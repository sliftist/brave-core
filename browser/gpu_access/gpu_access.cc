// Copyright (c) 2026 The Brave Authors. All rights reserved.
// This Source Code Form is subject to the terms of the Mozilla Public
// License, v. 2.0. If a copy of the MPL was not distributed with this file,
// You can obtain one at https://mozilla.org/MPL/2.0/.

#include "brave/browser/gpu_access/gpu_access.h"

#include <utility>
#include <vector>

#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/values.h"
#include "brave/browser/gpu_access/window_gpu_tracker.h"
#include "chrome/browser/profiles/profile.h"
#include "components/prefs/pref_registry_simple.h"
#include "components/prefs/pref_service.h"
#include "components/prefs/scoped_user_pref_update.h"
#include "content/public/browser/gpu_data_manager.h"
#include "content/public/browser/navigation_controller.h"
#include "content/public/browser/reload_type.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/web_contents.h"
#include "net/base/registry_controlled_domains/registry_controlled_domain.h"
#include "url/gurl.h"
#include "url/origin.h"
#include "url/url_constants.h"

namespace gpu_access {

namespace {

constexpr char kAllowedSitesPref[] = "brave.gpu_access.allowed_sites";

using ChangedCallbackList =
    base::RepeatingCallbackList<void(content::WebContents*)>;

ChangedCallbackList& GetChangedCallbacks() {
  static base::NoDestructor<ChangedCallbackList> callbacks;
  return *callbacks;
}

bool NeedsPermission(const url::SchemeHostPort& tuple) {
  return tuple.scheme() == url::kHttpScheme ||
         tuple.scheme() == url::kHttpsScheme ||
         tuple.scheme() == url::kFileScheme;
}

std::string GetSite(const url::SchemeHostPort& tuple) {
  if (tuple.host().empty()) {
    return tuple.Serialize();
  }
  const std::string domain =
      net::registry_controlled_domains::GetDomainAndRegistry(
          tuple.host(),
          net::registry_controlled_domains::INCLUDE_PRIVATE_REGISTRIES);
  return domain.empty() ? tuple.host() : domain;
}

bool IsSiteAllowed(content::BrowserContext* context, const std::string& site) {
  return Profile::FromBrowserContext(context)
      ->GetPrefs()
      ->GetList(kAllowedSitesPref)
      .contains(site);
}

std::vector<content::RenderFrameHost*> FindMainFrames(
    content::RenderProcessHost* process,
    const GURL& url) {
  const url::Origin origin = url::Origin::Create(url);
  std::vector<content::RenderFrameHost*> matching;
  std::vector<content::RenderFrameHost*> all;
  process->ForEachRenderFrameHost([&](content::RenderFrameHost* frame) {
    content::RenderFrameHost* main_frame = frame->GetOutermostMainFrame();
    all.push_back(main_frame);
    if (frame->GetLastCommittedOrigin() == origin) {
      matching.push_back(main_frame);
    }
  });
  return matching.empty() ? all : matching;
}

bool OnGpuAccessRequest(int render_process_id,
                        const GURL& url,
                        content::GpuAccessRequest request) {
  content::RenderProcessHost* process =
      content::RenderProcessHost::FromID(render_process_id);
  if (!process) {
    return false;
  }

  content::BrowserContext* context = process->GetBrowserContext();
  const std::vector<content::RenderFrameHost*> main_frames =
      FindMainFrames(process, url);
  if (main_frames.empty()) {
    const url::SchemeHostPort tuple =
        url::Origin::Create(url).GetTupleOrPrecursorTupleIfOpaque();
    return !NeedsPermission(tuple) || IsSiteAllowed(context, GetSite(tuple));
  }

  bool any_allowed = false;
  for (content::RenderFrameHost* main_frame : main_frames) {
    const url::SchemeHostPort tuple = main_frame->GetLastCommittedOrigin()
                                          .GetTupleOrPrecursorTupleIfOpaque();
    // Pages outside of tabs, such as extension popups, get their tracker here.
    WindowGpuTracker* tracker = nullptr;
    if (auto* contents =
            content::WebContents::FromRenderFrameHost(main_frame)) {
      WindowGpuTracker::CreateForWebContents(contents);
      tracker = WindowGpuTracker::FromWebContents(contents);
    }
    if (!NeedsPermission(tuple)) {
      any_allowed = true;
      if (tracker && request != content::GpuAccessRequest::kQueryVideo) {
        tracker->SetPageUsesGpu();
      }
      continue;
    }
    const std::string site = GetSite(tuple);
    PageGpuAccess* access = PageGpuAccess::GetForCurrentDocument(main_frame);
    const bool allowed =
        access ? access->allowed() : IsSiteAllowed(context, site);
    any_allowed |= allowed;
    if (request == content::GpuAccessRequest::kQueryVideo) {
      continue;
    }
    if (!access) {
      PageGpuAccess::CreateForCurrentDocument(main_frame, site, allowed);
      access = PageGpuAccess::GetForCurrentDocument(main_frame);
    }
    if (!access->AddRequest(request)) {
      continue;
    }
    if (auto* web_contents =
            content::WebContents::FromRenderFrameHost(main_frame)) {
      GetChangedCallbacks().Notify(web_contents);
    }
  }
  return any_allowed;
}

}  // namespace

PageGpuAccess::PageGpuAccess(content::RenderFrameHost* render_frame_host,
                             std::string site,
                             bool allowed)
    : content::DocumentUserData<PageGpuAccess>(render_frame_host),
      site_(std::move(site)),
      allowed_(allowed) {}

PageGpuAccess::~PageGpuAccess() = default;

bool PageGpuAccess::AddRequest(content::GpuAccessRequest request) {
  return requests_.insert(request).second;
}

DOCUMENT_USER_DATA_KEY_IMPL(PageGpuAccess);

void RegisterProfilePrefs(PrefRegistrySimple* registry) {
  registry->RegisterListPref(kAllowedSitesPref);
}

void Install() {
  content::GpuDataManager::SetGpuAccessCallback(
      base::BindRepeating(&OnGpuAccessRequest));
}

base::CallbackListSubscription AddChangedCallback(ChangedCallback callback) {
  return GetChangedCallbacks().Add(std::move(callback));
}

bool IsPageAllowed(content::WebContents* web_contents) {
  content::RenderFrameHost* main_frame = web_contents->GetPrimaryMainFrame();
  if (PageGpuAccess* access =
          PageGpuAccess::GetForCurrentDocument(main_frame)) {
    return access->allowed();
  }
  const url::SchemeHostPort tuple = main_frame->GetLastCommittedOrigin()
                                        .GetTupleOrPrecursorTupleIfOpaque();
  return NeedsPermission(tuple) &&
         IsSiteAllowed(web_contents->GetBrowserContext(), GetSite(tuple));
}

void ToggleSiteAndReload(content::WebContents* web_contents) {
  PageGpuAccess* access =
      PageGpuAccess::GetForCurrentDocument(web_contents->GetPrimaryMainFrame());
  if (!access) {
    return;
  }
  const std::string site = access->site();
  const bool allow = !access->allowed();
  {
    ScopedListPrefUpdate update(
        Profile::FromBrowserContext(web_contents->GetBrowserContext())
            ->GetPrefs(),
        kAllowedSitesPref);
    update->EraseValue(base::Value(site));
    if (allow) {
      update->Append(site);
    }
  }
  LOG(WARNING) << "GPU access for " << site << " changed from "
               << (allow ? "blocked" : "allowed") << " to "
               << (allow ? "allowed" : "blocked");
  web_contents->GetController().Reload(content::ReloadType::NORMAL, true);
}

}  // namespace gpu_access
