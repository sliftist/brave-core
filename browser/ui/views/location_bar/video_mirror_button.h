// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_VIDEO_MIRROR_BUTTON_H_
#define BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_VIDEO_MIRROR_BUTTON_H_

#include <optional>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "chrome/browser/ui/views/location_bar/icon_label_bubble_view.h"
#include "ui/base/metadata/metadata_header_macros.h"

namespace content {
class WebContents;
}

namespace gfx {
class FontList;
}

// Shows the video of the page in the headset, and stops that. It is only there
// when the page has a video and a headset was found, see VideoMirrorDevice.
class VideoMirrorButton : public IconLabelBubbleView {
  METADATA_HEADER(VideoMirrorButton, IconLabelBubbleView)
 public:
  using GetWebContentsCallback =
      base::RepeatingCallback<content::WebContents*()>;

  VideoMirrorButton(const gfx::FontList& font_list,
                    IconLabelBubbleView::Delegate* delegate,
                    GetWebContentsCallback get_web_contents);
  VideoMirrorButton(const VideoMirrorButton&) = delete;
  VideoMirrorButton& operator=(const VideoMirrorButton&) = delete;
  ~VideoMirrorButton() override;

  void Update();

 protected:
  bool ShouldShowSeparator() const override;
  bool ShowBubble(const ui::Event& event) override;
  SkColor GetBackgroundColor() const override;
  void UpdateBorder() override;

 private:
  void OnMirrorChanged(content::WebContents* web_contents);

  const GetWebContentsCallback get_web_contents_;
  base::CallbackListSubscription subscription_;
  // What it looks like now.
  std::optional<bool> is_mirroring_;
};

#endif  // BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_VIDEO_MIRROR_BUTTON_H_
