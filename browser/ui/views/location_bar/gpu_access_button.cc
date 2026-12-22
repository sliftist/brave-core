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
#include "content/public/browser/gpu_data_manager.h"
#include "content/public/browser/web_contents.h"
#include "third_party/skia/include/core/SkColor.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/size.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/background.h"
#include "ui/views/border.h"

namespace {

constexpr base::TimeDelta kFlashInterval = base::Milliseconds(250);
constexpr int kFlashCount = 12;
constexpr float kCornerRadius = 6.0f;
constexpr auto kPadding = gfx::Insets::VH(2, 8);
constexpr SkColor kBlockedColor = SkColorSetRGB(0xFF, 0x6D, 0x00);
constexpr SkColor kFlashColor = SkColorSetRGB(0xFF, 0xF1, 0x00);
constexpr SkColor kAllowedColor = SkColorSetRGB(0x2E, 0x7D, 0x32);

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

GpuAccessButton::GpuAccessButton(GetWebContentsCallback get_web_contents)
    : views::LabelButton(base::BindRepeating(&GpuAccessButton::OnPressed,
                                             base::Unretained(this)),
                         u"GPU"),
      get_web_contents_(std::move(get_web_contents)) {
  SetBorder(views::CreateEmptyBorder(kPadding));
  SetMinSize(gfx::Size());
  SetVisible(false);
  subscription_ = gpu_access::AddChangedCallback(base::BindRepeating(
      &GpuAccessButton::OnAccessChanged, base::Unretained(this)));
  UpdateColors();
}

GpuAccessButton::~GpuAccessButton() = default;

void GpuAccessButton::Update() {
  content::WebContents* web_contents = get_web_contents_.Run();
  gpu_access::PageGpuAccess* access =
      web_contents ? gpu_access::PageGpuAccess::GetForCurrentDocument(
                         web_contents->GetPrimaryMainFrame())
                   : nullptr;
  if (!access) {
    flash_timer_.Stop();
    flashes_left_ = 0;
    SetVisible(false);
    return;
  }

  allowed_ = access->allowed();
  const std::u16string site = base::UTF8ToUTF16(access->site());
  const std::u16string text =
      allowed_ ? base::StrCat({u"Stop ", site, u" from using the GPU"})
               : base::StrCat({u"Let ", site, u" use the GPU"});
  std::vector<std::u16string_view> requests;
  for (content::GpuAccessRequest request : access->requests()) {
    requests.push_back(GetRequestLabel(request));
  }
  SetTooltipText(base::StrCat(
      {text, u"\nAsked for: ", base::JoinString(requests, u", ")}));
  GetViewAccessibility().SetName(text);

  if (allowed_) {
    flash_timer_.Stop();
    flashes_left_ = 0;
  } else if (!access->has_flashed()) {
    access->set_has_flashed();
    flashes_left_ = kFlashCount;
    flash_timer_.Start(FROM_HERE, kFlashInterval, this,
                       &GpuAccessButton::OnFlashTimer);
  }
  UpdateColors();
  SetVisible(true);
}

void GpuAccessButton::OnAccessChanged(content::WebContents* web_contents) {
  if (web_contents == get_web_contents_.Run()) {
    Update();
  }
}

void GpuAccessButton::OnPressed() {
  if (content::WebContents* web_contents = get_web_contents_.Run()) {
    gpu_access::ToggleSiteAndReload(web_contents);
  }
}

void GpuAccessButton::OnFlashTimer() {
  if (--flashes_left_ <= 0) {
    flash_timer_.Stop();
  }
  UpdateColors();
}

void GpuAccessButton::UpdateColors() {
  const bool flash = flashes_left_ % 2 != 0;
  const SkColor background =
      allowed_ ? kAllowedColor : (flash ? kFlashColor : kBlockedColor);
  SetBackground(views::CreateRoundedRectBackground(background, kCornerRadius));
  SetEnabledTextColors(allowed_ ? SK_ColorWHITE : SK_ColorBLACK);
  SchedulePaint();
}

BEGIN_METADATA(GpuAccessButton)
END_METADATA
