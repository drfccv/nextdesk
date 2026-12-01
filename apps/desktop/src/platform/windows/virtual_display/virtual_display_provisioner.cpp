/*
 * @Author: DI JUNKUN
 * @Date: 2026-09-20
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "virtual_display_provisioner.h"

#include <algorithm>
#include <functional>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

#include "display_presence.h"
#include "named_pipe_deadline.h"
#include "rd_log.h"
#include "session_helper_shared.h"
#include "usbmmidd_virtual_display.h"
#include "vdd_client.h"

namespace crossdesk {

namespace {

using Json = nlohmann::json;

constexpr DWORD kHelperStatusTimeoutMs = 500;
constexpr DWORD kHelperCommandTimeoutMs = 2000;
constexpr DWORD kHelperPollIntervalMs = 250;
constexpr DWORD kPlugTimeoutMs = 20 * 1000;
constexpr DWORD kInstallAndPlugTimeoutMs = 120 * 1000;
constexpr DWORD kUnplugTimeoutMs = 10 * 1000;
constexpr DWORD kPresenceSettleTimeoutMs = 5 * 1000;

// The driver creates one monitor per configured slot; one is enough for a
// headless host and keeps teardown unambiguous.
constexpr double kVddDefaultRefresh = 60.0;
// Every listed resolution offers these rates, which is how a controller can ask
// for a higher refresh rate without the driver being reconfigured per session.
constexpr double kVddGlobalRefreshRates[] = {60.0, 90.0, 120.0, 144.0};

// Sizes a controller can switch to while a headless host is captured: 16:9,
// 16:10, ultrawide and the usual portrait shapes.
constexpr struct {
  int width;
  int height;
} kVddExtraSizes[] = {
    {800, 600},    {1024, 768},  {1280, 720},   {1366, 768},  {1600, 900},
    {1920, 1080},  {1920, 1200}, {2048, 1152},  {2560, 1440}, {2560, 1600},
    {3440, 1440},  {3840, 2160}, {1080, 1920},  {1200, 1920}, {1440, 2560},
    {2160, 3840},
};

bool HasProvisioningPrivileges() {
  BYTE admin_sid[SECURITY_MAX_SID_SIZE];
  DWORD size = sizeof(admin_sid);
  BOOL member = FALSE;
  return CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admin_sid, &size) &&
         CheckTokenMembership(nullptr, admin_sid, &member) && member;
}

// Requested resolution first, then everything the video settings can ask for, so
// a rejected request still leaves a usable desktop behind and every option the
// controller offers exists on the virtual monitor.
std::vector<VddMode> VddModesFor(VirtualDisplayMode requested) {
  std::vector<VddMode> modes;
  auto append = [&modes](int width, int height) {
    if (width <= 0 || height <= 0) return;
    const bool seen = std::any_of(
        modes.begin(), modes.end(), [width, height](const VddMode& existing) {
          return existing.width == width && existing.height == height;
        });
    if (!seen) modes.push_back({width, height, kVddDefaultRefresh});
  };
  append(requested.width, requested.height);
  for (const auto& size : kVddExtraSizes) append(size.width, size.height);
  return modes;
}

std::vector<double> VddGlobalRates() {
  return std::vector<double>(std::begin(kVddGlobalRefreshRates),
                             std::end(kVddGlobalRefreshRates));
}

// Wait specifically for the VDD target. Another display can hotplug while the
// driver starts, and the VDD can reuse the same GDI name after a restart.
bool WaitForVddDisplay(DWORD timeout_ms,
                       const std::function<bool()>& cancelled,
                       std::wstring* name) {
  const ULONGLONG deadline = GetTickCount64() + timeout_ms;
  while (!cancelled()) {
    const auto displays = VddClient::DisplayDeviceNames();
    if (!displays.empty()) {
      *name = displays.front();
      return true;
    }
    if (GetTickCount64() >= deadline) break;
    Sleep(kHelperPollIntervalMs);
  }
  return false;
}

struct HelperVirtualDisplayStatus {
  bool ok = false;
  bool package_available = false;
  bool driver_installed = false;
  int plugged_monitors = 0;
  bool busy = false;
  std::string last_error;
  std::string error;  // transport or helper-reported error
};

std::wstring OwnSessionHelperPipeName() {
  DWORD session_id = 0xFFFFFFFF;
  if (!ProcessIdToSessionId(GetCurrentProcessId(), &session_id)) return {};
  return GetCrossDeskSessionHelperPipeName(session_id);
}

bool QueryHelper(const std::wstring& pipe, const std::string& command,
                 DWORD timeout_ms, Json* json, std::string* error) {
  std::vector<uint8_t> response;
  DWORD code = 0;
  if (!QueryNamedPipeWithDeadline(pipe, command, timeout_ms, &response, error,
                                  &code)) {
    *error += ":" + std::to_string(code);
    return false;
  }
  *json = Json::parse(response.begin(), response.end(), nullptr, false);
  if (json->is_discarded() || !json->is_object()) {
    *error = "invalid_helper_json";
    return false;
  }
  if (!json->value("ok", false)) {
    *error = json->value("error", std::string("helper_error"));
    return false;
  }
  return true;
}

HelperVirtualDisplayStatus QueryHelperStatus(const std::wstring& pipe) {
  HelperVirtualDisplayStatus status;
  Json json;
  if (!QueryHelper(pipe, kCrossDeskVirtualDisplayStatusCommand,
                   kHelperStatusTimeoutMs, &json, &status.error)) {
    return status;
  }
  status.ok = true;
  status.package_available = json.value("package_available", false);
  status.driver_installed = json.value("driver_installed", false);
  status.plugged_monitors = json.value("plugged_monitors", 0);
  status.busy = json.value("busy", false);
  status.last_error = json.value("last_error", std::string());
  return status;
}

// Waits for the helper job to finish; returns false with the job's error.
// |cancelled| stops the wait early (the helper job itself keeps running).
bool WaitForHelperJob(const std::wstring& pipe, DWORD timeout_ms,
                      const std::function<bool()>& cancelled,
                      HelperVirtualDisplayStatus* final_status,
                      std::string* error) {
  const ULONGLONG deadline = GetTickCount64() + timeout_ms;
  while (true) {
    *final_status = QueryHelperStatus(pipe);
    if (!final_status->ok) {
      *error = final_status->error;
      return false;
    }
    if (!final_status->busy) {
      if (!final_status->last_error.empty()) {
        *error = final_status->last_error;
        return false;
      }
      return true;
    }
    if (cancelled()) {
      *error = "cancelled";
      return false;
    }
    if (GetTickCount64() >= deadline) {
      *error = "helper_job_timeout";
      return false;
    }
    Sleep(kHelperPollIntervalMs);
  }
}

bool WaitForDisplayPresence(DWORD timeout_ms,
                            const std::function<bool()>& cancelled) {
  const ULONGLONG deadline = GetTickCount64() + timeout_ms;
  while (true) {
    if (ClassifyDisplayPresence(ProbeDisplayPresence()) ==
        DisplayPresence::present) {
      return true;
    }
    if (cancelled() || GetTickCount64() >= deadline) return false;
    Sleep(kHelperPollIntervalMs);
  }
}

}  // namespace

bool VirtualDisplayProvisioner::AcquireViaHelper(VirtualDisplayMode mode,
                                                 std::string* error,
                                                 bool* helper_reachable) {
  *helper_reachable = false;
  const std::wstring pipe = OwnSessionHelperPipeName();
  if (pipe.empty()) {
    *error = "session_id_unavailable";
    return false;
  }
  HelperVirtualDisplayStatus status = QueryHelperStatus(pipe);
  if (!status.ok) {
    *error = status.error;
    return false;
  }
  *helper_reachable = true;
  if (!status.package_available) {
    *error = "usbmmidd_package_missing";
    return false;
  }
  const auto cancelled = [this] { return Cancelled(); };
  if (status.busy) {
    // A previous unplug may still be running; let it finish first.
    if (!WaitForHelperJob(pipe, kUnplugTimeoutMs, cancelled, &status, error))
      return false;
  }
  Json json;
  if (!QueryHelper(pipe, BuildVirtualDisplayPlugCommand(mode),
                   kHelperCommandTimeoutMs, &json, error)) {
    return false;
  }
  const DWORD timeout =
      status.driver_installed ? kPlugTimeoutMs : kInstallAndPlugTimeoutMs;
  if (!WaitForHelperJob(pipe, timeout, cancelled, &status, error)) {
    // The helper finishes the plug on its own; Release() must undo it.
    pending_helper_release_ = true;
    Release();
    return false;
  }
  if (!WaitForVddDisplay(kPresenceSettleTimeoutMs, cancelled,
                         &vdd_display_name_)) {
    *error = Cancelled() ? "cancelled" : "vdd_display_not_arrived";
    pending_helper_release_ = true;
    Release();
    return false;
  }
  return true;
}

bool VirtualDisplayProvisioner::AcquireLocally(VirtualDisplayMode mode,
                                               std::string* error) {
  if (!LocateUsbmmiddPackage().Available()) {
    *error = "usbmmidd_package_missing";
    return false;
  }
  return ProvisionUsbmmiddDisplay(mode, &plugged_locally_, error);
}

bool VirtualDisplayProvisioner::AcquireViaVdd(VirtualDisplayMode mode,
                                              std::string* error) {
  if (!VddClient::Available()) {
    *error = "vdd_driver_missing";
    return false;
  }
  VddConfig config;
  config.monitor_count = 1;
  config.global_refresh_rates = VddGlobalRates();
  config.resolutions = VddModesFor(mode);
  if (!VddClient::Configure(config, error)) return false;
  vdd_active_ = true;
  std::wstring device;
  if (!WaitForVddDisplay(kPresenceSettleTimeoutMs,
                         [this] { return Cancelled(); }, &device)) {
    *error = Cancelled() ? "cancelled" : "vdd_display_not_arrived";
    Release();
    return false;
  }
  vdd_display_name_ = device;
  std::string apply_error;
  if (!VddClient::ApplyMode(
          device, {mode.width, mode.height, kVddDefaultRefresh},
          &apply_error)) {
    LOG_WARN("Virtual display: requested mode {}x{} not applied: {}",
             mode.width, mode.height, apply_error);
  }
  return true;
}

bool VirtualDisplayProvisioner::Acquire(VirtualDisplayMode mode,
                                        std::string* error) {
  std::string local_error;
  if (error == nullptr) error = &local_error;
  if (Cancelled()) {
    *error = "cancelled";
    return false;
  }
  if (active_.load(std::memory_order_relaxed)) {
    if (vdd_active_ || via_helper_) {
      const auto names = VddClient::DisplayDeviceNames();
      if (std::find(names.begin(), names.end(), vdd_display_name_) !=
          names.end()) {
        return VddClient::ApplyMode(
            vdd_display_name_, {mode.width, mode.height, kVddDefaultRefresh},
            error);
      }
      LOG_WARN("Virtual display: virtual display target disappeared");
      Release();
    } else if (CountUsbmmiddMonitors() > 0) {
      return ApplyUsbmmiddDisplayMode(mode, error);
    } else {
      // Windows can remove a boot-time target while restoring display
      // topology. The old ownership count no longer describes any attached
      // monitor.
      LOG_WARN("Virtual display target disappeared; recreating it");
      active_.store(false, std::memory_order_relaxed);
      via_helper_ = pending_helper_release_ = false;
      plugged_locally_ = 0;
    }
  }
  bool helper_reachable = false;
  const ULONGLONG started = GetTickCount64();
  bool ok = false;
  const bool privileged = HasProvisioningPrivileges();
  if (privileged && VddClient::Available()) {
    std::string vdd_error;
    ok = AcquireViaVdd(mode, &vdd_error);
    if (!ok) {
      if (Cancelled() || vdd_active_) {
        *error = vdd_error;
        return false;
      }
      LOG_WARN("Virtual display: virtual display driver not available ({}), "
               "trying the bundled driver",
               vdd_error);
    }
    via_helper_ = false;
  }
  if (!ok && privileged) {
    // A user-token helper cannot inspect/authorize a SYSTEM caller. SYSTEM
    // and elevated GUI hosts already have the rights required by the driver.
    LOG_INFO("Virtual display: provisioning with this host's administrator/SYSTEM token");
    ok = AcquireLocally(mode, error);
    via_helper_ = false;
  } else if (!ok) {
    ok = AcquireViaHelper(mode, error, &helper_reachable);
    via_helper_ = ok;
    if (!ok && !helper_reachable && *error != "cancelled") {
      LOG_INFO("Virtual display: session helper unreachable ({}), trying in-process provisioning", *error);
      error->clear();
      ok = AcquireLocally(mode, error);
    }
  }
  if (!ok) {
    LOG_WARN("Virtual display: provisioning failed after {} ms, error={}",
             GetTickCount64() - started, *error);
    return false;
  }
  // The desktop moves onto the new target asynchronously; DXGI needs it.
  if (!WaitForDisplayPresence(kPresenceSettleTimeoutMs,
                              [this] { return Cancelled(); })) {
    LOG_WARN("Virtual display: monitor plugged but no display target became "
             "available within {} ms",
             kPresenceSettleTimeoutMs);
  }
  active_.store(true, std::memory_order_relaxed);
  LOG_INFO("Virtual display: monitor ready via {} in {} ms (requested {}x{})",
           vdd_active_ ? "virtual display driver"
                       : (via_helper_ ? "session helper" : "this process"),
           GetTickCount64() - started, mode.width, mode.height);
  return true;
}

void VirtualDisplayProvisioner::Release() {
  const bool was_active = active_.exchange(false, std::memory_order_relaxed);
  if (vdd_active_) {
    std::string vdd_error;
    if (!VddClient::RemoveMonitors(&vdd_error)) {
      LOG_WARN("Virtual display: removing the virtual monitor failed: {}",
               vdd_error);
    } else {
      vdd_active_ = false;
      vdd_display_name_.clear();
      LOG_INFO("Virtual display: virtual monitor released");
    }
    return;
  }
  // via_helper_ is only set by a completed helper plug; a cancelled one is
  // tracked by pending_helper_release_ instead.
  const bool release_helper =
      (via_helper_ && was_active) || pending_helper_release_;
  const bool release_local = !release_helper && plugged_locally_ > 0;
  if (!release_helper && !release_local) return;
  std::string error;
  bool ok = false;
  if (release_helper) {
    const std::wstring pipe = OwnSessionHelperPipeName();
    Json json;
    HelperVirtualDisplayStatus status;
    ok = !pipe.empty() &&
         QueryHelper(pipe, kCrossDeskVirtualDisplayUnplugCommand,
                     kHelperCommandTimeoutMs, &json, &error);
    // Wait for the unplug so a Start() right after this Stop() probes the
    // desktop without the outgoing monitor. A plug still running in the helper
    // queues the unplug behind itself; the next Acquire() waits for that job.
    if (ok && !json.value("queued", false)) {
      ok = WaitForHelperJob(pipe, kUnplugTimeoutMs, [] { return false; },
                            &status, &error);
    }
    if (ok) pending_helper_release_ = false;
  } else {
    ok = ReleaseUsbmmiddDisplays(plugged_locally_, &error);
    if (ok) plugged_locally_ = 0;
  }
  if (ok) {
    via_helper_ = false;
    vdd_display_name_.clear();
    LOG_INFO("Virtual display: monitor released");
  } else {
    LOG_WARN("Virtual display: release failed, error={}", error);
    // Keep the owner eligible to retry after a physical-monitor hotplug.
    active_.store(was_active, std::memory_order_relaxed);
  }
}

}  // namespace crossdesk
