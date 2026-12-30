// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/ui/webui/settings/video_mirror_handler.h"

#include <utility>

#include "base/functional/bind.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "content/public/browser/web_ui.h"

using video_mirror::VideoMirrorDevice;

VideoMirrorHandler::VideoMirrorHandler() = default;

VideoMirrorHandler::~VideoMirrorHandler() = default;

void VideoMirrorHandler::RegisterMessages() {
  web_ui()->RegisterMessageCallback(
      "checkVideoMirrorDevice",
      base::BindRepeating(&VideoMirrorHandler::HandleCheck,
                          base::Unretained(this)));
  web_ui()->RegisterMessageCallback(
      "showVideoMirrorCode",
      base::BindRepeating(&VideoMirrorHandler::HandleShowCode,
                          base::Unretained(this)));
  web_ui()->RegisterMessageCallback(
      "pairVideoMirrorDevice",
      base::BindRepeating(&VideoMirrorHandler::HandlePair,
                          base::Unretained(this)));
}

void VideoMirrorHandler::OnJavascriptDisallowed() {
  weak_factory_.InvalidateWeakPtrs();
}

void VideoMirrorHandler::HandleCheck(const base::ListValue& args) {
  VideoMirrorDevice::Get()->Check(Answer(args));
}

void VideoMirrorHandler::HandleShowCode(const base::ListValue& args) {
  VideoMirrorDevice::Get()->ShowCode(Answer(args));
}

void VideoMirrorHandler::HandlePair(const base::ListValue& args) {
  VideoMirrorDevice::Get()->Pair(args[1].GetString(), Answer(args));
}

VideoMirrorDevice::StatusCallback VideoMirrorHandler::Answer(
    const base::ListValue& args) {
  AllowJavascript();
  return base::BindOnce(&VideoMirrorHandler::OnAnswered,
                        weak_factory_.GetWeakPtr(), args[0].Clone());
}

void VideoMirrorHandler::OnAnswered(base::Value callback_id,
                                    const VideoMirrorDevice::Status& status) {
  ResolveJavascriptCallback(
      callback_id,
      base::DictValue()
          .Set("isFound", status.is_found)
          .Set("isPaired", status.is_paired)
          .Set("computer",
               base::StrCat(
                   {video_mirror::kServiceAddress, ":",
                    base::NumberToString(video_mirror::kServicePort)}))
          .Set("headset", status.headset)
          .Set("problem", status.problem)
          .Set("checked", status.checked.InMillisecondsFSinceUnixEpoch()));
}
