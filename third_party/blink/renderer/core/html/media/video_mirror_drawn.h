// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_THIRD_PARTY_BLINK_RENDERER_CORE_HTML_MEDIA_VIDEO_MIRROR_DRAWN_H_
#define BRAVE_THIRD_PARTY_BLINK_RENDERER_CORE_HTML_MEDIA_VIDEO_MIRROR_DRAWN_H_

#include <optional>

#include "base/memory/scoped_refptr.h"
#include "base/time/time.h"
#include "brave/components/video_mirror/common/video_mirror.mojom-blink.h"
#include "media/base/video_frame.h"
#include "third_party/blink/renderer/core/core_export.h"
#include "third_party/blink/renderer/platform/heap/garbage_collected.h"
#include "third_party/blink/renderer/platform/mojo/heap_mojo_receiver.h"
#include "third_party/blink/renderer/platform/mojo/heap_mojo_remote.h"
#include "third_party/blink/renderer/platform/supplementable.h"
#include "third_party/blink/renderer/platform/timer.h"

namespace blink {

class ExecutionContext;
class HTMLCanvasElement;
class LocalDOMWindow;
class VideoMirrorSink;
class VideoMirrorSpeakers;

// A video that a page decodes and draws on a canvas by itself, with WebCodecs,
// and not with a video element (VideoMirrorSource). For the browser it is a
// video like those: it gets the decoded frames that are drawn, and what the page
// plays with Web Audio. There is one for each page. Drawing in a worker isn't
// noticed.
class CORE_EXPORT VideoMirrorDrawn final
    : public GarbageCollected<VideoMirrorDrawn>,
      public Supplement<LocalDOMWindow>,
      public video_mirror::mojom::blink::VideoMirror {
 public:
  static const char kSupplementName[];

  // To be called whenever a page draws a frame. `canvas` is null when it isn't
  // known which one it goes to.
  static void Add(ExecutionContext* context,
                  const HTMLCanvasElement* canvas,
                  scoped_refptr<media::VideoFrame> frame);

  // Through which all Web Audio of a page goes. Null for a worker.
  static scoped_refptr<VideoMirrorSpeakers> SpeakersOf(
      ExecutionContext* context);

  explicit VideoMirrorDrawn(LocalDOMWindow& window);
  VideoMirrorDrawn(const VideoMirrorDrawn&) = delete;
  VideoMirrorDrawn& operator=(const VideoMirrorDrawn&) = delete;
  ~VideoMirrorDrawn() override;

  void Trace(Visitor* visitor) const override;

  // video_mirror::mojom::blink::VideoMirror:
  void GetArea(GetAreaCallback callback) override;
  void Start(mojo::PlatformHandle socket) override;
  void Stop() override;

 private:
  static VideoMirrorDrawn* From(ExecutionContext* context);

  void AddNow(const HTMLCanvasElement* canvas,
              scoped_refptr<media::VideoFrame> frame);
  void SetPlaying(bool is_playing);
  // Whether there were no more frames.
  void Look(TimerBase*);

  HeapMojoRemote<video_mirror::mojom::blink::VideoMirrorHost> host_;
  HeapMojoReceiver<video_mirror::mojom::blink::VideoMirror, VideoMirrorDrawn>
      receiver_;
  HeapTaskRunnerTimer<VideoMirrorDrawn> timer_;
  // The one that is drawn on, if that is known.
  WeakMember<const HTMLCanvasElement> canvas_;
  const scoped_refptr<VideoMirrorSpeakers> speakers_;
  scoped_refptr<VideoMirrorSink> sink_;
  std::optional<media::VideoFrame::ID> last_frame_;
  base::TimeTicks last_time_;
  // One after the other, since the last break.
  int count_ = 0;
  bool is_playing_ = false;
};

}  // namespace blink

#endif  // BRAVE_THIRD_PARTY_BLINK_RENDERER_CORE_HTML_MEDIA_VIDEO_MIRROR_DRAWN_H_
