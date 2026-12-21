#ifndef BRAVE_BROWSER_UI_TABS_PUBLIC_APP_TABS_CONTROLLER_H_
#define BRAVE_BROWSER_UI_TABS_PUBLIC_APP_TABS_CONTROLLER_H_

#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "base/callback_list.h"
#include "base/memory/raw_ref.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"

class AppTabThumbnailTracker;

class AppTabsController : public TabStripModelObserver {
 public:
  struct TabThumbnailInfo {
    std::string path;
    uint64_t revision = 0;
  };

  DECLARE_USER_DATA(AppTabsController);

  static AppTabsController* From(BrowserWindowInterface* browser);
  static const AppTabsController* From(const BrowserWindowInterface* browser);
  static bool AppliesTo(const BrowserWindowInterface* browser);
  static bool IsOwnTabStripHidden(const BrowserWindowInterface* browser);

  explicit AppTabsController(BrowserWindowInterface& browser);
  AppTabsController(const AppTabsController&) = delete;
  AppTabsController& operator=(const AppTabsController&) = delete;
  ~AppTabsController() override;

  void EnsureWindowTag();
  void ToggleOwnTabStrip();
  void SetOwnTabStripHidden(bool hidden);
  TabThumbnailInfo GetTabThumbnail(int32_t tab_handle) const;
  uint64_t GetTabNetworkBytes(int32_t tab_handle) const;

  bool own_tab_strip_hidden() const {
    return own_tab_strip_hidden_;
  }

  const std::string& window_id() const {
    return window_id_;
  }

  const std::string& window_tag() const {
    return window_tag_;
  }

  BrowserWindowInterface& browser() {
    return *browser_;
  }

  const BrowserWindowInterface& browser() const {
    return *browser_;
  }

  base::CallbackListSubscription AddTabStripVisibilityCallback(
      base::RepeatingClosure callback);

 private:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnTabChangedAt(tabs::TabInterface* tab,
                      TabChangeType change_type) override;
  void OnTabPinnedStateChanged(tabs::TabInterface* tab, int index) override;
  void OnSplitTabChanged(const SplitTabChange& change) override;

  void RefreshTabTrackers();

  const raw_ref<BrowserWindowInterface> browser_;
  std::string window_id_;
  std::string window_tag_;
  bool tagged_ = false;
  bool own_tab_strip_hidden_ = false;
  std::map<int32_t, base::CallbackListSubscription> tab_ui_subscriptions_;
  std::map<int32_t, std::unique_ptr<AppTabThumbnailTracker>>
      thumbnail_trackers_;
  base::RepeatingClosureList visibility_callbacks_;

  ui::ScopedUnownedUserData<AppTabsController> scoped_unowned_user_data_;
};

#endif
