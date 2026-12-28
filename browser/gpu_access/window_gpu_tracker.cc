// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/gpu_access/window_gpu_tracker.h"

#include <algorithm>
#include <vector>

#include "base/containers/flat_set.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/task/single_thread_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "brave/browser/gpu_access/gpu_access.h"
#include "content/public/browser/web_contents.h"
#include "ui/aura/window_tree_host.h"
#include "ui/compositor/compositor.h"

namespace gpu_access {

namespace {

// How long a window stays composited on the GPU after its last page that may use
// the GPU is gone, so that going through tabs doesn't change it back and forth.
constexpr base::TimeDelta kBackToCpuDelay = base::Seconds(2);

struct TrackerState {
  base::flat_set<raw_ptr<WindowGpuTracker>> trackers;
  std::vector<base::WeakPtr<aura::WindowTreeHost>> gpu_hosts;
  base::OneShotTimer back_to_cpu_timer;
  bool update_pending = false;
};

TrackerState& GetState() {
  static base::NoDestructor<TrackerState> state;
  return *state;
}

base::flat_set<aura::WindowTreeHost*> GetHostsThatWantGpu() {
  base::flat_set<aura::WindowTreeHost*> hosts;
  for (WindowGpuTracker* tracker : GetState().trackers) {
    aura::WindowTreeHost* host = tracker->GetHost();
    if (host && host->compositor() && tracker->WantsGpuWindow()) {
      hosts.insert(host);
    }
  }
  return hosts;
}

void ReturnUnusedWindowsToCpu() {
  const base::flat_set<aura::WindowTreeHost*> wanted = GetHostsThatWantGpu();
  std::erase_if(GetState().gpu_hosts, [&](const auto& host) {
    if (!host || !host->compositor()) {
      return true;
    }
    if (wanted.contains(host.get())) {
      return false;
    }
    LOG(WARNING) << "Window compositing changed from GPU to CPU";
    host->compositor()->SetUseGpuDisplay(false);
    return true;
  });
}

void UpdateWindows() {
  TrackerState& state = GetState();

  const base::flat_set<aura::WindowTreeHost*> wanted = GetHostsThatWantGpu();
  for (aura::WindowTreeHost* host : wanted) {
    if (!host->compositor()->use_gpu_display()) {
      LOG(WARNING) << "Window compositing changed from CPU to GPU";
      host->compositor()->SetUseGpuDisplay(true);
      state.gpu_hosts.push_back(host->GetWeakPtr());
    }
  }

  const bool has_unused =
      std::ranges::any_of(state.gpu_hosts, [&](const auto& host) {
        return !host || !wanted.contains(host.get());
      });
  if (!has_unused) {
    state.back_to_cpu_timer.Stop();
  } else if (!state.back_to_cpu_timer.IsRunning()) {
    state.back_to_cpu_timer.Start(FROM_HERE, kBackToCpuDelay,
                                  base::BindOnce(&ReturnUnusedWindowsToCpu));
  }
}

// For when a page or window is in the middle of being made or destroyed.
void ScheduleUpdate() {
  TrackerState& state = GetState();
  if (state.update_pending) {
    return;
  }
  state.update_pending = true;
  base::SingleThreadTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce([] {
        GetState().update_pending = false;
        UpdateWindows();
      }));
}

}  // namespace

WindowGpuTracker::WindowGpuTracker(content::WebContents* web_contents)
    : content::WebContentsObserver(web_contents),
      content::WebContentsUserData<WindowGpuTracker>(*web_contents) {
  GetState().trackers.insert(this);
  if (aura::Window* window = web_contents->GetNativeView()) {
    observation_.Observe(window);
  }
  ScheduleUpdate();
}

WindowGpuTracker::~WindowGpuTracker() {
  GetState().trackers.erase(this);
  ScheduleUpdate();
}

void WindowGpuTracker::SetPageUsesGpu() {
  if (!page_uses_gpu_) {
    page_uses_gpu_ = true;
    UpdateWindows();
  }
}

bool WindowGpuTracker::WantsGpuWindow() {
  if (!web_contents() ||
      web_contents()->GetVisibility() == content::Visibility::HIDDEN) {
    return false;
  }
  return page_uses_gpu_ || IsPageAllowed(web_contents());
}

aura::WindowTreeHost* WindowGpuTracker::GetHost() {
  return observation_.IsObserving() ? observation_.GetSource()->GetHost()
                                    : nullptr;
}

void WindowGpuTracker::PrimaryPageChanged(content::Page& page) {
  page_uses_gpu_ = false;
  UpdateWindows();
}

void WindowGpuTracker::OnVisibilityChanged(content::Visibility visibility) {
  // Not posted: the window has to change before it shows this page for the first
  // time, or the picture of a paused video is lost.
  UpdateWindows();
}

void WindowGpuTracker::OnWindowAddedToRootWindow(aura::Window* window) {
  UpdateWindows();
}

void WindowGpuTracker::OnWindowRemovingFromRootWindow(aura::Window* window,
                                                      aura::Window* new_root) {
  ScheduleUpdate();
}

void WindowGpuTracker::OnWindowDestroying(aura::Window* window) {
  observation_.Reset();
  ScheduleUpdate();
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(WindowGpuTracker);

}  // namespace gpu_access
