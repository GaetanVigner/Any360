// The title's window through GTK 3 on X11 (any360/host/title_window.h). GTK, GDK, Xlib-XCB and XCB are the runtime's,
// already in the process: their functions are looked up, nothing is linked, so a runtime without them costs nothing.
#include "any360/host/title_window.h"

#include <vulkan/vulkan.h>

#if !defined(_WIN32) && __has_include(<xcb/xcb.h>)
#define ANY360_TITLE_WINDOW_X11 1
#include <dlfcn.h>
#include <xcb/xcb.h>
#include <vulkan/vulkan_xcb.h>

#include <algorithm>
#include <cstdlib>
#include <vector>
#endif

namespace any360::host::rexglue {

#ifdef ANY360_TITLE_WINDOW_X11
namespace {

struct GList {
  void* data;
  GList* next;
  GList* prev;
};
using GType = size_t;

template <typename F>
bool Find(F& f, const char* name) {
  f = reinterpret_cast<F>(dlsym(RTLD_DEFAULT, name));
  return f != nullptr;
}

struct Gtk {
  GList* (*list_toplevels)() = nullptr;
  void (*list_free)(GList*) = nullptr;
  int (*is_a)(void*, GType) = nullptr;
  GType (*container_type)() = nullptr;
  GType (*drawing_area_type)() = nullptr;
  GList* (*children)(void*) = nullptr;
  int (*visible)(void*) = nullptr;
  int (*width)(void*) = nullptr;
  int (*height)(void*) = nullptr;
  void* (*gdk_window)(void*) = nullptr;
  void* (*display)(void*) = nullptr;
  GType (*x11_display_type)() = nullptr;
  unsigned long (*x11_xid)(void*) = nullptr;
  void* (*x11_xdisplay)(void*) = nullptr;
  void* (*xcb_connection)(void*) = nullptr;

  bool Load(std::string& error) {
    if (!Find(list_toplevels, "gtk_window_list_toplevels")) {
      error = "GTK 3 is not loaded";
      return false;
    }
    if (!Find(list_free, "g_list_free") || !Find(is_a, "g_type_check_instance_is_a") ||
        !Find(container_type, "gtk_container_get_type") || !Find(drawing_area_type, "gtk_drawing_area_get_type") ||
        !Find(children, "gtk_container_get_children") || !Find(visible, "gtk_widget_is_visible") ||
        !Find(width, "gtk_widget_get_allocated_width") || !Find(height, "gtk_widget_get_allocated_height") ||
        !Find(gdk_window, "gtk_widget_get_window") || !Find(display, "gtk_widget_get_display")) {
      error = "GTK 3 is loaded without the functions a window lookup needs";
      return false;
    }
    if (!Find(x11_display_type, "gdk_x11_display_get_type") || !Find(x11_xid, "gdk_x11_window_get_xid") ||
        !Find(x11_xdisplay, "gdk_x11_display_get_xdisplay")) {
      error = "GDK has no X11 backend";
      return false;
    }
    if (!Find(xcb_connection, "XGetXCBConnection")) {
      error = "Xlib-XCB (XGetXCBConnection) is not loaded";
      return false;
    }
    return true;
  }

  WindowCandidate Candidate(void* widget) const {
    return {visible(widget) != 0, uint32_t(std::max(width(widget), 0)), uint32_t(std::max(height(widget), 0))};
  }

  void DrawingAreas(void* widget, std::vector<void*>& out) const {
    if (is_a(widget, drawing_area_type())) out.push_back(widget);
    if (!is_a(widget, container_type())) return;
    GList* list = children(widget);
    for (GList* node = list; node; node = node->next) DrawingAreas(node->data, out);
    list_free(list);
  }
};

void* Largest(const Gtk& gtk, const std::vector<void*>& widgets) {
  std::vector<WindowCandidate> candidates;
  candidates.reserve(widgets.size());
  for (void* widget : widgets) candidates.push_back(gtk.Candidate(widget));
  const size_t best = LargestVisibleWindow(candidates);
  return best == kNoWindow ? nullptr : widgets[best];
}

struct Xcb {
  decltype(&xcb_get_geometry) geometry = nullptr;
  decltype(&xcb_get_geometry_reply) reply = nullptr;
  Xcb() {
    Find(geometry, "xcb_get_geometry");
    Find(reply, "xcb_get_geometry_reply");
  }
};

PFN_vkGetInstanceProcAddr InstanceProcAddr() {
  if (void* loader = dlopen("libvulkan.so.1", RTLD_NOW | RTLD_NOLOAD)) {
    auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(loader, "vkGetInstanceProcAddr"));
    dlclose(loader);
    if (get) return get;
  }
  return reinterpret_cast<PFN_vkGetInstanceProcAddr>(dlsym(RTLD_DEFAULT, "vkGetInstanceProcAddr"));
}

}  // namespace

bool FindGtkX11Window(X11Window& out, std::string& error) {
  out = {};
  Gtk gtk;
  if (!gtk.Load(error)) return false;
  GList* list = gtk.list_toplevels();
  std::vector<void*> toplevels;
  for (GList* node = list; node; node = node->next) toplevels.push_back(node->data);
  gtk.list_free(list);
  void* const toplevel = Largest(gtk, toplevels);
  if (!toplevel) {
    error = "GTK shows no window";
    return false;
  }
  std::vector<void*> areas;
  gtk.DrawingAreas(toplevel, areas);
  void* widget = Largest(gtk, areas);
  if (!widget) widget = toplevel;
  void* const display = gtk.display(widget);
  if (!display || !gtk.is_a(display, gtk.x11_display_type())) {
    error = "GTK draws on a display system other than X11";
    return false;
  }
  void* const gdk_window = gtk.gdk_window(widget);
  if (!gdk_window) {
    error = "the GTK window is not realized yet";
    return false;
  }
  out.window = uint32_t(gtk.x11_xid(gdk_window));
  out.connection = gtk.xcb_connection(gtk.x11_xdisplay(display));
  if (!out) {
    error = "the GTK window has no X11 window";
    out = {};
    return false;
  }
  return true;
}

bool X11WindowSize(const X11Window& window, uint32_t& width, uint32_t& height) {
  static const Xcb xcb;
  if (!window || !xcb.geometry || !xcb.reply) return false;
  auto* connection = static_cast<xcb_connection_t*>(window.connection);
  xcb_get_geometry_reply_t* reply = xcb.reply(connection, xcb.geometry(connection, window.window), nullptr);
  if (!reply) return false;
  width = reply->width;
  height = reply->height;
  std::free(reply);
  return true;
}

std::span<const char* const> X11SurfaceExtensions() {
  static const char* const kExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_XCB_SURFACE_EXTENSION_NAME};
  return kExtensions;
}

VkSurfaceKHR_T* CreateX11Surface(VkInstance_T* instance, const X11Window& window) {
  const PFN_vkGetInstanceProcAddr get = InstanceProcAddr();
  auto create = get ? reinterpret_cast<PFN_vkCreateXcbSurfaceKHR>(get(instance, "vkCreateXcbSurfaceKHR")) : nullptr;
  if (!create || !window) return nullptr;
  VkXcbSurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_XCB_SURFACE_CREATE_INFO_KHR};
  info.connection = static_cast<xcb_connection_t*>(window.connection);
  info.window = window.window;
  VkSurfaceKHR surface = VK_NULL_HANDLE;
  if (create(instance, &info, nullptr, &surface) != VK_SUCCESS) return nullptr;
  return surface;
}

#else

bool FindGtkX11Window(X11Window& out, std::string& error) {
  out = {};
  error = "this build has no X11 window support";
  return false;
}

bool X11WindowSize(const X11Window&, uint32_t&, uint32_t&) { return false; }

std::span<const char* const> X11SurfaceExtensions() { return {}; }

VkSurfaceKHR_T* CreateX11Surface(VkInstance_T*, const X11Window&) { return nullptr; }

#endif

}  // namespace any360::host::rexglue
