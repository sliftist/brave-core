// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_TAB_LOAD_BUTTON_H_
#define BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_TAB_LOAD_BUTTON_H_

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

// Says how much more than expected the tab uses, while it does. Opens the task
// manager.
class TabLoadButton : public IconLabelBubbleView {
  METADATA_HEADER(TabLoadButton, IconLabelBubbleView)
 public:
  using GetWebContentsCallback =
      base::RepeatingCallback<content::WebContents*()>;

  TabLoadButton(const gfx::FontList& font_list,
                IconLabelBubbleView::Delegate* delegate,
                GetWebContentsCallback get_web_contents,
                base::RepeatingClosure open_task_manager);
  TabLoadButton(const TabLoadButton&) = delete;
  TabLoadButton& operator=(const TabLoadButton&) = delete;
  ~TabLoadButton() override;

  void Update();

 protected:
  bool ShouldShowSeparator() const override;
  bool ShowBubble(const ui::Event& event) override;
  SkColor GetBackgroundColor() const override;
  void UpdateBorder() override;

 private:
  void OnLoadChanged(content::WebContents* web_contents);

  const GetWebContentsCallback get_web_contents_;
  const base::RepeatingClosure open_task_manager_;
  base::CallbackListSubscription subscription_;
};

#endif  // BRAVE_BROWSER_UI_VIEWS_LOCATION_BAR_TAB_LOAD_BUTTON_H_
