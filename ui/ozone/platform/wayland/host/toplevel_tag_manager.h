#ifndef BRAVE_UI_OZONE_PLATFORM_WAYLAND_HOST_TOPLEVEL_TAG_MANAGER_H_
#define BRAVE_UI_OZONE_PLATFORM_WAYLAND_HOST_TOPLEVEL_TAG_MANAGER_H_

#include "ui/ozone/platform/wayland/common/wayland_object.h"

namespace ui {

class ToplevelTagManager : public wl::GlobalObjectRegistrar<ToplevelTagManager> {
 public:
  static constexpr char kInterfaceName[] = "xdg_toplevel_tag_manager_v1";

  static void Instantiate(WaylandConnection* connection,
                          wl_registry* registry,
                          uint32_t name,
                          const std::string& interface,
                          uint32_t version);

  ToplevelTagManager() = delete;
};

}  // namespace ui

#endif
