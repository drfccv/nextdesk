#include "harmony_video_decoder.h"
#include "dav1d/dav1d_av1_decoder.h"
#include "openh264/openh264_decoder.h"
#include <dav1d/dav1d.h>
#include <hilog/log.h>
#include <multimedia/player_framework/native_avbuffer.h>
#include <multimedia/player_framework/native_avcapability.h>
#include <multimedia/player_framework/native_avformat.h>
#include <libyuv.h>
#include <algorithm>
#include <cstring>

namespace minirtc {
namespace {
constexpr const char* kLogTag = "CrossDeskDecoder";
const char* Mime(VideoCodecType type) { return type == VideoCodecType::AV1 ? "video/av01" : "video/avc"; }
bool HardwareFailure(const char* stage, int error) {
  OH_LOG_Print(LOG_APP, LOG_WARN, 0, kLogTag, "Hardware decoder failure: stage=%{public}s code=%{public}d", stage, error);
  return false;
}
bool Size(int w, int h) { return w > 0 && h > 0 && w <= 8192 && h <= 8192 && !(w & 1) && !(h & 1); }
int Field(OH_AVFormat* format, const char* name, int fallback) {
  int32_t value = fallback; OH_AVFormat_GetIntValue(format, name, &value); return value;
}
}
HarmonyVideoDecoder::HarmonyVideoDecoder(std::shared_ptr<SystemClock> clock, VideoCodecType type)
    : clock_(std::move(clock)), type_(type) {}
HarmonyVideoDecoder::~HarmonyVideoDecoder() {
  StopHardware();
  OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag,
    "Decode summary: mime=%{public}s hardware_frames=%{public}llu software_frames=%{public}llu",
    Mime(type_), static_cast<unsigned long long>(hardware_frames_), static_cast<unsigned long long>(software_frames_));
}
bool HarmonyVideoDecoder::Supported(VideoCodecType type) {
  if (type != VideoCodecType::H264 && type != VideoCodecType::AV1) return false;
  auto* capability = OH_AVCodec_GetCapabilityByCategory(Mime(type), false, HARDWARE);
  return capability && OH_AVCapability_IsHardware(capability);
}
int HarmonyVideoDecoder::Init() {
  std::lock_guard lock(mutex_);
  if (initialized_) return -1;
  const bool hardware = Supported(type_);
  OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag, "Decode request: mime=%{public}s hardware_available=%{public}d", Mime(type_), int(hardware));
  if (!hardware && Fallback("no hardware capability") != 0) return -1;
  initialized_ = true; return 0;
}
void HarmonyVideoDecoder::StopHardware() {
  stop_ = true;
  if (output_.joinable()) output_.join();
  if (codec_) { OH_VideoDecoder_Stop(codec_); OH_VideoDecoder_Destroy(codec_); codec_ = nullptr; }
  std::lock_guard lock(pending_mutex_); pending_.clear();
}
int HarmonyVideoDecoder::Fallback(const char* reason) {
  StopHardware();
  if (type_ == VideoCodecType::H264) software_ = std::make_unique<OpenH264Decoder>(clock_, false);
  else software_ = std::make_unique<Dav1dAv1Decoder>(clock_, false);
  if (software_->Init() != 0) {
    OH_LOG_Print(LOG_APP, LOG_ERROR, 0, kLogTag, "Software decoder initialization failed: mime=%{public}s", Mime(type_));
    software_.reset(); return -1;
  }
  OH_LOG_Print(LOG_APP, LOG_WARN, 0, kLogTag,
    "Decoder selected: mode=software mime=%{public}s name=%{public}s reason=%{public}s",
    Mime(type_), software_->GetDecoderName().c_str(), reason);
  return 0;
}
namespace {
// The hardware decoder runs one to two frames behind at 1440p/120, so a queue
// that is fed every arriving frame keeps growing and the picture trails the
// input by hundreds of milliseconds. Skipping non-IDR input while a small
// in-flight window is full bounds that latency without dropping key frames.
bool LooksLikeKeyFrame(const uint8_t* data, size_t size) {
  for (size_t i = 0; i + 4 < size; ++i) {
    if (data[i] != 0 || data[i + 1] != 0) continue;
    const size_t offset = data[i + 2] == 1 ? i + 3
                          : (data[i + 2] == 0 && data[i + 3] == 1) ? i + 4 : 0;
    if (offset == 0 || offset >= size) continue;
    const int type = data[offset] & 0x1F;
    if (type == 5 || type == 7) return true;
    i = offset;
  }
  return false;
}
constexpr size_t kMaxInFlightFrames = 6;
}  // namespace

int HarmonyVideoDecoder::DecodeSoftware(std::unique_ptr<ReceivedFrame> frame, std::function<void(const DecodedFrame*)> callback) {
  return software_->Decode(std::move(frame), [this, callback = std::move(callback)](const DecodedFrame* output) {
    if (output && ++software_frames_ == 1) {
      OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag,
        "First decoded frame: mode=software mime=%{public}s name=%{public}s size=%{public}ux%{public}u",
        Mime(type_), software_->GetDecoderName().c_str(), output->DecodedWidth(), output->DecodedHeight());
    }
    if (callback) callback(output);
  });
}
bool HarmonyVideoDecoder::Configure(int w, int h) {
  StopHardware();
  auto* capability = OH_AVCodec_GetCapabilityByCategory(Mime(type_), false, HARDWARE);
  if (!capability || !OH_AVCapability_IsHardware(capability)) return HardwareFailure("hardware capability unavailable", 0);
  if (!OH_AVCapability_IsVideoSizeSupported(capability, w, h)) return HardwareFailure("unsupported video size", 0);
  const char* name = OH_AVCapability_GetName(capability);
  if (!name) return HardwareFailure("missing component name", 0);
  name_ = name; codec_ = OH_VideoDecoder_CreateByName(name);
  if (!codec_) return HardwareFailure("create", 0);
  auto* format = OH_AVFormat_Create();
  if (!format) return HardwareFailure("create format", 0);
  OH_AVFormat_SetIntValue(format, OH_MD_KEY_WIDTH, w); OH_AVFormat_SetIntValue(format, OH_MD_KEY_HEIGHT, h);
  OH_AVFormat_SetIntValue(format, OH_MD_KEY_PIXEL_FORMAT, AV_PIXEL_FORMAT_NV12);
  OH_AVFormat_SetIntValue(format, OH_MD_KEY_ENABLE_SYNC_MODE, 1);
  OH_AVFormat_SetIntValue(format, OH_MD_KEY_VIDEO_ENABLE_LOW_LATENCY, 1);
  const auto configured = OH_VideoDecoder_Configure(codec_, format);
  OH_AVFormat_Destroy(format);
  if (configured != AV_ERR_OK) return HardwareFailure("configure", configured);
  const auto prepared = OH_VideoDecoder_Prepare(codec_);
  if (prepared != AV_ERR_OK) return HardwareFailure("prepare", prepared);
  const auto started = OH_VideoDecoder_Start(codec_);
  if (started != AV_ERR_OK) return HardwareFailure("start", started);
  OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag,
    "Decoder selected: mode=hardware mime=%{public}s name=%{public}s size=%{public}dx%{public}d",
    Mime(type_), name_.c_str(), w, h);
  configured_width_ = w; configured_height_ = h; width_ = w; height_ = h;
  configured_at_us_ = clock_->CurrentTimeUs(); failed_ = false; stop_ = false; output_ = std::thread([this] { Drain(); }); return true;
}
void HarmonyVideoDecoder::RecoverAtKeyFrame() {
  std::lock_guard lock(mutex_);
  if (software_ || !codec_) return;
  // Flushing invalidated output indices the drain thread still owned, which
  // tripped the failure path and pushed the session into software decoding.
  // The hardware decoder is healthy (input waits stayed in single digits of
  // milliseconds), so only drop stale bookkeeping and keep decoding on it.
  {
    std::lock_guard pending_lock(pending_mutex_);
    pending_.clear();
  }
}

int HarmonyVideoDecoder::Decode(std::unique_ptr<ReceivedFrame> frame, std::function<void(const DecodedFrame*)> callback) {
  std::lock_guard lock(mutex_);
  if (!initialized_ || !frame || !frame->Buffer() || !frame->Size() || frame->Size() > 8*1024*1024) return -1;
  if (software_) return DecodeSoftware(std::move(frame), std::move(callback));
  // Diagnostic: how long a frame waited between arrival and decoder submission.
  {
    const auto now_us = clock_->CurrentTimeUs();
    const auto received_us = frame->ReceivedTimestamp();
    if (received_us > 0 && now_us > received_us) {
      static std::atomic<uint64_t> frames{0}, waited_us{0};
      const auto waited = static_cast<uint64_t>(now_us - received_us);
      waited_us.fetch_add(waited);
      const auto count = frames.fetch_add(1) + 1;
      if (count % 120 == 0)
        LOG_INFO("Decode queue: frames={} avg_wait_ms={}",
                 count, waited_us.load() / count / 1000);
    }
  }
  {
    // Localize the client-side stall: input wait, decode, or presentation.
    const auto now_us = clock_->CurrentTimeUs();
    const auto arrived = frame->ReceivedTimestamp();
    if (arrived > 0 && now_us > arrived) {
      static std::atomic<uint64_t> n{0}, sum{0};
      sum.fetch_add(static_cast<uint64_t>(now_us - arrived));
      const auto c = n.fetch_add(1) + 1;
      if (c % 120 == 0)
        OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag,
                     "Input wait avg=%{public}llu ms frames=%{public}llu",
                     static_cast<unsigned long long>(sum.load() / c / 1000),
                     static_cast<unsigned long long>(c));
    }
  }
  const auto entered_us = clock_->CurrentTimeUs();
  int w = configured_width_, h = configured_height_;
  if (type_ == VideoCodecType::H264) { parser_.ParseBitstream(frame->Buffer(), frame->Size()); parser_.GetResolution(&w, &h); }
  else { Dav1dSequenceHeader header{}; if (dav1d_parse_sequence_header(&header, frame->Buffer(), frame->Size()) == 0) { w = header.max_width; h = header.max_height; } }
  if (!Size(w, h)) return -1; // Request an initial key frame rather than guessing dimensions.
  const bool configure = !codec_ || w != configured_width_ || h != configured_height_;
  if (configure && !Configure(w, h)) {
    if (Fallback("hardware configuration failed") != 0) return -1;
    return DecodeSoftware(std::move(frame), std::move(callback));
  }
  {
    std::lock_guard lock(pending_mutex_);
    // A deep in-flight window is a throughput symptom, not a hardware fault:
    // falling back to software here turned 1440p into a ~25 fps software decode
    // and multiplied latency. Only skip stale input and stay on hardware.
    if (pending_.size() >= kMaxInFlightFrames && type_ == VideoCodecType::H264 &&
               !LooksLikeKeyFrame(frame->Buffer(), frame->Size())) {
      // Decoder throughput is the bottleneck; keep the window bounded.
      static std::atomic<uint64_t> skipped{0};
      const auto count = skipped.fetch_add(1) + 1;
      if (count % 120 == 1)
        LOG_INFO("Decoder backlog {} frames, skipped {} non-key input frames",
                 pending_.size(), count);
      return 0;
    }
  }
  uint32_t index = 0;
  // A busy decoder refuses input until an output buffer is returned. Retry
  // instead of declaring failure: falling back to software decoding at 1440p
  // is far worse than waiting a few milliseconds for a slot.
  OH_AVErrCode input_status = AV_ERR_TRY_AGAIN_LATER;
  for (int attempt = 0; attempt < 20 && !failed_; ++attempt) {
    input_status = OH_VideoDecoder_QueryInputBuffer(codec_, &index, 5000);
    if (input_status == AV_ERR_OK) break;
  }
  if (!failed_ && input_status == AV_ERR_OK) {
    auto* buffer = OH_VideoDecoder_GetInputBuffer(codec_, index);
    auto* bytes = buffer ? OH_AVBuffer_GetAddr(buffer) : nullptr;
    if (bytes && OH_AVBuffer_GetCapacity(buffer) >= static_cast<int64_t>(frame->Size())) {
      std::memcpy(bytes, frame->Buffer(), frame->Size());
      const auto pts = next_pts_ = std::max(next_pts_ + 1, clock_->CurrentTimeUs());
      OH_AVCodecBufferAttr attr{}; attr.pts = pts; attr.size = static_cast<int32_t>(frame->Size());
      // Register metadata before handing the buffer to an asynchronous output thread.
      { std::lock_guard lock(pending_mutex_); pending_.emplace(pts, Pending{frame->CapturedTimestamp(), frame->ReceivedTimestamp(), clock_->CurrentTimeUs(), callback}); }
      if (OH_AVBuffer_SetBufferAttr(buffer, &attr) == AV_ERR_OK &&
      OH_VideoDecoder_PushInputBuffer(codec_, index) == AV_ERR_OK) {
    const auto spent_us = clock_->CurrentTimeUs() - entered_us;
    static std::atomic<uint64_t> n{0}, sum{0}, worst{0};
    sum.fetch_add(static_cast<uint64_t>(spent_us));
    uint64_t prior = worst.load();
    while (spent_us > prior && !worst.compare_exchange_weak(prior, spent_us)) {}
    const auto c = n.fetch_add(1) + 1;
    if (c % 120 == 0)
      OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag,
                   "Decode call avg=%{public}llu ms worst=%{public}llu ms frames=%{public}llu",
                   static_cast<unsigned long long>(sum.load() / c / 1000),
                   static_cast<unsigned long long>(worst.load() / 1000),
                   static_cast<unsigned long long>(c));
    return 0;
  }
    }
  }
  if (Fallback(failed_ ? "hardware output failed or timed out" : "hardware input submission failed") != 0) return -1;
  DecodeSoftware(std::move(frame), std::move(callback));
  return -1; // Abandoned reference frames require a fresh key frame in the same codec.
}
void HarmonyVideoDecoder::Drain() {
  while (!stop_ && !failed_) {
    uint32_t index = 0;
    const auto status = OH_VideoDecoder_QueryOutputBuffer(codec_, &index, 10000);
    if (status == AV_ERR_TRY_AGAIN_LATER || status == AV_ERR_STREAM_CHANGED) continue;
    if (status != AV_ERR_OK) {
      if (static_cast<int>(status) == 8) continue;  // AV_ERR_INVALID_STATE
      HardwareFailure("query output", status); failed_ = true; break;
    }
    const bool ok = Output(index);
    const auto released = OH_VideoDecoder_FreeOutputBuffer(codec_, index);
    if (!ok) {
      HardwareFailure("invalid output buffer or format", released); failed_ = true;
    } else if (released != AV_ERR_OK && static_cast<int>(released) != 8) {
      // 8 = AV_ERR_INVALID_STATE: a recovery flush invalidated the index we just
      // rendered. Expected during recovery, not a hardware fault.
      HardwareFailure("release output", released); failed_ = true;
    }
  }
}
bool HarmonyVideoDecoder::Output(uint32_t index) {
  auto* buffer = OH_VideoDecoder_GetOutputBuffer(codec_, index);
  OH_AVCodecBufferAttr attr{};
  if (!buffer || OH_AVBuffer_GetBufferAttr(buffer, &attr) != AV_ERR_OK) return false;
  if (!attr.size) return true;
  Pending pending;
  { std::lock_guard lock(pending_mutex_);
    auto it = pending_.find(attr.pts); if (it == pending_.end()) return true;
    pending = std::move(it->second); pending_.erase(it);
  }
  auto* format = OH_VideoDecoder_GetOutputDescription(codec_); if (!format) return false;
  const int w = Field(format, OH_MD_KEY_VIDEO_PIC_WIDTH, configured_width_);
  const int h = Field(format, OH_MD_KEY_VIDEO_PIC_HEIGHT, configured_height_);
  const int stride = Field(format, OH_MD_KEY_VIDEO_STRIDE, 0), slice = Field(format, OH_MD_KEY_VIDEO_SLICE_HEIGHT, 0);
  const int color = Field(format, OH_MD_KEY_PIXEL_FORMAT, -1);
  const int left = Field(format, OH_MD_KEY_VIDEO_CROP_LEFT, 0), top = Field(format, OH_MD_KEY_VIDEO_CROP_TOP, 0);
  OH_AVFormat_Destroy(format);
  const int capacity = OH_AVBuffer_GetCapacity(buffer); const uint8_t* base = OH_AVBuffer_GetAddr(buffer);
  if (!Size(w,h) || stride < w || slice < h || stride > 16384 || slice > 16384 || (stride & 1) || (slice & 1) ||
      left < 0 || top < 0 || (left & 1) || (top & 1) || int64_t(left)+w > stride || int64_t(top)+h > slice ||
      !base || attr.offset < 0 || attr.size < 0 || int64_t(attr.offset)+attr.size > capacity ||
      int64_t(stride)*slice*3/2 > attr.size) return false;
  base += attr.offset;
  DecodedFrame output(size_t(w)*h*3/2, w, h); auto* y = output.MutableBuffer(); auto* uv = y+size_t(w)*h;
  const auto* input_y = base + size_t(top)*stride + left;
  const auto* input_uv = base + size_t(stride)*slice + size_t(top/2)*stride + left;
  int result = -1;
  if (color == AV_PIXEL_FORMAT_NV12) result = libyuv::NV12Copy(input_y, stride, input_uv, stride, y, w, uv, w, w, h);
  else if (color == AV_PIXEL_FORMAT_NV21) result = libyuv::NV21ToNV12(input_y, stride, input_uv, stride, y, w, uv, w, w, h);
  else if (color == AV_PIXEL_FORMAT_YUVI420) {
    const auto* u = base + size_t(stride)*slice + size_t(top/2)*(stride/2) + left/2;
    const auto* v = u + size_t(stride/2)*(slice/2);
    result = libyuv::I420ToNV12(input_y, stride, u, stride/2, v, stride/2, y, w, uv, w, w, h);
  }
  if (result != 0) return false;
  output.SetDecodedWidth(w); output.SetDecodedHeight(h); output.SetCapturedTimestamp(pending.captured);
  output.SetReceivedTimestamp(pending.received); output.SetDecodedTimestamp(clock_->CurrentTimeUs());
  width_ = w; height_ = h;
  if (++hardware_frames_ == 1) {
    OH_LOG_Print(LOG_APP, LOG_INFO, 0, kLogTag,
      "First decoded frame: mode=hardware mime=%{public}s name=%{public}s size=%{public}dx%{public}d",
      Mime(type_), name_.c_str(), w, h);
  }
  if (!stop_ && pending.callback) pending.callback(&output);
  return true;
}
int HarmonyVideoDecoder::GetResolution(int* w, int* h) const {
  std::lock_guard lock(mutex_); if (!w || !h) return -1;
  if (software_) return software_->GetResolution(w,h);
  *w = width_; *h = height_; return *w && *h ? 0 : -1;
}
std::string HarmonyVideoDecoder::GetDecoderName() const {
  std::lock_guard lock(mutex_);
  if (software_) return software_->GetDecoderName();
  if (name_.empty()) return {};
  // The full vendor component name remains in the hardware decoder logs.
  return type_ == VideoCodecType::AV1 ? "OHCodec (AV1)" : "OHCodec (H.264)";
}
}
