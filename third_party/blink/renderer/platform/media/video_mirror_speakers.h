// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_SPEAKERS_H_
#define BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_SPEAKERS_H_

#include <atomic>

#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "base/time/time.h"
#include "third_party/blink/renderer/platform/platform_export.h"

namespace media {
class AudioBus;
}

namespace blink {

class VideoMirrorSink;

// What a page plays with Web Audio, on its way to the speakers of the computer.
// While a video of the page is shown elsewhere its sound goes there too, and
// the computer is silent.
class PLATFORM_EXPORT VideoMirrorSpeakers
    : public base::RefCountedThreadSafe<VideoMirrorSpeakers> {
 public:
  VideoMirrorSpeakers();
  VideoMirrorSpeakers(const VideoMirrorSpeakers&) = delete;
  VideoMirrorSpeakers& operator=(const VideoMirrorSpeakers&) = delete;

  void SetMirror(scoped_refptr<VideoMirrorSink> mirror);
  // Unless another one is there by now.
  void ClearMirror(const VideoMirrorSink* mirror);

  // On the thread of the audio device. `from` tells apart what plays at once.
  void Take(const void* from,
            media::AudioBus& sound,
            int sample_rate,
            base::TimeTicks heard);

 private:
  friend class base::RefCountedThreadSafe<VideoMirrorSpeakers>;
  ~VideoMirrorSpeakers();

  // So that no lock is taken for the sound of all other pages.
  std::atomic<bool> has_mirror_{false};
  base::Lock lock_;
  scoped_refptr<VideoMirrorSink> mirror_ GUARDED_BY(lock_);
};

}  // namespace blink

#endif  // BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_SPEAKERS_H_
