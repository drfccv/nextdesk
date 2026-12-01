/*
 * Shared Wayland portal session state used by the Linux Wayland capturer and
 * input controllers. The capturer alone creates and closes the session.
 */

#ifndef _WAYLAND_PORTAL_SHARED_H_
#define _WAYLAND_PORTAL_SHARED_H_

#include <cstdint>
#include <memory>
#include <string>

struct DBusConnection;

namespace crossdesk {

class WaylandEisInput;

struct SharedWaylandPortalSessionInfo {
  DBusConnection* connection = nullptr;
  std::string session_handle;
  uint32_t stream_id = 0;
  int width = 0;
  int height = 0;
  bool pointer_granted = false;
  bool keyboard_granted = false;
  std::shared_ptr<WaylandEisInput> eis;
};

bool PublishSharedWaylandPortalSession(
    const SharedWaylandPortalSessionInfo& info);
enum class WaylandPortalDevice { kPointer, kKeyboard };
// Acquiring refs the connection, but does not keep the Portal session alive.
bool AcquireSharedWaylandPortalSession(WaylandPortalDevice device,
                                      SharedWaylandPortalSessionInfo* out);
bool HasSharedWaylandPortalDevice(WaylandPortalDevice device);
bool IsSharedWaylandPortalSessionCurrent(DBusConnection* connection,
                                        const std::string& handle);
void UnpublishSharedWaylandPortalSession(DBusConnection* connection);
void CloseWaylandPortalSessionAndConnection(DBusConnection* connection,
                                            const std::string& session_handle,
                                            const char* close_action);

}  // namespace crossdesk

#endif
