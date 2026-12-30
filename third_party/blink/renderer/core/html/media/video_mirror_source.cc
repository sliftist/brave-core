// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/third_party/blink/renderer/core/html/media/video_mirror_source.h"

#include <utility>

#include "base/memory/ref_counted.h"
#include "brave/third_party/blink/renderer/core/html/media/video_mirror_drawn.h"
#include "brave/third_party/blink/renderer/platform/media/video_mirror_player.h"
#include "brave/third_party/blink/renderer/platform/media/video_mirror_sink.h"
#include "brave/third_party/blink/renderer/platform/media/video_mirror_speakers.h"
#include "third_party/blink/public/platform/browser_interface_broker_proxy.h"
#include "third_party/blink/public/platform/web_media_player.h"
#include "third_party/blink/renderer/core/dom/document.h"
#include "third_party/blink/renderer/core/execution_context/execution_context.h"
#include "third_party/blink/renderer/core/frame/local_frame.h"
#include "third_party/blink/renderer/core/html/media/html_video_element.h"

namespace blink {

// static
const char VideoMirrorSource::kSupplementName[] = "VideoMirrorSource";

// static
void VideoMirrorSource::Update(HTMLVideoElement& element) {
  auto* source = Supplement<HTMLVideoElement>::From<VideoMirrorSource>(element);
  if (source && source->context_ != element.GetExecutionContext()) {
    // It is in another document now, which has to be told anew.
    source->Stop();
    source->host_.reset();
    source->receiver_.reset();
    source = nullptr;
  }
  if (!source) {
    VideoMirrorPlayer* player =
        VideoMirrorPlayer::Of(element.GetWebMediaPlayer());
    if (!player || !player->CanMirror() || !element.GetExecutionContext() ||
        !element.GetDocument().GetFrame()) {
      return;
    }
    source = MakeGarbageCollected<VideoMirrorSource>(element);
    ProvideTo(element, source);
  }
  source->UpdateNow();
}

VideoMirrorSource::VideoMirrorSource(HTMLVideoElement& element)
    : Supplement<HTMLVideoElement>(element),
      host_(element.GetExecutionContext()),
      receiver_(this, element.GetExecutionContext()),
      context_(element.GetExecutionContext()) {}

VideoMirrorSource::~VideoMirrorSource() = default;

void VideoMirrorSource::Trace(Visitor* visitor) const {
  visitor->Trace(host_);
  visitor->Trace(receiver_);
  visitor->Trace(context_);
  Supplement<HTMLVideoElement>::Trace(visitor);
}

void VideoMirrorSource::GetArea(GetAreaCallback callback) {
  std::move(callback).Run(
      GetSupplementable()->BoundsInWidget().size().Area64());
}

void VideoMirrorSource::Start(mojo::PlatformHandle socket) {
  if (!socket.is_valid_fd()) {
    return;
  }
  sink_ = base::MakeRefCounted<VideoMirrorSink>(socket.TakeFD());
  // Some pages play the sound of a silent element by themselves.
  speakers_ = VideoMirrorDrawn::SpeakersOf(context_);
  if (speakers_) {
    speakers_->SetMirror(sink_);
  }
  Attach();
}

void VideoMirrorSource::Stop() {
  if (VideoMirrorPlayer* player = VideoMirrorPlayer::Of(player_.get())) {
    player->StopMirror();
  }
  if (speakers_) {
    speakers_->ClearMirror(sink_.get());
  }
  speakers_ = nullptr;
  player_ = nullptr;
  sink_ = nullptr;
}

void VideoMirrorSource::UpdateNow() {
  const HTMLVideoElement& element = *GetSupplementable();
  const VideoMirrorPlayer* player =
      VideoMirrorPlayer::Of(element.GetWebMediaPlayer());
  const bool is_available = player && player->CanMirror();
  const bool is_playing =
      is_available && !element.paused() && !element.ended();
  if (sink_ && is_available && element.GetWebMediaPlayer() != player_.get()) {
    Attach();
  }
  if (is_available == is_available_ && is_playing == is_playing_) {
    return;
  }
  if (!host_.is_bound()) {
    Connect();
  }
  if (!host_.is_bound()) {
    return;
  }
  if (sink_ && is_playing && !is_playing_) {
    sink_->Played();
  }
  is_available_ = is_available;
  is_playing_ = is_playing;
  host_->Changed(is_available, is_playing);
}

void VideoMirrorSource::Connect() {
  LocalFrame* frame = GetSupplementable()->GetDocument().GetFrame();
  if (!frame || !context_ || context_->IsContextDestroyed()) {
    return;
  }
  auto task_runner = context_->GetTaskRunner(TaskType::kInternalMedia);
  frame->GetBrowserInterfaceBroker().GetInterface(
      host_.BindNewPipeAndPassReceiver(task_runner));
  host_->SetVideo(receiver_.BindNewPipeAndPassRemote(task_runner));
}

void VideoMirrorSource::Attach() {
  WebMediaPlayer* of_element = GetSupplementable()->GetWebMediaPlayer();
  VideoMirrorPlayer* player = VideoMirrorPlayer::Of(of_element);
  if (!player || !player->CanMirror()) {
    return;
  }
  player_ = of_element->AsWeakPtr();
  player->StartMirror(sink_);
}

}  // namespace blink
