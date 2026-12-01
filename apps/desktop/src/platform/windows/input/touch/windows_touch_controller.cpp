#include "windows_touch_controller.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>

#include "rd_log.h"
#include "windows_input_injector.h"

namespace crossdesk {
namespace {

// Windows cancels injected contacts that stop being updated, and a stationary
// contact otherwise ages into a press-and-hold gesture. UU re-sends an
// unchanged move for live contacts; the same heartbeat keeps a held finger from
// turning into a right-click on the host.
constexpr DWORD kKeepAliveIntervalMs = 120;

// POINTER_TOUCH_INFO::pressure is 0..1024, not the normalised wire value.
constexpr int kTouchPressureMax = 1024;

struct ContactGeometry {
  POINT centre;
  RECT rect;
};

ContactGeometry ComputeGeometry(const DisplayInfo& display,
                                const TouchPoint& point) {
  const int width_range = (std::max)(1, display.width - 1);
  const int height_range = (std::max)(1, display.height - 1);
  ContactGeometry geometry{};
  geometry.centre.x =
      display.left + static_cast<int>(std::lround(
                         std::clamp(point.x, 0.0f, 1.0f) * width_range));
  geometry.centre.y =
      display.top + static_cast<int>(std::lround(
                        std::clamp(point.y, 0.0f, 1.0f) * height_range));
  // A zero-area contact is ignored by parts of the input stack.
  const int radius_x = (std::max)(
      1, static_cast<int>(std::lround(std::clamp(point.radius_x, 0.0f, 1.0f) *
                                      display.width)));
  const int radius_y = (std::max)(
      1, static_cast<int>(std::lround(std::clamp(point.radius_y, 0.0f, 1.0f) *
                                      display.height)));
  geometry.rect = RECT{geometry.centre.x - radius_x, geometry.centre.y - radius_y,
                       geometry.centre.x + radius_x,
                       geometry.centre.y + radius_y};
  return geometry;
}

}  // namespace

PlatformTouchController::PlatformTouchController() = default;

PlatformTouchController::~PlatformTouchController() {
  StopKeepAlive();
  ReleaseAll();
}

bool PlatformTouchController::EnsureInitialized() {
  if (initialized_) return true;
  const UINT result = RunInjectionOnUserDesktop([]() -> UINT {
    if (InitializeTouchInjection(static_cast<UINT>(kMaxTouchPoints),
                                 TOUCH_FEEDBACK_DEFAULT)) {
      return 1;
    }
    const DWORD error = GetLastError();
    // A second initialization in the same process is refused, but injection
    // stays available and shares the existing contact budget.
    if (error == ERROR_ACCESS_DENIED) {
      SetLastError(ERROR_SUCCESS);
      return 1;
    }
    return 0;
  });
  if (result == 0) {
    LOG_WARN(
        "Touch injection unavailable, InitializeTouchInjection failed, error={}",
        GetLastError());
    return false;
  }
  initialized_ = true;
  LOG_INFO("Touch injection initialized, max_contacts={}", kMaxTouchPoints);
  return true;
}

bool PlatformTouchController::TouchInjectionSupported() {
  PlatformTouchController probe;
  return probe.EnsureInitialized();
}

PlatformTouchController::Slot* PlatformTouchController::FindSlotLocked(
    uint32_t remote_id) {
  for (Slot& slot : slots_) {
    if (slot.used && slot.remote_id == remote_id) return &slot;
  }
  return nullptr;
}

PlatformTouchController::Slot* PlatformTouchController::AcquireSlotLocked(
    uint32_t remote_id) {
  if (Slot* existing = FindSlotLocked(remote_id)) return existing;
  for (Slot& slot : slots_) {
    if (slot.used) continue;
    slot.used = true;
    slot.remote_id = remote_id;
    slot.info = POINTER_TOUCH_INFO{};
    return &slot;
  }
  return nullptr;
}

bool PlatformTouchController::InjectFrame(const POINTER_TOUCH_INFO* contacts,
                                          UINT count) {
  if (count == 0) return true;
  const UINT sent = RunInjectionOnUserDesktop([contacts, count]() -> UINT {
    if (!InjectTouchInput(count, contacts)) return 0;
    return count;
  });
  return sent == count;
}

int PlatformTouchController::SendTouchCommand(
    const RemoteAction& action, int display_index,
    const std::vector<DisplayInfo>& display_info_list) {
  if (action.type != ControlType::touch) return -1;
  if (display_index < 0 ||
      display_index >= static_cast<int>(display_info_list.size())) {
    LOG_WARN("Touch command skipped, invalid display_index={}, displays={}",
             display_index, display_info_list.size());
    return -1;
  }
  const DisplayInfo display = display_info_list[display_index];
  if (display.width <= 0 || display.height <= 0) {
    LOG_WARN("Touch command skipped, invalid display geometry {}x{}",
             display.width, display.height);
    return -1;
  }
  if (!EnsureInitialized()) return -1;

  const TouchPhase phase = action.t.phase;
  const std::size_t point_count =
      std::min(action.t.point_count, kMaxTouchPoints);

  // Windows rejects a frame that omits contacts which are still down
  // (InjectTouchInput answers ERROR_INVALID_PARAMETER), so every call carries
  // the complete contact set: unchanged contacts as UPDATE, plus the
  // transitions this frame actually introduces.
  std::array<POINTER_TOUCH_INFO, kMaxTouchPoints> frame{};
  UINT frame_count = 0;
  std::array<Slot*, kMaxTouchPoints> lifted{};
  UINT lifted_count = 0;
  std::array<Slot*, kMaxTouchPoints> pressed{};
  UINT pressed_count = 0;
  bool injection_failed = false;

  auto remember = [](std::array<Slot*, kMaxTouchPoints>& list, UINT& count,
                     Slot* slot) {
    for (UINT index = 0; index < count; ++index) {
      if (list[index] == slot) return;
    }
    if (count < kMaxTouchPoints) list[count++] = slot;
  };

  {
    std::lock_guard<std::mutex> lock(mutex_);

    // 1. Apply this frame's payload to contact state.
    if (phase == TouchPhase::cancel) {
      // Every live contact is cancelled below; payload points are irrelevant.
    } else {
      const bool ending = phase == TouchPhase::end;
      for (std::size_t index = 0; index < point_count; ++index) {
        const TouchPoint& point = action.t.points[index];
        Slot* slot = FindSlotLocked(point.id);
        bool newly_pressed = false;
        if (!slot && !ending) {
          // A move for an unknown contact means the controller started
          // mid-stream or a frame was lost: adopt it rather than drop it.
          slot = AcquireSlotLocked(point.id);
          newly_pressed = slot != nullptr;
        }
        if (!slot) {
          if (ending) continue;  // already lifted by an earlier frame
          LOG_WARN("Touch contact dropped, no free slot for id={}", point.id);
          continue;
        }
        const ContactGeometry geometry = ComputeGeometry(display, point);
        POINTER_TOUCH_INFO& contact = slot->info;
        contact.pointerInfo.pointerType = PT_TOUCH;
        // The slot index is the Windows pointer id, so one finger keeps one
        // contact for its whole lifetime and never collides with another.
        contact.pointerInfo.pointerId =
            static_cast<UINT32>(slot - slots_.data()) + 1;
        contact.pointerInfo.ptPixelLocation = geometry.centre;
        contact.touchFlags = TOUCH_FLAG_NONE;
        contact.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_ORIENTATION |
                            TOUCH_MASK_PRESSURE;
        contact.rcContact = geometry.rect;
        contact.orientation = static_cast<UINT32>(
            std::lround(std::clamp(point.angle, 0.0f, 359.0f)));
        contact.pressure = static_cast<UINT32>(std::lround(
            std::clamp(point.pressure, 0.0f, 1.0f) * kTouchPressureMax));
        if (ending) {
          remember(lifted, lifted_count, slot);
        } else if (newly_pressed) {
          remember(pressed, pressed_count, slot);
        }
      }
    }

    // 2. Emit the complete contact set with per-contact transition flags.
    for (Slot& slot : slots_) {
      if (!slot.used) continue;
      DWORD flags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE |
                    POINTER_FLAG_INCONTACT;
      const bool is_lifted =
          std::any_of(lifted.begin(), lifted.begin() + lifted_count,
                      [&slot](Slot* entry) { return entry == &slot; });
      const bool is_pressed =
          std::any_of(pressed.begin(), pressed.begin() + pressed_count,
                      [&slot](Slot* entry) { return entry == &slot; });
      if (phase == TouchPhase::cancel) {
        flags = POINTER_FLAG_CANCELED;
      } else if (is_lifted) {
        flags = POINTER_FLAG_UP;
      } else if (is_pressed) {
        flags = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE |
                POINTER_FLAG_INCONTACT;
      }
      POINTER_TOUCH_INFO contact = slot.info;
      contact.pointerInfo.pointerFlags = flags;
      slot.info = contact;
      frame[frame_count++] = contact;
    }

    if (frame_count > 0 && !InjectFrame(frame.data(), frame_count)) {
      const DWORD error = GetLastError();
      LOG_WARN(
          "Touch injection failed, phase={}, contacts={}, pointer_id={}, "
          "flags=0x{:X}, error={}",
          static_cast<int>(phase), frame_count,
          frame[0].pointerInfo.pointerId, frame[0].pointerInfo.pointerFlags,
          error);
      // Windows rejects every later frame that mentions a contact it never
      // accepted, so one rejected frame would poison the session: all following
      // frames fail with the same error and touch looks dead until restart.
      // Drop the whole table instead; the next START/MOVE re-acquires contacts.
      for (Slot& slot : slots_) {
        slot.used = false;
        slot.remote_id = 0;
        slot.info = POINTER_TOUCH_INFO{};
      }
      injection_failed = true;
      recovered_pending_ = true;
    } else {
      if (recovered_pending_) {
        recovered_pending_ = false;
        LOG_INFO("Touch injection recovered, phase={}, contacts={}",
                 static_cast<int>(phase), frame_count);
      }
      for (UINT index = 0; index < lifted_count; ++index) {
        lifted[index]->used = false;
        lifted[index]->remote_id = 0;
        lifted[index]->info = POINTER_TOUCH_INFO{};
      }
      if (phase == TouchPhase::cancel) {
        for (Slot& slot : slots_) {
          slot.used = false;
          slot.remote_id = 0;
          slot.info = POINTER_TOUCH_INFO{};
        }
      }
    }
  }

  if (injection_failed) {
    // No contacts are tracked any more, so nothing may keep re-injecting them.
    StopKeepAlive();
    return -1;
  }

  // Keep-alive is managed outside the contact lock: stopping joins a thread
  // that also reads the contact table.
  if (phase == TouchPhase::start) {
    StartKeepAlive();
  } else if (phase == TouchPhase::end || phase == TouchPhase::cancel) {
    if (!HasActiveContacts()) StopKeepAlive();
  }
  return 0;
}

bool PlatformTouchController::HasActiveContacts() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return std::any_of(slots_.begin(), slots_.end(),
                     [](const Slot& slot) { return slot.used; });
}

void PlatformTouchController::ReleaseAll() {
  StopKeepAlive();
  std::lock_guard<std::mutex> lock(mutex_);
  if (!initialized_) return;
  std::array<POINTER_TOUCH_INFO, kMaxTouchPoints> frame{};
  UINT frame_count = 0;
  for (Slot& slot : slots_) {
    if (!slot.used) continue;
    frame[frame_count] = slot.info;
    frame[frame_count].pointerInfo.pointerFlags = POINTER_FLAG_UP;
    ++frame_count;
  }
  if (frame_count == 0) return;
  if (!InjectFrame(frame.data(), frame_count)) {
    LOG_WARN("Touch release failed, contacts={}, error={}", frame_count,
             GetLastError());
    return;
  }
  for (Slot& slot : slots_) {
    if (!slot.used) continue;
    slot.used = false;
    slot.remote_id = 0;
    slot.info = POINTER_TOUCH_INFO{};
  }
  LOG_INFO("Released remote touch contacts, count={}", frame_count);
}

void PlatformTouchController::StartKeepAlive() {
  std::lock_guard<std::mutex> lock(keep_alive_mutex_);
  if (keep_alive_running_) return;
  keep_alive_stopping_ = false;
  keep_alive_running_ = true;
  keep_alive_ = std::thread([this] { KeepAliveLoop(); });
}

void PlatformTouchController::StopKeepAlive() {
  {
    std::lock_guard<std::mutex> lock(keep_alive_mutex_);
    if (!keep_alive_running_) return;
    keep_alive_stopping_ = true;
  }
  if (keep_alive_.joinable()) keep_alive_.join();
  std::lock_guard<std::mutex> lock(keep_alive_mutex_);
  keep_alive_running_ = false;
}

void PlatformTouchController::KeepAliveLoop() {
  for (;;) {
    {
      std::lock_guard<std::mutex> lock(keep_alive_mutex_);
      if (keep_alive_stopping_) return;
    }
    std::this_thread::sleep_for(
        std::chrono::milliseconds(kKeepAliveIntervalMs));
    {
      std::lock_guard<std::mutex> lock(keep_alive_mutex_);
      if (keep_alive_stopping_) return;
    }

    std::array<POINTER_TOUCH_INFO, kMaxTouchPoints> frame{};
    UINT frame_count = 0;
    {
      std::lock_guard<std::mutex> lock(mutex_);
      for (const Slot& slot : slots_) {
        if (!slot.used) continue;
        frame[frame_count] = slot.info;
        frame[frame_count].pointerInfo.pointerFlags = POINTER_FLAG_UPDATE |
                                                     POINTER_FLAG_INRANGE |
                                                     POINTER_FLAG_INCONTACT;
        ++frame_count;
      }
    }
    if (frame_count == 0) return;
    if (!InjectFrame(frame.data(), frame_count)) {
      LOG_DEBUG("Touch keep-alive injection failed, contacts={}", frame_count);
    }
  }
}

}  // namespace crossdesk
