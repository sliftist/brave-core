// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_GPU_ACCESS_BUTTON_H_
#define BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_GPU_ACCESS_BUTTON_H_

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/timer/timer.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/views/controls/button/label_button.h"

namespace content {
class WebContents;
}

class GpuAccessButton : public views::LabelButton {
  METADATA_HEADER(GpuAccessButton, views::LabelButton)
 public:
  using GetWebContentsCallback =
      base::RepeatingCallback<content::WebContents*()>;

  explicit GpuAccessButton(GetWebContentsCallback get_web_contents);
  GpuAccessButton(const GpuAccessButton&) = delete;
  GpuAccessButton& operator=(const GpuAccessButton&) = delete;
  ~GpuAccessButton() override;

  void Update();

 private:
  void OnAccessChanged(content::WebContents* web_contents);
  void OnPressed();
  void OnFlashTimer();
  void UpdateColors();

  const GetWebContentsCallback get_web_contents_;
  base::CallbackListSubscription subscription_;
  base::RepeatingTimer flash_timer_;
  int flashes_left_ = 0;
  bool allowed_ = false;
};

#endif  // BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_GPU_ACCESS_BUTTON_H_
