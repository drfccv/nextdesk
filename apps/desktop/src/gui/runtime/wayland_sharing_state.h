#ifndef NEXTDESK_WAYLAND_SHARING_STATE_H_
#define NEXTDESK_WAYLAND_SHARING_STATE_H_

#include <string_view>

namespace crossdesk {

// Optional host_info metadata; older peers omit/ignore the field.
enum class WaylandSharingState { kUnknown, kPending, kViewOnly, kLimited, kActive, kStopped };

inline constexpr std::string_view WaylandSharingStateName(WaylandSharingState state) {
  switch (state) {
    case WaylandSharingState::kPending: return "pending";
    case WaylandSharingState::kViewOnly: return "view_only";
    case WaylandSharingState::kLimited: return "limited_input";
    case WaylandSharingState::kActive: return "active";
    case WaylandSharingState::kStopped: return "stopped";
    default: return {};
  }
}

inline constexpr WaylandSharingState ParseWaylandSharingState(std::string_view name) {
  for (auto state : {WaylandSharingState::kPending, WaylandSharingState::kViewOnly,
                     WaylandSharingState::kLimited, WaylandSharingState::kActive,
                     WaylandSharingState::kStopped}) {
    if (name == WaylandSharingStateName(state)) return state;
  }
  return WaylandSharingState::kUnknown;
}

inline constexpr bool WaylandSharingAllowsInput(WaylandSharingState state) {
  return state == WaylandSharingState::kUnknown || state == WaylandSharingState::kActive ||
         state == WaylandSharingState::kLimited;
}

}  // namespace crossdesk

#endif
