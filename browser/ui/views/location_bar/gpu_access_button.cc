// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/ui/views/location_bar/gpu_access_button.h"

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/time/time.h"
#include "brave/browser/gpu_access/gpu_access.h"
#include "brave/ui/color/nala/nala_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/gpu_data_manager.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_provider.h"
#include "ui/gfx/animation/animation.h"
#include "ui/gfx/animation/tween.h"
#include "ui/gfx/color_utils.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"
#include "ui/views/layout/flex_layout_types.h"

namespace {

constexpr base::TimeDelta kLabelDuration = base::Seconds(6);
constexpr base::TimeDelta kGlowDuration = base::Milliseconds(700);
constexpr int kGlowCount = 2;
constexpr float kGlowStrength = 0.3f;
constexpr int kHorizontalPadding = 4;
constexpr views::Inset1D kLabelPadding(2, 4);

std::u16string_view GetRequestLabel(content::GpuAccessRequest request) {
  switch (request) {
    case content::GpuAccessRequest::kQueryVideo:
      return u"";
    case content::GpuAccessRequest::kWebGL:
      return u"WebGL";
    case content::GpuAccessRequest::kWebGPU:
      return u"WebGPU";
    case content::GpuAccessRequest::kVideoPlayback:
      return u"video playback";
    case content::GpuAccessRequest::kVideoDecoding:
      return u"video decoding (WebCodecs)";
    case content::GpuAccessRequest::kVideoEncoding:
      return u"video encoding (WebCodecs)";
    case content::GpuAccessRequest::kVideoCall:
      return u"video call (WebRTC)";
  }
}

}  // namespace

GpuAccessButton::GpuAccessButton(const gfx::FontList& font_list,
                                 IconLabelBubbleView::Delegate* delegate,
                                 GetWebContentsCallback get_web_contents)
    : IconLabelBubbleView(font_list, delegate),
      get_web_contents_(std::move(get_web_contents)) {
  SetUpForInOutAnimation(kLabelDuration);
  SetBackgroundVisibility(BackgroundVisibility::kWithLabel);
  SetExpandedLabelAdditionalInsets(kLabelPadding);
  SetCornerRadii(gfx::RoundedCornersF(
      GetLayoutConstant(LayoutConstant::kLocationBarChildCornerRadius)));
  UpdateBorder();
  SetLabel(u"GPU blocked", u"GPU");
  ResetSlideAnimation(false);
  glow_.SetThrobDuration(kGlowDuration);
  glow_.SetTweenType(gfx::Tween::EASE_IN_OUT);
  SetVisible(false);
  subscription_ = gpu_access::AddChangedCallback(base::BindRepeating(
      &GpuAccessButton::OnAccessChanged, base::Unretained(this)));
}

GpuAccessButton::~GpuAccessButton() = default;

void GpuAccessButton::Update() {
  content::WebContents* web_contents = get_web_contents_.Run();
  gpu_access::PageGpuAccess* access =
      web_contents ? gpu_access::PageGpuAccess::GetForCurrentDocument(
                         web_contents->GetPrimaryMainFrame())
                   : nullptr;
  if (!access) {
    document_.reset();
    StopAttention();
    SetVisible(false);
    return;
  }

  const bool allowed = access->allowed();
  const std::u16string site = base::UTF8ToUTF16(access->site());
  const std::u16string text =
      allowed ? base::StrCat({u"Stop ", site, u" from using the GPU"})
              : base::StrCat({u"Let ", site, u" use the GPU"});
  std::vector<std::u16string_view> requests;
  for (content::GpuAccessRequest request : access->requests()) {
    requests.push_back(GetRequestLabel(request));
  }
  SetTooltipText(base::StrCat(
      {text, u"\nAsked for: ", base::JoinString(requests, u", ")}));
  GetViewAccessibility().SetName(text);

  const blink::DocumentToken document =
      web_contents->GetPrimaryMainFrame()->GetDocumentToken();
  if (document_ != document) {
    document_ = document;
    StopAttention();
    const ui::ColorId color = allowed ? nala::kColorSystemfeedbackSuccessIcon
                                      : nala::kColorSystemfeedbackWarningIcon;
    SetCustomForegroundColorId(color);
    SetImageModel(ui::ImageModel::FromVectorIcon(
        allowed ? vector_icons::kDeveloperBoardIcon
                : vector_icons::kDeveloperBoardOffIcon,
        color, GetLayoutConstant(LayoutConstant::kLocationBarTrailingIconSize)));
    UpdateBackground();
  }
  SetVisible(true);

  if (!allowed && !access->has_flashed()) {
    access->set_has_flashed();
    AnimateIn(std::nullopt);
    if (!gfx::Animation::PrefersReducedMotion()) {
      glow_.StartThrobbing(kGlowCount);
    }
  }
}

bool GpuAccessButton::ShouldShowSeparator() const {
  return false;
}

bool GpuAccessButton::ShowBubble(const ui::Event& event) {
  content::WebContents* web_contents = get_web_contents_.Run();
  if (!web_contents) {
    return false;
  }
  gpu_access::ToggleSiteAndReload(web_contents);
  return true;
}

SkColor GpuAccessButton::GetBackgroundColor() const {
  if (!PaintedOnSolidBackground()) {
    return IconLabelBubbleView::GetBackgroundColor();
  }
  const ui::ColorProvider* colors = GetColorProvider();
  return color_utils::AlphaBlend(
      colors->GetColor(nala::kColorSystemfeedbackWarningIcon),
      colors->GetColor(nala::kColorSystemfeedbackWarningBackground),
      static_cast<float>(glow_.GetCurrentValue()) * kGlowStrength);
}

void GpuAccessButton::UpdateBorder() {
  SetBorder(views::CreateEmptyBorder(gfx::Insets::VH(
      GetLayoutConstant(LayoutConstant::kLocationBarChildInteriorPadding),
      kHorizontalPadding)));
}

void GpuAccessButton::AnimationProgressed(const gfx::Animation* animation) {
  if (animation == &glow_) {
    PaintGlow();
    return;
  }
  IconLabelBubbleView::AnimationProgressed(animation);
}

void GpuAccessButton::AnimationEnded(const gfx::Animation* animation) {
  if (animation == &glow_) {
    PaintGlow();
    return;
  }
  IconLabelBubbleView::AnimationEnded(animation);
}

void GpuAccessButton::OnAccessChanged(content::WebContents* web_contents) {
  if (web_contents == get_web_contents_.Run()) {
    Update();
  }
}

void GpuAccessButton::StopAttention() {
  glow_.Reset();
  ResetSlideAnimation(false);
}

void GpuAccessButton::PaintGlow() {
  if (GetWidget() && PaintedOnSolidBackground()) {
    SetBackground(views::CreateRoundedRectBackground(GetBackgroundColor(),
                                                     GetCornerRadii()));
  }
}

BEGIN_METADATA(GpuAccessButton)
END_METADATA
