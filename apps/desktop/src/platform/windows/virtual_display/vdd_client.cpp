/*
 * @Author: DI JUNKUN
 * @Date: 2026-11-28
 * Copyright (c) 2026 by DI JUNKUN, All Rights Reserved.
 */

#include "vdd_client.h"

#include <SetupAPI.h>
#include <cfg.h>
#include <cfgmgr32.h>
#include <devguid.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "vdd_identity.h"

namespace crossdesk {

namespace {

// Documented default. The installer places the file here and the driver reads
// it when its device node starts, so a configuration change needs a restart.
constexpr wchar_t kDefaultSettingsPath[] =
    L"C:\\VirtualDisplayDriver\\vdd_settings.xml";

std::wstring Expand(const wchar_t* value) {
  wchar_t buffer[1024];
  const DWORD written =
      ExpandEnvironmentStringsW(value, buffer, static_cast<DWORD>(1024));
  if (written == 0 || written > 1024) return value;
  return buffer;
}

// Disabled device nodes are still present and must be discoverable for the
// next remote session. Match the same hardware ID as the installer.
template <typename Action>
bool WithVddDevice(Action action, std::string* error = nullptr) {
  HDEVINFO info = SetupDiGetClassDevsW(&GUID_DEVCLASS_DISPLAY, nullptr,
                                       nullptr, DIGCF_PRESENT);
  if (info == INVALID_HANDLE_VALUE) {
    if (error) *error = "vdd_enum_failed";
    return false;
  }
  bool found = false;
  bool success = false;
  SP_DEVINFO_DATA data{};
  data.cbSize = sizeof(data);
  for (DWORD index = 0; SetupDiEnumDeviceInfo(info, index, &data); ++index) {
    wchar_t instance[MAX_DEVICE_ID_LEN] = {};
    if (!SetupDiGetDeviceInstanceIdW(info, &data, instance, MAX_DEVICE_ID_LEN,
                                     nullptr) ||
        !InstanceHasVddHardwareId(instance)) {
      continue;
    }
    found = true;
    success = action(info, data);
    break;
  }
  SetupDiDestroyDeviceInfoList(info);
  if (!found && error) *error = "vdd_device_not_found";
  return success;
}

bool SetDeviceState(bool enabled, std::string* error) {
  return WithVddDevice([enabled, error](HDEVINFO info, SP_DEVINFO_DATA& data) {
    ULONG status = 0;
    ULONG problem = 0;
    const bool disabled =
        CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0) == CR_SUCCESS &&
        (status & DN_HAS_PROBLEM) != 0 && problem == CM_PROB_DISABLED;
    if (!enabled && disabled) return true;

    SP_PROPCHANGE_PARAMS params{};
    params.ClassInstallHeader.cbSize = sizeof(SP_CLASSINSTALL_HEADER);
    params.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
    params.StateChange = enabled ? (disabled ? DICS_ENABLE : DICS_PROPCHANGE)
                                 : DICS_DISABLE;
    params.Scope = DICS_FLAG_GLOBAL;
    if (!SetupDiSetClassInstallParamsW(info, &data, &params.ClassInstallHeader,
                                       sizeof(params)) ||
        !SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, info, &data)) {
      if (error) {
        const DWORD code = GetLastError();
        *error = (enabled ? "vdd_start_failed:" : "vdd_disable_failed:") +
                 std::to_string(code);
      }
      return false;
    }
    SP_DEVINSTALL_PARAMS_W install{};
    install.cbSize = sizeof(install);
    if (SetupDiGetDeviceInstallParamsW(info, &data, &install) &&
        (install.Flags & (DI_NEEDRESTART | DI_NEEDREBOOT))) {
      if (error) *error = "vdd_device_change_requires_reboot";
      return false;
    }
    return true;
  }, error);
}

std::string FormatRate(double rate) {
  char buffer[32] = {};
  if (std::fabs(rate - std::round(rate)) < 1e-6) {
    std::snprintf(buffer, sizeof(buffer), "%.0f", rate);
  } else {
    std::snprintf(buffer, sizeof(buffer), "%.2f", rate);
  }
  return buffer;
}

std::string BuildMonitorsBlock(int count) {
  return "\n        <count>" + std::to_string(count) + "</count>\n    ";
}

std::string BuildGlobalBlock(const std::vector<double>& rates) {
  std::string body = "\n";
  for (double rate : rates) {
    body += "        <g_refresh_rate>" + FormatRate(rate) +
            "</g_refresh_rate>\n";
  }
  body += "    ";
  return body;
}

std::string BuildResolutionsBlock(const std::vector<VddMode>& modes) {
  std::string body = "\n";
  for (const auto& mode : modes) {
    body += "        <resolution>\n";
    body += "            <width>" + std::to_string(mode.width) + "</width>\n";
    body += "            <height>" + std::to_string(mode.height) + "</height>\n";
    body += "            <refresh_rate>" + FormatRate(mode.refresh) +
            "</refresh_rate>\n";
    body += "        </resolution>\n";
  }
  body += "    ";
  return body;
}

// Replaces one top-level block in the user's document, leaving every other
// setting (HDR, colour depth, cursor size) untouched.
bool ReplaceBlock(std::string& document, const char* tag,
                  const std::string& body) {
  const std::string open = std::string("<") + tag + ">";
  const std::string close = std::string("</") + tag + ">";
  const size_t begin = document.find(open);
  if (begin == std::string::npos) return false;
  const size_t end = document.find(close, begin);
  if (end == std::string::npos) return false;
  document.replace(begin, end + close.size() - begin, open + body + close);
  return true;
}

std::string BuildDocument(const VddConfig& config) {
  std::string document = "<?xml version='1.0' encoding='utf-8'?>\n";
  document += "<vdd_settings>\n";
  document += "    <monitors>" + BuildMonitorsBlock(config.monitor_count) +
              "</monitors>\n";
  document += "    <gpu>\n        <friendlyname>" +
              config.gpu_friendly_name + "</friendlyname>\n    </gpu>\n";
  document += "    <global>" +
              BuildGlobalBlock(config.global_refresh_rates) + "</global>\n";
  document += "    <resolutions>" +
              BuildResolutionsBlock(config.resolutions) + "</resolutions>\n";
  document +=
      "    <cursor>\n        <HardwareCursor>true</HardwareCursor>\n"
      "        <AlphaCursorSupport>true</AlphaCursorSupport>\n    </cursor>\n";
  document += "</vdd_settings>\n";
  return document;
}

bool WriteDocument(const std::wstring& path, const std::string& document,
                   std::string* error) {
  const std::filesystem::path target(path);
  std::error_code code;
  if (!target.parent_path().empty()) {
    std::filesystem::create_directories(target.parent_path(), code);
    if (code) {
      if (error) *error = "vdd_settings_dir_failed";
      return false;
    }
  }
  std::filesystem::path temporary = target;
  temporary += L".tmp";
  {
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    if (!out) {
      if (error) *error = "vdd_settings_open_failed";
      return false;
    }
    out.write(document.data(), static_cast<std::streamsize>(document.size()));
    if (!out) {
      if (error) *error = "vdd_settings_write_failed";
      return false;
    }
  }
  if (!MoveFileExW(temporary.c_str(), target.c_str(),
                   MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
    if (error) *error = "vdd_settings_replace_failed";
    return false;
  }
  return true;
}

std::string ReadDocument(const std::wstring& path) {
  std::ifstream in(std::filesystem::path(path), std::ios::binary);
  if (!in) return {};
  return std::string(std::istreambuf_iterator<char>(in),
                     std::istreambuf_iterator<char>());
}

}  // namespace

std::wstring VddClient::SettingsPath() {
  const std::wstring program_data =
      Expand(L"%ProgramData%\\VirtualDisplayDriver\\vdd_settings.xml");
  const std::wstring candidates[] = {kDefaultSettingsPath, program_data};
  for (const auto& candidate : candidates) {
    std::error_code code;
    if (std::filesystem::exists(candidate, code)) return candidate;
  }
  return kDefaultSettingsPath;
}

int VddClient::ConfiguredMonitorCount() {
  if (!WithVddDevice([](HDEVINFO, SP_DEVINFO_DATA& data) {
        ULONG status = 0;
        ULONG problem = 0;
        return CM_Get_DevNode_Status(&status, &problem, data.DevInst, 0) ==
                   CR_SUCCESS && (status & DN_STARTED) != 0;
      })) {
    return 0;
  }
  const std::string document = ReadDocument(SettingsPath());
  if (document.empty()) return 0;
  const size_t open = document.find("<count>");
  if (open == std::string::npos) return 0;
  const size_t close = document.find("</count>", open);
  if (close == std::string::npos) return 0;
  int value = 0;
  for (size_t index = open + 7; index < close; ++index) {
    const char c = document[index];
    if (c >= '0' && c <= '9') {
      value = value * 10 + (c - '0');
    } else if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
      return 0;
    }
  }
  return value;
}

bool VddClient::Available() {
  return WithVddDevice([](HDEVINFO, SP_DEVINFO_DATA&) { return true; });
}

bool VddClient::Configure(const VddConfig& config, std::string* error) {
  const std::wstring path = SettingsPath();
  std::string document = ReadDocument(path);
  if (!document.empty()) {
    const bool patched =
        ReplaceBlock(document, "monitors",
                     BuildMonitorsBlock(config.monitor_count)) &&
        ReplaceBlock(document, "global",
                     BuildGlobalBlock(config.global_refresh_rates)) &&
        ReplaceBlock(document, "resolutions",
                     BuildResolutionsBlock(config.resolutions));
    if (!patched) document.clear();
  }
  if (document.empty()) document = BuildDocument(config);
  if (!WriteDocument(path, document, error)) return false;
  return SetDeviceState(true, error);
}

bool VddClient::RemoveMonitors(std::string* error) {
  // The bundled driver can start a monitor with count=0. Disable its PnP
  // node to remove the output, then reset the saved count for the next start.
  if (!SetDeviceState(false, error)) return false;
  const std::wstring path = SettingsPath();
  std::string document = ReadDocument(path);
  if (document.empty() ||
      !ReplaceBlock(document, "monitors", BuildMonitorsBlock(0))) {
    VddConfig fallback;
    fallback.monitor_count = 0;
    fallback.resolutions.push_back(VddMode{1920, 1080, 60.0});
    document = BuildDocument(fallback);
  }
  return WriteDocument(path, document, error);
}

bool VddClient::ApplyMode(const std::wstring& device, VddMode mode,
                          std::string* error) {
  if (device.empty() || mode.width <= 0 || mode.height <= 0) {
    if (error) *error = "vdd_invalid_mode";
    return false;
  }
  DEVMODEW devmode{};
  devmode.dmSize = sizeof(devmode);
  devmode.dmPelsWidth = static_cast<DWORD>(mode.width);
  devmode.dmPelsHeight = static_cast<DWORD>(mode.height);
  devmode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT;
  if (mode.refresh > 0.0) {
    devmode.dmDisplayFrequency =
        static_cast<DWORD>(std::lround(mode.refresh));
    devmode.dmFields |= DM_DISPLAYFREQUENCY;
  }
  // Temporary mode: the previous desktop configuration is restored when the
  // virtual monitor disappears.
  const LONG result = ChangeDisplaySettingsExW(device.c_str(), &devmode,
                                               nullptr, 0, nullptr);
  if (result != DISP_CHANGE_SUCCESSFUL) {
    if (error) *error = "vdd_change_mode_failed:" + std::to_string(result);
    return false;
  }
  return true;
}

std::vector<std::wstring> VddClient::DisplayDeviceNames() {
  std::vector<std::wstring> names;
  DISPLAY_DEVICEW device{};
  device.cb = sizeof(device);
  for (DWORD index = 0; EnumDisplayDevicesW(nullptr, index, &device, 0);
       ++index) {
    if ((device.StateFlags & DISPLAY_DEVICE_ATTACHED_TO_DESKTOP) != 0 &&
        IsVddDisplayDevice(device.DeviceName)) {
      names.emplace_back(device.DeviceName);
    }
    device.cb = sizeof(device);
  }
  return names;
}

}  // namespace crossdesk
