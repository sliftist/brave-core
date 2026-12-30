// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/third_party/blink/renderer/platform/media/video_mirror_sink.h"

#include <errno.h>
#include <sys/socket.h>
#include <sys/uio.h>

#include <algorithm>
#include <memory>
#include <optional>
#include <utility>

#include "base/logging.h"
#include "base/posix/eintr_wrapper.h"
#include "base/task/thread_pool.h"
#include "gpu/command_buffer/client/client_shared_image.h"
#include "gpu/command_buffer/client/raster_interface.h"
#include "media/base/audio_bus.h"
#include "media/base/audio_sample_types.h"
#include "media/base/channel_layout.h"
#include "media/base/channel_mixer.h"
#include "media/base/video_frame.h"
#include "media/base/video_frame_converter.h"
#include "media/base/video_frame_pool.h"
#include "media/base/video_util.h"
#include "media/base/wait_and_replace_sync_token_client.h"
#include "third_party/blink/renderer/platform/graphics/web_graphics_context_3d_provider_util.h"
#include "third_party/blink/renderer/platform/weborigin/kurl.h"
#include "third_party/blink/renderer/platform/wtf/vector.h"
#include "third_party/libyuv/include/libyuv/rotate.h"
#include "ui/gfx/color_space.h"

namespace blink {

namespace {

// Every picture fills one of these two sizes on one side at least, whatever
// size the site sends right now: it changes that with the speed of the network,
// and whoever gets the pictures would have to begin anew each time.
constexpr int kLongerSide = 1920;
constexpr int kShorterSide = 1080;
// Pictures that may wait for the writer. More only means that it is too slow.
constexpr int kMostWaiting = 3;
constexpr int kChannels = 2;
// Once what is heard was silent for so long, another sound may take its place.
constexpr base::TimeDelta kOtherSoundAfter = base::Seconds(1);
// Room for about two pictures, so that the writer seldom waits.
constexpr int kSocketBytes = 8 * 1024 * 1024;

// Nothing follows the header of kPlayed.
enum class Kind : uint32_t { kPicture = 1, kSound = 2, kPlayed = 3 };

// Everything is little endian, as on every computer this runs on.
struct Header {
  uint32_t kind;
  // Bytes after this header.
  uint32_t size;
  // Microseconds of the monotonic clock.
  int64_t time;
  // Of a picture: its width and height; the three planes of I420 follow without
  // gaps. Of sound: its rate and channels; 16 bit samples follow, those of all
  // channels beside each other.
  uint32_t first;
  uint32_t second;
  // Of a picture, as H.273 numbers them: the matrix of its colors, their
  // transfer function, and 1 if they use all values from 0 to 255.
  uint8_t matrix;
  uint8_t transfer;
  uint8_t full_range;
  uint8_t unused[5];
};
static_assert(sizeof(Header) == 32);

int64_t Microseconds(base::TimeTicks time) {
  return (time - base::TimeTicks()).InMicroseconds();
}

uint8_t MatrixNumber(const gfx::ColorSpace& colors) {
  switch (colors.GetMatrixID()) {
    case gfx::ColorSpace::MatrixID::BT470BG:
    case gfx::ColorSpace::MatrixID::SMPTE170M:
      return 6;
    case gfx::ColorSpace::MatrixID::BT2020_NCL:
      return 9;
    default:
      return 1;
  }
}

uint8_t TransferNumber(const gfx::ColorSpace& colors) {
  switch (colors.GetTransferID()) {
    case gfx::ColorSpace::TransferID::PQ:
      return 16;
    case gfx::ColorSpace::TransferID::HLG:
      return 18;
    default:
      return 1;
  }
}

gfx::Size Fitted(const gfx::Size& size) {
  const bool is_wide = size.width() >= size.height();
  const double across = is_wide ? kLongerSide : kShorterSide;
  const double down = is_wide ? kShorterSide : kLongerSide;
  const double scale =
      std::min(across / size.width(), down / size.height());
  auto even = [](double side) {
    return std::max(2, static_cast<int>(side / 2 + 0.5) * 2);
  };
  return gfx::Size(even(size.width() * scale), even(size.height() * scale));
}

}  // namespace

class VideoMirrorSink::Writer {
 public:
  Writer(base::ScopedFD socket,
         scoped_refptr<base::RefCountedData<std::atomic<int>>> waiting)
      : socket_(std::move(socket)), waiting_(std::move(waiting)) {
    setsockopt(socket_.get(), SOL_SOCKET, SO_SNDBUF, &kSocketBytes,
               sizeof(kSocketBytes));
  }
  Writer(const Writer&) = delete;
  Writer& operator=(const Writer&) = delete;
  ~Writer() = default;

  void WritePicture(scoped_refptr<media::VideoFrame> frame,
                    base::TimeTicks shown) {
    WritePictureNow(std::move(frame), shown);
    --waiting_->data;
  }

  void WriteSound(std::unique_ptr<media::AudioBus> sound,
                  int sample_rate,
                  base::TimeTicks heard,
                  float volume) {
    if (!socket_.is_valid()) {
      return;
    }
    if (sound->channels() != kChannels) {
      if (!mixer_ || mixed_channels_ != sound->channels()) {
        mixed_channels_ = sound->channels();
        mixer_ = std::make_unique<media::ChannelMixer>(
            media::ChannelLayoutConfig::Guess(mixed_channels_),
            media::ChannelLayoutConfig::Stereo());
      }
      auto mixed = media::AudioBus::Create(kChannels, sound->frames());
      mixer_->Transform(sound.get(), mixed.get());
      sound = std::move(mixed);
    }
    sound->Scale(volume);
    samples_.resize(static_cast<wtf_size_t>(sound->frames()) * kChannels);
    sound->ToInterleaved<media::SignedInt16SampleTypeTraits>(samples_);
    Header header = {};
    header.kind = static_cast<uint32_t>(Kind::kSound);
    header.size = static_cast<uint32_t>(samples_.size() * sizeof(int16_t));
    header.time = Microseconds(heard);
    header.first = sample_rate;
    header.second = kChannels;
    Write(header, {base::as_byte_span(samples_)});
  }

  void WritePlayed() {
    Header header = {};
    header.kind = static_cast<uint32_t>(Kind::kPlayed);
    header.time = Microseconds(base::TimeTicks::Now());
    Write(header, {});
  }

 private:
  void WritePictureNow(scoped_refptr<media::VideoFrame> frame,
                       base::TimeTicks shown) {
    if (!socket_.is_valid()) {
      return;
    }
    const media::VideoTransformation turned =
        frame->metadata().transformation.value_or(media::VideoTransformation());
    const gfx::Size natural = frame->natural_size();
    if (natural.IsEmpty()) {
      return;
    }
    scoped_refptr<media::VideoFrame> readable = Readable(frame);
    if (!readable) {
      Fail("cannot be read", *frame);
      return;
    }
    const bool on_side = media::IsOrthogonal(turned.rotation);
    gfx::Size size = Fitted(
        on_side ? gfx::Size(natural.height(), natural.width()) : natural);
    if (on_side) {
      size.Transpose();
    }
    scoped_refptr<media::VideoFrame> picture = Pooled(scaled_, size);
    if (!picture) {
      Fail("cannot be scaled", *frame);
      return;
    }
    if (!converter_.ConvertAndScale(*readable, *picture).is_ok()) {
      Fail("cannot be converted", *frame);
      return;
    }
    // What the converter made of a page's own RGB is as it says.
    const gfx::ColorSpace colors = media::IsRGB(frame->format())
                                       ? picture->ColorSpace()
                                       : frame->ColorSpace();
    if (described_ != frame->format()) {
      described_ = frame->format();
      LOG(WARNING) << "Video mirror: the pictures are "
                   << frame->AsHumanReadableString() << ", read as "
                   << readable->AsHumanReadableString() << ", and sent as "
                   << size.ToString() << " in " << colors.ToString();
    }
    if (turned.rotation != media::VIDEO_ROTATION_0) {
      if (on_side) {
        size.Transpose();
      }
      scoped_refptr<media::VideoFrame> upright = Pooled(turned_, size);
      if (!upright || !Turn(*picture, *upright, turned.rotation)) {
        Fail("cannot be turned", *frame);
        return;
      }
      picture = std::move(upright);
    }

    Header header = {};
    header.kind = static_cast<uint32_t>(Kind::kPicture);
    header.time = Microseconds(shown);
    header.first = size.width();
    header.second = size.height();
    header.matrix = MatrixNumber(colors);
    header.transfer = TransferNumber(colors);
    header.full_range = colors.GetRangeID() == gfx::ColorSpace::RangeID::FULL;
    // Without gaps between the rows.
    pixels_.resize(static_cast<wtf_size_t>(size.GetArea() * 3 / 2));
    base::span<uint8_t> left(pixels_);
    for (size_t plane = 0; plane < 3; plane++) {
      const size_t across = plane ? size.width() / 2 : size.width();
      const size_t rows = plane ? size.height() / 2 : size.height();
      const base::span<const uint8_t> from =
          picture->GetVisiblePlaneData(plane);
      const size_t stride = picture->stride(plane);
      for (size_t row = 0; row < rows; row++) {
        left.take_first(across).copy_from(from.subspan(row * stride, across));
      }
    }
    header.size = pixels_.size();
    Write(header, {base::span<const uint8_t>(pixels_)});
  }

  // As it is, if the processor can read it, or a copy of it that it can.
  scoped_refptr<media::VideoFrame> Readable(
      scoped_refptr<media::VideoFrame> frame) {
    if (frame->HasDirectCpuAccess()) {
      return frame;
    }
    if (frame->HasMappableSharedImage() &&
        !frame->HasNativeMappableSharedImage()) {
      return media::ConvertToMemoryMappedFrame(std::move(frame));
    }
    if (!frame->HasSharedImage()) {
      return nullptr;
    }
    if (context_ && context_->IsContextLost()) {
      // The graphics process was started anew.
      context_.reset();
    }
    if (!context_) {
      context_ = CreateRasterGraphicsContextProvider(
          KURL("chrome://VideoMirror"),
          Platform::RasterContextType::kWebCodecsReadback);
      if (!context_ || !context_->BindToCurrentSequence()) {
        context_.reset();
        return nullptr;
      }
    }
    if (frame->shared_image()->format().PrefersExternalSampler()) {
      return ReadAsRgb(*frame);
    }
    return media::ReadbackTextureBackedFrameToMemorySync(
        *frame, context_->RasterInterface(), &read_);
  }

  // Of a picture whose planes only the driver knows, which gives its pixels as
  // RGB. media::ReadbackTextureBackedFrameToMemorySync() does that for 8 bits
  // without minding the colors, and reads those of 10 bits as if they had
  // planes.
  scoped_refptr<media::VideoFrame> ReadAsRgb(media::VideoFrame& frame) {
    gpu::raster::RasterInterface* ri = context_->RasterInterface();
    const gfx::Rect& visible = frame.visible_rect();
    scoped_refptr<media::VideoFrame> result = read_.CreateFrame(
        media::PIXEL_FORMAT_XRGB, visible.size(), gfx::Rect(visible.size()),
        visible.size(), base::TimeDelta());
    if (!result) {
      return nullptr;
    }
    // The driver takes every video for one in BT.601: what is 191, 62, 30 in
    // BT.709 comes out as 180, 51, 33. Made into YUV the same way again, it has
    // the numbers of the video, which mean what the video says.
    result->set_color_space(gfx::ColorSpace::CreateREC601());
    const scoped_refptr<gpu::ClientSharedImage> image = frame.shared_image();
    std::unique_ptr<gpu::RasterScopedAccess> access =
        image->BeginRasterAccess(ri, frame.acquire_sync_token(),
                                 /*readonly=*/true);
    const SkImageInfo info =
        SkImageInfo::Make(visible.width(), visible.height(),
                          kBGRA_8888_SkColorType, kOpaque_SkAlphaType);
    const bool is_read = ri->ReadbackImagePixels(
        image->mailbox(), image->size(), info,
        static_cast<GLuint>(result->stride(0)), visible.x(), visible.y(),
        /*plane_index=*/0, result->GetWritableVisibleData(0));
    media::WaitAndReplaceSyncTokenClient client(ri, std::move(access));
    frame.UpdateReleaseSyncToken(&client);
    return is_read ? result : nullptr;
  }

  scoped_refptr<media::VideoFrame> Pooled(media::VideoFramePool& pool,
                                          const gfx::Size& size) {
    return pool.CreateFrame(media::PIXEL_FORMAT_I420, size, gfx::Rect(size),
                            size, base::TimeDelta());
  }

  bool Turn(const media::VideoFrame& from,
            media::VideoFrame& to,
            media::VideoRotation rotation) {
    auto stride = [](const media::VideoFrame& frame, size_t plane) {
      return static_cast<int>(frame.stride(plane));
    };
    return libyuv::I420Rotate(
               from.visible_data(0), stride(from, 0), from.visible_data(1),
               stride(from, 1), from.visible_data(2), stride(from, 2),
               to.GetWritableVisibleData(0), stride(to, 0),
               to.GetWritableVisibleData(1), stride(to, 1),
               to.GetWritableVisibleData(2), stride(to, 2),
               from.visible_rect().width(), from.visible_rect().height(),
               static_cast<libyuv::RotationMode>(rotation)) == 0;
  }

  void Fail(const char* what, const media::VideoFrame& frame) {
    if (has_failed_) {
      return;
    }
    has_failed_ = true;
    LOG(WARNING) << "Video mirror: a picture " << what << ": "
                 << frame.AsHumanReadableString();
  }

  void Write(const Header& header,
             std::initializer_list<base::span<const uint8_t>> parts) {
    WriteAll(base::byte_span_from_ref(header));
    for (base::span<const uint8_t> part : parts) {
      WriteAll(part);
    }
  }

  void WriteAll(base::span<const uint8_t> bytes) {
    while (!bytes.empty() && socket_.is_valid()) {
      const ssize_t written = HANDLE_EINTR(
          send(socket_.get(), bytes.data(), bytes.size(), MSG_NOSIGNAL));
      if (written <= 0) {
        // Whoever listened does not want any more.
        if (errno != EPIPE && errno != ECONNRESET) {
          PLOG(WARNING) << "Video mirror: writing stopped";
        }
        socket_.reset();
        return;
      }
      bytes = bytes.subspan(static_cast<size_t>(written));
    }
  }

  base::ScopedFD socket_;
  scoped_refptr<base::RefCountedData<std::atomic<int>>> waiting_;
  std::unique_ptr<WebGraphicsContext3DProvider> context_;
  media::VideoFramePool read_;
  media::VideoFramePool scaled_;
  media::VideoFramePool turned_;
  media::VideoFrameConverter converter_;
  Vector<uint8_t> pixels_;
  Vector<int16_t> samples_;
  std::unique_ptr<media::ChannelMixer> mixer_;
  int mixed_channels_ = 0;
  bool has_failed_ = false;
  media::VideoPixelFormat described_ = media::PIXEL_FORMAT_UNKNOWN;
};

VideoMirrorSink::VideoMirrorSink(base::ScopedFD socket)
    : waiting_(
          base::MakeRefCounted<base::RefCountedData<std::atomic<int>>>(
              std::in_place, 0)) {
  // The graphics context belongs to one thread.
  writer_ = base::SequenceBound<Writer>(
      base::ThreadPool::CreateSingleThreadTaskRunner(
          {base::MayBlock(), base::WithBaseSyncPrimitives(),
           base::TaskPriority::USER_BLOCKING,
           base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
          base::SingleThreadTaskRunnerThreadMode::DEDICATED),
      std::move(socket), waiting_);
}

VideoMirrorSink::~VideoMirrorSink() = default;

void VideoMirrorSink::AddPicture(scoped_refptr<media::VideoFrame> frame,
                                 base::TimeTicks shown) {
  if (frame->metadata().protected_video) {
    return;
  }
  if (++waiting_->data > kMostWaiting) {
    --waiting_->data;
    return;
  }
  writer_.AsyncCall(&Writer::WritePicture).WithArgs(std::move(frame), shown);
}

void VideoMirrorSink::AddSound(const void* from,
                               const media::AudioBus& sound,
                               int sample_rate,
                               base::TimeTicks heard,
                               float volume) {
  {
    base::AutoLock lock(lock_);
    const uintptr_t source = reinterpret_cast<uintptr_t>(from);
    const bool is_loud = volume > 0 && !sound.AreFramesZero();
    if (source != sound_from_) {
      if (!is_loud ||
          (sound_from_ && heard - last_loud_ < kOtherSoundAfter)) {
        return;
      }
      sound_from_ = source;
    }
    if (is_loud) {
      last_loud_ = heard;
    }
  }
  auto copy = media::AudioBus::Create(sound.channels(), sound.frames());
  sound.CopyTo(copy.get());
  writer_.AsyncCall(&Writer::WriteSound)
      .WithArgs(std::move(copy), sample_rate, heard, volume);
}

void VideoMirrorSink::Played() {
  writer_.AsyncCall(&Writer::WritePlayed);
}

}  // namespace blink
