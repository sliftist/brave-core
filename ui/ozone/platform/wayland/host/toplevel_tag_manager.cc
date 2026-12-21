#include "brave/ui/ozone/platform/wayland/host/toplevel_tag_manager.h"

#include <xdg-toplevel-tag-v1-client-protocol.h>

#include <algorithm>

#include "base/check_op.h"
#include "base/logging.h"
#include "ui/ozone/platform/wayland/host/wayland_connection.h"

namespace ui {

namespace {

constexpr uint32_t kMaxVersion = 1;

}  // namespace

void ToplevelTagManager::Instantiate(WaylandConnection* connection,
                                     wl_registry* registry,
                                     uint32_t name,
                                     const std::string& interface,
                                     uint32_t version) {
  CHECK_EQ(interface, kInterfaceName);

  if (connection->toplevel_tag_manager_v1_) {
    return;
  }

  auto instance = wl::Bind<::xdg_toplevel_tag_manager_v1>(
      registry, name, std::min(version, kMaxVersion));
  if (!instance) {
    LOG(ERROR) << "Failed to bind " << kInterfaceName;
    return;
  }
  connection->toplevel_tag_manager_v1_ = std::move(instance);
}

}  // namespace ui
