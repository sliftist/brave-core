// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_PLAYER_H_
#define BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_PLAYER_H_

#include <atomic>

#include "base/memory/raw_ptr.h"
#include "base/memory/scoped_refptr.h"
#include "base/synchronization/lock.h"
#include "base/thread_annotations.h"
#include "media/base/audio_renderer_sink.h"
#include "third_party/blink/renderer/platform/platform_export.h"

namespace blink {

class VideoMirrorSink;
class WebMediaPlayer;

// What a player does that can send its pictures and sound to a VideoMirrorSink.
// All of it is on the main thread. It is no part of WebMediaPlayer, since all of
// Blink would have to be compiled again for each change of that.
class PLATFORM_EXPORT VideoMirrorPlayer {
 public:
  // None for a player that can't.
  static VideoMirrorPlayer* Of(const WebMediaPlayer* player);

  explicit VideoMirrorPlayer(const WebMediaPlayer* player);
  VideoMirrorPlayer(const VideoMirrorPlayer&) = delete;
  VideoMirrorPlayer& operator=(const VideoMirrorPlayer&) = delete;
  virtual ~VideoMirrorPlayer();

  // Not without pictures, and never of protected ones.
  virtual bool CanMirror() const = 0;
  virtual void StartMirror(scoped_refptr<VideoMirrorSink> sink) = 0;
  virtual void StopMirror() = 0;

 private:
  const raw_ptr<const void> player_;
};

// Stands between the player and where its sound goes, and gives a copy of it to
// a VideoMirrorSink while there is one.
class PLATFORM_EXPORT VideoMirrorAudioTap
    : public media::SwitchableAudioRendererSink,
      public media::AudioRendererSink::RenderCallback {
 public:
  explicit VideoMirrorAudioTap(
      scoped_refptr<media::SwitchableAudioRendererSink> to);
  VideoMirrorAudioTap(const VideoMirrorAudioTap&) = delete;
  VideoMirrorAudioTap& operator=(const VideoMirrorAudioTap&) = delete;

  // On any thread.
  void SetMirror(scoped_refptr<VideoMirrorSink> mirror);

  // media::SwitchableAudioRendererSink:
  void Initialize(const media::AudioParameters& params,
                  RenderCallback* callback) override;
  void Start() override;
  void Stop() override;
  void Play() override;
  void Pause(PauseReason reason) override;
  void Flush() override;
  bool SetVolume(double volume) override;
  media::OutputDeviceInfo GetOutputDeviceInfo() override;
  void GetOutputDeviceInfoAsync(OutputDeviceInfoCB info_cb) override;
  bool IsOptimizedForHardwareParameters() override;
  bool CurrentThreadIsRenderingThread() override;
  void SwitchOutputDevice(const std::string& device_id,
                          media::OutputDeviceStatusCB callback) override;

  // media::AudioRendererSink::RenderCallback:
  int Render(base::TimeDelta delay,
             base::TimeTicks delay_timestamp,
             const media::AudioGlitchInfo& glitch_info,
             media::AudioBus* dest) override;
  void OnRenderError() override;

 private:
  ~VideoMirrorAudioTap() override;

  const scoped_refptr<media::SwitchableAudioRendererSink> to_;
  raw_ptr<RenderCallback, DanglingUntriaged> from_ = nullptr;
  int sample_rate_ = 0;

  // So that no lock is taken for the sound of all the other videos.
  std::atomic<bool> has_mirror_{false};
  base::Lock lock_;
  scoped_refptr<VideoMirrorSink> mirror_ GUARDED_BY(lock_);
  double volume_ GUARDED_BY(lock_) = 1.0;
};

}  // namespace blink

#endif  // BRAVE_THIRD_PARTY_BLINK_RENDERER_PLATFORM_MEDIA_VIDEO_MIRROR_PLAYER_H_
