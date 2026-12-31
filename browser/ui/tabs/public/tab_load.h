#ifndef BRAVE_BROWSER_UI_TABS_PUBLIC_TAB_LOAD_H_
#define BRAVE_BROWSER_UI_TABS_PUBLIC_TAB_LOAD_H_

#include <array>
#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "base/callback_list.h"
#include "base/functional/callback.h"
#include "base/memory/weak_ptr.h"
#include "base/process/process_handle.h"
#include "content/public/browser/web_contents_user_data.h"

namespace content {
class WebContents;
}

namespace tab_load {

enum class Resource { kGpu, kCpu, kVram, kRam };
inline constexpr size_t kResourceCount = 4;

// What a tab uses that is more than expected of a tab. The tab header, the
// address bar and the tab bar of the desktop all show this.
//
// GPU is how much of the screen the tab has redrawn: the time the GPU needs for
// that is counted for the desktop and not for the browser, so it can't be read
// for a tab.
class TabLoad : public content::WebContentsUserData<TabLoad> {
 public:
  struct Usage {
    double value = 0;
    bool high = false;
    int samples_against = 0;
  };

  TabLoad(const TabLoad&) = delete;
  TabLoad& operator=(const TabLoad&) = delete;
  ~TabLoad() override;

  void Update(const std::array<double, kResourceCount>& values,
              double frames_per_second);

  bool IsHigh() const;
  // In steps, and only while it is high.
  std::optional<int> GetHighValue(Resource resource) const;
  // For the tab header. Empty if nothing is high.
  std::u16string GetTitlePrefix() const;
  // For the address bar: how much, and how much more than expected.
  std::u16string GetSummary() const;
  std::u16string GetDetails() const;

 private:
  friend content::WebContentsUserData<TabLoad>;
  explicit TabLoad(content::WebContents* web_contents);

  std::array<Usage, kResourceCount> usages_;
  double frames_per_second_ = 0;

  WEB_CONTENTS_USER_DATA_KEY_DECL();
};

struct TabInput {
  TabInput();
  TabInput(TabInput&&);
  TabInput& operator=(TabInput&&);
  ~TabInput();

  base::WeakPtr<content::WebContents> contents;
  std::set<base::ProcessId> pids;
  uint64_t vram_bytes = 0;
};

// Measures what all tabs used since the last call.
void Sample(std::vector<TabInput> tabs);

using ChangedCallback = base::RepeatingCallback<void(content::WebContents*)>;
base::CallbackListSubscription AddChangedCallback(ChangedCallback callback);

}  // namespace tab_load

#endif  // BRAVE_BROWSER_UI_TABS_PUBLIC_TAB_LOAD_H_
