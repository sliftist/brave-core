// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/ui/views/location_bar/tab_load_button.h"

#include <string>
#include <utility>

#include "base/functional/bind.h"
#include "brave/browser/ui/tabs/public/tab_load.h"
#include "brave/ui/color/nala/nala_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/layout/flex_layout_types.h"

namespace {

constexpr int kHorizontalPadding = 4;
constexpr views::Inset1D kLabelPadding(2, 4);

}  // namespace

TabLoadButton::TabLoadButton(const gfx::FontList& font_list,
                             IconLabelBubbleView::Delegate* delegate,
                             GetWebContentsCallback get_web_contents,
                             base::RepeatingClosure open_task_manager)
    : IconLabelBubbleView(font_list, delegate),
      get_web_contents_(std::move(get_web_contents)),
      open_task_manager_(std::move(open_task_manager)) {
  SetBackgroundVisibility(BackgroundVisibility::kWithLabel);
  SetExpandedLabelAdditionalInsets(kLabelPadding);
  SetCornerRadii(gfx::RoundedCornersF(
      GetLayoutConstant(LayoutConstant::kLocationBarChildCornerRadius)));
  UpdateBorder();
  SetCustomForegroundColorId(nala::kColorSystemfeedbackWarningIcon);
  SetVisible(false);
  subscription_ = tab_load::AddChangedCallback(base::BindRepeating(
      &TabLoadButton::OnLoadChanged, base::Unretained(this)));
}

TabLoadButton::~TabLoadButton() = default;

void TabLoadButton::Update() {
  content::WebContents* web_contents = get_web_contents_.Run();
  const tab_load::TabLoad* load =
      web_contents ? tab_load::TabLoad::FromWebContents(web_contents) : nullptr;
  if (!load || !load->IsHigh()) {
    SetVisible(false);
    return;
  }
  const std::u16string summary = load->GetSummary();
  const bool resized = GetVisible() && summary != label()->GetText();
  SetImageModel(ui::ImageModel::FromVectorIcon(
      vector_icons::kWarningIcon, nala::kColorSystemfeedbackWarningIcon,
      GetLayoutConstant(LayoutConstant::kLocationBarTrailingIconSize)));
  SetLabel(summary, summary);
  SetTooltipText(load->GetDetails());
  UpdateBackground();
  SetVisible(true);
  if (resized) {
    PreferredSizeChanged();
  }
}

bool TabLoadButton::ShouldShowSeparator() const {
  return false;
}

bool TabLoadButton::ShowBubble(const ui::Event& event) {
  open_task_manager_.Run();
  return true;
}

SkColor TabLoadButton::GetBackgroundColor() const {
  if (!PaintedOnSolidBackground()) {
    return IconLabelBubbleView::GetBackgroundColor();
  }
  return GetColorProvider()->GetColor(
      nala::kColorSystemfeedbackWarningBackground);
}

void TabLoadButton::UpdateBorder() {
  SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(
      GetLayoutConstant(LayoutConstant::kLocationBarChildInteriorPadding),
      kHorizontalPadding)));
}

void TabLoadButton::OnLoadChanged(content::WebContents* web_contents) {
  if (web_contents == get_web_contents_.Run()) {
    Update();
  }
}

BEGIN_METADATA(TabLoadButton)
END_METADATA
