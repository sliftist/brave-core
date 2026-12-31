#include "brave/browser/ui/tabs/public/tab_load.h"

#include <unistd.h>

#include <algorithm>
#include <map>
#include <string_view>
#include <utility>

#include "base/files/file_path.h"
#include "base/files/file_util.h"
#include "base/functional/bind.h"
#include "base/logging.h"
#include "base/no_destructor.h"
#include "base/strings/strcat.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_split.h"
#include "base/strings/string_util.h"
#include "base/strings/stringprintf.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/thread_pool.h"
#include "base/time/time.h"
#include "components/viz/common/surfaces/frame_sink_id.h"
#include "components/viz/host/host_frame_sink_manager.h"
#include "content/public/browser/browser_child_process_host_iterator.h"
#include "content/public/browser/invalidate_type.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_widget_host.h"
#include "content/public/browser/visibility.h"
#include "content/public/browser/web_contents.h"
#include "content/public/common/process_type.h"
#include "mojo/public/cpp/bindings/callback_helpers.h"
#include "services/viz/privileged/mojom/compositing/frame_sinks_metrics_recorder.mojom.h"
#include "ui/aura/env.h"
#include "ui/compositor/compositor.h"

namespace tab_load {

namespace {

constexpr double kMega = 1000.0 * 1000.0;
constexpr double kGigabyte = 1000.0 * kMega;
constexpr double kGibibyte = 1024.0 * 1024.0 * 1024.0;
constexpr double kKibibyte = 1024.0;

// About a 4K half screen at 60 frames a second.
constexpr double kGpuLimit = 160 * kMega;
// One core.
constexpr double kCpuLimit = 100;
// These two are also the limits of the tab bar of the desktop.
constexpr double kVramLimit = 1 * kGibibyte;
constexpr double kRamLimit = 10 * kGigabyte;

// GPU and CPU jump about, so they have to stay high or low for some samples.
constexpr int kSamplesUntilHigh = 3;
constexpr int kSamplesUntilLow = 3;
// Of the limit. With less than this it is over at once.
constexpr double kStillBusyFraction = 0.5;
constexpr int kPublishedStep = 10;
// The CPU time of the GPU process goes to the tabs by how much they redraw. A
// tab that redraws much less than this gets next to none of it.
constexpr double kGpuProcessShareFloor = 20 * kMega;
// Of the frames that are still on their way when the counting begins.
constexpr base::TimeDelta kCountingHeadStart = base::Seconds(2);
constexpr base::TimeDelta kCountingBucket = base::Seconds(1);

constexpr char16_t kWarningSign[] = u"\u26A0 ";
constexpr char16_t kSeparator[] = u" \u00B7 ";

// Counted from the first field after the name in /proc/<pid>/stat.
constexpr size_t kStatUserTimeField = 11;
constexpr size_t kStatSystemTimeField = 12;
constexpr std::string_view kAnonymousMemoryLine = "RssAnon:";

struct ResourceInfo {
  std::u16string_view name;
  double limit;
  bool jumpy;
};

constexpr std::array<ResourceInfo, kResourceCount> kResources = {{
    {u"GPU", kGpuLimit, true},
    {u"CPU", kCpuLimit, true},
    {u"VRAM", kVramLimit, false},
    {u"RAM", kRamLimit, false},
}};

std::u16string FormatAmount(Resource resource, double value) {
  switch (resource) {
    case Resource::kGpu:
      return base::ASCIIToUTF16(
          base::StringPrintf("%.0f MP/s", value / kMega));
    case Resource::kCpu:
      return base::ASCIIToUTF16(base::StringPrintf("%.0f%%", value));
    case Resource::kVram:
      return base::ASCIIToUTF16(
          base::StringPrintf("%.1f GB", value / kGibibyte));
    case Resource::kRam:
      return base::ASCIIToUTF16(
          base::StringPrintf("%.1f GB", value / kGigabyte));
  }
}

struct ProcessUse {
  double cpu_seconds = 0;
  double ram_bytes = 0;
};

using ProcessUses = std::map<base::ProcessId, ProcessUse>;

ProcessUses ReadProcesses(std::set<base::ProcessId> pids) {
  const double ticks_per_second = sysconf(_SC_CLK_TCK);
  ProcessUses uses;
  for (base::ProcessId pid : pids) {
    const base::FilePath dir =
        base::FilePath("/proc").Append(base::NumberToString(pid));
    std::string stat;
    std::string status;
    if (!base::ReadFileToString(dir.Append("stat"), &stat) ||
        !base::ReadFileToString(dir.Append("status"), &status)) {
      continue;
    }
    const size_t name_end = stat.rfind(')');
    if (name_end == std::string::npos) {
      continue;
    }
    const std::vector<std::string_view> fields = base::SplitStringPiece(
        std::string_view(stat).substr(name_end + 1), " ", base::TRIM_WHITESPACE,
        base::SPLIT_WANT_NONEMPTY);
    uint64_t user = 0;
    uint64_t system = 0;
    if (fields.size() <= kStatSystemTimeField ||
        !base::StringToUint64(fields[kStatUserTimeField], &user) ||
        !base::StringToUint64(fields[kStatSystemTimeField], &system)) {
      continue;
    }
    ProcessUse use;
    use.cpu_seconds = (user + system) / ticks_per_second;
    for (std::string_view line : base::SplitStringPiece(
             status, "\n", base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY)) {
      if (!base::StartsWith(line, kAnonymousMemoryLine)) {
        continue;
      }
      const std::vector<std::string_view> parts = base::SplitStringPiece(
          line.substr(kAnonymousMemoryLine.size()), base::kWhitespaceASCII,
          base::TRIM_WHITESPACE, base::SPLIT_WANT_NONEMPTY);
      uint64_t kibibytes = 0;
      if (!parts.empty() && base::StringToUint64(parts[0], &kibibytes)) {
        use.ram_bytes = kibibytes * kKibibyte;
      }
    }
    uses[pid] = use;
  }
  return uses;
}

base::ProcessId GetGpuProcessId() {
  for (content::BrowserChildProcessHostIterator it(content::PROCESS_TYPE_GPU);
       !it.Done(); ++it) {
    const base::Process& process = it.GetProcess();
    if (process.IsValid()) {
      return process.Pid();
    }
  }
  return base::kNullProcessId;
}

class Monitor {
 public:
  static Monitor& GetInstance() {
    static base::NoDestructor<Monitor> instance;
    return *instance;
  }

  void Sample(std::vector<TabInput> inputs) {
    if (sampling_) {
      return;
    }
    viz::HostFrameSinkManager* manager =
        aura::Env::GetInstance()->context_factory()
            ? aura::Env::GetInstance()
                  ->context_factory()
                  ->GetHostFrameSinkManager()
            : nullptr;
    // There is none while the GPU process starts anew.
    if (!manager || !manager->HasFrameSinkManager()) {
      return;
    }
    sampling_ = true;
    tabs_.clear();
    for (TabInput& input : inputs) {
      if (!input.contents) {
        continue;
      }
      Tab tab;
      tab.visible =
          input.contents->GetVisibility() == content::Visibility::VISIBLE;
      input.contents->ForEachRenderFrameHost(
          [&tab](content::RenderFrameHost* frame) {
            if (frame->IsRenderFrameLive() && frame->GetRenderWidgetHost()) {
              tab.sinks.insert(frame->GetRenderWidgetHost()->GetFrameSinkId());
            }
          });
      tab.input = std::move(input);
      tabs_.push_back(std::move(tab));
    }

    viz::mojom::FrameSinksMetricsRecorder& recorder =
        manager->GetFrameSinksMetricsRecorderForTest();
    const base::TimeTicks now = base::TimeTicks::Now();
    recorder.StopFrameCounting(mojo::WrapCallbackWithDefaultInvokeIfNotRun(
        base::BindOnce(&Monitor::OnFrames, base::Unretained(this),
                       now - counting_since_),
        nullptr));
    recorder.StartFrameCounting(now - kCountingHeadStart, kCountingBucket);
    counting_since_ = now;
  }

  base::CallbackListSubscription AddChangedCallback(ChangedCallback callback) {
    return callbacks_.Add(std::move(callback));
  }

  void NotifyChanged(content::WebContents* contents) {
    callbacks_.Notify(contents);
  }

 private:
  struct Tab {
    TabInput input;
    bool visible = false;
    std::set<viz::FrameSinkId> sinks;
    double pixels_per_second = 0;
    double frames_per_second = 0;
  };

  void OnFrames(base::TimeDelta elapsed,
                viz::mojom::FrameCountingDataPtr data) {
    if (data) {
      AddFrames(*data, elapsed.InSecondsF());
    }
    std::set<base::ProcessId> pids;
    for (const Tab& tab : tabs_) {
      pids.insert(tab.input.pids.begin(), tab.input.pids.end());
    }
    const base::ProcessId gpu_pid = GetGpuProcessId();
    if (gpu_pid != base::kNullProcessId) {
      pids.insert(gpu_pid);
    }
    base::ThreadPool::PostTaskAndReplyWithResult(
        FROM_HERE,
        // Anything less waits for as long as a page keeps the browser busy.
        {base::MayBlock(), base::TaskPriority::USER_VISIBLE,
         base::TaskShutdownBehavior::SKIP_ON_SHUTDOWN},
        base::BindOnce(&ReadProcesses, std::move(pids)),
        base::BindOnce(&Monitor::OnProcesses, base::Unretained(this),
                       gpu_pid));
  }

  void AddFrames(const viz::mojom::FrameCountingData& data, double seconds) {
    for (const auto& sink : data.per_sink_data) {
      if (sink->is_root) {
        continue;
      }
      double frames = 0;
      for (uint16_t count : sink->presented_frames) {
        frames += count;
      }
      // Videos and canvases have sinks of their own, which only say from which
      // process they are. Only tabs that can be seen draw.
      std::vector<Tab*> owners;
      for (Tab& tab : tabs_) {
        if (tab.sinks.contains(sink->frame_sink_id)) {
          owners = {&tab};
          break;
        }
        if (tab.visible && std::ranges::any_of(tab.sinks, [&](const auto& id) {
              return id.client_id() == sink->frame_sink_id.client_id();
            })) {
          owners.push_back(&tab);
        }
      }
      for (Tab* tab : owners) {
        tab->pixels_per_second +=
            sink->damaged_pixels / seconds / owners.size();
        tab->frames_per_second =
            std::max(tab->frames_per_second, frames / seconds);
      }
    }
  }

  void OnProcesses(base::ProcessId gpu_pid, ProcessUses uses) {
    const base::TimeTicks now = base::TimeTicks::Now();
    const double seconds = (now - processes_at_).InSecondsF();
    auto get_cpu = [&](base::ProcessId pid) {
      auto use = uses.find(pid);
      auto before = processes_.find(pid);
      if (use == uses.end() || before == processes_.end()) {
        return 0.0;
      }
      return std::max(0.0, use->second.cpu_seconds -
                               before->second.cpu_seconds) /
             seconds * 100;
    };

    std::map<base::ProcessId, int> tab_counts;
    std::map<base::ProcessId, int> visible_counts;
    double all_pixels = 0;
    for (const Tab& tab : tabs_) {
      for (base::ProcessId pid : tab.input.pids) {
        ++tab_counts[pid];
        visible_counts[pid] += tab.visible ? 1 : 0;
      }
      all_pixels += tab.pixels_per_second;
    }
    const double gpu_process_cpu = get_cpu(gpu_pid);

    for (const Tab& tab : tabs_) {
      if (!tab.input.contents) {
        continue;
      }
      double cpu = gpu_process_cpu * tab.pixels_per_second /
                   (all_pixels + kGpuProcessShareFloor);
      double ram = 0;
      for (base::ProcessId pid : tab.input.pids) {
        auto use = uses.find(pid);
        if (use == uses.end()) {
          continue;
        }
        ram += use->second.ram_bytes / tab_counts[pid];
        // Tabs in the background are slowed down, so it is those that can be
        // seen, if there are any.
        const int visible = visible_counts[pid];
        if (visible == 0) {
          cpu += get_cpu(pid) / tab_counts[pid];
        } else if (tab.visible) {
          cpu += get_cpu(pid) / visible;
        }
      }
      TabLoad::CreateForWebContents(tab.input.contents.get());
      TabLoad::FromWebContents(tab.input.contents.get())
          ->Update({tab.pixels_per_second, cpu,
                    static_cast<double>(tab.input.vram_bytes), ram},
                   tab.frames_per_second);
    }

    processes_ = std::move(uses);
    processes_at_ = now;
    tabs_.clear();
    sampling_ = false;
  }

  bool sampling_ = false;
  std::vector<Tab> tabs_;
  base::TimeTicks counting_since_ = base::TimeTicks::Now();
  ProcessUses processes_;
  base::TimeTicks processes_at_ = base::TimeTicks::Now();
  base::RepeatingCallbackList<void(content::WebContents*)> callbacks_;
};

}  // namespace

TabInput::TabInput() = default;
TabInput::TabInput(TabInput&&) = default;
TabInput& TabInput::operator=(TabInput&&) = default;
TabInput::~TabInput() = default;

TabLoad::TabLoad(content::WebContents* web_contents)
    : content::WebContentsUserData<TabLoad>(*web_contents) {}

TabLoad::~TabLoad() = default;

void TabLoad::Update(const std::array<double, kResourceCount>& values,
                     double frames_per_second) {
  const std::u16string prefix_before = GetTitlePrefix();
  const std::u16string summary_before = GetSummary();
  frames_per_second_ = frames_per_second;
  VLOG(1) << "tab redraws " << values[0] / kMega << " MP/s at "
          << frames_per_second << " frames a second, CPU " << values[1]
          << "%, VRAM " << values[2] / kGibibyte << " GB, RAM "
          << values[3] / kGigabyte << " GB";
  for (size_t i = 0; i < kResourceCount; ++i) {
    Usage& usage = usages_[i];
    usage.value = values[i];
    const bool over = usage.value > kResources[i].limit;
    if (over == usage.high) {
      usage.samples_against = 0;
      continue;
    }
    ++usage.samples_against;
    int needed = 1;
    if (kResources[i].jumpy) {
      if (over) {
        needed = kSamplesUntilHigh;
      } else if (usage.value > kResources[i].limit * kStillBusyFraction) {
        needed = kSamplesUntilLow;
      }
    }
    if (usage.samples_against >= needed) {
      usage.high = over;
      usage.samples_against = 0;
    }
  }

  const std::u16string prefix = GetTitlePrefix();
  if (prefix != prefix_before) {
    std::vector<std::u16string> amounts;
    for (size_t i = 0; i < kResourceCount; ++i) {
      const Resource resource = static_cast<Resource>(i);
      amounts.push_back(base::StrCat(
          {kResources[i].name, u" ", FormatAmount(resource, usages_[i].value),
           u" of ", FormatAmount(resource, kResources[i].limit)}));
    }
    LOG(INFO) << "[pid " << getpid() << "] load warning of a tab changed from ["
              << base::UTF16ToUTF8(summary_before) << "] to ["
              << base::UTF16ToUTF8(GetSummary())
              << "]: " << base::UTF16ToUTF8(base::JoinString(amounts, u", "))
              << ", "
              << base::StringPrintf("%.0f", frames_per_second_)
              << " frames a second";
    GetWebContents().NotifyNavigationStateChanged(content::INVALIDATE_TYPE_TAB);
  }
  if (GetSummary() != summary_before) {
    Monitor::GetInstance().NotifyChanged(&GetWebContents());
  }
}

bool TabLoad::IsHigh() const {
  return std::ranges::any_of(usages_, &Usage::high);
}

std::optional<int> TabLoad::GetHighValue(Resource resource) const {
  const Usage& usage = usages_[static_cast<size_t>(resource)];
  if (!usage.high) {
    return std::nullopt;
  }
  const double value =
      resource == Resource::kGpu ? usage.value / kMega : usage.value;
  return static_cast<int>(value / kPublishedStep + 0.5) * kPublishedStep;
}

std::u16string TabLoad::GetTitlePrefix() const {
  std::vector<std::u16string_view> names;
  for (size_t i = 0; i < kResourceCount; ++i) {
    if (usages_[i].high) {
      names.push_back(kResources[i].name);
    }
  }
  if (names.empty()) {
    return std::u16string();
  }
  return base::StrCat({kWarningSign, base::JoinString(names, u" "), kSeparator});
}

std::u16string TabLoad::GetSummary() const {
  std::vector<std::u16string> parts;
  for (size_t i = 0; i < kResourceCount; ++i) {
    if (!usages_[i].high) {
      continue;
    }
    const Resource resource = static_cast<Resource>(i);
    std::u16string part = base::StrCat(
        {kResources[i].name, u" ", FormatAmount(resource, usages_[i].value)});
    const double extra = usages_[i].value - kResources[i].limit;
    if (extra > 0) {
      base::StrAppend(&part, {u", ", FormatAmount(resource, extra), u" over"});
    }
    parts.push_back(std::move(part));
  }
  return base::JoinString(parts, kSeparator);
}

std::u16string TabLoad::GetDetails() const {
  std::vector<std::u16string> lines;
  for (size_t i = 0; i < kResourceCount; ++i) {
    const Resource resource = static_cast<Resource>(i);
    std::u16string line = base::StrCat(
        {kResources[i].name, u": ", FormatAmount(resource, usages_[i].value),
         u", expected up to ", FormatAmount(resource, kResources[i].limit)});
    if (resource == Resource::kGpu) {
      base::StrAppend(
          &line, {u" (million pixels redrawn a second, ",
                  base::ASCIIToUTF16(
                      base::StringPrintf("%.0f", frames_per_second_)),
                  u" frames a second)"});
    }
    lines.push_back(std::move(line));
  }
  return base::JoinString(lines, u"\n");
}

WEB_CONTENTS_USER_DATA_KEY_IMPL(TabLoad);

void Sample(std::vector<TabInput> tabs) {
  Monitor::GetInstance().Sample(std::move(tabs));
}

base::CallbackListSubscription AddChangedCallback(ChangedCallback callback) {
  return Monitor::GetInstance().AddChangedCallback(std::move(callback));
}

}  // namespace tab_load
