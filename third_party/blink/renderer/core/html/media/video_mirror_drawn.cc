// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/third_party/blink/renderer/core/html/media/video_mirror_drawn.h"

#include <algorithm>
#include <utility>

#include "base/memory/ref_counted.h"
#include "brave/third_party/blink/renderer/platform/media/video_mirror_sink.h"
#include "brave/third_party/blink/renderer/platform/media/video_mirror_speakers.h"
#include "third_party/blink/public/platform/browser_interface_broker_proxy.h"
#include "third_party/blink/renderer/core/dom/document.h"
#include "third_party/blink/renderer/core/dom/element_traversal.h"
#include "third_party/blink/renderer/core/frame/local_dom_window.h"
#include "third_party/blink/renderer/core/frame/local_frame.h"
#include "third_party/blink/renderer/core/html/canvas/html_canvas_element.h"

namespace blink {

namespace {

// So many frames in a row are a video, and not a picture made of one.
constexpr int kPlaysFrom = 6;
// Without a new frame for so long it doesn't play any more. No video that plays
// has fewer.
constexpr base::TimeDelta kStillAfter = base::Milliseconds(700);

}  // namespace

// static
const char VideoMirrorDrawn::kSupplementName[] = "VideoMirrorDrawn";

// static
void VideoMirrorDrawn::Add(ExecutionContext* context,
                           const HTMLCanvasElement* canvas,
                           scoped_refptr<media::VideoFrame> frame) {
  if (!frame || (canvas && !canvas->isConnected())) {
    return;
  }
  if (VideoMirrorDrawn* drawn = From(context)) {
    drawn->AddNow(canvas, std::move(frame));
  }
}

// static
scoped_refptr<VideoMirrorSpeakers> VideoMirrorDrawn::SpeakersOf(
    ExecutionContext* context) {
  VideoMirrorDrawn* drawn = From(context);
  return drawn ? drawn->speakers_ : nullptr;
}

// static
VideoMirrorDrawn* VideoMirrorDrawn::From(ExecutionContext* context) {
  auto* window = DynamicTo<LocalDOMWindow>(context);
  if (!window || window->IsContextDestroyed() || !window->GetFrame()) {
    return nullptr;
  }
  auto* drawn = Supplement<LocalDOMWindow>::From<VideoMirrorDrawn>(*window);
  if (!drawn) {
    drawn = MakeGarbageCollected<VideoMirrorDrawn>(*window);
    ProvideTo(*window, drawn);
  }
  return drawn;
}

VideoMirrorDrawn::VideoMirrorDrawn(LocalDOMWindow& window)
    : Supplement<LocalDOMWindow>(window),
      host_(&window),
      receiver_(this, &window),
      timer_(window.GetTaskRunner(TaskType::kInternalMedia),
             this,
             &VideoMirrorDrawn::Look),
      speakers_(base::MakeRefCounted<VideoMirrorSpeakers>()) {}

VideoMirrorDrawn::~VideoMirrorDrawn() = default;

void VideoMirrorDrawn::Trace(Visitor* visitor) const {
  visitor->Trace(host_);
  visitor->Trace(receiver_);
  visitor->Trace(timer_);
  visitor->Trace(canvas_);
  Supplement<LocalDOMWindow>::Trace(visitor);
}

void VideoMirrorDrawn::GetArea(GetAreaCallback callback) {
  uint64_t area = 0;
  if (canvas_) {
    area = canvas_->BoundsInWidget().size().Area64();
  } else if (Document* document = GetSupplementable()->document()) {
    for (const HTMLCanvasElement& canvas :
         Traversal<HTMLCanvasElement>::DescendantsOf(*document)) {
      area = std::max<uint64_t>(area, canvas.BoundsInWidget().size().Area64());
    }
  }
  std::move(callback).Run(area);
}

void VideoMirrorDrawn::Start(mojo::PlatformHandle socket) {
  if (!socket.is_valid_fd()) {
    return;
  }
  sink_ = base::MakeRefCounted<VideoMirrorSink>(socket.TakeFD());
  speakers_->SetMirror(sink_);
}

void VideoMirrorDrawn::Stop() {
  speakers_->ClearMirror(sink_.get());
  sink_ = nullptr;
}

void VideoMirrorDrawn::AddNow(const HTMLCanvasElement* canvas,
                              scoped_refptr<media::VideoFrame> frame) {
  // The same one again, as for a canvas that has another size now.
  if (last_frame_ == frame->unique_id()) {
    return;
  }
  const base::TimeTicks now = base::TimeTicks::Now();
  if (now - last_time_ > kStillAfter) {
    count_ = 0;
    canvas_ = canvas;
  } else if (canvas_ != canvas) {
    // Of two at once it is the first.
    return;
  }
  last_frame_ = frame->unique_id();
  last_time_ = now;
  if (++count_ >= kPlaysFrom) {
    SetPlaying(true);
  }
  if (sink_) {
    sink_->AddPicture(std::move(frame), now);
  }
}

void VideoMirrorDrawn::SetPlaying(bool is_playing) {
  if (is_playing_ == is_playing) {
    return;
  }
  if (is_playing && !host_.is_bound()) {
    LocalDOMWindow* window = GetSupplementable();
    // What only looks into a video without showing it draws nothing.
    if (!canvas_ && !Traversal<HTMLCanvasElement>::FirstWithin(
                        *window->document())) {
      return;
    }
    auto task_runner = window->GetTaskRunner(TaskType::kInternalMedia);
    window->GetFrame()->GetBrowserInterfaceBroker().GetInterface(
        host_.BindNewPipeAndPassReceiver(task_runner));
    host_->SetVideo(receiver_.BindNewPipeAndPassRemote(task_runner));
  }
  is_playing_ = is_playing;
  if (is_playing) {
    timer_.StartRepeating(kStillAfter / 2, FROM_HERE);
    if (sink_) {
      sink_->Played();
    }
  } else {
    timer_.Stop();
  }
  host_->Changed(/*is_available=*/true, is_playing);
}

void VideoMirrorDrawn::Look(TimerBase*) {
  if (base::TimeTicks::Now() - last_time_ > kStillAfter) {
    SetPlaying(false);
  }
}

}  // namespace blink
