// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/video_mirror/video_mirror_tab.h"

#include <errno.h>
#include <sys/socket.h>

#include <algorithm>

#include "base/barrier_callback.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/posix/eintr_wrapper.h"
#include "base/strings/strcat.h"
#include "base/strings/utf_string_conversions.h"
#include "base/synchronization/lock.h"
#include "base/task/bind_post_task.h"
#include "base/task/single_thread_task_runner.h"
#include "base/task/thread_pool.h"
#include "base/thread_annotations.h"
#include "base/time/time.h"
#include "base/unguessable_token.h"
#include "base/values.h"
#include "brave/browser/video_mirror/video_mirror_device.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "mojo/public/cpp/platform/platform_handle.h"
#include "ui/gfx/geometry/size.h"

namespace video_mirror {

namespace {

// A site often stops one video a moment before it begins the next one.
constexpr base::TimeDelta kReconsiderAfter = base::Milliseconds(300);
// While a video is paused, only one that is at least this much of its size
// takes its place: a small one that plays is a preview.
constexpr double kLeastOfPaused = 0.5;

using ChangedCallbackList =
    base::RepeatingCallbackList<void(content::WebContents*)>;

ChangedCallbackList& GetChangedCallbacks() {
  static base::NoDestructor<ChangedCallbackList> callbacks;
  return *callbacks;
}

int OpenVideoSocket(const std::string& stream) {
  std::string problem;
  base::ScopedFD socket = ConnectToService(
      "POST", base::StrCat({"/browser/video/", stream}), &problem);
  if (!socket.is_valid()) {
    LOG(WARNING) << "Play in VR: " << problem;
  }
  return socket.release();
}

}  // namespace

// The one that is there as long as the tab is shown in the headset. The service
// closes it when it is not to be any more, and learns from it what the tab is
// called.
class VideoMirrorTab::Connection
    : public base::RefCountedThreadSafe<VideoMirrorTab::Connection> {
 public:
  Connection() = default;
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;

  // Both callbacks run on the calling sequence.
  void Open(const std::string& stream,
            std::string first_words,
            base::OnceCallback<void(bool)> connected,
            base::OnceClosure closed) {
    base::ThreadPool::CreateSingleThreadTaskRunner(
        {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
         base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
        base::SingleThreadTaskRunnerThreadMode::DEDICATED)
        ->PostTask(FROM_HERE,
                   base::BindOnce(
                       &Connection::Run, this, stream, std::move(first_words),
                       base::BindPostTaskToCurrentDefault(std::move(connected)),
                       base::BindPostTaskToCurrentDefault(std::move(closed))));
  }

  void Say(const std::string& words) {
    base::AutoLock lock(lock_);
    if (socket_.is_valid()) {
      // Some bytes now and then, which always fit.
      send(socket_.get(), words.data(), words.size(),
           MSG_NOSIGNAL | MSG_DONTWAIT);
    }
  }

  void Close() {
    base::AutoLock lock(lock_);
    is_closed_ = true;
    if (socket_.is_valid()) {
      shutdown(socket_.get(), SHUT_RDWR);
    }
  }

 private:
  friend class base::RefCountedThreadSafe<Connection>;
  ~Connection() = default;

  void Run(const std::string& stream,
           const std::string& first_words,
           base::OnceCallback<void(bool)> connected,
           base::OnceClosure closed) {
    std::string problem;
    base::ScopedFD socket = ConnectToService(
        "POST", base::StrCat({"/browser/tab/", stream}), &problem);
    const bool is_connected =
        socket.is_valid() && SendAll(socket.get(), first_words);
    if (!is_connected) {
      LOG(WARNING) << "Play in VR: " << problem;
    }
    const int number = socket.get();
    {
      base::AutoLock lock(lock_);
      if (is_closed_) {
        return;
      }
      socket_ = std::move(socket);
    }
    std::move(connected).Run(is_connected);
    if (!is_connected) {
      return;
    }
    // Nothing is ever said here but the end.
    char nothing[64];
    while (HANDLE_EINTR(recv(number, nothing, sizeof(nothing), 0)) > 0) {
    }
    {
      base::AutoLock lock(lock_);
      socket_.reset();
    }
    std::move(closed).Run();
  }

  base::Lock lock_;
  base::ScopedFD socket_ GUARDED_BY(lock_);
  bool is_closed_ GUARDED_BY(lock_) = false;
};

VideoMirrorTab::Video::Video() = default;
VideoMirrorTab::Video::~Video() = default;

// static
void VideoMirrorTab::BindHost(
    content::RenderFrameHost* frame,
    mojo::PendingReceiver<mojom::VideoMirrorHost> receiver) {
  content::WebContents* web_contents =
      content::WebContents::FromRenderFrameHost(frame);
  if (!web_contents) {
    return;
  }
  CreateForWebContents(web_contents);
  VideoMirrorTab* tab = FromWebContents(web_contents);
  const int id = tab->next_id_++;
  auto video = std::make_unique<Video>();
  video->frame = frame->GetGlobalId();
  tab->videos_[id] = std::move(video);
  tab->receivers_.Add(tab, std::move(receiver), id);
}

// static
base::CallbackListSubscription VideoMirrorTab::AddChangedCallback(
    ChangedCallback callback) {
  return GetChangedCallbacks().Add(std::move(callback));
}

VideoMirrorTab::VideoMirrorTab(content::WebContents* web_contents)
    : content::WebContentsObserver(web_contents),
      content::WebContentsUserData<VideoMirrorTab>(*web_contents) {
  receivers_.set_disconnect_handler(base::BindRepeating(
      &VideoMirrorTab::OnVideoGone, base::Unretained(this)));
}

VideoMirrorTab::~VideoMirrorTab() {
  if (connection_) {
    connection_->Close();
  }
}

bool VideoMirrorTab::CanMirror() const {
  return VideoMirrorDevice::Get()->is_found() &&
         std::ranges::any_of(videos_, [this](const auto& entry) {
           return entry.second->is_playing && IsUsable(*entry.second);
         });
}

void VideoMirrorTab::Toggle() {
  if (is_mirroring()) {
    Stop();
  } else {
    Start();
  }
}

void VideoMirrorTab::PrimaryPageChanged(content::Page& page) {
  OnVideosChanged();
}

void VideoMirrorTab::TitleWasSet(content::NavigationEntry* entry) {
  if (connection_) {
    connection_->Say(
        base::WriteJson(base::DictValue().Set(
                            "title", web_contents()->GetTitle()))
            .value_or("{}") +
        "\n");
  }
}

void VideoMirrorTab::SetVideo(mojo::PendingRemote<mojom::VideoMirror> video) {
  mojo::Remote<mojom::VideoMirror>& remote =
      videos_.at(receivers_.current_context())->remote;
  remote.reset();
  remote.Bind(std::move(video));
}

void VideoMirrorTab::Changed(bool is_available, bool is_playing) {
  Video& video = *videos_.at(receivers_.current_context());
  video.is_available = is_available;
  video.is_playing = is_playing;
  OnVideosChanged();
}

void VideoMirrorTab::OnVideoGone() {
  const int id = receivers_.current_context();
  if (shown_ == id) {
    shown_.reset();
  }
  videos_.erase(id);
  OnVideosChanged();
}

bool VideoMirrorTab::IsUsable(const Video& video) const {
  if (!video.is_available || !video.remote.is_bound()) {
    return false;
  }
  // A page that is kept to go back to still has its videos.
  const content::RenderFrameHost* frame =
      content::RenderFrameHost::FromID(video.frame);
  return frame && frame->IsActive();
}

void VideoMirrorTab::OnVideosChanged() {
  if (videos_.empty()) {
    device_ = {};
  } else if (!device_) {
    device_ = VideoMirrorDevice::Get()->Watch(base::BindRepeating(
        &VideoMirrorTab::NotifyChanged, base::Unretained(this)));
  }
  if (is_mirroring()) {
    reconsider_timer_.Start(FROM_HERE, kReconsiderAfter, this,
                            &VideoMirrorTab::Reconsider);
  }
  NotifyChanged();
}

void VideoMirrorTab::NotifyChanged() {
  GetChangedCallbacks().Notify(web_contents());
}

void VideoMirrorTab::Start() {
  const int number = ++number_;
  stream_ = base::UnguessableToken::Create().ToString();
  connection_ = base::MakeRefCounted<Connection>();
  connection_->Open(
      stream_,
      base::WriteJson(
          base::DictValue().Set("title", web_contents()->GetTitle()))
              .value_or("{}") +
          "\n",
      base::BindOnce(&VideoMirrorTab::OnConnected, weak_factory_.GetWeakPtr(),
                     number),
      base::BindOnce(&VideoMirrorTab::OnConnectionClosed,
                     weak_factory_.GetWeakPtr(), number));
  // The page goes on as if it was looked at, whatever is in front of it.
  capture_ = web_contents()->IncrementCapturerCount(
      gfx::Size(), /*stay_hidden=*/false, /*stay_awake=*/false,
      /*is_activity=*/false);
  LOG(WARNING) << "Play in VR: began to show a tab, as " << stream_;
  NotifyChanged();
}

void VideoMirrorTab::OnConnected(int number, bool is_connected) {
  if (number != number_ || !connection_) {
    return;
  }
  if (!is_connected) {
    Stop();
    return;
  }
  // The headset plays the sound, and both would be heard.
  if (!web_contents()->IsAudioMuted()) {
    web_contents()->SetAudioMuted(true);
    muted_by_us_ = true;
  }
  Reconsider();
}

void VideoMirrorTab::OnConnectionClosed(int number) {
  if (number == number_ && connection_) {
    Stop();
  }
}

void VideoMirrorTab::Stop() {
  LOG(WARNING) << "Play in VR: stopped to show the tab of " << stream_;
  if (shown_) {
    videos_.at(*shown_)->remote->Stop();
  }
  shown_.reset();
  connection_->Close();
  connection_ = nullptr;
  reconsider_timer_.Stop();
  capture_.RunAndReset();
  if (muted_by_us_) {
    web_contents()->SetAudioMuted(false);
    muted_by_us_ = false;
  }
  NotifyChanged();
}

void VideoMirrorTab::Reconsider() {
  if (!connection_) {
    return;
  }
  const Video* shown = shown_ ? videos_.at(*shown_).get() : nullptr;
  if (shown && IsUsable(*shown) && shown->is_playing) {
    return;
  }
  std::vector<int> usable;
  for (const auto& [id, video] : videos_) {
    if (IsUsable(*video)) {
      usable.push_back(id);
    }
  }
  if (usable.empty()) {
    return;
  }
  auto done = base::BarrierCallback<std::pair<int, uint64_t>>(
      usable.size(),
      base::BindOnce(&VideoMirrorTab::OnAreas, weak_factory_.GetWeakPtr()));
  for (int id : usable) {
    videos_.at(id)->remote->GetArea(
        mojo::WrapCallbackWithDefaultInvokeIfNotRun(
            base::BindOnce(
                [](base::OnceCallback<void(std::pair<int, uint64_t>)> done,
                   int id, uint64_t area) {
                  std::move(done).Run({id, area});
                },
                base::OnceCallback<void(std::pair<int, uint64_t>)>(done), id),
            0u));
  }
}

void VideoMirrorTab::OnAreas(Areas areas) {
  if (!connection_) {
    return;
  }
  uint64_t area_shown = 0;
  bool can_stay = false;
  for (const auto& [id, area] : areas) {
    if (shown_ == id && videos_.contains(id) && IsUsable(*videos_.at(id))) {
      area_shown = area;
      can_stay = true;
      if (videos_.at(id)->is_playing) {
        return;
      }
    }
  }
  std::optional<int> best;
  std::pair<bool, uint64_t> best_is;
  for (const auto& [id, area] : areas) {
    if (!videos_.contains(id) || !IsUsable(*videos_.at(id))) {
      continue;
    }
    const std::pair<bool, uint64_t> is(videos_.at(id)->is_playing, area);
    if (!best || is > best_is) {
      best = id;
      best_is = is;
    }
  }
  if (!best || best == shown_) {
    return;
  }
  if (can_stay &&
      (!best_is.first || best_is.second < kLeastOfPaused * area_shown)) {
    return;
  }
  Show(*best);
}

void VideoMirrorTab::Show(int id) {
  if (shown_) {
    videos_.at(*shown_)->remote->Stop();
  }
  shown_ = id;
  base::ThreadPool::PostTaskAndReplyWithResult(
      FROM_HERE,
      {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
       base::TaskShutdownBehavior::CONTINUE_ON_SHUTDOWN},
      base::BindOnce(&OpenVideoSocket, stream_),
      base::BindOnce(&VideoMirrorTab::OnVideoSocket,
                     weak_factory_.GetWeakPtr(), number_, id));
}

void VideoMirrorTab::OnVideoSocket(int number, int id, int socket) {
  base::ScopedFD owned(socket);
  if (number != number_ || !connection_ || shown_ != id || !owned.is_valid()) {
    return;
  }
  videos_.at(id)->remote->Start(mojo::PlatformHandle(std::move(owned)));
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(VideoMirrorTab);

}  // namespace video_mirror
