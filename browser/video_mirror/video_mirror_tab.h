// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_VIDEO_MIRROR_VIDEO_MIRROR_TAB_H_
#define BRAVE_BROWSER_VIDEO_MIRROR_VIDEO_MIRROR_TAB_H_

#include <stdint.h>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "base/callback_list.h"
#include "base/containers/flat_map.h"
#include "base/functional/callback.h"
#include "base/functional/callback_helpers.h"
#include "base/memory/scoped_refptr.h"
#include "base/memory/weak_ptr.h"
#include "base/timer/timer.h"
#include "brave/components/video_mirror/common/video_mirror.mojom.h"
#include "content/public/browser/global_routing_id.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "mojo/public/cpp/bindings/pending_receiver.h"
#include "mojo/public/cpp/bindings/receiver_set.h"
#include "mojo/public/cpp/bindings/remote.h"

namespace video_mirror {

// Shows what plays in a tab in the headset, as a monitor would: the page plays
// it, and whatever video it goes on with, also after a navigation, is shown.
class VideoMirrorTab : public content::WebContentsObserver,
                       public content::WebContentsUserData<VideoMirrorTab>,
                       public mojom::VideoMirrorHost {
 public:
  using ChangedCallback =
      base::RepeatingCallbackList<void(content::WebContents*)>::CallbackType;

  static void BindHost(content::RenderFrameHost* frame,
                       mojo::PendingReceiver<mojom::VideoMirrorHost> receiver);

  // `callback` runs when CanMirror() or is_mirroring() of any tab may have
  // changed.
  static base::CallbackListSubscription AddChangedCallback(
      ChangedCallback callback);

  ~VideoMirrorTab() override;

  // There is a headset, and a video of the page plays.
  bool CanMirror() const;
  bool is_mirroring() const { return !!connection_; }
  void Toggle();

  // content::WebContentsObserver:
  void PrimaryPageChanged(content::Page& page) override;
  void TitleWasSet(content::NavigationEntry* entry) override;

  // mojom::VideoMirrorHost:
  void SetVideo(mojo::PendingRemote<mojom::VideoMirror> video) override;
  void Changed(bool is_available, bool is_playing) override;

 private:
  friend content::WebContentsUserData<VideoMirrorTab>;
  class Connection;

  struct Video {
    Video();
    ~Video();
    content::GlobalRenderFrameHostId frame;
    mojo::Remote<mojom::VideoMirror> remote;
    bool is_available = false;
    bool is_playing = false;
  };
  using Areas = std::vector<std::pair<int, uint64_t>>;

  explicit VideoMirrorTab(content::WebContents* web_contents);

  void Start();
  void Stop();
  void OnConnected(int number, bool is_connected);
  void OnConnectionClosed(int number);

  // Whether it is on the page that is shown, and has pictures.
  bool IsUsable(const Video& video) const;
  void OnVideoGone();
  void OnVideosChanged();

  // Finds the video to show, if the one that is shown is done.
  void Reconsider();
  void OnAreas(Areas areas);
  void Show(int id);
  void OnVideoSocket(int number, int id, int socket);

  void NotifyChanged();

  mojo::ReceiverSet<mojom::VideoMirrorHost, int> receivers_;
  base::flat_map<int, std::unique_ptr<Video>> videos_;
  int next_id_ = 0;
  // Only while the page has a video.
  base::CallbackListSubscription device_;

  // All of these only while it is mirrored. `number_` tells one time from the
  // next.
  scoped_refptr<Connection> connection_;
  int number_ = 0;
  std::string stream_;
  std::optional<int> shown_;
  base::ScopedClosureRunner capture_;
  bool muted_by_us_ = false;
  base::OneShotTimer reconsider_timer_;

  base::WeakPtrFactory<VideoMirrorTab> weak_factory_{this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace video_mirror

#endif  // BRAVE_BROWSER_VIDEO_MIRROR_VIDEO_MIRROR_TAB_H_
