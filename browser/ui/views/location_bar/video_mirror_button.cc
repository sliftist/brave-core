// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/ui/views/location_bar/video_mirror_button.h"

#include <algorithm>
#include <iterator>
#include <string_view>
#include <utility>

#include "base/functional/bind.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "brave/browser/video_mirror/video_mirror_tab.h"
#include "brave/ui/color/nala/nala_color_id.h"
#include "chrome/browser/ui/layout_constants.h"
#include "components/vector_icons/vector_icons.h"
#include "content/public/browser/web_contents.h"
#include "ui/base/ime/text_input_type.h"
#include "ui/base/metadata/metadata_impl_macros.h"
#include "ui/base/models/image_model.h"
#include "ui/color/color_provider.h"
#include "ui/events/event.h"
#include "ui/events/keycodes/keyboard_codes.h"
#include "ui/gfx/geometry/insets.h"
#include "ui/gfx/geometry/rounded_corners_f.h"
#include "ui/views/accessibility/view_accessibility.h"
#include "ui/views/border.h"
#include "ui/views/layout/flex_layout_types.h"
#include "ui/views/view_utils.h"

namespace {

using video_mirror::VideoMirrorDevice;
using video_mirror::VideoMirrorTab;

constexpr int kHorizontalPadding = 4;
constexpr views::Inset1D kLabelPadding(2, 4);
// Of the code that the headset shows.
constexpr size_t kCodeDigits = 6;
// Wide enough for what is in the field before anything is typed.
constexpr int kCodeWidthInChars = 9;

std::string GetDigits(std::u16string_view text) {
  std::string digits;
  std::ranges::copy_if(base::UTF16ToUTF8(text), std::back_inserter(digits),
                       &base::IsAsciiDigit<char>);
  return digits;
}

}  // namespace

VideoMirrorCodeField::VideoMirrorCodeField(const gfx::FontList& font_list) {
  SetFontList(font_list);
  SetTextInputType(ui::TEXT_INPUT_TYPE_NUMBER);
  SetDefaultWidthInChars(kCodeWidthInChars);
  SetPlaceholderText(u"Code");
  GetViewAccessibility().SetName(u"Code shown in the headset");
  SetTooltipText(u"Code shown in the headset");
  set_controller(this);
  SetVisible(false);
}

VideoMirrorCodeField::~VideoMirrorCodeField() {
  set_controller(nullptr);
}

void VideoMirrorCodeField::Begin() {
  SetText(u"");
  SetEnabled(true);
  SetVisible(true);
  RequestFocus();
}

void VideoMirrorCodeField::End() {
  SetVisible(false);
  // Screen readers go by its size.
  SetBoundsRect(gfx::Rect());
}

void VideoMirrorCodeField::ContentsChanged(views::Textfield* sender,
                                           const std::u16string& new_contents) {
  const std::string code = GetDigits(new_contents);
  if (code.size() >= kCodeDigits && GetEnabled()) {
    on_code_.Run(code.substr(0, kCodeDigits));
  }
}

bool VideoMirrorCodeField::HandleKeyEvent(views::Textfield* sender,
                                          const ui::KeyEvent& key_event) {
  if (key_event.type() != ui::EventType::kKeyPressed ||
      key_event.key_code() != ui::VKEY_ESCAPE) {
    return false;
  }
  on_cancel_.Run();
  return true;
}

BEGIN_METADATA(VideoMirrorCodeField)
END_METADATA

VideoMirrorButton::VideoMirrorButton(const gfx::FontList& font_list,
                                     IconLabelBubbleView::Delegate* delegate,
                                     GetWebContentsCallback get_web_contents,
                                     VideoMirrorCodeField* code_field)
    : IconLabelBubbleView(font_list, delegate),
      get_web_contents_(std::move(get_web_contents)),
      code_field_(code_field) {
  SetBackgroundVisibility(BackgroundVisibility::kWithLabel);
  SetExpandedLabelAdditionalInsets(kLabelPadding);
  SetCornerRadii(gfx::RoundedCornersF(
      GetLayoutConstant(LayoutConstant::kLocationBarChildCornerRadius)));
  UpdateBorder();
  SetVisible(false);
  code_field->set_on_code(base::BindRepeating(&VideoMirrorButton::OnCodeTyped,
                                              weak_factory_.GetWeakPtr()));
  code_field->set_on_cancel(base::BindRepeating(
      &VideoMirrorButton::EndPairing, weak_factory_.GetWeakPtr()));
  subscription_ = VideoMirrorTab::AddChangedCallback(base::BindRepeating(
      &VideoMirrorButton::OnMirrorChanged, base::Unretained(this)));
}

VideoMirrorButton::~VideoMirrorButton() = default;

VideoMirrorCodeField* VideoMirrorButton::code_field() {
  return views::AsViewClass<VideoMirrorCodeField>(code_field_.view());
}

void VideoMirrorButton::Update() {
  content::WebContents* web_contents = get_web_contents_.Run();
  if (pairing_for_ && pairing_for_.get() != web_contents) {
    // Another tab is shown. This calls back.
    EndPairing();
    return;
  }
  auto* tab =
      web_contents ? VideoMirrorTab::FromWebContents(web_contents) : nullptr;
  // While a code is typed it stays, whatever the network says for a moment.
  if (!tab ||
      (!tab->is_mirroring() && !tab->CanMirror() && !pairing_for_)) {
    SetVisible(false);
    return;
  }

  State state = State::kUnpaired;
  std::u16string label = u"Pair VR";
  std::u16string explained =
      u"A headset is there. Show a code in it, to be typed here";
  if (tab->is_mirroring()) {
    state = State::kPlaying;
    label = u"Playing in VR";
    explained = u"Stop showing this tab in the headset";
  } else if (pairing_for_) {
    label = pairing_label_;
    explained = pairing_problem_.empty() ? pairing_label_ : pairing_problem_;
  } else if (VideoMirrorDevice::Get()->is_paired()) {
    state = State::kPaired;
    label = u"Play in VR";
    explained = u"Show the video of this tab in the headset";
  }
  SetTooltipText(explained);
  if (state_ != state || label_ != label) {
    state_ = state;
    label_ = label;
    ui::ColorId color = nala::kColorSystemfeedbackWarningText;
    if (state == State::kPaired) {
      color = nala::kColorSystemfeedbackSuccessText;
    } else if (state == State::kPlaying) {
      color = nala::kColorSystemfeedbackSuccessBackground;
    }
    SetLabel(label, label);
    SetCustomForegroundColorId(color);
    SetImageModel(ui::ImageModel::FromVectorIcon(
        state == State::kPlaying ? vector_icons::kCardboardFilledIcon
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
  auto* tab =
      web_contents ? VideoMirrorTab::FromWebContents(web_contents) : nullptr;
  if (!tab) {
    return false;
  }
  if (pairing_for_) {
    EndPairing();
  } else if (tab->is_mirroring() || VideoMirrorDevice::Get()->is_paired()) {
    tab->Toggle();
  } else {
    BeginPairing(web_contents);
  }
  return true;
}

void VideoMirrorButton::BeginPairing(content::WebContents* web_contents) {
  pairing_for_ = web_contents->GetWeakPtr();
  pairing_label_ = u"Type the code in the headset";
  pairing_problem_.clear();
  // At once, so that nothing is waited for before one can type.
  if (VideoMirrorCodeField* field = code_field()) {
    field->Begin();
  }
  Update();
  VideoMirrorDevice::Get()->ShowCode(
      base::BindOnce(&VideoMirrorButton::OnCodeShown,
                     weak_factory_.GetWeakPtr(), ++pairing_number_));
}

void VideoMirrorButton::EndPairing() {
  ++pairing_number_;
  pairing_for_ = nullptr;
  if (VideoMirrorCodeField* field = code_field()) {
    field->End();
  }
  Update();
}

void VideoMirrorButton::OnCodeShown(int number,
                                    const VideoMirrorDevice::Status& status) {
  if (number != pairing_number_ || status.problem.empty()) {
    return;
  }
  pairing_label_ = u"No code in the headset";
  pairing_problem_ = base::UTF8ToUTF16(status.problem);
  Update();
}

void VideoMirrorButton::OnCodeTyped(const std::string& code) {
  if (!pairing_for_) {
    return;
  }
  code_field()->SetEnabled(false);
  pairing_label_ = u"Pairing…";
  pairing_problem_.clear();
  Update();
  VideoMirrorDevice::Get()->Pair(
      code, base::BindOnce(&VideoMirrorButton::OnPaired,
                           weak_factory_.GetWeakPtr(), ++pairing_number_));
}

void VideoMirrorButton::OnPaired(int number,
                                 const VideoMirrorDevice::Status& status) {
  if (number != pairing_number_) {
    return;
  }
  if (status.is_paired) {
    const base::WeakPtr<content::WebContents> web_contents = pairing_for_;
    EndPairing();
    auto* tab = web_contents
                    ? VideoMirrorTab::FromWebContents(web_contents.get())
                    : nullptr;
    // What it was pressed for.
    if (tab && !tab->is_mirroring()) {
      tab->Toggle();
    }
    return;
  }
  pairing_problem_ = base::UTF8ToUTF16(status.problem);
  // The others are longer, and are in the tooltip.
  pairing_label_ =
      status.problem == "Wrong code" ? u"Wrong code, try again" : u"Not paired";
  if (VideoMirrorCodeField* field = code_field()) {
    field->Begin();
  }
  Update();
}

SkColor VideoMirrorButton::GetBackgroundColor() const {
  if (!PaintedOnSolidBackground()) {
    return IconLabelBubbleView::GetBackgroundColor();
  }
  ui::ColorId color = nala::kColorSystemfeedbackWarningBackground;
  if (state_ == State::kPaired) {
    color = nala::kColorSystemfeedbackSuccessBackground;
  } else if (state_ == State::kPlaying) {
    color = nala::kColorSystemfeedbackSuccessIcon;
  }
  return GetColorProvider()->GetColor(color);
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
