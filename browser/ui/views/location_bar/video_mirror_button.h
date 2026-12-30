// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_VIDEO_MIRROR_BUTTON_H_
#define BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_VIDEO_MIRROR_BUTTON_H_

#include <string>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "brave/browser/video_mirror/video_mirror_device.h"
#include "chrome/browser/ui/views/location_bar/icon_label_bubble_view.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/controls/textfield/textfield.h"
#include "ui/views/controls/textfield/textfield_controller.h"
#include "ui/views/view_tracker.h"

namespace content {
class WebContents;
}

namespace gfx {
class FontList;
}

// Where the code is typed that the headset shows. It is given on as soon as it
// has all its digits.
class VideoMirrorCodeField : public views::Textfield,
                             public views::TextfieldController {
  METADATA_HEADER(VideoMirrorCodeField, views::Textfield)
 public:
  explicit VideoMirrorCodeField(const gfx::FontList& font_list);
  VideoMirrorCodeField(const VideoMirrorCodeField&) = delete;
  VideoMirrorCodeField& operator=(const VideoMirrorCodeField&) = delete;
  ~VideoMirrorCodeField() override;

  void set_on_code(base::RepeatingCallback<void(const std::string&)> callback) {
    on_code_ = std::move(callback);
  }
  void set_on_cancel(base::RepeatingClosure callback) {
    on_cancel_ = std::move(callback);
  }

  // Empties it, and has the keyboard type there.
  void Begin();
  void End();

  // views::TextfieldController:
  void ContentsChanged(views::Textfield* sender,
                       const std::u16string& new_contents) override;
  bool HandleKeyEvent(views::Textfield* sender,
                      const ui::KeyEvent& key_event) override;

 private:
  base::RepeatingCallback<void(const std::string&)> on_code_;
  base::RepeatingClosure on_cancel_;
};

// Shows the video of the page in the headset, and stops that. It is only there
// while a video of the page plays and a headset was found (VideoMirrorDevice), and
// says whether that is paired. When it isn't, pressing it has the headset show
// a code, which is typed in the field beside it, and then the video is shown.
class VideoMirrorButton : public IconLabelBubbleView {
  METADATA_HEADER(VideoMirrorButton, IconLabelBubbleView)
 public:
  using GetWebContentsCallback =
      base::RepeatingCallback<content::WebContents*()>;

  // `code_field` is hidden and shown by this.
  VideoMirrorButton(const gfx::FontList& font_list,
                    IconLabelBubbleView::Delegate* delegate,
                    GetWebContentsCallback get_web_contents,
                    VideoMirrorCodeField* code_field);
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
  enum class State { kNone, kUnpaired, kPaired, kPlaying };

  VideoMirrorCodeField* code_field();
  void OnMirrorChanged(content::WebContents* web_contents);
  void BeginPairing(content::WebContents* web_contents);
  void EndPairing();
  void OnCodeShown(int number,
                   const video_mirror::VideoMirrorDevice::Status& status);
  void OnCodeTyped(const std::string& code);
  void OnPaired(int number,
                const video_mirror::VideoMirrorDevice::Status& status);

  const GetWebContentsCallback get_web_contents_;
  base::CallbackListSubscription subscription_;
  views::ViewTracker code_field_;

  State state_ = State::kNone;
  std::u16string label_;

  // The tab whose video is to be shown once the code was typed, and what is
  // said meanwhile. `pairing_number_` tells one time from the next.
  base::WeakPtr<content::WebContents> pairing_for_;
  int pairing_number_ = 0;
  std::u16string pairing_label_;
  std::u16string pairing_problem_;

  base::WeakPtrFactory<VideoMirrorButton> weak_factory_{this};
};

#endif  // BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_VIDEO_MIRROR_BUTTON_H_
