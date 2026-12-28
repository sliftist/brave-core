/* Copyright (c) 2022 The Brave Authors. All rights reserved.
 * This Source Code Form is subject to the terms of the Mozilla Public
 * License, v. 2.0. If a copy of the MPL was not distributed with this file,
 * You can obtain one at https://mozilla.org/MPL/2.0/. */

#include "brave/browser/gpu_access/gpu_access.h"
#include "brave/browser/ui/views/overlay/brave_video_overlay_window_views.h"
#include "ui/compositor/compositor.h"

#define BRAVE_UPDATE_MAX_SIZE max_size_ = work_area.size();
#define BRAVE_VIDEO_OVERLAY_WINDOW_CREATED            \
  overlay_window->GetCompositor()->SetUseGpuDisplay( \
      gpu_access::IsPageAllowed(controller->GetWebContents()));

#include <chrome/browser/ui/views/overlay/video_overlay_window_views.cc>

#undef BRAVE_VIDEO_OVERLAY_WINDOW_CREATED
#undef BRAVE_UPDATE_MAX_SIZE
