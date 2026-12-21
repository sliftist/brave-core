#ifndef BRAVE_BROWSER_UI_TABS_PUBLIC_WINDOW_PER_TAB_CONTROLLER_H_
#define BRAVE_BROWSER_UI_TABS_PUBLIC_WINDOW_PER_TAB_CONTROLLER_H_

#include <vector>

#include "base/memory/raw_ref.h"
#include "base/memory/weak_ptr.h"
#include "chrome/browser/ui/browser_window/public/browser_window_interface.h"
#include "chrome/browser/ui/tabs/tab_strip_model_observer.h"
#include "ui/base/unowned_user_data/scoped_unowned_user_data.h"

class WindowPerTabController : public TabStripModelObserver {
 public:
  DECLARE_USER_DATA(WindowPerTabController);

  explicit WindowPerTabController(BrowserWindowInterface& browser);
  WindowPerTabController(const WindowPerTabController&) = delete;
  WindowPerTabController& operator=(const WindowPerTabController&) = delete;
  ~WindowPerTabController() override;

  static bool AppliesTo(const BrowserWindowInterface* browser) {
    return browser &&
           browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
  }

 private:
  void OnTabStripModelChanged(
      TabStripModel* tab_strip_model,
      const TabStripModelChange& change,
      const TabStripSelectionChange& selection) override;
  void OnSplitTabChanged(const SplitTabChange& change) override;

  void ScheduleSpread();
  void SpreadTabsIntoWindows();
  std::vector<int> FindTabsNeedingOwnWindow() const;
  void MoveToOwnWindow(const std::vector<int>& indices);

  const raw_ref<BrowserWindowInterface> browser_;
  bool spread_scheduled_ = false;

  ui::ScopedUnownedUserData<WindowPerTabController> scoped_unowned_user_data_;
  base::WeakPtrFactory<WindowPerTabController> weak_ptr_factory_{this};
};

#endif
