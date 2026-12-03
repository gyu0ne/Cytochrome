#pragma once

#include "engine/adapter.h"
#include "runtime/download_bridge.h"

#include "include/cef_browser.h"
#include "include/cef_context_menu_handler.h"
#include "include/cef_image.h"
#include "include/cef_request_context.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_panel.h"

#include <functional>
#include <memory>

namespace browser {
// Only this adapter knows CEF. Every callback sink must enqueue, never mutate Domain.
class CefEngineAdapter final : public EngineAdapter, public DownloadEngine {
 public:
  using Sink = std::function<void(EngineEvent)>;
  using Diagnostic = std::function<void(const char*, TabId, std::int64_t, int)>;
  using Probe = std::function<void(TabId, std::int64_t, const std::string&)>;
  CefEngineAdapter(CefRefPtr<CefPanel> host,
                   CefRefPtr<CefRequestContext> context,
                   ProfileId profile,
                   Sink sink,
                   Diagnostic diagnostic,
                   Probe probe);
  ~CefEngineAdapter() override;
  void submit(const EngineRequest& request) override;
  CefRefPtr<CefBrowser> browser(TabId tab, std::int64_t generation) const;
  CefRefPtr<CefBrowserView> view(TabId tab, std::int64_t generation) const;
  void layout();
  bool empty() const;
  void fail_next_creation();  // Explicit diagnostic injection, never a production policy.
  void focus(TabId tab, std::int64_t generation);
  bool toggle_fullscreen(TabId tab, std::int64_t generation);
  std::uint64_t enable_downloads(CefDownloadBridge::Sink sink);
  void download_command(const DownloadCommand& command) override;
  void shutdown_downloads();
  using PageTab = std::function<void(TabId, std::int64_t, std::int64_t, bool, const std::string&)>;
  void enable_page_tabs(PageTab ready);
  void reject_page_tab(std::int64_t token);
  using Icon = std::function<void(TabId, std::int64_t, const std::string&, CefRefPtr<CefImage>)>;
  void enable_icons(Icon icon);
  using ContextMenu =
      std::function<void(CefRefPtr<CefMenuModel>, CefRefPtr<CefRunContextMenuCallback>, CefPoint)>;
  void enable_context_menu(ContextMenu menu);
  using InspectElement = std::function<bool(CefRefPtr<CefBrowser>, CefPoint)>;
  void enable_devtools(InspectElement inspect, std::function<void(int)> closed);
  using LoginMessage = std::function<bool(TabId,
                                          std::int64_t,
                                          CefRefPtr<CefBrowser>,
                                          CefRefPtr<CefFrame>,
                                          CefRefPtr<CefProcessMessage>)>;
  struct LoginPost {
    std::string frame, address, result;
    std::uint64_t started;
    int browser;
    bool navigation, success;
    bool xhr = false;
    std::uint64_t request_order = 0, response_order = 0;
    bool headers_only = false;
  };
  using LoginResponse = std::function<void(TabId, std::int64_t, const LoginPost&)>;
  void enable_login_messages(LoginMessage reply, LoginResponse response);
  bool trusted_login_page(TabId tab, std::int64_t generation, const std::string& url) const;
  using ClosePresentation = std::function<void(TabId, std::int64_t, std::int64_t)>;
  void enable_close_presentation(ClosePresentation closing);
  void set_browser_startup_info(CefRefPtr<CefDictionaryValue> extra);
  bool set_debug_capture(TabId tab, std::int64_t generation, bool enabled);
  void enable_split_poc();  // Disposable same-host two-pane presentation only.
  void project_split_poc(const Snapshot& snapshot);
  void enable_split_layout(CefRefPtr<CefView> divider);
  void project_contents(const Snapshot& snapshot, WorkspaceId workspace = {});
  bool owns(TabId tab, std::int64_t generation) const;
  std::string transfer_eligibility(const std::vector<Tab>& tabs,
                                   const CefEngineAdapter& destination) const;
  bool transfer_views(const std::vector<Tab>& tabs,
                      CefEngineAdapter& destination,
                      int fail_after = -1,
                      bool rollback = false);

 private:
  struct State;
  class Client;
  std::shared_ptr<State> state_;
};
}  // namespace browser
