// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_VIDEO_MIRROR_VIDEO_MIRROR_DEVICE_H_
#define BRAVE_BROWSER_VIDEO_MIRROR_VIDEO_MIRROR_DEVICE_H_

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "base/callback_list.h"
#include "base/files/scoped_file.h"
#include "base/functional/callback.h"
#include "base/no_destructor.h"
#include "base/time/time.h"
#include "base/timer/timer.h"

namespace video_mirror {

// The service of Video AR on this computer. It finds the headset in the local
// network, and is the only one that speaks to it: encrypted, and only once the
// code that the headset shows was typed here.
inline constexpr char kServiceAddress[] = "127.0.0.1";
inline constexpr int kServicePort = 47656;

// A connection to the service that asked for `path`, and says it is the
// browser. Waits for the network. Not valid if the service isn't there, and
// `problem` says why.
base::ScopedFD ConnectToService(std::string_view method,
                                std::string_view path,
                                std::string* problem);
bool SendAll(int socket, std::string_view text);

// The headset with the app of Video AR.
class VideoMirrorDevice {
 public:
  struct Status {
    // The app is open in it.
    bool is_found = false;
    // It was told the code, and gets what the browser shows it.
    bool is_paired = false;
    // Where the headset is, or was last. Empty if it was never seen.
    std::string headset;
    // What is wrong, in words for the user.
    std::string problem;
    base::Time checked;
  };
  using StatusCallback = base::OnceCallback<void(const Status&)>;

  static VideoMirrorDevice* Get();

  VideoMirrorDevice(const VideoMirrorDevice&) = delete;
  VideoMirrorDevice& operator=(const VideoMirrorDevice&) = delete;

  bool is_found() const { return status_ && status_->is_found; }
  bool is_paired() const { return status_ && status_->is_paired; }

  // What is known now.
  void Refresh(StatusCallback callback);

  // Looks everywhere in the network now, and has one that isn't paired show its
  // code.
  void Check(StatusCallback callback);

  // Has the headset show a code, and gives it what was typed. After a wrong one
  // it still shows it, or another one.
  void ShowCode(StatusCallback callback);
  void Pair(const std::string& code, StatusCallback callback);

  // It is looked for as long as somebody waits for it. `callback` runs when it
  // is found, lost or paired.
  base::CallbackListSubscription Watch(base::RepeatingClosure callback);

 private:
  friend base::NoDestructor<VideoMirrorDevice>;
  VideoMirrorDevice();
  ~VideoMirrorDevice();

  void Look();
  void Ask(std::string method, std::string path, StatusCallback callback);
  void OnAnswered(StatusCallback callback, Status status);
  void OnUnwatched();

  std::optional<Status> status_;
  bool is_looking_ = false;
  base::RepeatingClosureList watchers_;
  base::RepeatingTimer timer_;
};

}  // namespace video_mirror

#endif  // BRAVE_BROWSER_VIDEO_MIRROR_VIDEO_MIRROR_DEVICE_H_
