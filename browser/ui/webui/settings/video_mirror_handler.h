// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_WEBUI_SETTINGS_VIDEO_MIRROR_HANDLER_H_
#define BRAVE_BROWSER_UI_WEBUI_SETTINGS_VIDEO_MIRROR_HANDLER_H_

#include "base/memory/weak_ptr.h"
#include "base/values.h"
#include "brave/browser/video_mirror/video_mirror_device.h"
#include "chrome/browser/ui/webui/settings/settings_page_ui_handler.h"

// Pairs the headset for "Play in VR" in the settings, and says there why it is
// not found.
class VideoMirrorHandler : public settings::SettingsPageUIHandler {
 public:
  VideoMirrorHandler();
  VideoMirrorHandler(const VideoMirrorHandler&) = delete;
  VideoMirrorHandler& operator=(const VideoMirrorHandler&) = delete;
  ~VideoMirrorHandler() override;

 private:
  // SettingsPageUIHandler:
  void RegisterMessages() override;
  void OnJavascriptAllowed() override {}
  void OnJavascriptDisallowed() override;

  void HandleCheck(const base::ListValue& args);
  void HandleShowCode(const base::ListValue& args);
  void HandlePair(const base::ListValue& args);
  video_mirror::VideoMirrorDevice::StatusCallback Answer(
      const base::ListValue& args);
  void OnAnswered(base::Value callback_id,
                  const video_mirror::VideoMirrorDevice::Status& status);

  base::WeakPtrFactory<VideoMirrorHandler> weak_factory_{this};
};

#endif  // BRAVE_BROWSER_UI_WEBUI_SETTINGS_VIDEO_MIRROR_HANDLER_H_
