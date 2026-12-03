#pragma once

#include <map>
#include <set>

#include "include/cef_render_process_handler.h"
#include "include/cef_v8.h"

class LoginFillRenderer final : public CefRenderProcessHandler {
 public:
  void OnBrowserCreated(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefDictionaryValue> extra_info) override;
  void OnBrowserDestroyed(CefRefPtr<CefBrowser> browser) override;
  void OnContextCreated(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefFrame> frame,
                        CefRefPtr<CefV8Context> context) override;
  void OnContextReleased(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefFrame> frame,
                         CefRefPtr<CefV8Context> context) override;
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source,
                                CefRefPtr<CefProcessMessage> message) override;

 private:
  struct Document {
    CefRefPtr<CefV8Context> context;
    CefRefPtr<CefV8Value> command;
    std::string token, request, address;
    bool checked = false;
  };
  std::map<int, Document> documents_;
  std::map<int, CefRefPtr<CefListValue>> user_scripts_;
  std::set<int> devtools_frontends_;
  std::uint64_t serial_ = 0;
  IMPLEMENT_REFCOUNTING(LoginFillRenderer);
};
