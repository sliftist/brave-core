#include "brave/browser/ui/tabs/public/window_per_tab_controller.h"

#include <memory>
#include <utility>

#include "base/functional/bind.h"
#include "base/task/sequenced_task_runner.h"
#include "base/types/to_address.h"
#include "brave/browser/ui/sidebar/sidebar_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/browser_commands.h"
#include "chrome/browser/ui/browser_window/public/create_browser_window.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_model.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "components/tabs/public/tab_interface.h"
#include "ui/base/base_window.h"

DEFINE_USER_DATA(WindowPerTabController);

WindowPerTabController::WindowPerTabController(BrowserWindowInterface& browser)
    : browser_(browser),
      scoped_unowned_user_data_(browser.GetUnownedUserDataHost(), *this) {
  if (AppliesTo(&browser)) {
    browser.GetTabStripModel()->AddObserver(this);
  }
}

WindowPerTabController::~WindowPerTabController() = default;

void WindowPerTabController::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (change.type() == TabStripModelChange::kInserted &&
      tab_strip_model->count() > 1) {
    ScheduleSpread();
  }
}

void WindowPerTabController::OnSplitTabChanged(const SplitTabChange& change) {
  if (change.type == SplitTabChange::Type::kRemoved) {
    ScheduleSpread();
  }
}

void WindowPerTabController::ScheduleSpread() {
  if (spread_scheduled_) {
    return;
  }
  spread_scheduled_ = true;
  base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
      FROM_HERE, base::BindOnce(&WindowPerTabController::SpreadTabsIntoWindows,
                                weak_ptr_factory_.GetWeakPtr()));
}

void WindowPerTabController::SpreadTabsIntoWindows() {
  spread_scheduled_ = false;
  if (browser_->IsDeleteScheduled() ||
      browser_->GetProfile()->ShutdownStarted()) {
    return;
  }
  while (true) {
    const std::vector<int> indices = FindTabsNeedingOwnWindow();
    if (indices.empty()) {
      return;
    }
    const int count_before = browser_->GetTabStripModel()->count();
    MoveToOwnWindow(indices);
    if (browser_->GetTabStripModel()->count() >= count_before) {
      return;
    }
  }
}

std::vector<int> WindowPerTabController::FindTabsNeedingOwnWindow() const {
  TabStripModel* model = browser_->GetTabStripModel();
  tabs::TabInterface* kept = nullptr;
  tabs::TabInterface* moving = nullptr;
  std::vector<int> indices;
  for (int i = 0; i < model->count(); ++i) {
    tabs::TabInterface* tab = model->GetTabAtIndex(i);
    if (sidebar::IsWebPanelTab(base::to_address(browser_),
                               tab->GetContents())) {
      continue;
    }
    if (!kept) {
      kept = tab;
      continue;
    }
    if (tab->IsSplit() && tab->GetSplit() == kept->GetSplit()) {
      continue;
    }
    if (!moving) {
      moving = tab;
      indices.push_back(i);
      continue;
    }
    if (tab->IsSplit() && tab->GetSplit() == moving->GetSplit()) {
      indices.push_back(i);
    }
  }
  return indices;
}

void WindowPerTabController::MoveToOwnWindow(const std::vector<int>& indices) {
  TabStripModel* model = browser_->GetTabStripModel();
  if (indices.size() > 1) {
    chrome::MoveTabsToNewWindow(base::to_address(browser_), indices);
    return;
  }
  const int index = indices.front();
  const bool was_active = model->active_index() == index;
  BrowserWindowInterface* window = CreateBrowserWindow(
      BrowserWindowCreateParams(browser_->GetProfile(), true));
  if (!window) {
    return;
  }
  window->GetTabStripModel()->InsertDetachedTabAt(
      0, model->DetachTabAtForInsertion(index), AddTabTypes::ADD_ACTIVE);
  if (was_active) {
    window->GetWindow()->Show();
  } else {
    window->GetWindow()->ShowInactive();
  }
}
