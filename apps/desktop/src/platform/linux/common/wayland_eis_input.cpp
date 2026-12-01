#include "wayland_eis_input.h"

#include <unistd.h>

#include <utility>

#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER && \
    __has_include(<libei-1.0/libei.h>)
#define NEXTDESK_EIS_ENABLED 1
#include <dlfcn.h>
#include <libei-1.0/libei.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <mutex>
#include <vector>
#endif

namespace crossdesk {

#if NEXTDESK_EIS_ENABLED
namespace {

// Optional at runtime, like PipeWire. Missing/older libei must not make the
// portable client unloadable or prevent the legacy Portal input path.
#define EIS_SYMBOLS(X)                     \
  X(ei_new_sender)                        \
  X(ei_configure_name)                    \
  X(ei_setup_backend_fd)                 \
  X(ei_unref)                            \
  X(ei_dispatch)                         \
  X(ei_get_event)                        \
  X(ei_event_get_type)                   \
  X(ei_event_get_seat)                   \
  X(ei_event_get_device)                 \
  X(ei_event_unref)                      \
  X(ei_seat_bind_capabilities)           \
  X(ei_device_ref)                       \
  X(ei_device_unref)                     \
  X(ei_device_has_capability)            \
  X(ei_device_start_emulating)           \
  X(ei_device_stop_emulating)            \
  X(ei_device_get_region)                \
  X(ei_region_get_x)                     \
  X(ei_region_get_y)                     \
  X(ei_region_get_width)                 \
  X(ei_region_get_height)                \
  X(ei_device_keyboard_key)             \
  X(ei_device_button_button)            \
  X(ei_device_pointer_motion_absolute)  \
  X(ei_device_scroll_discrete)           \
  X(ei_device_frame)                     \
  X(ei_now)

struct EisApi {
  void* library = dlopen("libei.so.1", RTLD_NOW | RTLD_LOCAL);
  bool ready = false;
  const char* (*ei_region_get_mapping_id)(ei_region*) = nullptr;
#define DECLARE(name) decltype(&::name) name = nullptr;
  EIS_SYMBOLS(DECLARE)
#undef DECLARE
  EisApi() {
    if (!library) return;
#define LOAD(name)                                                   \
    name = reinterpret_cast<decltype(name)>(dlsym(library, #name));  \
    if (!name) return;
    EIS_SYMBOLS(LOAD)
    // Mapping IDs were added in libei 1.1. The binary still builds against
    // older headers and retains the Portal Notify path with an old runtime.
    LOAD(ei_region_get_mapping_id)
    ready = true;
#undef LOAD
  }
  ~EisApi() { if (library) dlclose(library); }
};
#undef EIS_SYMBOLS

EisApi& Api() {
  static EisApi api;
  return api;
}

}  // namespace

struct WaylandEisInput::Impl {
  ~Impl() { Close(); }

  bool Dispatch() {
    if (!context) return false;
    auto& api = Api();
    api.ei_dispatch(context);
    while (auto* e = api.ei_get_event(context)) {
      switch (api.ei_event_get_type(e)) {
        case EI_EVENT_DISCONNECT:
          api.ei_event_unref(e);
          Close();
          return false;
        case EI_EVENT_SEAT_ADDED: {
          auto* seat = api.ei_event_get_seat(e);
          if (keyboard) api.ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_KEYBOARD, nullptr);
          if (pointer) {
            api.ei_seat_bind_capabilities(seat, EI_DEVICE_CAP_POINTER_ABSOLUTE,
                                         EI_DEVICE_CAP_BUTTON, EI_DEVICE_CAP_SCROLL,
                                         nullptr);
          }
          break;
        }
        case EI_EVENT_DEVICE_PAUSED:
        case EI_EVENT_DEVICE_REMOVED: {
          auto* device = api.ei_event_get_device(e);
          const auto it = std::find(devices.begin(), devices.end(), device);
          if (it != devices.end()) {
            api.ei_device_unref(*it);
            devices.erase(it);
          }
          break;
        }
        case EI_EVENT_DEVICE_RESUMED: {
          auto* device = api.ei_event_get_device(e);
          if (std::find(devices.begin(), devices.end(), device) == devices.end()) {
            api.ei_device_start_emulating(device, ++sequence);
            if (api.ei_device_has_capability(device, EI_DEVICE_CAP_POINTER_ABSOLUTE))
              devices.insert(devices.begin(), api.ei_device_ref(device));
            else
              devices.push_back(api.ei_device_ref(device));
          }
          break;
        }
        default: break;
      }
      api.ei_event_unref(e);
    }
    return true;
  }

  void Close() {
    if (!context) return;
    auto& api = Api();
    for (auto* device : devices) {
      api.ei_device_stop_emulating(device);
      api.ei_device_unref(device);
    }
    devices.clear();
    context = api.ei_unref(context);
  }

  template <typename Send>
  bool SendTo(ei_device_capability capability, Send send) {
    std::lock_guard lock(mutex);
    if (!Dispatch()) return false;
    auto& api = Api();
    for (auto* device : devices) {
      if (api.ei_device_has_capability(device, capability) && send(device)) {
        api.ei_device_frame(device, api.ei_now(context));
        return true;
      }
    }
    return false;
  }

  std::mutex mutex;
  ei* context = nullptr;
  std::vector<ei_device*> devices;
  std::string mapping_id;
  uint32_t sequence = 0;
  bool keyboard = false;
  bool pointer = false;
};

bool WaylandEisInput::Available() { return Api().ready; }

std::shared_ptr<WaylandEisInput> WaylandEisInput::Open(
    int fd, std::string mapping_id, bool keyboard, bool pointer) {
  auto impl = std::make_unique<Impl>();
  if (!Available() || !(impl->context = Api().ei_new_sender(nullptr))) {
    close(fd);
    return {};
  }
  impl->mapping_id = std::move(mapping_id);
  impl->keyboard = keyboard;
  impl->pointer = pointer;
  Api().ei_configure_name(impl->context, "NextDesk");
  if (Api().ei_setup_backend_fd(impl->context, fd) < 0) return {};
  return std::shared_ptr<WaylandEisInput>(new WaylandEisInput(std::move(impl)));
}

bool WaylandEisInput::Poll() {
  std::lock_guard lock(impl_->mutex);
  return impl_->Dispatch();
}

void WaylandEisInput::Shutdown() {
  std::lock_guard lock(impl_->mutex);
  impl_->Close();
}

bool WaylandEisInput::Key(uint32_t code, bool down) {
  return impl_->SendTo(EI_DEVICE_CAP_KEYBOARD, [=](auto* device) {
    Api().ei_device_keyboard_key(device, code, down);
    return true;
  });
}

bool WaylandEisInput::Button(uint32_t code, bool down) {
  return impl_->SendTo(EI_DEVICE_CAP_BUTTON, [=](auto* device) {
    Api().ei_device_button_button(device, code, down);
    return true;
  });
}

bool WaylandEisInput::Move(double x_fraction, double y_fraction) {
  if (impl_->mapping_id.empty() || !std::isfinite(x_fraction) ||
      !std::isfinite(y_fraction)) return false;
  return impl_->SendTo(EI_DEVICE_CAP_POINTER_ABSOLUTE, [=, this](auto* device) {
    auto& api = Api();
    for (size_t i = 0; auto* region = api.ei_device_get_region(device, i); ++i) {
      const char* id = api.ei_region_get_mapping_id(region);
      if (!id || impl_->mapping_id != id) continue;
      const double width = api.ei_region_get_width(region);
      const double height = api.ei_region_get_height(region);
      if (width <= 0 || height <= 0) continue;
      const double left = api.ei_region_get_x(region);
      const double top = api.ei_region_get_y(region);
      api.ei_device_pointer_motion_absolute(
          device, left + std::clamp(x_fraction * width, 0.0, width - 1),
          top + std::clamp(y_fraction * height, 0.0, height - 1));
      return true;
    }
    return false;
  });
}

bool WaylandEisInput::Scroll(uint32_t axis, int32_t steps) {
  return impl_->SendTo(EI_DEVICE_CAP_SCROLL, [=](auto* device) {
    const auto value = static_cast<int32_t>(std::clamp<int64_t>(
        static_cast<int64_t>(steps) * 120, std::numeric_limits<int32_t>::min(),
        std::numeric_limits<int32_t>::max()));
    Api().ei_device_scroll_discrete(device, axis == 1 ? value : 0,
                                   axis == 0 ? value : 0);
    return true;
  });
}

#else
struct WaylandEisInput::Impl {};
bool WaylandEisInput::Available() { return false; }
std::shared_ptr<WaylandEisInput> WaylandEisInput::Open(int fd, std::string,
                                                       bool, bool) {
  close(fd);
  return {};
}
bool WaylandEisInput::Poll() { return false; }
void WaylandEisInput::Shutdown() {}
bool WaylandEisInput::Key(uint32_t, bool) { return false; }
bool WaylandEisInput::Button(uint32_t, bool) { return false; }
bool WaylandEisInput::Move(double, double) { return false; }
bool WaylandEisInput::Scroll(uint32_t, int32_t) { return false; }
#endif

WaylandEisInput::WaylandEisInput(std::unique_ptr<Impl> impl)
    : impl_(std::move(impl)) {}
WaylandEisInput::~WaylandEisInput() = default;

}  // namespace crossdesk
