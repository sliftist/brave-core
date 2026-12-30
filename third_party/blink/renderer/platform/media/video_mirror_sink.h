// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_SINK_H_
#define BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_SINK_H_

#include <stdint.h>

#include <atomic>

#include "base/files/scoped_file.h"
#include "base/memory/ref_counted.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "base/threading/sequence_bound.h"
#include "base/time/time.h"
#include "third_party/blink/renderer/platform/platform_export.h"

namespace media {
class AudioBus;
class VideoFrame;
}  // namespace media

namespace blink {

// Writes the pictures and the sound of a playing video to a socket, on a thread
// of its own. Each begins with a VideoMirrorHeader. All functions can be called
// on any thread and never wait.
class PLATFORM_EXPORT VideoMirrorSink
    : public base::RefCountedThreadSafe<VideoMirrorSink> {
 public:
  explicit VideoMirrorSink(base::ScopedFD socket);
  VideoMirrorSink(const VideoMirrorSink&) = delete;
  VideoMirrorSink& operator=(const VideoMirrorSink&) = delete;

  // `shown` is when it is on the screen, and `heard` when the first sample is
  // in the speakers.
  void AddPicture(scoped_refptr<media::VideoFrame> frame,
                  base::TimeTicks shown);
  // Of what sounds at once, which `from` tells apart, only one is taken: what
  // comes from an element may come again from Web Audio.
  void AddSound(const void* from,
                const media::AudioBus& sound,
                int sample_rate,
                base::TimeTicks heard,
                float volume);

  // It begins to play, also after a pause.
  void Played();

 private:
  friend class base::RefCountedThreadSafe<VideoMirrorSink>;
  class Writer;

  ~VideoMirrorSink();

  base::SequenceBound<Writer> writer_;
  // Pictures the writer has not done yet. Shared with it, since it can outlive
  // this.
  scoped_refptr<base::RefCountedData<std::atomic<int>>> waiting_;

  base::Lock lock_;
  // What is taken, only to be compared, and when it was more than silence.
  uintptr_t sound_from_ GUARDED_BY(lock_) = 0;
  base::TimeTicks last_loud_ GUARDED_BY(lock_);
};

}  // namespace blink

#endif  // BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_SINK_H_
