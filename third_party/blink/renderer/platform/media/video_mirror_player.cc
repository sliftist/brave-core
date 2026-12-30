// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/third_party/blink/renderer/platform/media/video_mirror_player.h"

#include <utility>

#include "base/containers/flat_map.h"
#include "base/no_destructor.h"
#include "brave/third_party/blink/renderer/platform/media/video_mirror_sink.h"
#include "media/base/audio_bus.h"
#include "media/base/audio_glitch_info.h"
#include "media/base/audio_parameters.h"

namespace blink {

namespace {

base::flat_map<const void*, VideoMirrorPlayer*>& GetPlayers() {
  static base::NoDestructor<base::flat_map<const void*, VideoMirrorPlayer*>>
      players;
  return *players;
}

}  // namespace

// static
VideoMirrorPlayer* VideoMirrorPlayer::Of(const WebMediaPlayer* player) {
  const auto found = GetPlayers().find(player);
  return found == GetPlayers().end() ? nullptr : found->second;
}

VideoMirrorPlayer::VideoMirrorPlayer(const WebMediaPlayer* player)
    : player_(player) {
  GetPlayers()[player] = this;
}

VideoMirrorPlayer::~VideoMirrorPlayer() {
  GetPlayers().erase(player_.get());
}

VideoMirrorAudioTap::VideoMirrorAudioTap(
    scoped_refptr<media::SwitchableAudioRendererSink> to)
    : to_(std::move(to)) {}

VideoMirrorAudioTap::~VideoMirrorAudioTap() = default;

void VideoMirrorAudioTap::SetMirror(scoped_refptr<VideoMirrorSink> mirror) {
  base::AutoLock lock(lock_);
  has_mirror_ = !!mirror;
  mirror_ = std::move(mirror);
  if (mirror_) {
    mirror_->SetVolume(volume_);
  }
}

void VideoMirrorAudioTap::Initialize(const media::AudioParameters& params,
                                     RenderCallback* callback) {
  from_ = callback;
  sample_rate_ = params.sample_rate();
  to_->Initialize(params, this);
}

void VideoMirrorAudioTap::Start() {
  to_->Start();
}

void VideoMirrorAudioTap::Stop() {
  to_->Stop();
}

void VideoMirrorAudioTap::Play() {
  to_->Play();
}

void VideoMirrorAudioTap::Pause(PauseReason reason) {
  to_->Pause(reason);
}

void VideoMirrorAudioTap::Flush() {
  to_->Flush();
}

bool VideoMirrorAudioTap::SetVolume(double volume) {
  {
    base::AutoLock lock(lock_);
    volume_ = volume;
    if (mirror_) {
      mirror_->SetVolume(volume);
    }
  }
  return to_->SetVolume(volume);
}

media::OutputDeviceInfo VideoMirrorAudioTap::GetOutputDeviceInfo() {
  return to_->GetOutputDeviceInfo();
}

void VideoMirrorAudioTap::GetOutputDeviceInfoAsync(OutputDeviceInfoCB info_cb) {
  to_->GetOutputDeviceInfoAsync(std::move(info_cb));
}

bool VideoMirrorAudioTap::IsOptimizedForHardwareParameters() {
  return to_->IsOptimizedForHardwareParameters();
}

bool VideoMirrorAudioTap::CurrentThreadIsRenderingThread() {
  return to_->CurrentThreadIsRenderingThread();
}

void VideoMirrorAudioTap::SwitchOutputDevice(
    const std::string& device_id,
    media::OutputDeviceStatusCB callback) {
  to_->SwitchOutputDevice(device_id, std::move(callback));
}

int VideoMirrorAudioTap::Render(base::TimeDelta delay,
                                base::TimeTicks delay_timestamp,
                                const media::AudioGlitchInfo& glitch_info,
                                media::AudioBus* dest) {
  const int frames = from_->Render(delay, delay_timestamp, glitch_info, dest);
  if (has_mirror_ && !dest->is_bitstream_format()) {
    base::AutoLock lock(lock_);
    if (mirror_) {
      // The rest may be anything.
      dest->ZeroFramesPartial(frames, dest->frames() - frames);
      mirror_->AddSound(*dest, sample_rate_, delay_timestamp + delay);
    }
  }
  return frames;
}

void VideoMirrorAudioTap::OnRenderError() {
  from_->OnRenderError();
}

}  // namespace blink
