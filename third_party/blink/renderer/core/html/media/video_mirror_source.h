// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_THIRD_PARTY_BLINK_RENDERER_CORE_HTML_MEDIA_VIDEO_MIRROR_SOURCE_H_
#define BRAVE_THIRD_PARTY_BLINK_RENDERER_CORE_HTML_MEDIA_VIDEO_MIRROR_SOURCE_H_

#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "brave/components/video_mirror/common/video_mirror.mojom-blink.h"
#include "third_party/blink/renderer/core/core_export.h"
#include "third_party/blink/renderer/platform/heap/garbage_collected.h"
#include "third_party/blink/renderer/platform/mojo/heap_mojo_receiver.h"
#include "third_party/blink/renderer/platform/mojo/heap_mojo_remote.h"
#include "third_party/blink/renderer/platform/supplementable.h"

namespace blink {

class ExecutionContext;
class HTMLVideoElement;
class VideoMirrorSink;
class VideoMirrorSpeakers;
class WebMediaPlayer;

// Lets the browser have what a video element shows sent to another program. It
// stays with the element, which gets a new player for each source.
class CORE_EXPORT VideoMirrorSource final
    : public GarbageCollected<VideoMirrorSource>,
      public Supplement<HTMLVideoElement>,
      public video_mirror::mojom::blink::VideoMirror {
 public:
  static const char kSupplementName[];

  // To be called whenever the element has another player, begins or stops to
  // play, or turns out to be protected.
  static void Update(HTMLVideoElement& element);

  explicit VideoMirrorSource(HTMLVideoElement& element);
  VideoMirrorSource(const VideoMirrorSource&) = delete;
  VideoMirrorSource& operator=(const VideoMirrorSource&) = delete;
  ~VideoMirrorSource() override;

  void Trace(Visitor* visitor) const override;

  // video_mirror::mojom::blink::VideoMirror:
  void GetArea(GetAreaCallback callback) override;
  void Start(mojo::PlatformHandle socket) override;
  void Stop() override;

 private:
  void UpdateNow();
  void Connect();
  // Has the player the element has now send everything to `sink_`.
  void Attach();

  HeapMojoRemote<video_mirror::mojom::blink::VideoMirrorHost> host_;
  HeapMojoReceiver<video_mirror::mojom::blink::VideoMirror, VideoMirrorSource>
      receiver_;
  WeakMember<ExecutionContext> context_;
  scoped_refptr<VideoMirrorSink> sink_;
  // Of the page, while there is a sink.
  scoped_refptr<VideoMirrorSpeakers> speakers_;
  // The one that sends to it.
  base::WeakPtr<WebMediaPlayer> player_;
  bool is_available_ = false;
  bool is_playing_ = false;
};

}  // namespace blink

#endif  // BRAVE_THIRD_PARTY_BLINK_RENDERER_CORE_HTML_MEDIA_VIDEO_MIRROR_SOURCE_H_
