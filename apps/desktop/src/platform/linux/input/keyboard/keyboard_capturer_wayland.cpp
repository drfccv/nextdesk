#include "keyboard_capturer.h"

#include <map>

#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
#include <X11/Xlib.h>
#include <X11/keysym.h>

#include <dbus/dbus.h>
#endif

#include "linux_evdev_keycode.h"
#include "rd_log.h"
#include "wayland_eis_input.h"
#include "wayland_portal_shared.h"

namespace crossdesk {

extern std::map<int, int> vkCodeToX11KeySym;

#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
namespace {

constexpr const char* kPortalBusName = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalObjectPath = "/org/freedesktop/portal/desktop";
constexpr const char* kPortalRemoteDesktopInterface =
    "org.freedesktop.portal.RemoteDesktop";
constexpr uint32_t kKeyboardReleased = 0u;
constexpr uint32_t kKeyboardPressed = 1u;

int NormalizeFallbackKeysym(int keysym) {
  if (keysym >= XK_A && keysym <= XK_Z) {
    return keysym - XK_A + XK_a;
  }
  return keysym;
}

void LogDbusError(const char* action, DBusError* error) {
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

bool PlatformKeyboardCapturer::InitWaylandPortal() {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (IsSharedWaylandPortalSessionCurrent(dbus_connection_, wayland_session_handle_))
    return true;
  CleanupWaylandPortal();
  SharedWaylandPortalSessionInfo session;
  if (!AcquireSharedWaylandPortalSession(WaylandPortalDevice::kKeyboard,
                                         &session)) return false;
  dbus_connection_ = session.connection;
  eis_ = std::move(session.eis);
  wayland_session_handle_ = std::move(session.session_handle);
  return true;
#else
  return false;
#endif
}

void PlatformKeyboardCapturer::CleanupWaylandPortal() {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (dbus_connection_) dbus_connection_unref(dbus_connection_);
#endif
  dbus_connection_ = nullptr;
  wayland_session_handle_.clear();
  eis_.reset();
}

int PlatformKeyboardCapturer::SendWaylandKeyboardCommand(int key_code, bool is_down,
                                                 uint32_t scan_code,
                                                 bool extended) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (!IsSharedWaylandPortalSessionCurrent(dbus_connection_,
                                           wayland_session_handle_)) {
    return -1;
  }

  const uint32_t key_state = is_down ? kKeyboardPressed : kKeyboardReleased;

  const int evdev_keycode =
      ResolveLinuxEvdevKeycodeFromWindowsKey(key_code, scan_code, extended);
  if (eis_) return evdev_keycode >= 0 && eis_->Key(evdev_keycode, is_down) ? 0 : -3;
  if (evdev_keycode >= 0 &&
      NotifyWaylandKeyboardKeycode(evdev_keycode, key_state)) {
    return 0;
  }

  const auto key_it = vkCodeToX11KeySym.find(key_code);
  if (key_it == vkCodeToX11KeySym.end()) {
    if (evdev_keycode >= 0) {
      LOG_ERROR(
          "Failed to send Wayland keyboard keycode event, vk_code={}, "
          "evdev_keycode={}, is_down={}",
          key_code, evdev_keycode, is_down);
      return -3;
    }
    return 0;
  }

  // Prefer keycode injection to preserve physical-key semantics and avoid
  // implicit Shift interpretation for uppercase keysyms.
  if (display_) {
    const int keysym = key_it->second;
    const KeyCode x11_keycode =
        XKeysymToKeycode(display_, static_cast<KeySym>(keysym));
    if (x11_keycode > 8) {
      const int x11_evdev_keycode = static_cast<int>(x11_keycode) - 8;
      if (NotifyWaylandKeyboardKeycode(x11_evdev_keycode, key_state)) {
        return 0;
      }
    }
  }

  const int keysym = key_it->second;
  const int fallback_keysym = NormalizeFallbackKeysym(keysym);
  if (NotifyWaylandKeyboardKeysym(fallback_keysym, key_state)) {
    return 0;
  }

  LOG_ERROR("Failed to send Wayland keyboard event, vk_code={}, is_down={}",
            key_code, is_down);
  return -3;
#else
  (void)key_code;
  (void)is_down;
  (void)scan_code;
  (void)extended;
  return -1;
#endif
}

bool PlatformKeyboardCapturer::NotifyWaylandKeyboardKeysym(int keysym, uint32_t state) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return SendWaylandPortalVoidCall(
      "NotifyKeyboardKeysym", [&](DBusMessageIter* iter) {
        const char* session_handle = wayland_session_handle_.c_str();
        int32_t key_sym = keysym;
        uint32_t key_state = state;
        dbus_message_iter_append_basic(iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        AppendEmptyOptionsDict(iter);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_INT32, &key_sym);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_UINT32, &key_state);
      });
#else
  (void)keysym;
  (void)state;
  return false;
#endif
}

bool PlatformKeyboardCapturer::NotifyWaylandKeyboardKeycode(int keycode,
                                                    uint32_t state) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return SendWaylandPortalVoidCall(
      "NotifyKeyboardKeycode", [&](DBusMessageIter* iter) {
        const char* session_handle = wayland_session_handle_.c_str();
        int32_t key_code = keycode;
        uint32_t key_state = state;
        dbus_message_iter_append_basic(iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        AppendEmptyOptionsDict(iter);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_INT32, &key_code);
        dbus_message_iter_append_basic(iter, DBUS_TYPE_UINT32, &key_state);
      });
#else
  (void)keycode;
  (void)state;
  return false;
#endif
}

bool PlatformKeyboardCapturer::SendWaylandPortalVoidCall(
    const char* method_name,
    const std::function<void(DBusMessageIter*)>& append_args) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  if (!dbus_connection_ || !method_name || method_name[0] == '\0') {
    return false;
  }

  DBusMessage* message = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, kPortalRemoteDesktopInterface,
      method_name);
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
