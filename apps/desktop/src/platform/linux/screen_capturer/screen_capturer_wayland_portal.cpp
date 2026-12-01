#include "screen_capturer_wayland.h"

#include <remote_action.h>
#include "screen_capturer_wayland_build.h"
#include "wayland_eis_input.h"
#include "wayland_portal_shared.h"

#if CROSSDESK_WAYLAND_BUILD_ENABLED

#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <cstring>
#include <functional>
#include <string>

#include "private_file.h"
#include "rd_log.h"
#include "shared_cursor_state.h"

namespace crossdesk {

namespace {

constexpr const char* kPortalBusName = "org.freedesktop.portal.Desktop";
constexpr const char* kPortalObjectPath = "/org/freedesktop/portal/desktop";
constexpr const char* kPortalRemoteDesktopInterface =
    "org.freedesktop.portal.RemoteDesktop";
constexpr const char* kPortalScreenCastInterface =
    "org.freedesktop.portal.ScreenCast";
constexpr const char* kPortalRequestInterface =
    "org.freedesktop.portal.Request";
constexpr const char* kPortalSessionInterface =
    "org.freedesktop.portal.Session";
constexpr const char* kPortalRequestPathPrefix =
    "/org/freedesktop/portal/desktop/request/";
constexpr const char* kPortalSessionPathPrefix =
    "/org/freedesktop/portal/desktop/session/";

constexpr uint32_t kScreenCastSourceMonitor = 1u;
constexpr uint32_t kCursorModeHidden = 1u;
constexpr uint32_t kCursorModeEmbedded = 2u;
constexpr uint32_t kCursorModeMetadata = 4u;
constexpr uint32_t kRemoteDesktopDeviceKeyboard = 1u;
constexpr uint32_t kRemoteDesktopDevicePointer = 2u;

std::string MakeToken(const char* prefix) {
  const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
  return std::string(prefix) + "_" + std::to_string(now);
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

void AppendDictEntryString(DBusMessageIter* dict, const char* key,
                           const std::string& value) {
  DBusMessageIter entry;
  DBusMessageIter variant;
  const char* key_cstr = key;
  const char* value_cstr = value.c_str();

  dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
  dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key_cstr);
  dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "s", &variant);
  dbus_message_iter_append_basic(&variant, DBUS_TYPE_STRING, &value_cstr);
  dbus_message_iter_close_container(&entry, &variant);
  dbus_message_iter_close_container(dict, &entry);
}

void AppendDictEntryUint32(DBusMessageIter* dict, const char* key,
                           uint32_t value) {
  DBusMessageIter entry;
  DBusMessageIter variant;
  const char* key_cstr = key;

  dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
  dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key_cstr);
  dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "u", &variant);
  dbus_message_iter_append_basic(&variant, DBUS_TYPE_UINT32, &value);
  dbus_message_iter_close_container(&entry, &variant);
  dbus_message_iter_close_container(dict, &entry);
}

void AppendDictEntryBool(DBusMessageIter* dict, const char* key, bool value) {
  DBusMessageIter entry;
  DBusMessageIter variant;
  const char* key_cstr = key;
  dbus_bool_t bool_value = value ? TRUE : FALSE;

  dbus_message_iter_open_container(dict, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
  dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &key_cstr);
  dbus_message_iter_open_container(&entry, DBUS_TYPE_VARIANT, "b", &variant);
  dbus_message_iter_append_basic(&variant, DBUS_TYPE_BOOLEAN, &bool_value);
  dbus_message_iter_close_container(&entry, &variant);
  dbus_message_iter_close_container(dict, &entry);
}

bool ReadIntLike(DBusMessageIter* iter, int* value) {
  if (!iter || !value) {
    return false;
  }

  const int type = dbus_message_iter_get_arg_type(iter);
  if (type == DBUS_TYPE_INT32) {
    int32_t temp = 0;
    dbus_message_iter_get_basic(iter, &temp);
    *value = static_cast<int>(temp);
    return true;
  }

  if (type == DBUS_TYPE_UINT32) {
    uint32_t temp = 0;
    dbus_message_iter_get_basic(iter, &temp);
    *value = static_cast<int>(temp);
    return true;
  }

  return false;
}

bool ReadPathLikeVariant(DBusMessageIter* variant, std::string* value) {
  if (!variant || !value) {
    return false;
  }

  const int type = dbus_message_iter_get_arg_type(variant);
  if (type == DBUS_TYPE_OBJECT_PATH || type == DBUS_TYPE_STRING) {
    const char* temp = nullptr;
    dbus_message_iter_get_basic(variant, &temp);
    if (temp && temp[0] != '\0') {
      *value = temp;
      return true;
    }
  }

  return false;
}

std::string BuildSessionHandleFromRequestPath(
    const std::string& request_path, const std::string& session_handle_token) {
  if (request_path.rfind(kPortalRequestPathPrefix, 0) != 0 ||
      session_handle_token.empty()) {
    return "";
  }

  const size_t sender_start = strlen(kPortalRequestPathPrefix);
  const size_t token_sep = request_path.find('/', sender_start);
  if (token_sep == std::string::npos || token_sep <= sender_start) {
    return "";
  }

  const std::string sender =
      request_path.substr(sender_start, token_sep - sender_start);
  if (sender.empty()) {
    return "";
  }

  return std::string(kPortalSessionPathPrefix) + sender + "/" +
         session_handle_token;
}

struct PortalResponseState {
  std::string request_path;
  bool received = false;
  DBusMessage* message = nullptr;
};

DBusHandlerResult HandlePortalResponseSignal(DBusConnection* connection,
                                             DBusMessage* message,
                                             void* user_data) {
  auto* state = static_cast<PortalResponseState*>(user_data);
  if (!state || !message) {
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  }

  if (!dbus_message_is_signal(message, kPortalRequestInterface, "Response")) {
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  }

  const char* path = dbus_message_get_path(message);
  if (!path || state->request_path != path) {
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  }

  if (state->message) {
    dbus_message_unref(state->message);
    state->message = nullptr;
  }

  state->message = dbus_message_ref(message);
  state->received = true;
  return DBUS_HANDLER_RESULT_HANDLED;
}

DBusMessage* WaitForPortalResponse(DBusConnection* connection,
                                   const std::string& request_path,
                                   const std::atomic<bool>& running,
                                   int timeout_ms = 120000) {
  if (!connection || request_path.empty()) {
    return nullptr;
  }

  PortalResponseState state;
  state.request_path = request_path;

  DBusError error;
  dbus_error_init(&error);

  const std::string match_rule =
      "type='signal',sender='org.freedesktop.portal.Desktop',interface='" +
      std::string(kPortalRequestInterface) +
      "',member='Response',path='" + request_path + "'";
  dbus_bus_add_match(connection, match_rule.c_str(), &error);
  if (dbus_error_is_set(&error)) {
    LogDbusError("dbus_bus_add_match", &error);
    dbus_error_free(&error);
    return nullptr;
  }

  dbus_connection_add_filter(connection, HandlePortalResponseSignal, &state,
                             nullptr);

  auto deadline =
      std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
  while (running.load() && !state.received &&
         std::chrono::steady_clock::now() < deadline) {
    dbus_connection_read_write(connection, 100);
    while (dbus_connection_dispatch(connection) == DBUS_DISPATCH_DATA_REMAINS) {
    }
  }

  dbus_connection_remove_filter(connection, HandlePortalResponseSignal, &state);

  DBusError remove_error;
  dbus_error_init(&remove_error);
  dbus_bus_remove_match(connection, match_rule.c_str(), &remove_error);
  if (dbus_error_is_set(&remove_error)) {
    dbus_error_free(&remove_error);
  }

  return state.message;
}

bool ExtractRequestPath(DBusMessage* reply, std::string* request_path) {
  if (!reply || !request_path) {
    return false;
  }

  const char* path = nullptr;
  DBusError error;
  dbus_error_init(&error);
  const dbus_bool_t ok = dbus_message_get_args(
      reply, &error, DBUS_TYPE_OBJECT_PATH, &path, DBUS_TYPE_INVALID);
  if (!ok || !path) {
    LogDbusError("dbus_message_get_args(request_path)", &error);
    dbus_error_free(&error);
    return false;
  }

  *request_path = path;
  return true;
}

bool ExtractPortalResponse(DBusMessage* message, uint32_t* response_code,
                           DBusMessageIter* results_array) {
  if (!message || !response_code || !results_array) {
    return false;
  }

  DBusMessageIter iter;
  if (!dbus_message_iter_init(message, &iter) ||
      dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_UINT32) {
    return false;
  }

  dbus_message_iter_get_basic(&iter, response_code);
  if (!dbus_message_iter_next(&iter) ||
      dbus_message_iter_get_arg_type(&iter) != DBUS_TYPE_ARRAY) {
    return false;
  }

  *results_array = iter;
  return true;
}

bool SendPortalRequestAndHandleResponse(
    DBusConnection* connection, const char* interface_name,
    const char* method_name, const char* action_name,
    const std::function<bool(DBusMessage*)>& append_message_args,
    const std::atomic<bool>& running,
    const std::function<bool(uint32_t, DBusMessageIter*)>& handle_results,
    std::string* request_path_out = nullptr) {
  if (!connection || !interface_name || interface_name[0] == '\0' ||
      !method_name || method_name[0] == '\0') {
    return false;
  }

  DBusMessage* message = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, interface_name, method_name);
  if (!message) {
    LOG_ERROR("Failed to allocate {} message", method_name);
    return false;
  }

  if (append_message_args && !append_message_args(message)) {
    dbus_message_unref(message);
    LOG_ERROR("{} arguments are malformed", method_name);
    return false;
  }

  DBusError error;
  dbus_error_init(&error);
  DBusMessage* reply = dbus_connection_send_with_reply_and_block(
      connection, message, -1, &error);
  dbus_message_unref(message);
  if (!reply) {
    LogDbusError(action_name ? action_name : method_name, &error);
    dbus_error_free(&error);
    return false;
  }

  std::string request_path;
  const bool got_request_path = ExtractRequestPath(reply, &request_path);
  dbus_message_unref(reply);
  if (!got_request_path) {
    return false;
  }
  if (request_path_out) {
    *request_path_out = request_path;
  }

  DBusMessage* response =
      WaitForPortalResponse(connection, request_path, running);
  if (!response) {
    if (running) LOG_ERROR("Timed out waiting for {} response", method_name);
    return false;
  }

  uint32_t response_code = 1;
  DBusMessageIter results;
  const bool parsed = ExtractPortalResponse(response, &response_code, &results);
  if (!parsed) {
    dbus_message_unref(response);
    LOG_ERROR("{} response was malformed", method_name);
    return false;
  }

  const bool ok = handle_results ? handle_results(response_code, &results)
                                 : (response_code == 0);
  dbus_message_unref(response);
  return ok;
}

}  // namespace

namespace {

// Opt-in is deliberately separate from the incoming connection/auth settings.
std::filesystem::path RestoreTokenPath() {
  const char* enabled = std::getenv("NEXTDESK_WAYLAND_PERSIST");
  if (!enabled || std::strcmp(enabled, "1") != 0) return {};
  const char* state_home = std::getenv("XDG_STATE_HOME");
  if (state_home && state_home[0] == '/')
    return std::filesystem::path(state_home) / "nextdesk" / "wayland-restore-token";
  const char* home = std::getenv("HOME");
  if (!home || home[0] != '/') return {};
  return std::filesystem::path(home) / ".local/state/nextdesk/wayland-restore-token";
}

std::string ReadRestoreToken(const std::filesystem::path& path) {
  try {
    auto token = private_file::Read(path);
    if (token.size() <= 4096 && token.find('\0') == std::string::npos &&
        dbus_validate_utf8(token.c_str(), nullptr)) return token;
  } catch (...) {
    LOG_WARN("Could not read the private Wayland restore token");
  }
  return {};
}

// The installed Linux packages supply crossdesk.desktop. A portable build
// without that desktop entry still works interactively if registration fails.
void RegisterPortalAppId(DBusConnection* connection) {
  auto* request = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, "org.freedesktop.host.portal.Registry",
      "Register");
  if (!request) return;
  const char* app_id = "crossdesk";
  DBusMessageIter args, options;
  dbus_message_iter_init_append(request, &args);
  dbus_message_iter_append_basic(&args, DBUS_TYPE_STRING, &app_id);
  dbus_message_iter_open_container(&args, DBUS_TYPE_ARRAY, "{sv}", &options);
  dbus_message_iter_close_container(&args, &options);
  DBusError error = DBUS_ERROR_INIT;
  auto* reply = dbus_connection_send_with_reply_and_block(connection, request,
                                                          1000, &error);
  dbus_message_unref(request);
  if (reply) {
    dbus_message_unref(reply);
    LOG_INFO("Wayland portal registered application ID crossdesk");
  } else {
    LOG_INFO("Wayland Portal app registration not available; using desktop identity");
  }
  dbus_error_free(&error);
}

bool ReadPortalUintProperty(DBusConnection* connection, const char* interface,
                            const char* property, uint32_t* value,
                            bool* unsupported = nullptr) {
  if (unsupported) *unsupported = false;
  auto* request = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, DBUS_INTERFACE_PROPERTIES, "Get");
  if (!request) return false;
  if (!dbus_message_append_args(request, DBUS_TYPE_STRING, &interface,
                                DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID)) {
    dbus_message_unref(request);
    return false;
  }
  DBusError error = DBUS_ERROR_INIT;
  auto* reply = dbus_connection_send_with_reply_and_block(connection, request,
                                                          3000, &error);
  dbus_message_unref(request);
  if (!reply) {
    const bool missing = dbus_error_has_name(&error, DBUS_ERROR_UNKNOWN_INTERFACE) ||
                         dbus_error_has_name(&error, DBUS_ERROR_UNKNOWN_PROPERTY) ||
                         dbus_error_has_name(&error, DBUS_ERROR_INVALID_ARGS);
    if (unsupported) *unsupported = missing;
    if (!missing) LogDbusError(property, &error);
    dbus_error_free(&error);
    return false;
  }
  DBusMessageIter args, variant;
  bool ok = dbus_message_iter_init(reply, &args) &&
            dbus_message_iter_get_arg_type(&args) == DBUS_TYPE_VARIANT;
  if (ok) {
    dbus_message_iter_recurse(&args, &variant);
    ok = dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_UINT32;
    if (ok) dbus_message_iter_get_basic(&variant, value);
  }
  dbus_message_unref(reply);
  return ok;
}

}  // namespace

bool ScreenCapturerWayland::DiscoverPortalCapabilities() {
  requested_devices_ = granted_devices_ = remote_desktop_version_ = 0;
  portal_closed_ = false;
  restore_token_path_.clear();
  stream_mapping_id_.clear();
  uint32_t devices = 0;
  bool unsupported = false;
  if (!ReadPortalUintProperty(dbus_connection_, kPortalRemoteDesktopInterface,
                              "AvailableDeviceTypes", &devices, &unsupported) &&
      !unsupported) return false;
  requested_devices_ = devices &
      (kRemoteDesktopDevicePointer | kRemoteDesktopDeviceKeyboard);
  if (!requested_devices_) {
    LOG_INFO("Wayland RemoteDesktop input is unavailable; requesting view-only ScreenCast");
  } else if (ReadPortalUintProperty(dbus_connection_, kPortalRemoteDesktopInterface,
                                    "version", &remote_desktop_version_) &&
             remote_desktop_version_ >= 2) {
    restore_token_path_ = RestoreTokenPath();
  }
  return true;
}

namespace {
struct CapturePortalWatch {
  std::string path;
  bool* closed;
};

DBusHandlerResult HandleCapturePortalClosed(DBusConnection*, DBusMessage* message,
                                           void* data) {
  auto& watch = *static_cast<CapturePortalWatch*>(data);
  if (!dbus_message_is_signal(message, kPortalSessionInterface, "Closed") ||
      !dbus_message_has_path(message, watch.path.c_str()))
    return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
  *watch.closed = true;
  return DBUS_HANDLER_RESULT_HANDLED;
}
}  // namespace

bool ScreenCapturerWayland::WatchPortalSession() {
  DBusError error = DBUS_ERROR_INIT;
  const std::string match =
      "type='signal',sender='org.freedesktop.portal.Desktop',interface='" +
      std::string(kPortalSessionInterface) + "',member='Closed',path='" +
      session_handle_ + "'";
  dbus_bus_add_match(dbus_connection_, match.c_str(), &error);
  if (dbus_error_is_set(&error)) {
    LogDbusError("Watch Session.Closed", &error);
    dbus_error_free(&error);
    return false;
  }
  auto watch = std::make_unique<CapturePortalWatch>(
      CapturePortalWatch{session_handle_, &portal_closed_});
  if (!dbus_connection_add_filter(dbus_connection_, HandleCapturePortalClosed,
                                  watch.get(), [](void* data) {
                                    delete static_cast<CapturePortalWatch*>(data);
                                  })) return false;
  portal_close_watch_ = watch.release();
  return true;
}

void ScreenCapturerWayland::StopWatchingPortalSession() {
  if (!portal_close_watch_) return;
  dbus_connection_remove_filter(dbus_connection_, HandleCapturePortalClosed,
                                portal_close_watch_);
  portal_close_watch_ = nullptr;
}

bool ScreenCapturerWayland::PortalSessionIsOpen() {
  if (portal_closed_ || !dbus_connection_) return false;
  const bool connected = dbus_connection_read_write(dbus_connection_, 0);
  // Dispatch instead of popping: Notify calls on input workers can have a
  // pending method reply on this same D-Bus connection.
  while (dbus_connection_dispatch(dbus_connection_) == DBUS_DISPATCH_DATA_REMAINS) {}
  if (!connected || portal_closed_) {
    running_ = false;
    UnpublishSharedWaylandPortalSession(dbus_connection_);
    LOG_INFO("Wayland portal session closed or disconnected; stopping capture and input");
    portal_closed_ = true;
  }
  return !portal_closed_;
}

void ScreenCapturerWayland::PublishPortalSession() {
  if (!granted_devices_) {
    LOG_INFO("Wayland portal session ready: view-only");
    return;
  }
  if (!PublishSharedWaylandPortalSession({
          dbus_connection_, session_handle_, pipewire_node_id_, logical_width_,
          logical_height_, (granted_devices_ & kRemoteDesktopDevicePointer) != 0,
          (granted_devices_ & kRemoteDesktopDeviceKeyboard) != 0, eis_})) {
    LOG_WARN("Failed to publish shared Wayland portal session; input is disabled");
  }
}

bool ScreenCapturerWayland::ConnectSessionBus() {
  if (dbus_connection_) {
    return true;
  }
  if (!dbus_threads_init_default()) return false;

  DBusError error;
  dbus_error_init(&error);

  dbus_connection_ = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
  if (!dbus_connection_) {
    LogDbusError("dbus_bus_get_private", &error);
    dbus_error_free(&error);
    return false;
  }

  dbus_connection_set_exit_on_disconnect(dbus_connection_, FALSE);
  RegisterPortalAppId(dbus_connection_);
  return true;
}

bool ScreenCapturerWayland::CreatePortalSession() {
  if (!dbus_connection_) {
    return false;
  }

  const std::string session_handle_token = MakeToken("crossdesk_session");
  std::string request_path;
  const bool ok = SendPortalRequestAndHandleResponse(
      dbus_connection_, requested_devices_ ? kPortalRemoteDesktopInterface
                                            : kPortalScreenCastInterface,
      "CreateSession",
      "CreateSession",
      [&](DBusMessage* message) {
        DBusMessageIter iter;
        DBusMessageIter options;
        dbus_message_iter_init_append(message, &iter);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}",
                                         &options);
        AppendDictEntryString(&options, "session_handle_token",
                              session_handle_token);
        AppendDictEntryString(&options, "handle_token",
                              MakeToken("crossdesk_req"));
        dbus_message_iter_close_container(&iter, &options);
        return true;
      },
      running_,
      [&](uint32_t response_code, DBusMessageIter* results) {
        if (response_code != 0) {
          LOG_ERROR("CreateSession was denied or malformed, response={}",
                    response_code);
          return false;
        }

        DBusMessageIter dict;
        dbus_message_iter_recurse(results, &dict);
        while (dbus_message_iter_get_arg_type(&dict) != DBUS_TYPE_INVALID) {
          if (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter entry;
            dbus_message_iter_recurse(&dict, &entry);

            const char* key = nullptr;
            dbus_message_iter_get_basic(&entry, &key);
            if (key && dbus_message_iter_next(&entry) &&
                dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT &&
                strcmp(key, "session_handle") == 0) {
              DBusMessageIter variant;
              std::string parsed_handle;
              dbus_message_iter_recurse(&entry, &variant);
              if (ReadPathLikeVariant(&variant, &parsed_handle) &&
                  !parsed_handle.empty()) {
                session_handle_ = parsed_handle;
                break;
              }
            }
          }
          dbus_message_iter_next(&dict);
        }
        return true;
      },
      &request_path);
  if (!ok) {
    return false;
  }

  if (session_handle_.empty()) {
    const std::string fallback_handle =
        BuildSessionHandleFromRequestPath(request_path, session_handle_token);
    if (!fallback_handle.empty()) {
      LOG_WARN(
          "CreateSession response missing session_handle, using derived handle "
          "{}",
          fallback_handle);
      session_handle_ = fallback_handle;
    }
  }

  if (session_handle_.empty()) {
    LOG_ERROR("CreateSession response did not include a session handle");
    return false;
  }

  return true;
}

bool ScreenCapturerWayland::SelectPortalSource() {
  if (!dbus_connection_ || session_handle_.empty()) {
    return false;
  }

  uint32_t available_cursor_modes = kCursorModeHidden | kCursorModeEmbedded;
  if (!GetAvailableCursorModes(&available_cursor_modes)) {
    LOG_WARN(
        "Unable to query portal cursor modes; using hidden/embedded fallback");
  }

  uint32_t cursor_mode = 0;
  cursor_metadata_enabled_ = false;
  if (!show_cursor_ && (available_cursor_modes & kCursorModeMetadata) != 0) {
    cursor_mode = kCursorModeMetadata;
    cursor_metadata_enabled_ = true;
  } else if (!show_cursor_ && (available_cursor_modes & kCursorModeHidden) != 0) {
    // Native controllers can draw a default arrow. Without metadata, do not
    // rely on an embedded pointer that may disappear with the last mouse.
    cursor_mode = kCursorModeHidden;
  } else if ((available_cursor_modes & kCursorModeEmbedded) != 0) {
    cursor_mode = kCursorModeEmbedded;
  } else if ((available_cursor_modes & kCursorModeMetadata) != 0) {
    cursor_mode = kCursorModeMetadata;
    cursor_metadata_enabled_ = true;
  } else if ((available_cursor_modes & kCursorModeHidden) != 0) {
    cursor_mode = kCursorModeHidden;
  }

  if (cursor_mode == 0) {
    LOG_ERROR("Wayland portal reports no supported cursor mode");
    return false;
  }

  if (cursor_mode == kCursorModeEmbedded) {
    // When metadata is unavailable, embedding is the only way to preserve the
    // exact Wayland cursor. Hide the controller-side cursor to avoid a double
    // cursor over the video stream.
    PublishSharedCursorState(CursorRenderMode::embedded, RemoteCursorShape::none);
  } else if (!cursor_metadata_enabled_) {
    // Hidden capture provides no native shape. Keep a visible default cursor
    // on the controller, independent of whether a local mouse is connected.
    PublishSharedCursorState(CursorRenderMode::separate,
                             RemoteCursorShape::default_cursor);
  } else {
    PublishSharedCursorState(CursorRenderMode::unknown, RemoteCursorShape::none);
  }

  LOG_INFO("Wayland portal cursor mode: {}",
           cursor_mode == kCursorModeMetadata
               ? "metadata"
               : (cursor_mode == kCursorModeEmbedded ? "embedded" : "hidden"));

  const char* session_handle = session_handle_.c_str();
  return SendPortalRequestAndHandleResponse(
      dbus_connection_, kPortalScreenCastInterface, "SelectSources",
      "SelectSources",
      [&](DBusMessage* message) {
        DBusMessageIter iter;
        DBusMessageIter options;
        dbus_message_iter_init_append(message, &iter);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}",
                                         &options);
        AppendDictEntryUint32(&options, "types", kScreenCastSourceMonitor);
        AppendDictEntryBool(&options, "multiple", false);
        AppendDictEntryUint32(&options, "cursor_mode", cursor_mode);
        AppendDictEntryString(&options, "handle_token",
                              MakeToken("crossdesk_req"));
        dbus_message_iter_close_container(&iter, &options);
        return true;
      },
      running_,
      [](uint32_t response_code, DBusMessageIter*) {
        if (response_code != 0) {
          LOG_ERROR("SelectSources was denied or malformed, response={}",
                    response_code);
          return false;
        }
        return true;
      });
}

bool ScreenCapturerWayland::GetAvailableCursorModes(uint32_t* modes) const {
  if (!dbus_connection_ || !modes) {
    return false;
  }

  DBusMessage* message = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, "org.freedesktop.DBus.Properties",
      "Get");
  if (!message) {
    return false;
  }

  const char* interface_name = kPortalScreenCastInterface;
  const char* property_name = "AvailableCursorModes";
  dbus_message_append_args(message, DBUS_TYPE_STRING, &interface_name,
                           DBUS_TYPE_STRING, &property_name,
                           DBUS_TYPE_INVALID);

  DBusError error;
  dbus_error_init(&error);
  DBusMessage* reply = dbus_connection_send_with_reply_and_block(
      dbus_connection_, message, -1, &error);
  dbus_message_unref(message);
  if (!reply) {
    LogDbusError("Get AvailableCursorModes", &error);
    dbus_error_free(&error);
    return false;
  }

  DBusMessageIter iter;
  bool parsed = false;
  if (dbus_message_iter_init(reply, &iter) &&
      dbus_message_iter_get_arg_type(&iter) == DBUS_TYPE_VARIANT) {
    DBusMessageIter variant;
    dbus_message_iter_recurse(&iter, &variant);
    if (dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_UINT32) {
      dbus_message_iter_get_basic(&variant, modes);
      parsed = true;
    }
  }
  dbus_message_unref(reply);
  return parsed;
}

bool ScreenCapturerWayland::SelectPortalDevices() {
  if (!dbus_connection_ || session_handle_.empty()) {
    return false;
  }

  const char* session_handle = session_handle_.c_str();
  const auto restore_token = restore_token_path_.empty()
                                 ? std::string{} : ReadRestoreToken(restore_token_path_);
  return SendPortalRequestAndHandleResponse(
      dbus_connection_, kPortalRemoteDesktopInterface, "SelectDevices",
      "SelectDevices",
      [&](DBusMessage* message) {
        DBusMessageIter iter;
        DBusMessageIter options;
        dbus_message_iter_init_append(message, &iter);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}",
                                         &options);
        AppendDictEntryUint32(&options, "types", requested_devices_);
        if (!restore_token_path_.empty()) {
          AppendDictEntryUint32(&options, "persist_mode", 2);
          if (!restore_token.empty())
            AppendDictEntryString(&options, "restore_token", restore_token);
        }
        AppendDictEntryString(&options, "handle_token",
                              MakeToken("crossdesk_req"));
        dbus_message_iter_close_container(&iter, &options);
        return true;
      },
      running_,
      [](uint32_t response_code, DBusMessageIter*) {
        if (response_code != 0) {
          LOG_ERROR("SelectDevices was denied or malformed, response={}",
                    response_code);
          return false;
        }
        return true;
      });
}

bool ScreenCapturerWayland::StartPortalSession() {
  if (!dbus_connection_ || session_handle_.empty()) {
    return false;
  }

  const char* session_handle = session_handle_.c_str();
  const char* parent_window = "";
  granted_devices_ = 0;
  std::string next_restore_token;
  const bool ok = SendPortalRequestAndHandleResponse(
      dbus_connection_, requested_devices_ ? kPortalRemoteDesktopInterface
                                            : kPortalScreenCastInterface,
      "Start", "Start",
      [&](DBusMessage* message) {
        DBusMessageIter iter;
        DBusMessageIter options;
        dbus_message_iter_init_append(message, &iter);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH,
                                       &session_handle);
        dbus_message_iter_append_basic(&iter, DBUS_TYPE_STRING, &parent_window);
        dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}",
                                         &options);
        AppendDictEntryString(&options, "handle_token",
                              MakeToken("crossdesk_req"));
        dbus_message_iter_close_container(&iter, &options);
        return true;
      },
      running_,
      [&](uint32_t response_code, DBusMessageIter* results) {
        if (response_code != 0) {
          LOG_ERROR("Start was denied or malformed, response={}",
                    response_code);
          return false;
        }

        uint32_t granted_devices = 0;
        DBusMessageIter dict;
        dbus_message_iter_recurse(results, &dict);
        while (dbus_message_iter_get_arg_type(&dict) != DBUS_TYPE_INVALID) {
          if (dbus_message_iter_get_arg_type(&dict) == DBUS_TYPE_DICT_ENTRY) {
            DBusMessageIter entry;
            dbus_message_iter_recurse(&dict, &entry);

            const char* key = nullptr;
            dbus_message_iter_get_basic(&entry, &key);
            if (key && dbus_message_iter_next(&entry) &&
                dbus_message_iter_get_arg_type(&entry) == DBUS_TYPE_VARIANT) {
              DBusMessageIter variant;
              dbus_message_iter_recurse(&entry, &variant);
              if (strcmp(key, "devices") == 0) {
                int granted_devices_int = 0;
                if (ReadIntLike(&variant, &granted_devices_int) &&
                    granted_devices_int >= 0) {
                  granted_devices = static_cast<uint32_t>(granted_devices_int);
                }
              } else if (strcmp(key, "restore_token") == 0 &&
                         dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_STRING) {
                ReadPathLikeVariant(&variant, &next_restore_token);
              } else if (strcmp(key, "streams") == 0 &&
                         dbus_message_iter_get_arg_type(&variant) == DBUS_TYPE_ARRAY) {
                DBusMessageIter streams;
                dbus_message_iter_recurse(&variant, &streams);

                if (dbus_message_iter_get_arg_type(&streams) ==
                    DBUS_TYPE_STRUCT) {
                  DBusMessageIter stream;
                  dbus_message_iter_recurse(&streams, &stream);

                  if (dbus_message_iter_get_arg_type(&stream) ==
                      DBUS_TYPE_UINT32) {
                    dbus_message_iter_get_basic(&stream, &pipewire_node_id_);
                  }

                  if (dbus_message_iter_next(&stream) &&
                      dbus_message_iter_get_arg_type(&stream) ==
                          DBUS_TYPE_ARRAY) {
                    DBusMessageIter props;
                    int stream_width = 0;
                    int stream_height = 0;
                    int logical_width = 0;
                    int logical_height = 0;
                    dbus_message_iter_recurse(&stream, &props);
                    while (dbus_message_iter_get_arg_type(&props) !=
                           DBUS_TYPE_INVALID) {
                      if (dbus_message_iter_get_arg_type(&props) ==
                          DBUS_TYPE_DICT_ENTRY) {
                        DBusMessageIter prop_entry;
                        dbus_message_iter_recurse(&props, &prop_entry);

                        const char* prop_key = nullptr;
                        dbus_message_iter_get_basic(&prop_entry, &prop_key);
                        if (prop_key && dbus_message_iter_next(&prop_entry) &&
                            dbus_message_iter_get_arg_type(&prop_entry) ==
                                DBUS_TYPE_VARIANT) {
                          DBusMessageIter prop_variant;
                          dbus_message_iter_recurse(&prop_entry, &prop_variant);
                          if (strcmp(prop_key, "mapping_id") == 0 &&
                              dbus_message_iter_get_arg_type(&prop_variant) == DBUS_TYPE_STRING) {
                            ReadPathLikeVariant(&prop_variant, &stream_mapping_id_);
                          } else if (dbus_message_iter_get_arg_type(&prop_variant) ==
                                     DBUS_TYPE_STRUCT) {
                            DBusMessageIter size_iter;
                            int width = 0;
                            int height = 0;
                            dbus_message_iter_recurse(&prop_variant,
                                                      &size_iter);
                            if (ReadIntLike(&size_iter, &width) &&
                                dbus_message_iter_next(&size_iter) &&
                                ReadIntLike(&size_iter, &height)) {
                              if (strcmp(prop_key, "logical_size") == 0) {
                                logical_width = width;
                                logical_height = height;
                              } else if (strcmp(prop_key, "size") == 0) {
                                stream_width = width;
                                stream_height = height;
                              }
                            }
                          }
                        }
                      }
                      dbus_message_iter_next(&props);
                    }

                    const int picked_width =
                        logical_width > 0 ? logical_width : stream_width;
                    const int picked_height =
                        logical_height > 0 ? logical_height : stream_height;
                    LOG_INFO(
                        "Wayland portal stream geometry: stream_size={}x{}, "
                        "logical_size={}x{}, pointer_space={}x{}",
                        stream_width, stream_height, logical_width,
                        logical_height, picked_width, picked_height);

                    portal_stream_width_ = stream_width;
                    portal_stream_height_ = stream_height;
                    portal_has_logical_size_ =
                        logical_width > 0 && logical_height > 0;

                    if (logical_width > 0 && logical_height > 0) {
                      logical_width_ = logical_width;
                      logical_height_ = logical_height;
                      UpdateDisplayGeometry(logical_width_, logical_height_);
                    } else if (stream_width > 0 && stream_height > 0) {
                      logical_width_ = stream_width;
                      logical_height_ = stream_height;
                      UpdateDisplayGeometry(logical_width_, logical_height_);
                    }
                  }
                }
              }
            }
          }

          dbus_message_iter_next(&dict);
        }
        granted_devices_ = granted_devices & requested_devices_;
        return true;
      });
  if (!ok) {
    return false;
  }

  if (pipewire_node_id_ == 0) {
    LOG_ERROR("Start response did not include a PipeWire node id");
    return false;
  }
  if (!restore_token_path_.empty()) {
    try {
      if (!next_restore_token.empty()) {
        private_file::EnsureDirectory(restore_token_path_.parent_path());
        private_file::Write(restore_token_path_, next_restore_token);
      } else {
        std::filesystem::remove(restore_token_path_);
        LOG_INFO("Wayland portal did not grant persistent restore permission");
      }
    } catch (...) {
      LOG_WARN("Could not update the private Wayland restore token");
    }
  }

  LOG_INFO("Wayland screencast ready, node_id={}", pipewire_node_id_);
  return true;
}

bool ScreenCapturerWayland::ConnectPortalEis() {
  if (!granted_devices_ || remote_desktop_version_ < 2 ||
      !WaylandEisInput::Available()) return true;
  const bool keyboard = (granted_devices_ & kRemoteDesktopDeviceKeyboard) != 0;
  const bool pointer = (granted_devices_ & kRemoteDesktopDevicePointer) != 0;
  // Without a mapping ID, only legacy absolute input can reliably address
  // the selected stream, especially with multiple monitors.
  if (pointer && stream_mapping_id_.empty()) return true;

  auto* request = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, kPortalRemoteDesktopInterface,
      "ConnectToEIS");
  if (!request) return false;
  DBusMessageIter iter, options;
  const char* handle = session_handle_.c_str();
  dbus_message_iter_init_append(request, &iter);
  dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &handle);
  dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &options);
  dbus_message_iter_close_container(&iter, &options);
  DBusError error = DBUS_ERROR_INIT;
  auto* reply = dbus_connection_send_with_reply_and_block(dbus_connection_,
                                                           request, 3000, &error);
  dbus_message_unref(request);
  if (!reply) {
    const bool unsupported = dbus_error_has_name(&error, DBUS_ERROR_UNKNOWN_METHOD) ||
                             dbus_error_has_name(&error, DBUS_ERROR_NOT_SUPPORTED);
    if (unsupported) LOG_INFO("EIS is unavailable; using authorized Portal Notify input");
    else LogDbusError("ConnectToEIS", &error);
    dbus_error_free(&error);
    return unsupported;
  }
  int fd = -1;
  const bool ok = dbus_message_get_args(reply, &error, DBUS_TYPE_UNIX_FD, &fd,
                                        DBUS_TYPE_INVALID);
  dbus_message_unref(reply);
  dbus_error_free(&error);
  if (ok && fd >= 0)
    eis_ = WaylandEisInput::Open(fd, stream_mapping_id_, keyboard, pointer);
  // After successful ConnectToEIS the portal forbids legacy input in this session.
  if (!eis_) {
    LOG_WARN("Unable to initialize the EIS sender; stopping the portal session");
    return false;
  }
  LOG_INFO("Wayland remote input uses EIS");
  return true;
}

bool ScreenCapturerWayland::OpenPipeWireRemote() {
  if (!dbus_connection_ || session_handle_.empty()) {
    return false;
  }

  DBusMessage* message = dbus_message_new_method_call(
      kPortalBusName, kPortalObjectPath, kPortalScreenCastInterface,
      "OpenPipeWireRemote");
  if (!message) {
    LOG_ERROR("Failed to allocate OpenPipeWireRemote message");
    return false;
  }

  DBusMessageIter iter;
  DBusMessageIter options;
  const char* session_handle = session_handle_.c_str();
  dbus_message_iter_init_append(message, &iter);
  dbus_message_iter_append_basic(&iter, DBUS_TYPE_OBJECT_PATH, &session_handle);
  dbus_message_iter_open_container(&iter, DBUS_TYPE_ARRAY, "{sv}", &options);
  dbus_message_iter_close_container(&iter, &options);

  DBusError error;
  dbus_error_init(&error);
  DBusMessage* reply = dbus_connection_send_with_reply_and_block(
      dbus_connection_, message, -1, &error);
  dbus_message_unref(message);
  if (!reply) {
    LogDbusError("OpenPipeWireRemote", &error);
    dbus_error_free(&error);
    return false;
  }

  DBusMessageIter reply_iter;
  if (!dbus_message_iter_init(reply, &reply_iter) ||
      dbus_message_iter_get_arg_type(&reply_iter) != DBUS_TYPE_UNIX_FD) {
    LOG_ERROR("OpenPipeWireRemote returned an unexpected payload");
    dbus_message_unref(reply);
    return false;
  }

  int received_fd = -1;
  dbus_message_iter_get_basic(&reply_iter, &received_fd);
  dbus_message_unref(reply);

  if (received_fd < 0) {
    LOG_ERROR("OpenPipeWireRemote returned an invalid fd");
    return false;
  }

  // libdbus hands ownership of the duplicated descriptor to the caller.
  pipewire_fd_ = received_fd;

  return true;
}

void ScreenCapturerWayland::CleanupDbus() {
  if (!dbus_connection_) {
    return;
  }

  dbus_connection_close(dbus_connection_);
  dbus_connection_unref(dbus_connection_);
  dbus_connection_ = nullptr;
}

void ScreenCapturerWayland::ClosePortalSession() {
  UnpublishSharedWaylandPortalSession(dbus_connection_);
  StopWatchingPortalSession();
  if (eis_) {
    eis_->Shutdown();
    eis_.reset();
  }
  if (dbus_connection_ && !session_handle_.empty() && !portal_closed_) {
    CloseWaylandPortalSessionAndConnection(dbus_connection_, session_handle_,
                                           "Session.Close");
    dbus_connection_ = nullptr;
  }

  session_handle_.clear();
  pipewire_node_id_ = 0;
  UpdateDisplayGeometry(
      logical_width_ > 0 ? logical_width_ : kFallbackWidth,
      logical_height_ > 0 ? logical_height_ : kFallbackHeight);
  granted_devices_ = 0;
}

}  // namespace crossdesk

#endif
