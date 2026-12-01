// Run on an isolated session bus (dbus-run-session), not the real desktop.
#include <dbus/dbus.h>

#include <cassert>

#include "rd_log.h"
#include "wayland_portal_shared.h"
#include "runtime/wayland_sharing_state.h"

namespace crossdesk {
std::shared_ptr<spdlog::logger> get_logger() { return spdlog::default_logger(); }
}

int main() {
  using namespace crossdesk;
  using Device = WaylandPortalDevice;
  static_assert(ParseWaylandSharingState("view_only") == WaylandSharingState::kViewOnly);
  static_assert(!WaylandSharingAllowsInput(WaylandSharingState::kStopped));
  static_assert(WaylandSharingAllowsInput(ParseWaylandSharingState("future")));
  assert(dbus_threads_init_default());
  DBusError error = DBUS_ERROR_INIT;
  auto* first = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
  assert(first);
  dbus_connection_set_exit_on_disconnect(first, FALSE);
  auto* next = dbus_bus_get_private(DBUS_BUS_SESSION, &error);
  assert(next);
  dbus_connection_set_exit_on_disconnect(next, FALSE);
  const std::string handle = "/org/freedesktop/portal/desktop/session/test/first";
  SharedWaylandPortalSessionInfo mouse, keyboard;
  assert(!AcquireSharedWaylandPortalSession(Device::kKeyboard, &keyboard));
  assert(PublishSharedWaylandPortalSession({first, handle, 1, 1280, 720, true, false, {}}));
  assert(AcquireSharedWaylandPortalSession(Device::kPointer, &mouse));
  assert(!AcquireSharedWaylandPortalSession(Device::kKeyboard, &keyboard));
  assert(IsSharedWaylandPortalSessionCurrent(mouse.connection, mouse.session_handle));
  assert(!PublishSharedWaylandPortalSession({next, handle, 2, 1920, 1080, true, true, {}}));

  // Revoking the session disallows new input even with an outstanding lease.
  UnpublishSharedWaylandPortalSession(first);
  dbus_connection_close(first);
  dbus_connection_unref(first);
  assert(!IsSharedWaylandPortalSessionCurrent(mouse.connection, mouse.session_handle));
  assert(!AcquireSharedWaylandPortalSession(Device::kPointer, &keyboard));
  assert(PublishSharedWaylandPortalSession({next, handle, 2, 1920, 1080, true, true, {}}));
  UnpublishSharedWaylandPortalSession(mouse.connection);
  dbus_connection_unref(mouse.connection);
  assert(AcquireSharedWaylandPortalSession(Device::kKeyboard, &keyboard));
  assert(keyboard.connection == next && keyboard.stream_id == 2);
  UnpublishSharedWaylandPortalSession(next);
  dbus_connection_unref(keyboard.connection);
  dbus_connection_close(next);
  dbus_connection_unref(next);
  dbus_error_free(&error);
}
