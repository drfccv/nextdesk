#pragma once

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>

namespace crossdesk {
inline constexpr std::string_view kDeviceWallpaperRequest = R"({"type":"device_wallpaper_request"})";
inline constexpr std::size_t kMaxWallpaperJpegBytes = 32 * 1024;
inline constexpr std::size_t kMaxWallpaperMessageBytes = 48 * 1024;
inline constexpr std::size_t kMaxWallpaperBase64Bytes = ((kMaxWallpaperJpegBytes + 2) / 3) * 4;

inline std::string DeviceWallpaperBase64(std::string_view message) {
  if (message.size() > kMaxWallpaperMessageBytes ||
      message.find("device_wallpaper") == std::string_view::npos) return {};
  const auto json = nlohmann::json::parse(message, nullptr, false);
  if (!json.is_object() || json.value("type", nlohmann::json{}) != "device_wallpaper") return {};
  const auto image = json.find("jpeg");
  if (image == json.end() || !image->is_string()) return {};
  const auto& encoded = image->get_ref<const std::string&>();
  if (encoded.empty() || encoded.size() > kMaxWallpaperBase64Bytes || encoded.size() % 4 ||
      encoded.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=") != std::string::npos)
    return {};
  return encoded;
}
}  // namespace crossdesk
