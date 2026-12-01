#include "remote_resolution_store.h"

#include <fstream>

#include <display_resolution_preferences.h>

#include "common/private_file.h"

namespace crossdesk {
namespace {
constexpr std::uintmax_t kMaxStoreBytes = 8 * 1024 * 1024;
}

bool RemoteResolutionStore::Load(const std::filesystem::path &path) {
  std::lock_guard lock(mutex_);
  path_ = path;
  devices_.clear();
  video_preferences_.clear();
  try {
    if (!std::filesystem::exists(path_)) return true;
    if (std::filesystem::file_size(path_) > kMaxStoreBytes) return false;
    std::ifstream input(path_, std::ios::binary);
    const auto json = nlohmann::json::parse(input);
    if (json.at("version") != 1 || !json.at("devices").is_object())
      return false;
    for (const auto &[device, values] : json.at("devices").items()) {
      std::vector<DisplayResolutionPreference> preferences;
      if (!device.empty() && ReadDisplayResolutionPreferences(values, preferences))
        devices_.emplace(device, std::move(preferences));
    }
    const auto video = json.find("video_settings");
    if (video != json.end() && video->is_object()) {
      for (const auto &[device, values] : video->items()) {
        if (device.empty() || !values.is_array() ||
            (values.size() != 3 && values.size() != 4)) continue;
        if (!std::all_of(values.begin(), values.begin() + 3,
                         [](const nlohmann::json &value) {
              return value.is_number_integer() && value >= 0 && value <= kVideoFrameRates.back();
            })) continue;
        int bitrate_mbps = 0;
        if (values.size() == 4) {
          if (!values[3].is_number_integer() || values[3].get<int>() < 0 ||
              values[3].get<int>() > kMaxVideoBitrateMbps) continue;
          bitrate_mbps = values[3].get<int>();
        }
        const VideoSettings settings{values[0].get<int>(), values[1].get<int>(),
                                     values[2].get<int>(), bitrate_mbps, 0, false};
        if (ValidVideoSettings(settings)) video_preferences_.emplace(device, settings);
      }
    }
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

std::vector<DisplayResolutionPreference>
RemoteResolutionStore::Get(const std::string &device) const {
  std::lock_guard lock(mutex_);
  const auto found = devices_.find(device);
  return found == devices_.end() ? std::vector<DisplayResolutionPreference>{}
                                : found->second;
}

bool RemoteResolutionStore::Remember(
    const std::string &device, const DisplayResolutionPreference &preference) {
  if (device.empty() || !ValidDisplayResolutionPreference(preference))
    return false;
  std::lock_guard lock(mutex_);
  if (path_.empty()) return false;
  auto updated = devices_;
  auto &preferences = updated[device];
  const auto found = std::find_if(preferences.begin(), preferences.end(),
      [&](const auto &saved) { return saved.display_key == preference.display_key; });
  if (found != preferences.end()) {
    if (found->resolution == preference.resolution) return true;
    *found = preference;
  } else {
    if (preferences.size() >= kMaxResolutionDisplays)
      preferences.erase(preferences.begin());
    preferences.push_back(preference);
  }
  if (!Write(updated, video_preferences_)) return false;
  devices_ = std::move(updated);
  return true;
}

std::optional<VideoSettings>
RemoteResolutionStore::GetVideoSettings(const std::string &device) const {
  std::lock_guard lock(mutex_);
  const auto found = video_preferences_.find(device);
  if (found == video_preferences_.end()) return std::nullopt;
  return found->second;
}

bool RemoteResolutionStore::RememberVideoSettings(
    const std::string &device, const VideoSettings &settings) {
  if (device.empty() || !ValidVideoSettings(settings)) return false;
  std::lock_guard lock(mutex_);
  if (path_.empty()) return false;
  auto updated = video_preferences_;
  updated[device] = settings;
  if (!Write(devices_, updated)) return false;
  video_preferences_ = std::move(updated);
  return true;
}

bool RemoteResolutionStore::Write(const Resolutions &devices,
                                  const VideoPreferences &video_preferences) const {
  try {
    nlohmann::json json{{"version", 1}, {"devices", nlohmann::json::object()}};
    for (const auto &[id, saved] : devices)
      json["devices"][id] = DisplayResolutionPreferencesJson(saved);
    for (const auto &[id, saved] : video_preferences)
      json["video_settings"][id] = {saved.quality, saved.frame_rate, saved.preference,
                                saved.bitrate_mbps};
    const auto text = json.dump(2);
    if (text.size() > kMaxStoreBytes) return false;
    private_file::EnsureDirectory(path_.parent_path());
    private_file::Write(path_, text);
    return true;
  } catch (const std::exception &) {
    return false;
  }
}

} // namespace crossdesk
