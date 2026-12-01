#include <algorithm>

#include <remote_action.h>
#include <cmath>
#include <cstring>

#include "mouse_controller.h"

#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
#include <dbus/dbus.h>
#endif

#include "rd_log.h"
#include "wayland_eis_input.h"
#include "wayland_portal_shared.h"

namespace crossdesk {

void PlatformMouseController::OnWaylandDisplayInfoListUpdated() {
  const uintptr_t stream0 =
      display_info_list_.empty()
          ? 0
          : reinterpret_cast<uintptr_t>(display_info_list_[0].handle);
  const int width0 =
      display_info_list_.empty() ? 0 : display_info_list_[0].width;
  const int height0 =
      display_info_list_.empty() ? 0 : display_info_list_[0].height;
  const bool should_log = !logged_wayland_display_info_ ||
                          stream0 != last_logged_wayland_stream_ ||
                          width0 != last_logged_wayland_width_ ||
                          height0 != last_logged_wayland_height_;

  if (!should_log) {
    return;
  }

  logged_wayland_display_info_ = true;
  last_logged_wayland_stream_ = stream0;
  last_logged_wayland_width_ = width0;
  last_logged_wayland_height_ = height0;

  for (size_t i = 0; i < display_info_list_.size(); ++i) {
    const auto& display = display_info_list_[i];
    LOG_INFO(
        "Wayland mouse display info [{}]: name={}, rect=({},{})->({},{}) "
        "size={}x{}, stream={}",
        i, display.name, display.left, display.top, display.right,
        display.bottom, display.width, display.height,
        reinterpret_cast<uintptr_t>(display.handle));
  }
}

#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
namespace {

constexpr const char* kPortalBusName = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalObjectPath = "/org/freedesktop/portal/desktop";
constexpr const char* kPortalRemoteDesktopInterface =
    "org.freedesktop.portal.RemoteDesktop";
constexpr uint32_t kPointerReleased = 0u;
constexpr uint32_t kPointerPressed = 1u;

constexpr uint32_t kPointerAxisVertical = 0u;
constexpr uint32_t kPointerAxisHorizontal = 1u;

constexpr int kBtnLeft = 0x110;
constexpr int kBtnRight = 0x111;
constexpr int kBtnMiddle = 0x112;

void LogDbusError(const char* action, DBusError* error) {
  if (action && error && dbus_error_is_set(error) &&
      strcmp(action, "NotifyPointerMotionAbsolute") == 0 && error->name &&
      strcmp(error->name, "org.freedesktop.DBus.Error.Failed") == 0 &&
      error->message && strcmp(error->message, "Invalid position") == 0) {
    return;
  }

  if (error && dbus_error_is_set(error)) {
    LOG_ERROR("{} failed: {} ({})", action,
              error->message ? error->message : "unknown",
              error->name ? error->name : "unknown");
  } else {
    LOG_ERROR("{} failed", action);
  }
}

void AppendEmptyOptionsDict(DBusMessageIter* iter) {
  DBusMessageIter options;
  dbus_message_iter_open_container(iter, DBUS_TYPE_ARRAY, "{sv}", &options);
  dbus_message_iter_close_container(iter, &options);
}

}  // namespace
#endif

bool PlatformMouseController::InitWaylandPortal() {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  CleanupWaylandPortal();
  SharedWaylandPortalSessionInfo session;
  if (!AcquireSharedWaylandPortalSession(WaylandPortalDevice::kPointer,
                                         &session)) return false;
  dbus_connection_ = session.connection;
  eis_ = std::move(session.eis);
  wayland_session_handle_ = std::move(session.session_handle);
  wayland_absolute_stream_id_ = session.stream_id;
  wayland_portal_space_width_ = session.width;
  wayland_portal_space_height_ = session.height;
  OnWaylandDisplayInfoListUpdated();
  return true;
#else
  return false;
#endif
}

void PlatformMouseController::CleanupWaylandPortal() {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (dbus_connection_) {
    dbus_connection_unref(dbus_connection_);
    dbus_connection_ = nullptr;
  }
#endif

  use_wayland_portal_ = false;
  wayland_session_handle_.clear();
  eis_.reset();
  last_display_index_ = -1;
  last_norm_x_ = -1.0;
  last_norm_y_ = -1.0;
  logged_wayland_display_info_ = false;
  last_logged_wayland_stream_ = 0;
  last_logged_wayland_width_ = 0;
  last_logged_wayland_height_ = 0;
  wayland_absolute_mode_ = WaylandAbsoluteMode::kUnknown;
  wayland_absolute_disabled_logged_ = false;
  wayland_absolute_stream_id_ = 0;
  wayland_portal_space_width_ = 0;
  wayland_portal_space_height_ = 0;
  pressed_buttons_ = 0;
}

int PlatformMouseController::SendWaylandMouseCommand(RemoteAction remote_action,
                                             int display_index) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (!IsSharedWaylandPortalSessionCurrent(dbus_connection_,
                                           wayland_session_handle_)) {
    return -1;
  }

  if (eis_) {
    bool sent = false;
    switch (remote_action.m.flag) {
      case MouseFlag::move:
        if (display_index != 0) return -2;
        sent = eis_->Move(remote_action.m.x, remote_action.m.y);
        break;
      case MouseFlag::left_down: case MouseFlag::left_up:
        sent = eis_->Button(kBtnLeft, remote_action.m.flag == MouseFlag::left_down);
        break;
      case MouseFlag::right_down: case MouseFlag::right_up:
        sent = eis_->Button(kBtnRight, remote_action.m.flag == MouseFlag::right_down);
        break;
      case MouseFlag::middle_down: case MouseFlag::middle_up:
        sent = eis_->Button(kBtnMiddle, remote_action.m.flag == MouseFlag::middle_down);
        break;
      default: break;
    }
    // The existing wheel handler normalizes platform wheel units. Its low-level
    // sender uses EIS below, never DBus Notify once EIS is connected.
    if (remote_action.m.flag == MouseFlag::move ||
        (static_cast<int>(remote_action.m.flag) >= 1 &&
         static_cast<int>(remote_action.m.flag) <= 6)) return sent ? 0 : -3;
  }
  switch (remote_action.m.flag) {
    case MouseFlag::move: {
      if (display_index < 0 ||
          display_index >= static_cast<int>(display_info_list_.size())) {
        LOG_ERROR("Invalid display index for Wayland mouse move: {}",
                  display_index);
        return -2;
      }
      if (wayland_absolute_stream_id_ == 0) {
        if (!wayland_absolute_disabled_logged_) {
          wayland_absolute_disabled_logged_ = true;
          LOG_ERROR(
              "Wayland absolute pointer stream id is missing; cannot send "
              "pointer motion");
        }
        return -3;
      }
      if (wayland_absolute_mode_ == WaylandAbsoluteMode::kDisabled) {
        if (!wayland_absolute_disabled_logged_) {
          wayland_absolute_disabled_logged_ = true;
          LOG_ERROR(
              "Wayland absolute pointer mode is unavailable for current "
              "portal session");
        }
        return -3;
      }

      const DisplayInfo& display_info = display_info_list_[display_index];
      const int width = std::max(display_info.width, 1);
      const int height = std::max(display_info.height, 1);

      const double norm_x =
          std::clamp(static_cast<double>(remote_action.m.x), 0.0, 1.0);
      const double norm_y =
          std::clamp(static_cast<double>(remote_action.m.y), 0.0, 1.0);

      if (last_display_index_ == display_index &&
          std::abs(norm_x - last_norm_x_) < 1e-6 &&
          std::abs(norm_y - last_norm_y_) < 1e-6) {
        return 0;
      }

      const uint32_t stream = wayland_absolute_stream_id_;
      const int portal_width =
          wayland_portal_space_width_ > 0 ? wayland_portal_space_width_ : width;
      const int portal_height = wayland_portal_space_height_ > 0
                                    ? wayland_portal_space_height_
                                    : height;
      const double abs_x = norm_x * static_cast<double>(width);
      const double abs_y = norm_y * static_cast<double>(height);
      const double max_x = std::nextafter(static_cast<double>(width), 0.0);
      const double max_y = std::nextafter(static_cast<double>(height), 0.0);
      const double send_x = std::clamp(abs_x, 0.0, std::max(max_x, 0.0));
      const double send_y = std::clamp(abs_y, 0.0, std::max(max_y, 0.0));
      const bool can_use_relative = last_display_index_ == display_index &&
                                    last_norm_x_ >= 0.0 && last_norm_y_ >= 0.0;
      const double rel_dx =
          (norm_x - last_norm_x_) * static_cast<double>(portal_width);
      const double rel_dy =
          (norm_y - last_norm_y_) * static_cast<double>(portal_height);

      auto accept_motion = [&]() {
        last_display_index_ = display_index;
        last_norm_x_ = norm_x;
        last_norm_y_ = norm_y;
        wayland_absolute_disabled_logged_ = false;
        return 0;
      };

      auto try_relative_fallback = [&]() -> bool {
        if (!can_use_relative) {
          return false;
        }
        if (std::abs(rel_dx) < 1e-6 && std::abs(rel_dy) < 1e-6) {
          return false;
        }
        if (NotifyWaylandPointerMotion(rel_dx, rel_dy)) {
          return true;
        }
        return false;
      };

      if (wayland_absolute_mode_ == WaylandAbsoluteMode::kDisabled) {
        if (try_relative_fallback()) {
          return accept_motion();
        }
        if (!wayland_absolute_disabled_logged_) {
          wayland_absolute_disabled_logged_ = true;
          LOG_ERROR("NotifyPointerMotionAbsolute rejected by portal backend");
        }
        return -3;
      }

      if (wayland_absolute_mode_ == WaylandAbsoluteMode::kPixels) {
        if (NotifyWaylandPointerMotionAbsolute(stream, send_x, send_y)) {
          return accept_motion();
        }
        if (try_relative_fallback()) {
          return accept_motion();
        }
      } else if (wayland_absolute_mode_ == WaylandAbsoluteMode::kUnknown) {
        if (NotifyWaylandPointerMotionAbsolute(stream, send_x, send_y)) {
          wayland_absolute_mode_ = WaylandAbsoluteMode::kPixels;
          LOG_INFO(
              "Wayland absolute pointer mode selected: pixel coordinates "
              "(pointer space {}x{})",
              width, height);
          return accept_motion();
        }
        if (try_relative_fallback()) {
          return accept_motion();
        }
      }

      if (!wayland_absolute_disabled_logged_) {
        wayland_absolute_disabled_logged_ = true;
        LOG_ERROR("NotifyPointerMotionAbsolute rejected by portal backend");
      }
      return -3;
    }
    case MouseFlag::left_down:
      if (!NotifyWaylandPointerButton(kBtnLeft, kPointerPressed)) {
        return -3;
      }
      break;
    case MouseFlag::left_up:
      if (!NotifyWaylandPointerButton(kBtnLeft, kPointerReleased)) {
        return -3;
      }
      break;
    case MouseFlag::right_down:
      if (!NotifyWaylandPointerButton(kBtnRight, kPointerPressed)) {
        return -3;
      }
      break;
    case MouseFlag::right_up:
      if (!NotifyWaylandPointerButton(kBtnRight, kPointerReleased)) {
        return -3;
      }
      break;
    case MouseFlag::middle_down:
      if (!NotifyWaylandPointerButton(kBtnMiddle, kPointerPressed)) {
        return -3;
      }
      break;
    case MouseFlag::middle_up:
      if (!NotifyWaylandPointerButton(kBtnMiddle, kPointerReleased)) {
        return -3;
      }
      break;
    case MouseFlag::wheel_vertical: {
      if (remote_action.m.s == 0) {
        return 0;
      }
      if (!NotifyWaylandPointerAxisDiscrete(kPointerAxisVertical,
                                            remote_action.m.s)) {
        return -3;
      }
      break;
    }
    case MouseFlag::wheel_horizontal: {
      if (remote_action.m.s == 0) {
        return 0;
      }
      if (!NotifyWaylandPointerAxisDiscrete(kPointerAxisHorizontal,
                                            remote_action.m.s)) {
        return -3;
      }
      break;
    }
  }

  return 0;
#else
  (void)remote_action;
  (void)display_index;
  return -1;
#endif
}

bool PlatformMouseController::NotifyWaylandPointerMotion(double dx, double dy) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return SendWaylandPortalVoidCall(
      "NotifyPointerMotion", [&](DBusMessageIter* iter) {
        const char* session_handle = wayland_session_handle_.c_str();
        dbus_message_iter_append_basic(iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        AppendEmptyOptionsDict(iter);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_DOUBLE, &dx);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_DOUBLE, &dy);
      });
#else
  (void)dx;
  (void)dy;
  return false;
#endif
}

bool PlatformMouseController::NotifyWaylandPointerMotionAbsolute(uint32_t stream,
                                                         double x, double y) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return SendWaylandPortalVoidCall(
      "NotifyPointerMotionAbsolute", [&](DBusMessageIter* iter) {
        const char* session_handle = wayland_session_handle_.c_str();
        uint32_t stream_id = stream;
        dbus_message_iter_append_basic(iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        AppendEmptyOptionsDict(iter);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_UINT32, &stream_id);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_DOUBLE, &x);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_DOUBLE, &y);
      });
#else
  (void)stream;
  (void)x;
  (void)y;
  return false;
#endif
}

bool PlatformMouseController::NotifyWaylandPointerButton(int button, uint32_t state) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return SendWaylandPortalVoidCall(
      "NotifyPointerButton", [&](DBusMessageIter* iter) {
        const char* session_handle = wayland_session_handle_.c_str();
        int32_t btn = button;
        uint32_t btn_state = state;
        dbus_message_iter_append_basic(iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        AppendEmptyOptionsDict(iter);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_INT32, &btn);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_UINT32, &btn_state);
      });
#else
  (void)button;
  (void)state;
  return false;
#endif
}

bool PlatformMouseController::NotifyWaylandPointerAxisDiscrete(uint32_t axis,
                                                       int32_t steps) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (eis_) return eis_->Scroll(axis, steps);
  return SendWaylandPortalVoidCall(
      "NotifyPointerAxisDiscrete", [&](DBusMessageIter* iter) {
        const char* session_handle = wayland_session_handle_.c_str();
        uint32_t axis_id = axis;
        int32_t discrete_steps = steps;
        dbus_message_iter_append_basic(iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        AppendEmptyOptionsDict(iter);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_UINT32, &axis_id);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_INT32, &discrete_steps);
      });
#else
  (void)axis;
  (void)steps;
  return false;
#endif
}

bool PlatformMouseController::SendWaylandPortalVoidCall(
    const char* method_name,
    const std::function<void(DBusMessageIter*)>& append_args) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (!dbus_connection_ || !method_name || method_name[0] == '\0') {
    return false;
  }

  DBusMessage* message =
      dbus_message_new_method_call(kPortalBusName, kPortalObjectPath,
                                   kPortalRemoteDesktopInterface, method_name);
  if (!message) {
    LOG_ERROR("Failed to allocate {} message", method_name);
    return false;
  }

  DBusMessageIter iter;
  dbus_message_iter_init_append(message, &iter);
  if (append_args) {
    append_args(&iter);
  }

  DBusError error;
  dbus_error_init(&error);
  DBusMessage* reply = dbus_connection_send_with_reply_and_block(
      dbus_connection_, message, 5000, &error);
  dbus_message_unref(message);
  if (!reply) {
    LogDbusError(method_name, &error);
    dbus_error_free(&error);
    return false;
  }

  if (dbus_message_get_type(reply) == DBUS_MESSAGE_TYPE_ERROR) {
    const char* error_name = dbus_message_get_error_name(reply);
    LOG_ERROR("{} returned DBus error: {}", method_name,
              error_name ? error_name : "unknown");
    dbus_message_unref(reply);
    return false;
  }

  dbus_message_unref(reply);
  return true;
#else
  (void)method_name;
  (void)append_args;
  return false;
#endif
}

}  // namespace crossdesk
