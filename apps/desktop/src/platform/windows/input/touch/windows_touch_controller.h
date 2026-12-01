/*
 * Multi-point touch injection for the Windows host.
 *
 * CrossDesk's mouse path emits synthetic mouse events, which cannot produce
 * gestures: no pinch, no two-finger scroll in apps, no pen/touch-only UI. This
 * module injects real WM_POINTER contacts through InitializeTouchInjection /
 * InjectTouchInput so the remote session sees the same multi-touch input an
 * attached touchscreen would produce.
 */

#ifndef _WINDOWS_TOUCH_CONTROLLER_H_
#define _WINDOWS_TOUCH_CONTROLLER_H_

#include <Windows.h>
#include <winuser.h>

#include <array>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

#include <remote_action.h>

#include "display_info.h"

namespace crossdesk {

class PlatformTouchController {
 public:
  PlatformTouchController();
  ~PlatformTouchController();

  PlatformTouchController(const PlatformTouchController&) = delete;
  PlatformTouchController& operator=(const PlatformTouchController&) = delete;

  // Injects one batched touch frame for |display_index|. Returns 0 when every
  // contact in the frame was accepted, -1 otherwise.
  int SendTouchCommand(const RemoteAction& action, int display_index,
                       const std::vector<DisplayInfo>& display_info_list);

  // Lifts every contact this process still holds. Safe to call with no
  // geometry, on disconnect, on queue overflow and during shutdown.
  void ReleaseAll();

  bool HasActiveContacts() const;

  // True when this process can inject touch at all. Probed without injecting
  // anything; used to decide whether to advertise the host capability.
  static bool TouchInjectionSupported();

 private:
  struct Slot {
    uint32_t remote_id = 0;
    bool used = false;
    POINTER_TOUCH_INFO info{};
  };

  // Lazily performs InitializeTouchInjection for this process.
  bool EnsureInitialized();

  // Injects |count| contacts as one frame.
  bool InjectFrame(const POINTER_TOUCH_INFO* contacts, UINT count);

  // Re-sends the current contacts so Windows does not age a stationary finger
  // into a press-and-hold gesture or cancel a stale contact. Mirrors UU's
  // keep-alive touch move.
  void StartKeepAlive();
  void StopKeepAlive();
  void KeepAliveLoop();

  Slot* FindSlotLocked(uint32_t remote_id);
  Slot* AcquireSlotLocked(uint32_t remote_id);

  mutable std::mutex mutex_;
  std::array<Slot, kMaxTouchPoints> slots_{};
  bool initialized_ = false;
  // Set when a frame was rejected, so the next accepted frame can report that
  // injection recovered instead of failing silently forever.
  bool recovered_pending_ = false;

  std::mutex keep_alive_mutex_;
  std::thread keep_alive_;
  bool keep_alive_running_ = false;
  bool keep_alive_stopping_ = false;
};

}  // namespace crossdesk

#endif
