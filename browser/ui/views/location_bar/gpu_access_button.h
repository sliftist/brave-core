// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_GPU_ACCESS_BUTTON_H_
#define BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_GPU_ACCESS_BUTTON_H_

#include <optional>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "chrome/browser/ui/views/location_bar/icon_label_bubble_view.h"
#include "third_party/blink/public/common/tokens/tokens.h"
#include "ui/base/metadata/metadata_header_macros.h"
#include "ui/gfx/animation/throb_animation.h"

namespace content {
class WebContents;
}

namespace gfx {
class FontList;
}

class GpuAccessButton : public IconLabelBubbleView {
  METADATA_HEADER(GpuAccessButton, IconLabelBubbleView)
 public:
  using GetWebContentsCallback =
      base::RepeatingCallback<content::WebContents*()>;

  GpuAccessButton(const gfx::FontList& font_list,
                  IconLabelBubbleView::Delegate* delegate,
                  GetWebContentsCallback get_web_contents);
  GpuAccessButton(const GpuAccessButton&) = delete;
  GpuAccessButton& operator=(const GpuAccessButton&) = delete;
  ~GpuAccessButton() override;

  void Update();

 protected:
  bool ShouldShowSeparator() const override;
  bool ShowBubble(const ui::Event& event) override;
  SkColor GetBackgroundColor() const override;
  void UpdateBorder() override;
  void AnimationProgressed(const gfx::Animation* animation) override;
  void AnimationEnded(const gfx::Animation* animation) override;

 private:
  void OnAccessChanged(content::WebContents* web_contents);
  void StopAttention();
  void PaintGlow();

  const GetWebContentsCallback get_web_contents_;
  base::CallbackListSubscription subscription_;
  std::optional<blink::DocumentToken> document_;
  gfx::ThrobAnimation glow_{this};
};

#endif  // BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_GPU_ACCESS_BUTTON_H_
