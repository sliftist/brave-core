// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_GPU_ACCESS_GPU_ACCESS_H_
#define BRAVE_BROWSER_GPU_ACCESS_GPU_ACCESS_H_

#include <string>

#include "base/callback_list.h"
#include "base/containers/flat_set.h"
#include "content/public/browser/document_user_data.h"
#include "content/public/browser/gpu_data_manager.h"

class PrefRegistrySimple;

namespace content {
class WebContents;
}

namespace gpu_access {

class PageGpuAccess : public content::DocumentUserData<PageGpuAccess> {
 public:
  ~PageGpuAccess() override;

  const std::string& site() const { return site_; }
  bool allowed() const { return allowed_; }
  bool has_flashed() const { return has_flashed_; }
  void set_has_flashed() { has_flashed_ = true; }
  const base::flat_set<content::GpuAccessRequest>& requests() const {
    return requests_;
  }
  bool AddRequest(content::GpuAccessRequest request);

 private:
  friend content::DocumentUserData<PageGpuAccess>;
  PageGpuAccess(content::RenderFrameHost* render_frame_host,
                std::string site,
                bool allowed);

  const std::string site_;
  const bool allowed_;
  bool has_flashed_ = false;
  base::flat_set<content::GpuAccessRequest> requests_;

  DOCUMENT_USER_DATA_KEY_DECL();
};

using ChangedCallback =
    base::RepeatingCallbackList<void(content::WebContents*)>::CallbackType;

void RegisterProfilePrefs(PrefRegistrySimple* registry);
void Install();
base::CallbackListSubscription AddChangedCallback(ChangedCallback callback);
void ToggleSiteAndReload(content::WebContents* web_contents);
// Whether the page that is shown is on a site that was given the GPU.
bool IsPageAllowed(content::WebContents* web_contents);

}  // namespace gpu_access

#endif  // BRAVE_BROWSER_GPU_ACCESS_GPU_ACCESS_H_
