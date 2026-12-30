// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/third_party/blink/renderer/platform/media/video_mirror_speakers.h"

#include <utility>

#include "brave/third_party/blink/renderer/platform/media/video_mirror_sink.h"
#include "media/base/audio_bus.h"

namespace blink {

VideoMirrorSpeakers::VideoMirrorSpeakers() = default;
VideoMirrorSpeakers::~VideoMirrorSpeakers() = default;

void VideoMirrorSpeakers::SetMirror(scoped_refptr<VideoMirrorSink> mirror) {
  base::AutoLock lock(lock_);
  has_mirror_ = !!mirror;
  mirror_ = std::move(mirror);
}

void VideoMirrorSpeakers::ClearMirror(const VideoMirrorSink* mirror) {
  base::AutoLock lock(lock_);
  if (mirror_.get() == mirror) {
    has_mirror_ = false;
    mirror_ = nullptr;
  }
}

void VideoMirrorSpeakers::Take(const void* from,
                               media::AudioBus& sound,
                               int sample_rate,
                               base::TimeTicks heard) {
  if (!has_mirror_) {
    return;
  }
  base::AutoLock lock(lock_);
  if (mirror_) {
    mirror_->AddSound(from, sound, sample_rate, heard, /*volume=*/1.0);
    sound.Zero();
  }
}

}  // namespace blink
