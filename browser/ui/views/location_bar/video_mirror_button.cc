// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/ui/views/location_bar/video_mirror_button.h"

#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "brave/browser/video_mirror/video_mirror_device.h"
#include "brave/browser/video_mirror/video_mirror_tab.h"
#include "brave/ui/color/nala/nala_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/page_navigator.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/page_transition_types.h"
#include "ui/base/window_open_disposition.h"
#include "url/gurl.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/layout/flex_layout_types.h"

namespace {

constexpr char kSettings[] = "chrome://settings/system";
constexpr int kHorizontalPadding = 4;
constexpr views::Inset1D kLabelPadding(2, 4);

}  // namespace

VideoMirrorButton::VideoMirrorButton(const gfx::FontList& font_list,
                                     IconLabelBubbleView::Delegate* delegate,
                                     GetWebContentsCallback get_web_contents)
    : IconLabelBubbleView(font_list, delegate),
      get_web_contents_(std::move(get_web_contents)) {
  SetBackgroundVisibility(BackgroundVisibility::kWithLabel);
  SetExpandedLabelAdditionalInsets(kLabelPadding);
  SetCornerRadii(gfx::RoundedCornersF(
      GetLayoutConstant(LayoutConstant::kLocationBarChildCornerRadius)));
  UpdateBorder();
  SetVisible(false);
  subscription_ = video_mirror::VideoMirrorTab::AddChangedCallback(
      base::BindRepeating(&VideoMirrorButton::OnMirrorChanged,
                          base::Unretained(this)));
}

VideoMirrorButton::~VideoMirrorButton() = default;

void VideoMirrorButton::Update() {
  content::WebContents* web_contents = get_web_contents_.Run();
  auto* tab = web_contents ? video_mirror::VideoMirrorTab::FromWebContents(
                                 web_contents)
                           : nullptr;
  if (!tab || (!tab->is_mirroring() && !tab->CanMirror())) {
    SetVisible(false);
    return;
  }
  const bool is_mirroring = tab->is_mirroring();
  if (is_mirroring_ != is_mirroring) {
    is_mirroring_ = is_mirroring;
    const ui::ColorId color = is_mirroring
                                  ? nala::kColorSystemfeedbackSuccessText
                                  : nala::kColorTextInteractive;
    const std::u16string_view text = is_mirroring ? u"In VR" : u"Play in VR";
    const std::u16string_view explained =
        is_mirroring ? u"Stop showing this tab in the headset"
                     : u"Show the video of this tab in the headset";
    SetLabel(text, explained);
    SetTooltipText(std::u16string(explained));
    SetCustomForegroundColorId(color);
    SetImageModel(ui::ImageModel::FromVectorIcon(
        is_mirroring ? vector_icons::kCardboardFilledIcon
                     : vector_icons::kCardboardIcon,
        color,
        GetLayoutConstant(LayoutConstant::kLocationBarTrailingIconSize)));
    UpdateBackground();
  }
  SetVisible(true);
}

bool VideoMirrorButton::ShouldShowSeparator() const {
  return false;
}

bool VideoMirrorButton::ShowBubble(const ui::Event& event) {
  content::WebContents* web_contents = get_web_contents_.Run();
  auto* tab = web_contents ? video_mirror::VideoMirrorTab::FromWebContents(
                                 web_contents)
                           : nullptr;
  if (!tab) {
    return false;
  }
  if (!tab->is_mirroring() &&
      !video_mirror::VideoMirrorDevice::Get()->is_paired()) {
    // The code of the headset is typed there.
    web_contents->OpenURL(
        content::OpenURLParams(GURL(kSettings), content::Referrer(),
                               WindowOpenDisposition::kNewForegroundTab,
                               ui::PAGE_TRANSITION_AUTO_TOPLEVEL,
                               /*is_renderer_initiated=*/false),
        /*navigation_handle_callback=*/{});
    return true;
  }
  tab->Toggle();
  return true;
}

SkColor VideoMirrorButton::GetBackgroundColor() const {
  if (!PaintedOnSolidBackground()) {
    return IconLabelBubbleView::GetBackgroundColor();
  }
  return GetColorProvider()->GetColor(
      is_mirroring_.value_or(false)
          ? nala::kColorSystemfeedbackSuccessBackground
          : nala::kColorContainerHighlight);
}

void VideoMirrorButton::UpdateBorder() {
  SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(
      GetLayoutConstant(LayoutConstant::kLocationBarChildInteriorPadding),
      kHorizontalPadding)));
}

void VideoMirrorButton::OnMirrorChanged(content::WebContents* web_contents) {
  if (web_contents == get_web_contents_.Run()) {
    Update();
  }
}

BEGIN_METADATA(VideoMirrorButton)
END_METADATA
