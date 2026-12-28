// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#ifndef BRAVE_BROWSER_GPU_ACCESS_WINDOW_GPU_TRACKER_H_
#define BRAVE_BROWSER_GPU_ACCESS_WINDOW_GPU_TRACKER_H_

#include "base/scoped_observation.h"
#include "content/public/browser/web_contents_observer.h"
#include "content/public/browser/web_contents_user_data.h"
#include "ui/aura/window.h"
#include "ui/aura/window_observer.h"

namespace gpu_access {

// Composites a window on the GPU while it shows a page that may use the GPU, so
// that the page's video and canvases get to the screen without being copied to
// the CPU. All other windows are composited on the CPU, to save GPU memory.
class WindowGpuTracker : public content::WebContentsObserver,
                         public content::WebContentsUserData<WindowGpuTracker>,
                         public aura::WindowObserver {
 public:
  ~WindowGpuTracker() override;

  // For pages that need no permission: they only get a GPU window once they use
  // the GPU.
  void SetPageUsesGpu();

  bool WantsGpuWindow();
  aura::WindowTreeHost* GetHost();

  // content::WebContentsObserver:
  void PrimaryPageChanged(content::Page& page) override;
  void OnVisibilityChanged(content::Visibility visibility) override;

  // aura::WindowObserver:
  void OnWindowAddedToRootWindow(aura::Window* window) override;
  void OnWindowRemovingFromRootWindow(aura::Window* window,
                                      aura::Window* new_root) override;
  void OnWindowDestroying(aura::Window* window) override;

 private:
  friend content::WebContentsUserData<WindowGpuTracker>;
  explicit WindowGpuTracker(content::WebContents* web_contents);

  bool page_uses_gpu_ = false;
  base::ScopedObservation<aura::Window, aura::WindowObserver> observation_{
      this};

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

}  // namespace gpu_access

#endif  // BRAVE_BROWSER_GPU_ACCESS_WINDOW_GPU_TRACKER_H_
