#include "screen_capturer_linux.h"

#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <utility>

#include <display_stream_id.h>
#include "platform.h"
#include "privacy_controller.h"
#include "rd_log.h"
#if defined(CROSSDESK_HAS_DRM) && CROSSDESK_HAS_DRM
#include "screen_capturer_drm.h"
#endif
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
#include "screen_capturer_wayland.h"
#endif
#include "screen_capturer_x11.h"

namespace crossdesk {

ScreenCapturerLinux::ScreenCapturerLinux() {}

ScreenCapturerLinux::~ScreenCapturerLinux() { Destroy(); }

int ScreenCapturerLinux::Init(const int fps, cb_desktop_data cb) {
  Destroy();

  if (!cb) {
    LOG_ERROR("Linux screen capturer callback is null");
    return -1;
  }

  fps_ = fps;
  callback_orig_ = std::move(cb);
  callback_ = [this](unsigned char* data, int size, int width, int height,
                     const char* reported_stream_id,
                     const MiniRtcNativeVideoFrame* native_frame) {
    const std::string mapped_stream_id = MapStreamId(reported_stream_id);
    if (mapped_stream_id.empty()) {
      if (!invalid_stream_id_logged_.exchange(true,
                                              std::memory_order_relaxed)) {
        LOG_WARN("Linux capturer dropping frame without a registered stream "
                 "id: reported='{}', size={}x{}, bytes={}",
                 reported_stream_id ? reported_stream_id : "", width, height,
                 size);
      }
      return;
    }
    invalid_stream_id_logged_.store(false, std::memory_order_relaxed);
    {
      std::lock_guard lock(privacy_mutex_);
      if (privacy_ && !capture_paused_ && !capture_announced_) {
        capture_announced_ = true;
        privacy_->CaptureChanged(true);
      }
    }
    if (callback_orig_) {
      callback_orig_(data, size, width, height, mapped_stream_id.c_str(),
                     native_frame);
    }
  };

  const char* force_backend = getenv("CROSSDESK_SCREEN_BACKEND");
  if (force_backend && force_backend[0] != '\0') {
    if (strcmp(force_backend, "drm") == 0) {
#if defined(CROSSDESK_HAS_DRM) && CROSSDESK_HAS_DRM
      LOG_INFO("Linux screen capturer forced backend: DRM");
      return InitDrm();
#else
      LOG_ERROR(
          "Linux screen capturer forced backend DRM is disabled at build time");
      return -1;
#endif
    }

    if (strcmp(force_backend, "x11") == 0) {
      if (IsWaylandSession()) {
        LOG_ERROR("An XWayland display is not a native Xorg desktop");
        return -1;
      }
      LOG_INFO("Linux screen capturer forced backend: X11");
      return InitX11();
    }
    if (strcmp(force_backend, "wayland") == 0) {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
      LOG_INFO("Linux screen capturer forced backend: Wayland");
      return InitWayland();
#else
      LOG_ERROR(
          "Linux screen capturer forced backend Wayland is disabled at build "
          "time");
      return -1;
#endif
    }

    LOG_WARN("Unknown CROSSDESK_SCREEN_BACKEND={}, using auto strategy",
             force_backend);
  }

  if (IsWaylandSession()) {
    LOG_INFO("Wayland session detected; using the desktop portal");
    return InitWayland();
  }
  return InitX11();
}

int ScreenCapturerLinux::Destroy() {
  Stop();
  if (impl_) {
    impl_->Destroy();
    impl_.reset();
  }

  backend_ = BackendType::kNone;
  callback_ = nullptr;
  callback_orig_ = nullptr;
  current_monitor_index_.store(0, std::memory_order_relaxed);
  invalid_stream_id_logged_.store(false, std::memory_order_relaxed);
  {
    std::lock_guard<std::mutex> lock(alias_mutex_);
    canonical_displays_.clear();
    stream_id_alias_.clear();
  }
  return 0;
}

int ScreenCapturerLinux::Start(bool show_cursor) {
  if (!impl_) {
    LOG_ERROR("Linux screen capturer backend is not initialized");
    return -1;
  }

  {
    std::lock_guard lock(privacy_mutex_);
    capture_paused_ = false;
  }

  // X11 output names, DRM connectors and Wayland stream handles may all change
  // after an HDMI hotplug, so rebuild the current backend before each session.
  const int refresh_ret = RefreshCurrentBackend();
  if (refresh_ret != 0) {
    LOG_WARN("Linux screen capturer backend refresh failed: {}", refresh_ret);
  }

  const int ret = impl_->Start(show_cursor);
  if (ret == 0) {
    return 0;
  }

  LOG_WARN("Linux screen capturer start failed: {}", ret);
  return ret;
}

bool ScreenCapturerLinux::UsesWaylandPortal() const {
  return backend_ == BackendType::kWayland && impl_;
}

bool ScreenCapturerLinux::WaylandCaptureReady() const {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return UsesWaylandPortal() &&
         static_cast<const ScreenCapturerWayland*>(impl_.get())->Ready();
#else
  return false;
#endif
}

bool ScreenCapturerLinux::WaylandCaptureFinished() const {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  return UsesWaylandPortal() &&
         static_cast<const ScreenCapturerWayland*>(impl_.get())->Finished();
#else
  return false;
#endif
}

int ScreenCapturerLinux::Stop() {
  if (!impl_) {
    return 0;
  }
  const int ret = impl_->Stop();
  {
    std::lock_guard lock(privacy_mutex_);
    capture_announced_ = false;
    if (privacy_) privacy_->CaptureChanged(false);
  }
  UpdateAliasesFromBackend(impl_.get());
  return ret;
}

int ScreenCapturerLinux::Pause(int monitor_index) {
  if (!impl_) {
    return -1;
  }
  const int ret = impl_->Pause(monitor_index);
  {
    // An in-flight frame must not announce running again after a pause.
    std::lock_guard lock(privacy_mutex_);
    capture_paused_ = true;
    capture_announced_ = false;
    if (privacy_) privacy_->CaptureChanged(false);
  }
  return ret;
}

int ScreenCapturerLinux::Resume(int monitor_index) {
  if (!impl_) {
    return -1;
  }
  {
    std::lock_guard lock(privacy_mutex_);
    capture_paused_ = false;
  }
  return impl_->Resume(monitor_index);
}

void ScreenCapturerLinux::SetX11VideoWanted(bool wanted) {
  if (backend_ != BackendType::kX11) return;
  // Automatic privacy on connection needs a first real frame before the
  // guard can engage. An idle subscription must not report a capture fault.
  if (!wanted) {
    std::lock_guard lock(privacy_mutex_);
    wanted = !capture_announced_ && privacy_ && privacy_->Requested();
  }
  static_cast<ScreenCapturerX11*>(impl_.get())->SetVideoWanted(wanted);
}

int ScreenCapturerLinux::SwitchTo(int monitor_index) {
  if (!impl_) {
    return -1;
  }
  const int ret = impl_->SwitchTo(monitor_index);
  if (ret == 0) {
    current_monitor_index_.store(monitor_index, std::memory_order_relaxed);
  }
  return ret;
}

int ScreenCapturerLinux::ResetToInitialMonitor() {
  if (!impl_) {
    return -1;
  }
  const int ret = impl_->ResetToInitialMonitor();
  if (ret == 0) {
    current_monitor_index_.store(initial_monitor_index_,
                                 std::memory_order_relaxed);
  }
  return ret;
}

std::vector<DisplayInfo> ScreenCapturerLinux::GetDisplayInfoList() {
  if (!impl_) {
    return std::vector<DisplayInfo>();
  }

  // Wayland backend may update display geometry/stream handle asynchronously
  // after Start(). Refresh aliases every time to keep canonical displays fresh.
  UpdateAliasesFromBackend(impl_.get());

  std::lock_guard<std::mutex> lock(alias_mutex_);
  if (!canonical_displays_.empty()) {
    return canonical_displays_;
  }

  return impl_->GetDisplayInfoList();
}

int ScreenCapturerLinux::InitX11() {
  auto backend = std::make_unique<ScreenCapturerX11>();
  const int ret = backend->Init(fps_, callback_);
  if (ret != 0) {
    backend->Destroy();
    LOG_WARN("Linux screen capturer X11 init failed: {}", ret);
    return ret;
  }

  UpdateAliasesFromBackend(backend.get());
  impl_ = std::move(backend);
  backend_ = BackendType::kX11;
  LOG_INFO("Linux screen capturer backend selected: X11");
  return 0;
}

int ScreenCapturerLinux::InitDrm() {
#if defined(CROSSDESK_HAS_DRM) && CROSSDESK_HAS_DRM
  auto backend = std::make_unique<ScreenCapturerDrm>();
  const int ret = backend->Init(fps_, callback_);
  if (ret != 0) {
    backend->Destroy();
    LOG_WARN("Linux screen capturer DRM init failed: {}", ret);
    return ret;
  }

  UpdateAliasesFromBackend(backend.get());
  impl_ = std::move(backend);
  backend_ = BackendType::kDrm;
  LOG_INFO("Linux screen capturer backend selected: DRM");
  return 0;
#else
  LOG_WARN("Linux screen capturer DRM backend is disabled at build time");
  return -1;
#endif
}

int ScreenCapturerLinux::InitWayland() {
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
  auto backend = std::make_unique<ScreenCapturerWayland>();
  const int ret = backend->Init(fps_, callback_);
  if (ret != 0) {
    backend->Destroy();
    LOG_WARN("Linux screen capturer Wayland init failed: {}", ret);
    return ret;
  }

  UpdateAliasesFromBackend(backend.get());
  impl_ = std::move(backend);
  backend_ = BackendType::kWayland;
  LOG_INFO("Linux screen capturer backend selected: Wayland");
  return 0;
#else
  LOG_WARN("Linux screen capturer Wayland backend is disabled at build time");
  return -1;
#endif
}

int ScreenCapturerLinux::RefreshCurrentBackend() {
  std::unique_ptr<ScreenCapturer> backend;
  const char* backend_name = "unknown";
  switch (backend_) {
    case BackendType::kX11:
      backend = std::make_unique<ScreenCapturerX11>();
      backend_name = "X11";
      break;
    case BackendType::kDrm:
#if defined(CROSSDESK_HAS_DRM) && CROSSDESK_HAS_DRM
      backend = std::make_unique<ScreenCapturerDrm>();
      backend_name = "DRM";
      break;
#else
      return -1;
#endif
    case BackendType::kWayland:
#if defined(CROSSDESK_HAS_WAYLAND_CAPTURER) && CROSSDESK_HAS_WAYLAND_CAPTURER
      backend = std::make_unique<ScreenCapturerWayland>();
      backend_name = "Wayland";
      break;
#else
      return -1;
#endif
    case BackendType::kNone:
      return -1;
  }

  const int ret = backend->Init(fps_, callback_);
  if (ret != 0) {
    backend->Destroy();
    return ret;
  }

  const int requested_monitor =
      current_monitor_index_.load(std::memory_order_relaxed);
  UpdateAliasesFromBackend(backend.get());
  if (requested_monitor > 0 && backend->SwitchTo(requested_monitor) != 0) {
    current_monitor_index_.store(0, std::memory_order_relaxed);
  }

  if (impl_) {
    impl_->Destroy();
  }

  impl_ = std::move(backend);
  LOG_INFO("Linux screen capturer {} backend refreshed before start",
           backend_name);
  return 0;
}

void ScreenCapturerLinux::UpdateAliasesFromBackend(ScreenCapturer* backend) {
  if (!backend) {
    return;
  }

  const auto backend_displays = backend->GetDisplayInfoList();
  if (backend_displays.empty()) {
    return;
  }

  std::lock_guard<std::mutex> lock(alias_mutex_);
  stream_id_alias_.clear();

  if (canonical_displays_.empty()) {
    canonical_displays_ = backend_displays;
    for (size_t i = 0; i < backend_displays.size(); ++i) {
      auto& canonical = canonical_displays_[i];
      const std::string stream_id = MakeDisplayStreamId(i);
      if (canonical.name.empty()) {
        canonical.name = stream_id;
      }
      stream_id_alias_[stream_id] = stream_id;
    }
    return;
  }

  if (canonical_displays_.size() < backend_displays.size()) {
    LOG_WARN("Linux capturer detected {} additional display(s); they remain "
             "unavailable until peer streams are reinitialized",
             backend_displays.size() - canonical_displays_.size());
  }

  auto similar = [](const DisplayInfo& current, const DisplayInfo& canonical) {
    return std::abs(current.left - canonical.left) <= 10 &&
           std::abs(current.top - canonical.top) <= 10 &&
           std::abs(current.width - canonical.width) <= 20 &&
           std::abs(current.height - canonical.height) <= 20;
  };
  std::vector<bool> used(canonical_displays_.size(), false);
  for (size_t current_index = 0; current_index < backend_displays.size();
       ++current_index) {
    const auto& backend_display = backend_displays[current_index];
    int canonical_index = -1;
    // Native identity survives a resolution change; geometry may now coincide
    // with another screen and must not redirect this stream to its slot.
    for (size_t i = 0; i < canonical_displays_.size(); ++i) {
      if (!used[i] && backend_display.handle &&
          backend_display.handle == canonical_displays_[i].handle &&
          backend_display.name == canonical_displays_[i].name) {
        canonical_index = static_cast<int>(i);
        break;
      }
    }
    for (size_t i = 0; i < canonical_displays_.size(); ++i) {
      if (canonical_index < 0 && !used[i] &&
          similar(backend_display, canonical_displays_[i])) {
        canonical_index = static_cast<int>(i);
        break;
      }
    }
    if (canonical_index < 0 && current_index < canonical_displays_.size() &&
        !used[current_index]) {
      canonical_index = static_cast<int>(current_index);
    }
    if (canonical_index < 0) {
      continue;
    }

    used[canonical_index] = true;
    const std::string backend_stream_id =
        MakeDisplayStreamId(current_index);
    const std::string stable_stream_id =
        MakeDisplayStreamId(static_cast<size_t>(canonical_index));
    stream_id_alias_[backend_stream_id] = stable_stream_id;

    // Refresh the user-visible label and geometry. The MiniRTC stream ID is
    // derived independently from this stable logical index.
    canonical_displays_[canonical_index] = backend_display;
    if (canonical_displays_[canonical_index].name.empty()) {
      canonical_displays_[canonical_index].name = stable_stream_id;
    }
  }
}

std::string ScreenCapturerLinux::MapStreamId(
    const char* reported_stream_id) const {
  std::string input_id = reported_stream_id ? reported_stream_id : "";
  std::lock_guard<std::mutex> lock(alias_mutex_);
  auto it = stream_id_alias_.find(input_id);
  if (it != stream_id_alias_.end()) {
    input_id = it->second;
  } else {
    input_id.clear();
  }

  return ResolveDisplayStreamId(
      input_id.c_str(), canonical_displays_.size(),
      current_monitor_index_.load(std::memory_order_relaxed));
}

}  // namespace crossdesk
