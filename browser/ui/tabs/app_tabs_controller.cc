#include "brave/browser/ui/tabs/public/app_tabs_controller.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <memory>
#include <optional>
#include <set>
#include <string_view>
#include <utility>
#include <vector>

#include "base/files/file_descriptor_watcher_posix.h"
#include "base/files/file_path.h"
#include "base/files/scoped_file.h"
#include "base/functional/bind.h"
#include "base/json/json_writer.h"
#include "base/logging.h"
#include "base/memory/raw_ptr.h"
#include "base/memory/weak_ptr.h"
#include "base/no_destructor.h"
#include "base/process/process.h"
#include "base/strings/string_number_conversions.h"
#include "base/strings/string_util.h"
#include "base/strings/utf_string_conversions.h"
#include "base/task/sequenced_task_runner.h"
#include "base/time/time.h"
#include "base/timer/timer.h"
#include "base/types/to_address.h"
#include "base/values.h"
#include "brave/browser/ui/sidebar/sidebar_utils.h"
#include "chrome/browser/profiles/profile.h"
#include "chrome/browser/ui/tab_ui_helper.h"
#include "chrome/browser/ui/tabs/tab_enums.h"
#include "chrome/browser/ui/tabs/tab_strip_model.h"
#include "chrome/browser/ui/tabs/tab_strip_user_gesture_details.h"
#include "chrome/browser/ui/thumbnails/thumbnail_image.h"
#include "chrome/browser/ui/thumbnails/thumbnail_tab_helper.h"
#include "chrome/common/chrome_isolated_world_ids.h"
#include "components/tabs/public/tab_interface.h"
#include "components/viz/common/frame_sinks/copy_output_result.h"
#include "content/public/browser/gpu_data_manager.h"
#include "content/public/browser/navigation_handle.h"
#include "content/public/browser/page.h"
#include "content/public/browser/render_frame_host.h"
#include "content/public/browser/render_process_host.h"
#include "content/public/browser/render_widget_host_view.h"
#include "content/public/browser/web_contents.h"
#include "content/public/browser/web_contents_observer.h"
#include "gpu/ipc/common/memory_stats.h"
#include "net/base/ip_address.h"
#include "net/base/ip_endpoint.h"
#include "net/base/url_util.h"
#include "skia/ext/image_operations.h"
#include "third_party/blink/public/mojom/loader/resource_load_info.mojom.h"
#include "third_party/skia/include/core/SkBitmap.h"
#include "ui/aura/window.h"
#include "ui/aura/window_tree_host_platform.h"
#include "ui/base/base_window.h"
#include "ui/gfx/codec/jpeg_codec.h"
#include "ui/gfx/geometry/rect.h"
#include "ui/gfx/geometry/size.h"
#include "ui/platform_window/extensions/wayland_extension.h"
#include "url/gurl.h"

namespace {

constexpr char kRuntimeEnvVar[] = "XDG_RUNTIME_DIR";
constexpr char kFallbackRuntimeDir[] = "/run/user/0";
constexpr char kRuntimeSubdir[] = "app-tabs";
constexpr char kThumbsSubdir[] = "thumbs";
constexpr char kStateFileName[] = "state.json";
constexpr char kTempStateFileName[] = "state.json.tmp";
constexpr char kControlFifoName[] = "ctl";
constexpr char kLockFileName[] = "lock";
constexpr char kWindowIdPrefix[] = "win-";
constexpr char kWindowTagPrefix[] = "app-tabs:";
constexpr char kThumbFilePrefix[] = "tab-";
constexpr char kThumbFileSuffix[] = ".jpg";
constexpr char kTempFileSuffix[] = ".tmp";
constexpr mode_t kBaseDirPermissions = 0755;
constexpr mode_t kProcessDirPermissions = 0700;
constexpr mode_t kFilePermissions = 0600;
constexpr size_t kReadBufferBytes = 4096;
constexpr int kTargetThumbWidth = 360;
constexpr int kTargetThumbHeight = 202;
constexpr uint32_t kMaxDownloadBitmapPx = 1600;
constexpr int kMinSeoImagePx = 48;
constexpr int kMaxStoredThumbWidth = 280;
constexpr int kMaxStoredThumbHeight = 280;
constexpr int kThumbnailJpegQuality = 82;
constexpr int kPageSnapshotDelayMs = 550;
constexpr int kSpaReprobeDelayMs = 500;
constexpr char kProcDirPrefix[] = "/proc/";
constexpr char kProcStatusSuffix[] = "/status";
constexpr char kRssAnonPrefix[] = "RssAnon:";
constexpr uint64_t kBytesPerKiB = 1024ULL;
constexpr uint64_t kResourceQuantizeBytes = 4ULL * 1024ULL * 1024ULL;
constexpr int kResourcePollIntervalSeconds = 3;

uint64_t QuantizeResourceBytes(uint64_t bytes) {
  return (bytes / kResourceQuantizeBytes) * kResourceQuantizeBytes;
}

uint64_t ReadProcessRssAnonBytes(base::ProcessId pid) {
  if (pid <= 0) {
    return 0;
  }
  std::string path =
      std::string(kProcDirPrefix) + base::NumberToString(pid) + kProcStatusSuffix;
  base::ScopedFD fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
  if (!fd.is_valid()) {
    return 0;
  }
  std::string contents;
  char buffer[kReadBufferBytes];
  while (true) {
    ssize_t count = read(fd.get(), buffer, sizeof(buffer));
    if (count < 0) {
      if (errno == EINTR) {
        continue;
      }
      return 0;
    }
    if (count == 0) {
      break;
    }
    contents.append(buffer, static_cast<size_t>(count));
  }
  std::string_view remaining(contents);
  while (!remaining.empty()) {
    size_t eol = remaining.find('\n');
    std::string_view line =
        eol == std::string_view::npos ? remaining : remaining.substr(0, eol);
    if (eol == std::string_view::npos) {
      remaining = std::string_view();
    } else {
      remaining.remove_prefix(eol + 1);
    }
    if (base::StartsWith(line, kRssAnonPrefix)) {
      line.remove_prefix(std::string_view(kRssAnonPrefix).size());
      line = base::TrimWhitespaceASCII(line, base::TRIM_ALL);
      size_t space = line.find(' ');
      std::string_view kb_str =
          space == std::string_view::npos ? line : line.substr(0, space);
      uint64_t kb = 0;
      if (base::StringToUint64(kb_str, &kb)) {
        return kb * kBytesPerKiB;
      }
      return 0;
    }
  }
  return 0;
}

std::u16string BuildExtractPreviewImageScript(const GURL& stale_url) {
  std::string stale_json =
      base::WriteJson(base::Value(stale_url.is_valid() ? stale_url.spec() : ""))
          .value_or("\"\"");
  std::string script = R"JS(
((staleUrl) => {
  const resolve = (raw) => {
    if (!raw || typeof raw !== 'string') {
      return '';
    }
    const trimmed = raw.trim();
    if (!trimmed) {
      return '';
    }
    try {
      const parsed = new URL(trimmed, document.baseURI);
      if (parsed.protocol === 'https:' ||
          parsed.protocol === 'http:' ||
          parsed.protocol === 'data:' ||
          parsed.protocol === 'blob:') {
        if (staleUrl && parsed.href === staleUrl) {
          return '';
        }
        return parsed.href;
      }
    } catch {
    }
    return '';
  };

  if (navigator.mediaSession &&
      navigator.mediaSession.metadata &&
      Array.isArray(navigator.mediaSession.metadata.artwork)) {
    let bestSrc = '';
    let bestArea = -1;
    for (const art of navigator.mediaSession.metadata.artwork) {
      if (!art || typeof art.src !== 'string') {
        continue;
      }
      const resolved = resolve(art.src);
      if (!resolved) {
        continue;
      }
      let area = 0;
      if (typeof art.sizes === 'string') {
        const parts = art.sizes.toLowerCase().split('x');
        if (parts.length === 2) {
          const w = parseInt(parts[0], 10);
          const h = parseInt(parts[1], 10);
          if (Number.isFinite(w) && Number.isFinite(h)) {
            area = w * h;
          }
        }
      }
      if (area >= bestArea) {
        bestArea = area;
        bestSrc = resolved;
      }
    }
    if (bestSrc) {
      return bestSrc;
    }
  }

  try {
    const loc = new URL(location.href);
    const host = loc.hostname.replace(/^www\./, '').replace(/^m\./, '');
    let ytId = '';
    if (host === 'youtube.com' || host === 'music.youtube.com') {
      if (loc.pathname === '/watch') {
        ytId = loc.searchParams.get('v') || '';
      } else if (loc.pathname.startsWith('/shorts/') ||
                 loc.pathname.startsWith('/live/')) {
        ytId = loc.pathname.split('/')[2] || '';
      }
    } else if (host === 'youtu.be') {
      ytId = loc.pathname.slice(1).split('/')[0] || '';
    }
    if (/^[A-Za-z0-9_-]{11}$/.test(ytId)) {
      const ytThumb = resolve('https://i.ytimg.com/vi/' + ytId + '/hqdefault.jpg');
      if (ytThumb) {
        return ytThumb;
      }
    }
  } catch {
  }

  const selectors = [
    'meta[property="og:image:secure_url"]',
    'meta[property="og:image"]',
    'meta[property="og:image:url"]',
    'meta[name="og:image"]',
    'meta[name="twitter:image"]',
    'meta[name="twitter:image:src"]',
    'meta[property="twitter:image"]',
    'meta[property="twitter:image:src"]',
    'meta[name="thumbnail"]',
    'meta[itemprop="thumbnailUrl"]',
    'meta[itemprop="image"]',
    'link[rel="image_src"]'
  ];
  for (const selector of selectors) {
    const element = document.querySelector(selector);
    const raw = element
        ? (element.getAttribute('content') || element.getAttribute('href'))
        : '';
    const resolved = resolve(raw);
    if (resolved) {
      return resolved;
    }
  }

  for (const video of document.querySelectorAll('video[poster]')) {
    const resolved = resolve(video.getAttribute('poster'));
    if (resolved) {
      return resolved;
    }
  }

  const pickFromJsonLd = (node) => {
    if (!node || typeof node !== 'object') {
      return '';
    }
    if (Array.isArray(node)) {
      for (const item of node) {
        const found = pickFromJsonLd(item);
        if (found) {
          return found;
        }
      }
      return '';
    }
    for (const key of ['thumbnailUrl', 'image']) {
      const value = node[key];
      if (typeof value === 'string') {
        const resolved = resolve(value);
        if (resolved) {
          return resolved;
        }
      } else if (Array.isArray(value)) {
        for (const entry of value) {
          const candidate = typeof entry === 'string'
              ? entry
              : (entry && (entry.url || entry.contentUrl));
          const resolved = resolve(candidate);
          if (resolved) {
            return resolved;
          }
        }
      } else if (value && typeof value === 'object') {
        const resolved = resolve(value.url || value.contentUrl);
        if (resolved) {
          return resolved;
        }
      }
    }
    if (node['@graph']) {
      return pickFromJsonLd(node['@graph']);
    }
    return '';
  };
  for (const script of document.querySelectorAll('script[type="application/ld+json"]')) {
    try {
      const found = pickFromJsonLd(JSON.parse(script.textContent || ''));
      if (found) {
        return found;
      }
    } catch {
    }
  }
  return '';
}))JS";
  script += "(" + stale_json + ");";
  return base::UTF8ToUTF16(script);
}

bool WriteBytesAtomically(const base::FilePath& temp_path,
                          const base::FilePath& final_path,
                          std::string_view contents) {
  base::ScopedFD fd(open(temp_path.value().c_str(),
                         O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC,
                         kFilePermissions));
  if (!fd.is_valid()) {
    return false;
  }
  std::string_view remaining = contents;
  while (!remaining.empty()) {
    ssize_t written = write(fd.get(), remaining.data(), remaining.size());
    if (written < 0) {
      if (errno == EINTR) {
        continue;
      }
      unlink(temp_path.value().c_str());
      return false;
    }
    remaining.remove_prefix(static_cast<size_t>(written));
  }
  fd.reset();
  if (rename(temp_path.value().c_str(), final_path.value().c_str()) != 0) {
    unlink(temp_path.value().c_str());
    return false;
  }
  return true;
}

void RemoveFilesInDirectory(const base::FilePath& dir_path) {
  DIR* dir = opendir(dir_path.value().c_str());
  if (!dir) {
    return;
  }
  while (true) {
    struct dirent* entry = readdir(dir);
    if (!entry) {
      break;
    }
    std::string_view name(entry->d_name);
    if (name == "." || name == "..") {
      continue;
    }
    unlink(dir_path.Append(name).value().c_str());
  }
  closedir(dir);
}

SkBitmap ScaleDownBitmapIfNeeded(const SkBitmap& bitmap) {
  int width = bitmap.width();
  int height = bitmap.height();
  if (width <= 0 || height <= 0) {
    return bitmap;
  }
  if (width <= kMaxStoredThumbWidth && height <= kMaxStoredThumbHeight) {
    return bitmap;
  }
  double scale_w = static_cast<double>(kMaxStoredThumbWidth) / width;
  double scale_h = static_cast<double>(kMaxStoredThumbHeight) / height;
  double scale = std::min(scale_w, scale_h);
  int target_w = std::max(1, static_cast<int>(width * scale + 0.5));
  int target_h = std::max(1, static_cast<int>(height * scale + 0.5));
  return skia::ImageOperations::Resize(
      bitmap, skia::ImageOperations::RESIZE_BETTER, target_w, target_h);
}

class AppTabsService {
 public:
  static AppTabsService& GetInstance() {
    static base::NoDestructor<AppTabsService> instance;
    return *instance;
  }

  std::string NextWindowId() {
    ++next_window_number_;
    return std::string(kWindowIdPrefix) +
           base::NumberToString(next_window_number_);
  }

  base::FilePath ThumbnailPathForTab(int32_t tab_handle) {
    EnsureInitialized();
    return thumbs_dir_path_.Append(std::string(kThumbFilePrefix) +
                                   base::NumberToString(tab_handle) +
                                   kThumbFileSuffix);
  }

  void Register(AppTabsController* controller) {
    EnsureInitialized();
    controllers_.push_back(controller);
    SchedulePublish();
  }

  void Unregister(AppTabsController* controller) {
    std::erase(controllers_, controller);
    if (controllers_.empty()) {
      TearDownDirectory();
      return;
    }
    PublishNow();
  }

  void SchedulePublish() {
    if (publish_scheduled_ || controllers_.empty()) {
      return;
    }
    if (!base::SequencedTaskRunner::HasCurrentDefault()) {
      PublishNow();
      return;
    }
    publish_scheduled_ = true;
    base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
        FROM_HERE,
        base::BindOnce(&AppTabsService::PublishScheduled,
                       base::Unretained(this)));
  }

 private:
  void EnsureInitialized() {
    if (initialized_) {
      return;
    }
    const char* runtime_env = std::getenv(kRuntimeEnvVar);
    base::FilePath runtime_root(
        (runtime_env && *runtime_env) ? runtime_env : kFallbackRuntimeDir);
    base::FilePath app_tabs_root = runtime_root.Append(kRuntimeSubdir);
    mkdir(app_tabs_root.value().c_str(), kBaseDirPermissions);

    dir_path_ = app_tabs_root.Append(base::NumberToString(getpid()));
    mkdir(dir_path_.value().c_str(), kProcessDirPermissions);

    thumbs_dir_path_ = dir_path_.Append(kThumbsSubdir);
    mkdir(thumbs_dir_path_.value().c_str(), kProcessDirPermissions);

    base::FilePath lock_path = dir_path_.Append(kLockFileName);
    lock_fd_.reset(open(lock_path.value().c_str(),
                        O_CREAT | O_RDWR | O_CLOEXEC,
                        kFilePermissions));
    if (lock_fd_.is_valid()) {
      flock(lock_fd_.get(), LOCK_EX | LOCK_NB);
    }

    base::FilePath ctl_path = dir_path_.Append(kControlFifoName);
    unlink(ctl_path.value().c_str());
    if (mkfifo(ctl_path.value().c_str(), kFilePermissions) == 0) {
      ctl_fd_.reset(open(ctl_path.value().c_str(),
                         O_RDWR | O_NONBLOCK | O_CLOEXEC));
      if (ctl_fd_.is_valid() && base::SequencedTaskRunner::HasCurrentDefault()) {
        ctl_watcher_ = base::FileDescriptorWatcher::WatchReadable(
            ctl_fd_.get(),
            base::BindRepeating(&AppTabsService::OnControlReadable,
                                base::Unretained(this)));
      }
    }

    initialized_ = true;
    last_written_.clear();
    if (base::SequencedTaskRunner::HasCurrentDefault()) {
      resource_timer_.Start(
          FROM_HERE,
          base::Seconds(kResourcePollIntervalSeconds),
          base::BindRepeating(&AppTabsService::PollResources,
                              base::Unretained(this)));
      base::SequencedTaskRunner::GetCurrentDefault()->PostTask(
          FROM_HERE,
          base::BindOnce(&AppTabsService::PollResources,
                         weak_ptr_factory_.GetWeakPtr()));
    }
  }

  void TearDownDirectory() {
    resource_timer_.Stop();
    gpu_poll_in_flight_ = false;
    gpu_stats_ = {};
    rss_anon_by_pid_.clear();
    weak_ptr_factory_.InvalidateWeakPtrs();
    ctl_watcher_.reset();
    ctl_fd_.reset();
    pending_input_.clear();
    last_written_.clear();
    if (!thumbs_dir_path_.empty()) {
      RemoveFilesInDirectory(thumbs_dir_path_);
      rmdir(thumbs_dir_path_.value().c_str());
    }
    if (!dir_path_.empty()) {
      unlink(dir_path_.Append(kTempStateFileName).value().c_str());
      unlink(dir_path_.Append(kStateFileName).value().c_str());
      unlink(dir_path_.Append(kControlFifoName).value().c_str());
      unlink(dir_path_.Append(kLockFileName).value().c_str());
      rmdir(dir_path_.value().c_str());
    }
    lock_fd_.reset();
    initialized_ = false;
  }

  void PollResources() {
    if (!initialized_ || controllers_.empty()) {
      return;
    }
    if (content::GpuDataManager::Initialized()) {
      if (gpu_poll_in_flight_) {
        return;
      }
      gpu_poll_in_flight_ = true;
      content::GpuDataManager::GetInstance()
          ->RequestVideoMemoryUsageStatsUpdate(
              base::BindOnce(&AppTabsService::OnVideoMemoryStats,
                             weak_ptr_factory_.GetWeakPtr()));
      return;
    }
    RefreshProcessRam();
    SchedulePublish();
  }

  void OnVideoMemoryStats(const gpu::VideoMemoryUsageStats& stats) {
    gpu_poll_in_flight_ = false;
    gpu_stats_ = stats;
    RefreshProcessRam();
    SchedulePublish();
  }

  void RefreshProcessRam() {
    std::set<base::ProcessId> pids;
    for (AppTabsController* controller : controllers_) {
      BrowserWindowInterface& browser = controller->browser();
      if (browser.IsDeleteScheduled() ||
          browser.GetProfile()->ShutdownStarted()) {
        continue;
      }
      TabStripModel* model = browser.GetTabStripModel();
      if (!model) {
        continue;
      }
      for (int i = 0; i < model->count(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!tab ||
            sidebar::IsWebPanelTab(base::to_address(&browser),
                                   tab->GetContents())) {
          continue;
        }
        if (content::WebContents* contents = tab->GetContents()) {
          contents->ForEachRenderFrameHost([&](content::RenderFrameHost* rfh) {
            if (!rfh || !rfh->IsRenderFrameLive() || !rfh->GetProcess()) {
              return;
            }
            const base::Process& proc = rfh->GetProcess()->GetProcess();
            if (proc.IsValid() && proc.Pid() > 0) {
              pids.insert(proc.Pid());
            }
          });
        }
      }
    }
    std::map<base::ProcessId, uint64_t> updated;
    for (base::ProcessId pid : pids) {
      updated[pid] = ReadProcessRssAnonBytes(pid);
    }
    rss_anon_by_pid_ = std::move(updated);
  }

  void PublishScheduled() {
    publish_scheduled_ = false;
    PublishNow();
  }

  void PublishNow() {
    if (!initialized_ || dir_path_.empty()) {
      return;
    }

    struct CollectedTab {
      int32_t raw_handle = 0;
      std::string id;
      std::string title;
      bool is_active = false;
      base::ProcessId main_pid = 0;
      std::set<base::ProcessId> pids;
    };
    struct CollectedWindow {
      raw_ptr<AppTabsController> controller = nullptr;
      std::string active_tab_id;
      std::vector<CollectedTab> tabs;
    };

    std::vector<CollectedWindow> collected_windows;
    std::map<base::ProcessId, size_t> pid_share_counts;

    for (AppTabsController* controller : controllers_) {
      BrowserWindowInterface& browser = controller->browser();
      if (browser.IsDeleteScheduled() ||
          browser.GetProfile()->ShutdownStarted()) {
        continue;
      }
      controller->EnsureWindowTag();
      TabStripModel* model = browser.GetTabStripModel();
      if (!model) {
        continue;
      }

      CollectedWindow collected_win;
      collected_win.controller = controller;
      const tabs::TabInterface* active_tab = model->GetActiveTab();

      for (int i = 0; i < model->count(); ++i) {
        tabs::TabInterface* tab = model->GetTabAtIndex(i);
        if (!tab ||
            sidebar::IsWebPanelTab(base::to_address(&browser),
                                   tab->GetContents())) {
          continue;
        }
        CollectedTab entry;
        entry.raw_handle = tab->GetHandle().raw_value();
        entry.id = base::NumberToString(entry.raw_handle);
        std::u16string title_u16;
        if (const TabUIHelper* helper = TabUIHelper::From(tab)) {
          title_u16 = helper->GetTitle();
        } else if (content::WebContents* contents = tab->GetContents()) {
          title_u16 = contents->GetTitle();
        }
        entry.title = base::UTF16ToUTF8(title_u16);
        entry.is_active = (tab == active_tab);
        if (entry.is_active || collected_win.active_tab_id.empty()) {
          collected_win.active_tab_id = entry.id;
        }
        if (content::WebContents* contents = tab->GetContents()) {
          if (content::RenderFrameHost* main_rfh =
                  contents->GetPrimaryMainFrame()) {
            if (main_rfh->IsRenderFrameLive() && main_rfh->GetProcess()) {
              const base::Process& proc = main_rfh->GetProcess()->GetProcess();
              if (proc.IsValid() && proc.Pid() > 0) {
                entry.main_pid = proc.Pid();
              }
            }
          }
          contents->ForEachRenderFrameHost([&](content::RenderFrameHost* rfh) {
            if (!rfh || !rfh->IsRenderFrameLive() || !rfh->GetProcess()) {
              return;
            }
            const base::Process& proc = rfh->GetProcess()->GetProcess();
            if (proc.IsValid() && proc.Pid() > 0) {
              entry.pids.insert(proc.Pid());
            }
          });
          if (entry.main_pid <= 0 && !entry.pids.empty()) {
            entry.main_pid = *entry.pids.begin();
          }
        }
        for (base::ProcessId pid : entry.pids) {
          ++pid_share_counts[pid];
          if (!rss_anon_by_pid_.contains(pid)) {
            rss_anon_by_pid_[pid] = ReadProcessRssAnonBytes(pid);
          }
        }
        collected_win.tabs.push_back(std::move(entry));
      }

      if (!collected_win.tabs.empty()) {
        collected_windows.push_back(std::move(collected_win));
      }
    }

    base::ListValue windows_list;
    for (CollectedWindow& collected_win : collected_windows) {
      AppTabsController* controller = collected_win.controller;
      base::ListValue tabs_list;
      for (CollectedTab& entry : collected_win.tabs) {
        uint64_t vram_bytes = 0;
        uint64_t ram_bytes = 0;
        for (base::ProcessId pid : entry.pids) {
          size_t shares = std::max<size_t>(1, pid_share_counts[pid]);
          auto gpu_it = gpu_stats_.process_map.find(pid);
          if (gpu_it != gpu_stats_.process_map.end() &&
              !gpu_it->second.has_duplicates) {
            vram_bytes += gpu_it->second.video_memory / shares;
          }
          auto ram_it = rss_anon_by_pid_.find(pid);
          if (ram_it != rss_anon_by_pid_.end()) {
            ram_bytes += ram_it->second / shares;
          }
        }
        uint64_t net_bytes = controller->GetTabNetworkBytes(entry.raw_handle);

        base::DictValue tab_dict;
        tab_dict.Set("id", std::move(entry.id));
        tab_dict.Set("title", std::move(entry.title));
        AppTabsController::TabThumbnailInfo thumb =
            controller->GetTabThumbnail(entry.raw_handle);
        if (!thumb.path.empty() && thumb.revision > 0) {
          tab_dict.Set("thumbnail", std::move(thumb.path));
          tab_dict.Set("thumbRev", base::NumberToString(thumb.revision));
        }
        if (entry.main_pid > 0) {
          tab_dict.Set("rendererPid", static_cast<int>(entry.main_pid));
        }
        base::DictValue resources_dict;
        resources_dict.Set(
            "vram", base::NumberToString(QuantizeResourceBytes(vram_bytes)));
        resources_dict.Set(
            "ram", base::NumberToString(QuantizeResourceBytes(ram_bytes)));
        resources_dict.Set(
            "net", base::NumberToString(QuantizeResourceBytes(net_bytes)));
        tab_dict.Set("resources", std::move(resources_dict));
        tabs_list.Append(std::move(tab_dict));
      }

      base::DictValue window_dict;
      window_dict.Set("window", controller->window_id());
      window_dict.Set("tag", controller->window_tag());
      window_dict.Set("ownTabBar", !controller->own_tab_strip_hidden());
      window_dict.Set("activeTab", std::move(collected_win.active_tab_id));
      window_dict.Set("tabs", std::move(tabs_list));
      windows_list.Append(std::move(window_dict));
    }

    base::DictValue root;
    root.Set("windows", std::move(windows_list));
    std::optional<std::string> json = base::WriteJson(root);
    if (!json || *json == last_written_) {
      return;
    }
    if (WriteBytesAtomically(dir_path_.Append(kTempStateFileName),
                             dir_path_.Append(kStateFileName),
                             *json)) {
      last_written_ = std::move(*json);
    }
  }

  void OnControlReadable() {
    if (!ctl_fd_.is_valid()) {
      return;
    }
    std::vector<char> buffer(kReadBufferBytes);
    while (true) {
      ssize_t count = read(ctl_fd_.get(), buffer.data(), buffer.size());
      if (count < 0) {
        if (errno == EINTR) {
          continue;
        }
        break;
      }
      if (count == 0) {
        break;
      }
      pending_input_.append(
          std::string_view(buffer).substr(0, static_cast<size_t>(count)));
    }

    while (true) {
      size_t newline = pending_input_.find('\n');
      if (newline == std::string::npos) {
        break;
      }
      std::string line = pending_input_.substr(0, newline);
      pending_input_.erase(0, newline + 1);
      HandleControlCommand(base::TrimWhitespaceASCII(line, base::TRIM_ALL));
    }
  }

  void HandleControlCommand(std::string_view line) {
    if (line.empty()) {
      return;
    }
    size_t space = line.find(' ');
    std::string_view action =
        space == std::string_view::npos ? line : line.substr(0, space);
    std::string_view arg =
        space == std::string_view::npos
            ? std::string_view()
            : base::TrimWhitespaceASCII(line.substr(space + 1), base::TRIM_ALL);

    if (action == "activate" || action == "close") {
      int32_t target_handle = 0;
      if (!base::StringToInt(arg, &target_handle) || target_handle == 0) {
        return;
      }
      for (AppTabsController* controller : controllers_) {
        TabStripModel* model = controller->browser().GetTabStripModel();
        if (!model) {
          continue;
        }
        for (int i = 0; i < model->count(); ++i) {
          tabs::TabInterface* tab = model->GetTabAtIndex(i);
          if (tab && tab->GetHandle().raw_value() == target_handle) {
            if (action == "activate") {
              model->ActivateTabAt(
                  i,
                  TabStripUserGestureDetails(
                      TabStripUserGestureDetails::GestureType::kOther));
            } else {
              model->CloseWebContentsAt(i, TabCloseTypes::CLOSE_USER_GESTURE);
            }
            return;
          }
        }
      }
      return;
    }

    if (action == "toggle-tabbar" || action == "hide-tabbar" ||
        action == "show-tabbar") {
      for (AppTabsController* controller : controllers_) {
        if (!arg.empty() && controller->window_id() != arg &&
            controller->window_tag() != arg) {
          continue;
        }
        if (action == "toggle-tabbar") {
          controller->ToggleOwnTabStrip();
        } else {
          controller->SetOwnTabStripHidden(action == "hide-tabbar");
        }
      }
    }
  }

  bool initialized_ = false;
  bool publish_scheduled_ = false;
  int next_window_number_ = 0;
  base::FilePath dir_path_;
  base::FilePath thumbs_dir_path_;
  base::ScopedFD lock_fd_;
  base::ScopedFD ctl_fd_;
  std::unique_ptr<base::FileDescriptorWatcher::Controller> ctl_watcher_;
  std::string pending_input_;
  std::string last_written_;
  std::vector<AppTabsController*> controllers_;
  base::RepeatingTimer resource_timer_;
  bool gpu_poll_in_flight_ = false;
  gpu::VideoMemoryUsageStats gpu_stats_;
  std::map<base::ProcessId, uint64_t> rss_anon_by_pid_;
  base::WeakPtrFactory<AppTabsService> weak_ptr_factory_{this};
};

}

class AppTabThumbnailTracker : public content::WebContentsObserver {
 public:
  explicit AppTabThumbnailTracker(tabs::TabInterface* tab)
      : tab_handle_(tab->GetHandle().raw_value()),
        thumb_path_(AppTabsService::GetInstance().ThumbnailPathForTab(
            tab->GetHandle().raw_value())),
        task_runner_(base::SequencedTaskRunner::HasCurrentDefault()
                         ? base::SequencedTaskRunner::GetCurrentDefault()
                         : nullptr) {
    BindTab(tab);
  }

  AppTabThumbnailTracker(const AppTabThumbnailTracker&) = delete;
  AppTabThumbnailTracker& operator=(const AppTabThumbnailTracker&) = delete;

  ~AppTabThumbnailTracker() override {
    thumbnail_subscription_.reset();
    if (!thumb_path_.empty()) {
      unlink(thumb_path_.value().c_str());
      base::FilePath temp_path(thumb_path_.value() + kTempFileSuffix);
      unlink(temp_path.value().c_str());
    }
  }

  void BindTab(tabs::TabInterface* tab) {
    if (!tab) {
      return;
    }
    content::WebContents* contents = tab->GetContents();
    if (contents != web_contents()) {
      Observe(contents);
      SubscribeToTabThumbnail(tab);
      if (contents && !contents->IsLoading()) {
        ProbePagePreviewImage();
        SchedulePageSnapshot();
      }
    }
  }

  void OnBecameActive() {
    if (!has_seo_thumbnail_ && revision_ == 0) {
      ProbePagePreviewImage();
      SchedulePageSnapshot();
    }
  }

  AppTabsController::TabThumbnailInfo info() const {
    if (revision_ == 0) {
      return {};
    }
    return {thumb_path_.value(), revision_};
  }

  uint64_t network_bytes() const {
    return network_bytes_;
  }

 private:
  void SubscribeToTabThumbnail(tabs::TabInterface* tab) {
    thumbnail_subscription_.reset();
    ThumbnailTabHelper* helper = ThumbnailTabHelper::From(tab);
    if (!helper || !helper->thumbnail()) {
      return;
    }
    scoped_refptr<ThumbnailImage> image = helper->thumbnail();
    thumbnail_subscription_ = image->Subscribe();
    thumbnail_subscription_->SetCompressedImageCallback(base::BindRepeating(
        &AppTabThumbnailTracker::OnCompressedTabThumbnail,
        weak_ptr_factory_.GetWeakPtr()));
    if (!has_seo_thumbnail_ && revision_ == 0) {
      image->RequestCompressedThumbnailData();
    }
  }

  void HandleUrlChange(const GURL& current_url, bool same_document) {
    if (current_url.is_empty() || current_url.EqualsIgnoringRef(committed_url_)) {
      return;
    }
    if (same_document && downloaded_seo_url_.is_valid()) {
      stale_seo_url_ = downloaded_seo_url_;
    } else if (!same_document) {
      stale_seo_url_ = GURL();
    }
    committed_url_ = current_url;
    ++navigation_epoch_;
    has_seo_thumbnail_ = false;
    downloaded_seo_url_ = GURL();
    ProbePagePreviewImage();
    SchedulePageSnapshot();
    if (same_document) {
      ScheduleSpaReprobe(navigation_epoch_, 2);
    }
  }

  void ScheduleSpaReprobe(uint64_t epoch, int remaining) {
    if (remaining <= 0) {
      return;
    }
    spa_reprobe_timer_.Start(
        FROM_HERE,
        base::Milliseconds(kSpaReprobeDelayMs * (3 - remaining)),
        base::BindOnce(&AppTabThumbnailTracker::OnSpaSettled,
                       weak_ptr_factory_.GetWeakPtr(),
                       epoch,
                       remaining - 1));
  }

  void OnSpaSettled(uint64_t epoch, int remaining) {
    if (epoch != navigation_epoch_) {
      return;
    }
    ProbePagePreviewImage();
    if (!has_seo_thumbnail_) {
      SchedulePageSnapshot();
    }
    ScheduleSpaReprobe(epoch, remaining);
  }

  void DidFinishNavigation(
      content::NavigationHandle* navigation_handle) override {
    if (!navigation_handle ||
        !navigation_handle->IsInPrimaryMainFrame() ||
        !navigation_handle->HasCommitted()) {
      return;
    }
    HandleUrlChange(navigation_handle->GetURL(),
                    navigation_handle->IsSameDocument());
  }

  void PrimaryPageChanged(content::Page& page) override {
    HandleUrlChange(page.GetMainDocument().GetLastCommittedURL(), false);
  }

  void TitleWasSet(content::NavigationEntry* entry) override {
    ProbePagePreviewImage();
    if (!has_seo_thumbnail_) {
      SchedulePageSnapshot();
    }
  }

  void DOMContentLoaded(content::RenderFrameHost* render_frame_host) override {
    if (render_frame_host && render_frame_host->IsInPrimaryMainFrame()) {
      ProbePagePreviewImage();
    }
  }

  void DidStopLoading() override {
    ProbePagePreviewImage();
    if (!has_seo_thumbnail_) {
      SchedulePageSnapshot();
    }
  }

  void ResourceLoadComplete(
      content::RenderFrameHost* render_frame_host,
      const content::GlobalRequestID& request_id,
      const GURL& original_url,
      const blink::mojom::ResourceLoadInfo& resource_load_info) override {
    if (resource_load_info.was_cached) {
      return;
    }
    if (resource_load_info.network_info &&
        resource_load_info.network_info->remote_endpoint &&
        resource_load_info.network_info->remote_endpoint->address()
            .IsLoopback()) {
      return;
    }
    const GURL& check_url =
        resource_load_info.final_url.is_valid() ? resource_load_info.final_url
                                                : original_url;
    if (check_url.is_valid() && net::IsLocalhost(check_url)) {
      return;
    }
    uint64_t received = resource_load_info.total_received_bytes.InBytes();
    if (received == 0) {
      return;
    }
    uint64_t before = QuantizeResourceBytes(network_bytes_);
    network_bytes_ += received;
    if (QuantizeResourceBytes(network_bytes_) != before) {
      AppTabsService::GetInstance().SchedulePublish();
    }
  }

  void ProbePagePreviewImage() {
    content::WebContents* contents = web_contents();
    if (!contents) {
      return;
    }
    content::RenderFrameHost* main_frame = contents->GetPrimaryMainFrame();
    if (!main_frame || !main_frame->IsRenderFrameLive()) {
      return;
    }
    GURL url = main_frame->GetLastCommittedURL();
    if (!url.SchemeIsHTTPOrHTTPS()) {
      return;
    }
    if (committed_url_.is_empty()) {
      committed_url_ = url;
    }
    main_frame->ExecuteJavaScriptInIsolatedWorld(
        BuildExtractPreviewImageScript(stale_seo_url_),
        base::BindOnce(&AppTabThumbnailTracker::OnPreviewUrlExtracted,
                       weak_ptr_factory_.GetWeakPtr(),
                       navigation_epoch_),
        ISOLATED_WORLD_ID_BRAVE_INTERNAL);
  }

  void OnPreviewUrlExtracted(uint64_t epoch, base::Value result) {
    if (epoch != navigation_epoch_ || !result.is_string()) {
      return;
    }
    const std::string& raw_url = result.GetString();
    if (raw_url.empty()) {
      return;
    }
    GURL image_url(raw_url);
    if (!image_url.is_valid()) {
      return;
    }
    if (has_seo_thumbnail_ && image_url == downloaded_seo_url_) {
      return;
    }
    content::WebContents* contents = web_contents();
    if (!contents) {
      return;
    }
    downloaded_seo_url_ = image_url;
    contents->DownloadImage(
        image_url,
        false,
        gfx::Size(kTargetThumbWidth, kTargetThumbHeight),
        kMaxDownloadBitmapPx,
        false,
        base::BindOnce(&AppTabThumbnailTracker::OnPreviewImageDownloaded,
                       weak_ptr_factory_.GetWeakPtr(),
                       epoch,
                       image_url));
  }

  void OnPreviewImageDownloaded(uint64_t epoch,
                                const GURL& image_url,
                                int id,
                                int http_status_code,
                                const GURL& requested_url,
                                const std::vector<SkBitmap>& bitmaps,
                                const std::vector<gfx::Size>& sizes) {
    if (epoch != navigation_epoch_) {
      return;
    }
    const SkBitmap* best = nullptr;
    int best_area = 0;
    for (const SkBitmap& candidate : bitmaps) {
      if (candidate.drawsNothing() ||
          candidate.width() < kMinSeoImagePx ||
          candidate.height() < kMinSeoImagePx) {
        continue;
      }
      int area = candidate.width() * candidate.height();
      if (area > best_area) {
        best = &candidate;
        best_area = area;
      }
    }
    if (!best) {
      if (downloaded_seo_url_ == image_url) {
        downloaded_seo_url_ = GURL();
      }
      if (!has_seo_thumbnail_) {
        SchedulePageSnapshot();
      }
      return;
    }
    if (StoreBitmap(*best)) {
      has_seo_thumbnail_ = true;
      downloaded_seo_url_ = image_url;
    }
  }

  void SchedulePageSnapshot() {
    if (has_seo_thumbnail_) {
      return;
    }
    snapshot_timer_.Start(
        FROM_HERE,
        base::Milliseconds(kPageSnapshotDelayMs),
        base::BindOnce(&AppTabThumbnailTracker::CapturePageSnapshot,
                       weak_ptr_factory_.GetWeakPtr(),
                       navigation_epoch_));
  }

  void CapturePageSnapshot(uint64_t epoch) {
    if (epoch != navigation_epoch_ || has_seo_thumbnail_) {
      return;
    }
    content::WebContents* contents = web_contents();
    if (!contents) {
      return;
    }
    content::RenderWidgetHostView* view = contents->GetRenderWidgetHostView();
    if (!view || !view->IsShowing()) {
      return;
    }
    gfx::Size view_size = view->GetViewBounds().size();
    if (view_size.width() <= 0 || view_size.height() <= 0) {
      return;
    }
    int crop_w = view_size.width();
    int crop_h = view_size.height();
    double scale_w = static_cast<double>(kMaxStoredThumbWidth) / crop_w;
    double scale_h = static_cast<double>(kMaxStoredThumbHeight) / crop_h;
    double scale = std::min({1.0, scale_w, scale_h});
    int out_w = std::max(1, static_cast<int>(crop_w * scale + 0.5));
    int out_h = std::max(1, static_cast<int>(crop_h * scale + 0.5));

    scoped_refptr<base::SequencedTaskRunner> runner = task_runner_;
    base::WeakPtr<AppTabThumbnailTracker> weak_self =
        weak_ptr_factory_.GetWeakPtr();
    view->CopyFromSurface(
        gfx::Rect(0, 0, crop_w, crop_h),
        gfx::Size(out_w, out_h),
        base::TimeDelta(),
        base::BindOnce(
            [](scoped_refptr<base::SequencedTaskRunner> target_runner,
               base::WeakPtr<AppTabThumbnailTracker> self,
               uint64_t captured_epoch,
               const content::CopyFromSurfaceResult& result) {
              if (!result.has_value() || result->bitmap.drawsNothing()) {
                return;
              }
              SkBitmap bitmap = result->bitmap;
              if (target_runner &&
                  !target_runner->RunsTasksInCurrentSequence()) {
                target_runner->PostTask(
                    FROM_HERE,
                    base::BindOnce(&AppTabThumbnailTracker::OnSurfaceBitmap,
                                   self,
                                   captured_epoch,
                                   std::move(bitmap)));
                return;
              }
              if (self) {
                self->OnSurfaceBitmap(captured_epoch, std::move(bitmap));
              }
            },
            runner,
            weak_self,
            epoch));
  }

  void OnSurfaceBitmap(uint64_t epoch, SkBitmap bitmap) {
    if (epoch != navigation_epoch_ || has_seo_thumbnail_) {
      return;
    }
    StoreBitmap(bitmap);
  }

  void OnCompressedTabThumbnail(
      ThumbnailImage::CompressedThumbnailData compressed) {
    if (has_seo_thumbnail_ || !compressed || compressed->data.empty()) {
      return;
    }
    std::string_view bytes(
        reinterpret_cast<const char*>(compressed->data.data()),
        compressed->data.size());
    WriteAndPublishBytes(bytes);
  }

  bool StoreBitmap(const SkBitmap& bitmap) {
    SkBitmap scaled = ScaleDownBitmapIfNeeded(bitmap);
    std::optional<std::vector<uint8_t>> encoded =
        gfx::JPEGCodec::Encode(scaled, kThumbnailJpegQuality);
    if (!encoded || encoded->empty()) {
      return false;
    }
    std::string_view bytes(reinterpret_cast<const char*>(encoded->data()),
                           encoded->size());
    return WriteAndPublishBytes(bytes);
  }

  bool WriteAndPublishBytes(std::string_view bytes) {
    base::FilePath temp_path(thumb_path_.value() + kTempFileSuffix);
    if (!WriteBytesAtomically(temp_path, thumb_path_, bytes)) {
      return false;
    }
    ++revision_;
    AppTabsService::GetInstance().SchedulePublish();
    return true;
  }

  const int32_t tab_handle_;
  const base::FilePath thumb_path_;
  scoped_refptr<base::SequencedTaskRunner> task_runner_;
  std::unique_ptr<ThumbnailImage::Subscription> thumbnail_subscription_;
  base::OneShotTimer snapshot_timer_;
  base::OneShotTimer spa_reprobe_timer_;
  GURL committed_url_;
  GURL downloaded_seo_url_;
  GURL stale_seo_url_;
  uint64_t navigation_epoch_ = 1;
  uint64_t revision_ = 0;
  uint64_t network_bytes_ = 0;
  bool has_seo_thumbnail_ = false;
  base::WeakPtrFactory<AppTabThumbnailTracker> weak_ptr_factory_{this};
};

DEFINE_USER_DATA(AppTabsController);

AppTabsController* AppTabsController::From(BrowserWindowInterface* browser) {
  if (!AppliesTo(browser)) {
    return nullptr;
  }
  return Get(browser->GetUnownedUserDataHost());
}

const AppTabsController* AppTabsController::From(
    const BrowserWindowInterface* browser) {
  if (!AppliesTo(browser)) {
    return nullptr;
  }
  return Get(browser->GetUnownedUserDataHost());
}

bool AppTabsController::AppliesTo(const BrowserWindowInterface* browser) {
  return browser &&
         browser->GetType() == BrowserWindowInterface::Type::TYPE_NORMAL;
}

bool AppTabsController::IsOwnTabStripHidden(
    const BrowserWindowInterface* browser) {
  const AppTabsController* controller = From(browser);
  return controller && controller->own_tab_strip_hidden();
}

AppTabsController::AppTabsController(BrowserWindowInterface& browser)
    : browser_(browser),
      scoped_unowned_user_data_(browser.GetUnownedUserDataHost(), *this) {
  if (!AppliesTo(&browser)) {
    return;
  }
  window_id_ = AppTabsService::GetInstance().NextWindowId();
  window_tag_ = std::string(kWindowTagPrefix) + window_id_;
  browser.GetTabStripModel()->AddObserver(this);
  RefreshTabTrackers();
  AppTabsService::GetInstance().Register(this);
}

AppTabsController::~AppTabsController() {
  if (!window_id_.empty()) {
    if (TabStripModel* model = browser_->GetTabStripModel()) {
      model->RemoveObserver(this);
    }
    thumbnail_trackers_.clear();
    AppTabsService::GetInstance().Unregister(this);
  }
}

AppTabsController::TabThumbnailInfo AppTabsController::GetTabThumbnail(
    int32_t tab_handle) const {
  auto it = thumbnail_trackers_.find(tab_handle);
  if (it == thumbnail_trackers_.end()) {
    return {};
  }
  return it->second->info();
}

uint64_t AppTabsController::GetTabNetworkBytes(int32_t tab_handle) const {
  auto it = thumbnail_trackers_.find(tab_handle);
  if (it == thumbnail_trackers_.end()) {
    return 0;
  }
  return it->second->network_bytes();
}

void AppTabsController::EnsureWindowTag() {
  if (tagged_ || window_tag_.empty()) {
    return;
  }
  ui::BaseWindow* base_window = browser_->GetWindow();
  if (!base_window) {
    return;
  }
  aura::Window* native_window = base_window->GetNativeWindow();
  if (!native_window) {
    return;
  }
  aura::WindowTreeHostPlatform* host =
      aura::WindowTreeHostPlatform::GetHostForWindow(native_window);
  if (!host) {
    return;
  }
  ui::PlatformWindow* platform_window = host->platform_window();
  if (!platform_window) {
    return;
  }
  if (ui::WaylandToplevelExtension* extension =
          ui::GetWaylandToplevelExtension(*platform_window)) {
    extension->SetToplevelTag(window_tag_);
    tagged_ = true;
  }
}

void AppTabsController::ToggleOwnTabStrip() {
  SetOwnTabStripHidden(!own_tab_strip_hidden_);
}

void AppTabsController::SetOwnTabStripHidden(bool hidden) {
  if (own_tab_strip_hidden_ == hidden) {
    return;
  }
  own_tab_strip_hidden_ = hidden;
  LOG(INFO) << "[pid " << getpid() << "] window " << window_id_
            << " ownTabBar changed: "
            << (hidden ? "true -> false" : "false -> true");
  visibility_callbacks_.Notify();
  AppTabsService::GetInstance().SchedulePublish();
}

base::CallbackListSubscription AppTabsController::AddTabStripVisibilityCallback(
    base::RepeatingClosure callback) {
  return visibility_callbacks_.Add(std::move(callback));
}

void AppTabsController::OnTabStripModelChanged(
    TabStripModel* tab_strip_model,
    const TabStripModelChange& change,
    const TabStripSelectionChange& selection) {
  if (change.type() == TabStripModelChange::kInserted ||
      change.type() == TabStripModelChange::kRemoved ||
      change.type() == TabStripModelChange::kReplaced) {
    RefreshTabTrackers();
  }
  if (selection.active_tab_changed() && selection.new_tab) {
    auto it = thumbnail_trackers_.find(
        selection.new_tab->GetHandle().raw_value());
    if (it != thumbnail_trackers_.end()) {
      it->second->OnBecameActive();
    }
  }
  AppTabsService::GetInstance().SchedulePublish();
}

void AppTabsController::OnTabChangedAt(tabs::TabInterface* tab,
                                       TabChangeType change_type) {
  AppTabsService::GetInstance().SchedulePublish();
}

void AppTabsController::OnTabPinnedStateChanged(tabs::TabInterface* tab,
                                                int index) {
  AppTabsService::GetInstance().SchedulePublish();
}

void AppTabsController::OnSplitTabChanged(const SplitTabChange& change) {
  AppTabsService::GetInstance().SchedulePublish();
}

void AppTabsController::RefreshTabTrackers() {
  TabStripModel* model = browser_->GetTabStripModel();
  if (!model) {
    tab_ui_subscriptions_.clear();
    thumbnail_trackers_.clear();
    return;
  }
  std::set<int32_t> active_handles;
  for (int i = 0; i < model->count(); ++i) {
    tabs::TabInterface* tab = model->GetTabAtIndex(i);
    if (!tab) {
      continue;
    }
    int32_t handle = tab->GetHandle().raw_value();
    active_handles.insert(handle);
    if (!tab_ui_subscriptions_.contains(handle)) {
      if (TabUIHelper* helper = TabUIHelper::From(tab)) {
        tab_ui_subscriptions_.emplace(
            handle,
            helper->AddTabUIChangeCallback(base::BindRepeating([]() {
              AppTabsService::GetInstance().SchedulePublish();
            })));
      }
    }
    auto tracker_it = thumbnail_trackers_.find(handle);
    if (tracker_it == thumbnail_trackers_.end()) {
      thumbnail_trackers_.emplace(
          handle, std::make_unique<AppTabThumbnailTracker>(tab));
    } else {
      tracker_it->second->BindTab(tab);
    }
  }
  std::erase_if(tab_ui_subscriptions_, [&](const auto& pair) {
    return !active_handles.contains(pair.first);
  });
  std::erase_if(thumbnail_trackers_, [&](const auto& pair) {
    return !active_handles.contains(pair.first);
  });
}
