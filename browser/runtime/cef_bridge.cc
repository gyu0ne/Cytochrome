#include "runtime/cef_bridge.h"

#include "core/navigation.h"
#include "include/views/cef_box_layout.h"
#include "ui/split_layout.h"

#include "include/cef_client.h"
#include "include/cef_color_ids.h"
#include "include/cef_command_line.h"
#include "include/cef_navigation_entry.h"
#include "include/cef_parser.h"
#include "include/cef_permission_handler.h"
#include "include/cef_resource_request_handler.h"
#include "include/cef_task.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_window.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <utility>

namespace browser {
namespace {
using Key = std::pair<TabId, std::int64_t>;
constexpr auto download_document = "data:text/html,";
constexpr int kOpenLinkInTab = 26501, kInspectElement = 26502;
cef_color_t view_background(CefRefPtr<CefPanel> host, bool newtab) {
  const auto color = host->GetWindow()->GetThemeColor(newtab ? CEF_ColorNewTabPageBackground
                                                           : CEF_ColorToolbar);
  return color == 0xffff0000 ? 0xffffffff : color;
}
class Task final : public CefTask {
 public:
  explicit Task(std::function<void()> work) : work_(std::move(work)) {}
  void Execute() override { work_(); }

 private:
  std::function<void()> work_;
  IMPLEMENT_REFCOUNTING(Task);
};
void owner_sequence() {
  if (!CefCurrentlyOn(TID_UI))
    throw std::logic_error("CEF adapter UI sequence violation");
}
std::string login_origin(const CefString& address) {
  CefURLParts parts;
  if (!CefParseURL(address, parts) || CefString(&parts.scheme) != "https" || !parts.host.length ||
      parts.username.length || parts.password.length)
    return {};
  return CefString(&parts.origin).ToString();
}
std::uint64_t login_post_order = 0;  // CEF IO sequence only.
class LoginRequest final : public CefResourceRequestHandler {
 public:
  using Complete = std::function<void(const CefEngineAdapter::LoginPost&)>;
  LoginRequest(CefEngineAdapter::LoginPost post, std::string origin, Complete complete)
      : post_(std::move(post)), origin_(std::move(origin)), complete_(std::move(complete)) {}
  void OnResourceRedirect(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest>,
                          CefRefPtr<CefResponse>, CefString& target) override {
    same_origin_ &= login_origin(target) == origin_;
  }
  bool OnResourceResponse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefRequest> request,
                          CefRefPtr<CefResponse> response) override {
    post_.response_order = ++login_post_order;
    if (post_.xhr)
      Publish(request, response, true, true);
    return false;
  }
  void OnResourceLoadComplete(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>,
                              CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                              URLRequestStatus status, int64_t) override {
    Publish(request, response, status == UR_SUCCESS, false);
  }

 private:
  void Publish(CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
               bool reached, bool headers_only) const {
    const int code = response ? response->GetStatus() : 0;
    const auto final_url = response ? response->GetURL() : CefString();
    auto post = post_;
    post.result = (final_url.empty() ? request->GetURL() : final_url).ToString();
    post.headers_only = headers_only;
    post.success = same_origin_ && reached && code >= 200 && code < 300 &&
                   login_origin(post.result) == origin_;
    CefPostTask(TID_UI, new Task([complete = complete_, post = std::move(post)] { complete(post); }));
  }
  CefEngineAdapter::LoginPost post_;
  const std::string origin_;
  Complete complete_;
  bool same_origin_ = true;
  IMPLEMENT_REFCOUNTING(LoginRequest);
};
class DebugRequest final : public CefResourceRequestHandler {
 public:
  DebugRequest(CefRefPtr<CefResourceRequestHandler> login, std::function<void(int)> complete)
      : login_(login), complete_(std::move(complete)) {}
  void OnResourceRedirect(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                          CefString& target) override {
    if (login_)
      login_->OnResourceRedirect(browser, frame, request, response, target);
  }
  bool OnResourceResponse(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                          CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response) override {
    return login_ && login_->OnResourceResponse(browser, frame, request, response);
  }
  void OnResourceLoadComplete(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame,
                              CefRefPtr<CefRequest> request, CefRefPtr<CefResponse> response,
                              URLRequestStatus status, int64_t bytes) override {
    if (login_)
      login_->OnResourceLoadComplete(browser, frame, request, response, status, bytes);
    const int code = response ? response->GetStatus() : 0;
    CefPostTask(TID_UI, new Task([complete = std::move(complete_), code] { complete(code); }));
  }

 private:
  CefRefPtr<CefResourceRequestHandler> login_;
  std::function<void(int)> complete_;
  IMPLEMENT_REFCOUNTING(DebugRequest);
};
}  // namespace
struct CefEngineAdapter::State : std::enable_shared_from_this<State> {
  struct Entry {
    CefRefPtr<CefBrowserView> view;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefClient> client;
    Key opener;
    bool foreground = true;
    int popup_id = 0;
    bool closing = false, destroyed = false, beforeunload = false;
    bool keep_downloads = false, waiting_for_destination = false;
    bool retaining_download = false, download_release_posted = false;
    std::int64_t request = 0;
    std::int64_t navigation_request = 0, navigation_sequence = 0;
    int navigation_error = 0, http_status = 0;
    bool stopped = false, navigation_pending = false;
    NavigationAttribution attribution;
    std::string local_document;
    bool matches_local_document(std::string_view address) const {
      return !local_document.empty() && address.substr(0, address.find('#')) == local_document;
    }
    int enable_id = 0;
    CefRefPtr<CefDevToolsMessageObserver> observer;
    CefRefPtr<CefRegistration> registration;
    CefRefPtr<CefRegistration> media_registration;
    std::optional<EngineRequest> find_active, find_pending;
    int find_engine_id = -1, find_closed_id = -1;
    std::int64_t document = 0;
    bool document_ready = false;
    CefSize preferred;
    double observed_zoom = std::numeric_limits<double>::quiet_NaN();
  };
  CefRefPtr<CefPanel> host;
  CefRefPtr<CefRequestContext> context;
  ProfileId profile;
  Sink sink;
  Diagnostic diagnostic;
  Probe probe;
  std::shared_ptr<CefDownloadBridge> downloads;
  std::map<Key, Entry> entries;
  bool fail_next = false;
  PageTab page_tab;
  Icon icon;
  ClosePresentation close_presentation;
  InspectElement inspect_element;
  std::function<void(int)> devtools_closed;
  CefRefPtr<CefDictionaryValue> browser_startup_info;
  ContextMenu context_menu;
  LoginMessage login_message;
  LoginResponse login_response;
  CefRefPtr<CefBoxLayout> split_layout;
  CefRefPtr<CefView> divider;
  bool production_layout = false;
  bool split_insets = false;
  std::int64_t next_popup = 1;

  void emit(EngineEventKind kind, Key key, std::int64_t request = 0) {
    EngineEvent event{kind, key.first, key.second, {}, {}, {}, false, false, request};
    if (entries.count(key) && entries.at(key).browser)
      event.browser_id = entries.at(key).browser->GetIdentifier();
    sink(std::move(event));
  }
  void find(Key key, const EngineRequest& request) {
    auto& entry = entries.at(key);
    if (entry.find_active) {
      entry.find_pending = request;
      return;
    }
    entry.find_pending.reset();
    entry.find_active = request;
    entry.find_engine_id = -1;
    // A coalesced A→B→A query must restart, not advance the previous A selection.
    if (!request.find_next)
      entry.browser->GetHost()->StopFinding(true);
    entry.browser->GetHost()->Find(request.find_text, request.find_forward, request.match_case,
                                   true);
  }
  void stop_find(Key key, bool clear) {
    auto& e = entries.at(key);
    e.find_closed_id = std::max(e.find_closed_id, e.find_engine_id);
    e.find_active.reset();
    e.find_pending.reset();
    e.browser->GetHost()->StopFinding(clear);
  }
  void zoom(Key key) {
    auto& e = entries.at(key);
    const double level = e.browser->GetHost()->GetZoomLevel();
    if (level == e.observed_zoom)
      return;
    e.observed_zoom = level;
    EngineEvent event{EngineEventKind::ZoomResult, key.first, key.second};
    event.browser_id = e.browser->GetIdentifier();
    event.document = e.document;
    event.zoom_level = level;
    sink(std::move(event));
  }
  void ready(Key key) {
    auto& e = entries.at(key);
    if (!e.document || e.document_ready || !e.browser || e.closing)
      return;
    e.document_ready = true;
    EngineEvent event{EngineEventKind::PageReady, key.first, key.second};
    event.browser_id = e.browser->GetIdentifier();
    event.document = e.document;
    sink(std::move(event));
  }
  void prepare(Key key) {
    auto& entry = entries.at(key);
    if (!entry.browser)
      return;  // OnAfterCreated resumes the same pending request.
    if (!entry.media_registration)
      entry.registration = entry.browser->GetHost()->AddDevToolsMessageObserver(entry.observer);
    entry.enable_id = entry.browser->GetHost()->ExecuteDevToolsMethod(0, "Page.enable", nullptr);
    if (!entry.enable_id) {
      const auto request = std::exchange(entry.request, 0);
      emit(EngineEventKind::CloseFailed, key, request);
    }
  }
  void detach(Key key) {
    owner_sequence();
    auto it = entries.find(key);
    if (it == entries.end() || !it->second.view)
      return;
    auto view = it->second.view;
    diagnostic("cef_detach_begin", key.first, key.second,
               it->second.browser ? it->second.browser->GetIdentifier() : 0);
    if (view->GetParentView())
      host->RemoveChildView(view);
    diagnostic("cef_detach_removed", key.first, key.second, 0);
    it->second.view = nullptr;
    // Release the last detached public View reference to complete Alloy teardown.
    view = nullptr;
  }
  void close(Key key, bool force = false) {
    auto it = entries.find(key);
    if (it == entries.end())
      return;
    it->second.closing = true;
    if (it->second.browser) {
      it->second.browser->GetHost()->CloseBrowser(force);
    } else {
      auto self = shared_from_this();
      CefPostTask(TID_UI, new Task([self, key] {
                    const auto found = self->entries.find(key);
                    if (found != self->entries.end() && !found->second.browser) {
                      self->detach(key);
                      self->entries.erase(key);
                      self->emit(EngineEventKind::CreationFailed, key);
                    }
                  }));
    }
  }
  void continue_close(Key key) {
    auto& entry = entries.at(key);
    if (entry.keep_downloads && downloads && downloads->active_from(key.first, key.second)) {
      // Wait for the native save dialog's result before navigating its parent Browser.
      entry.waiting_for_destination = downloads->choosing_destination_from(key.first, key.second);
      if (entry.waiting_for_destination)
        return;
      // Alloy cancels the transfer when its original Browser is destroyed.
      entry.retaining_download = true;
      entry.browser->GetMainFrame()->LoadURL(download_document);
    } else {
      entry.waiting_for_destination = false;
      entry.browser->GetHost()->CloseBrowser(false);
      diagnostic("graceful_close_started", key.first, key.second, 0);
    }
  }
  void release_download_host(Key key) {
    auto& entry = entries.at(key);
    if (!entry.retaining_download || !entry.closing || entry.download_release_posted ||
        downloads->active_from(key.first, key.second))
      return;
    entry.download_release_posted = true;
    auto self = shared_from_this();
    CefPostTask(TID_UI, new Task([self, key] {
      if (const auto it = self->entries.find(key); it != self->entries.end() && it->second.browser)
        self->close(key, true);
    }));
  }
};
class CefEngineAdapter::Client final : public CefClient,
                                       public CefFindHandler,
                                       public CefContextMenuHandler,
                                       public CefDialogHandler,
                                       public CefDownloadHandler,
                                       public CefLifeSpanHandler,
                                       public CefDisplayHandler,
                                       public CefLoadHandler,
                                       public CefRequestHandler,
                                       public CefPermissionHandler,
                                       public CefKeyboardHandler,
                                       public CefJSDialogHandler,
                                       public CefFocusHandler,
                                       public CefDevToolsMessageObserver,
                                       public CefBrowserViewDelegate {
 public:
  Client(std::weak_ptr<State> state, Key key) : state_(std::move(state)), key_(key) {}
  CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
  CefRefPtr<CefDisplayHandler> GetDisplayHandler() override { return this; }
  CefRefPtr<CefLoadHandler> GetLoadHandler() override { return this; }
  CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
  CefRefPtr<CefPermissionHandler> GetPermissionHandler() override { return this; }
  CefRefPtr<CefKeyboardHandler> GetKeyboardHandler() override { return this; }
  CefRefPtr<CefJSDialogHandler> GetJSDialogHandler() override { return this; }
  CefRefPtr<CefFocusHandler> GetFocusHandler() override { return this; }
  CefRefPtr<CefDownloadHandler> GetDownloadHandler() override { return this; }
  CefRefPtr<CefFindHandler> GetFindHandler() override { return this; }
  CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }
  bool OnRequestMediaAccessPermission(CefRefPtr<CefBrowser> browser,
                                      CefRefPtr<CefFrame> frame,
                                      const CefString& requesting_origin,
                                      uint32_t permissions,
                                      CefRefPtr<CefMediaAccessCallback> callback) override {
    constexpr uint32_t audio = CEF_MEDIA_PERMISSION_DEVICE_AUDIO_CAPTURE;
    constexpr uint32_t video = CEF_MEDIA_PERMISSION_DEVICE_VIDEO_CAPTURE;
    if (!frame || !frame->IsMain() || !permissions || (permissions & ~(audio | video)))
      return false;
    CefURLParts request, page;
    if (!CefParseURL(requesting_origin, request) || !CefParseURL(frame->GetURL(), page) ||
        !request.host.length || CefString(&request.origin) != CefString(&page.origin) ||
        (CefString(&request.scheme) != "https" && CefString(&request.scheme) != "http"))
      return false;
    const auto context = browser->GetHost()->GetRequestContext();
    const auto allowed = [&](cef_content_setting_types_t type) {
      return context->GetContentSetting(requesting_origin, requesting_origin, type) ==
             CEF_CONTENT_SETTING_VALUE_ALLOW;
    };
    // Alloy denies by default. Honor only the device permissions granted to this site.
    if (((permissions & audio) && !allowed(CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_MIC)) ||
        ((permissions & video) && !allowed(CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_CAMERA)))
      return false;
    callback->Continue(permissions);
    return true;
  }
  bool OnProcessMessageReceived(CefRefPtr<CefBrowser> browser,
                                CefRefPtr<CefFrame> frame,
                                CefProcessId source,
                                CefRefPtr<CefProcessMessage> message) override {
    const auto s = state_.lock();
    return source == PID_RENDERER && s && s->login_message && frame && frame->IsMain() &&
           s->login_message(key_.first, key_.second, browser, frame, message);
  }
  bool OnOpenURLFromTab(CefRefPtr<CefBrowser>,
                        CefRefPtr<CefFrame>,
                        const CefString& url,
                        cef_window_open_disposition_t disposition,
                        bool gesture) override {
    if (disposition != CEF_WOD_NEW_BACKGROUND_TAB && disposition != CEF_WOD_NEW_FOREGROUND_TAB &&
        disposition != CEF_WOD_NEW_WINDOW)
      return false;
    if (auto s = state_.lock(); s && s->page_tab && gesture && web_url(url.ToString())) {
      s->page_tab(key_.first, key_.second, 0, disposition != CEF_WOD_NEW_BACKGROUND_TAB,
                  url.ToString());
    }
    return true;
  }
  void OnBeforeContextMenu(CefRefPtr<CefBrowser>,
                           CefRefPtr<CefFrame> frame,
                           CefRefPtr<CefContextMenuParams> params,
                           CefRefPtr<CefMenuModel> model) override {
    const auto forward = model->GetIndexOf(MENU_ID_FORWARD);
    if (forward >= 0 && model->GetIndexOf(MENU_ID_RELOAD) < 0)
      model->InsertItemAt(forward + 1, MENU_ID_RELOAD, "새로고침");
    if (auto s = state_.lock(); s && s->page_tab && web_url(params->GetLinkUrl().ToString())) {
      model->AddSeparator();
      model->AddItem(kOpenLinkInTab, "새 탭에서 링크 열기");
    }
    if (frame && web_url(frame->GetURL().ToString())) {
      if (model->GetCount() && model->GetTypeAt(model->GetCount() - 1) != MENUITEMTYPE_SEPARATOR)
        model->AddSeparator();
      model->AddItem(kInspectElement, "검사");
    }
  }
  bool OnContextMenuCommand(CefRefPtr<CefBrowser> browser,
                            CefRefPtr<CefFrame> frame,
                            CefRefPtr<CefContextMenuParams> params,
                            int command,
                            EventFlags) override {
    if (command != kOpenLinkInTab && command != MENU_ID_VIEW_SOURCE && command != kInspectElement)
      return false;
    const auto s = state_.lock();
    if (!s)
      return true;
    const auto entry = s->entries.find(key_);
    if (entry == s->entries.end() || entry->second.closing || entry->second.request ||
        !entry->second.browser || !entry->second.browser->IsSame(browser))
      return true;
    if (command == kInspectElement) {
      const CefPoint point(params->GetXCoord(), params->GetYCoord());
      if (!s->inspect_element || !s->inspect_element(browser, point))
        browser->GetHost()->ShowDevTools({}, nullptr, {}, point);
    } else if (s->page_tab) {
      const bool source = command == MENU_ID_VIEW_SOURCE;
      auto url = source && frame ? frame->GetURL().ToString() : params->GetLinkUrl().ToString();
      if (web_url(url)) {
        if (source)
          url.insert(0, view_source_prefix);
        s->page_tab(key_.first, key_.second, 0, source, url);
      }
    }
    return true;
  }
  bool RunContextMenu(CefRefPtr<CefBrowser>,
                      CefRefPtr<CefFrame>,
                      CefRefPtr<CefContextMenuParams> params,
                      CefRefPtr<CefMenuModel> model,
                      CefRefPtr<CefRunContextMenuCallback> callback) override {
    const auto state = state_.lock();
    if (!state || !state->context_menu || !model->GetCount())
      return false;
    const auto entry = state->entries.find(key_);
    if (entry == state->entries.end() || !entry->second.view || entry->second.closing)
      return false;
    const auto view = entry->second.view;
    const auto bounds = view->GetBoundsInScreen();
    const auto inset = view->GetInsets();
    // The presenter copies the model now: CEF forbids retaining this borrowed model.
    state->context_menu(model, callback,
                        CefPoint(bounds.x + inset.left + params->GetXCoord(),
                                 bounds.y + inset.top + params->GetYCoord()));
    return true;
  }
  void OnFindResult(CefRefPtr<CefBrowser> browser,
                    int identifier,
                    int count,
                    const CefRect&,
                    int ordinal,
                    bool final) override {
    auto s = state_.lock();
    if (!s)
      return;
    auto it = s->entries.find(key_);
    if (it == s->entries.end() || !it->second.browser || !it->second.browser->IsSame(browser) ||
        it->second.closing)
      return;
    auto& e = it->second;
    if (!e.find_active || identifier <= e.find_closed_id)
      return;
    if (e.find_engine_id < 0)
      e.find_engine_id = identifier;
    if (identifier != e.find_engine_id)
      return;
    EngineEvent event{EngineEventKind::FindResult, key_.first, key_.second};
    event.browser_id = browser->GetIdentifier();
    event.page_request = e.find_active->page_request;
    event.document = e.document;
    event.find_identifier = identifier;
    event.find_count = std::max(0, count);
    event.find_ordinal = std::max(0, ordinal);
    event.find_final = final;
    s->sink(std::move(event));
    if (final) {
      e.find_closed_id = identifier;
      e.find_active.reset();
      if (e.find_pending && !e.request) {
        const auto pending = *e.find_pending;
        s->find(key_, pending);
      }
    }
  }
  CefRefPtr<CefDialogHandler> GetDialogHandler() override { return this; }
  bool OnFileDialog(CefRefPtr<CefBrowser>,
                    FileDialogMode mode,
                    const CefString&,
                    const CefString&,
                    const std::vector<CefString>&,
                    const std::vector<CefString>&,
                    const std::vector<CefString>&,
                    CefRefPtr<CefFileDialogCallback> callback) override {
    const auto command = CefCommandLine::GetGlobalCommandLine();
    if (!command->HasSwitch("download-lifetime-test") ||
        command->GetSwitchValue("download-lifetime-test") == "manual")
      return false;
    const std::filesystem::path directory(
        command->GetSwitchValue("download-test-directory").ToWString());
    static unsigned next = 0;
    const auto path = directory / ("file-" + std::to_string(++next) + ".bin");
    // The disposable bootstrap validates this fresh, owned output directory.
    if (mode != FILE_DIALOG_SAVE || std::filesystem::exists(path))
      callback->Cancel();
    else
      callback->Continue({CefString(path.wstring())});
    return true;
  }
  bool CanDownload(CefRefPtr<CefBrowser> browser, const CefString&, const CefString&) override {
    auto state = state_.lock();
    if (!state || !state->downloads)
      return false;
    const auto it = state->entries.find(key_);
    state->diagnostic("download_can_download", key_.first, key_.second, browser->GetIdentifier());
    return it != state->entries.end() && !it->second.closing && !it->second.retaining_download &&
           it->second.browser &&
           it->second.browser->IsSame(browser) && state->downloads->can_download();
  }
  bool OnBeforeDownload(CefRefPtr<CefBrowser> browser,
                        CefRefPtr<CefDownloadItem> item,
                        const CefString& name,
                        CefRefPtr<CefBeforeDownloadCallback> callback) override {
    auto state = state_.lock();
    if (!state || !state->downloads)
      return false;
    state->diagnostic("download_before", key_.first, key_.second, browser->GetIdentifier());
    const auto it = state->entries.find(key_);
    if (it == state->entries.end() || it->second.closing || it->second.retaining_download ||
        !it->second.browser ||
        !it->second.browser->IsSame(browser))
      return false;
    return state->downloads->before(browser, key_.first, key_.second, item, name, callback);
  }
  void OnDownloadUpdated(CefRefPtr<CefBrowser> browser,
                         CefRefPtr<CefDownloadItem> item,
                         CefRefPtr<CefDownloadItemCallback> callback) override {
    auto state = state_.lock();
    if (state && state->downloads) {
      state->diagnostic("download_updated_callback", key_.first, key_.second,
                        browser->GetIdentifier());
      const auto it = state->entries.find(key_);
      if (it != state->entries.end() && it->second.browser && it->second.browser->IsSame(browser)) {
        state->downloads->update(browser, key_.first, key_.second, item, callback);
        state->release_download_host(key_);
      }
    }
  }
  bool OnSetFocus(CefRefPtr<CefBrowser>, FocusSource source) override {
    if (auto state = state_.lock()) {
      state->diagnostic("cef_focus_requested", key_.first, key_.second, static_cast<int>(source));
    }
    return false;
  }
  void OnGotFocus(CefRefPtr<CefBrowser> browser) override {
    if (auto state = state_.lock()) {
      state->diagnostic("cef_content_focused", key_.first, key_.second, browser->GetIdentifier());
      const auto entry = state->entries.find(key_);
      if (entry == state->entries.end() || entry->second.closing || !entry->second.view)
        return;
      const auto view = entry->second.view;
      const auto window = view->GetWindow();
      if (!window || !window->IsActive() || !window->IsEnabled() || !view->IsDrawn() ||
          !view->HasFocus())
        return;
      EngineEvent event{EngineEventKind::ContentFocused, key_.first, key_.second};
      event.browser_id = browser->GetIdentifier();
      event.focus_time = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::system_clock::now().time_since_epoch())
                             .count();
      state->sink(std::move(event));
    }
  }
  cef_runtime_style_t GetBrowserRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    auto state = state_.lock();
    if (state && state->production_layout) {
      const auto entry = state->entries.find(key_);
      if (entry != state->entries.end() && entry->second.preferred.width > 0)
        return entry->second.preferred;
      const auto size = view->GetSize();
      return CefSize(std::max(1, size.width), std::max(1, size.height));
    }
    return state && state->split_layout ? CefSize(1, 1) : CefSize();
  }
  void OnAfterCreated(CefRefPtr<CefBrowser> browser) override {
    auto state = state_.lock();
    if (!state)
      return;
    const auto found = state->entries.find(key_);
    if (found == state->entries.end()) {
      browser->GetHost()->CloseBrowser(true);
      return;
    }
    auto& entry = found->second;
    entry.browser = browser;
    entry.observer = this;
    // Alloy's audio capture mutes the source, so observe player state through DevTools.
    entry.media_registration = browser->GetHost()->AddDevToolsMessageObserver(this);
    if (entry.media_registration)
      browser->GetHost()->ExecuteDevToolsMethod(0, "Media.enable", nullptr);
    state->diagnostic("cef_created", key_.first, key_.second, browser->GetIdentifier());
    state->emit(EngineEventKind::Created, key_);
    if (entry.request)
      state->prepare(key_);
    else if (entry.closing)
      state->close(key_);
  }
  bool OnBeforeUnloadDialog(CefRefPtr<CefBrowser>,
                            const CefString&,
                            bool,
                            CefRefPtr<CefJSDialogCallback>) override {
    if (auto state = state_.lock(); state && state->entries.count(key_)) {
      auto& entry = state->entries.at(key_);
      if (entry.request)
        entry.beforeunload = true;
      state->diagnostic("default_beforeunload_requested", key_.first, key_.second, 0);
    }
    return false;  // Chromium/CEF owns both eligibility and the unmodified default dialog.
  }
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser> browser,
                              int id,
                              bool success,
                              const void*,
                              size_t) override {
    if (auto state = state_.lock()) {
      auto it = state->entries.find(key_);
      if (it == state->entries.end() || id != it->second.enable_id || !it->second.request)
        return;
      auto& entry = it->second;
      entry.enable_id = 0;
      if (success) {
        state->diagnostic("close_observer_ready", key_.first, key_.second, 0);
        state->continue_close(key_);
      } else {
        const auto request = std::exchange(entry.request, 0);
        state->emit(EngineEventKind::CloseFailed, key_, request);
      }
    }
  }
  void OnDevToolsEvent(CefRefPtr<CefBrowser> browser,
                       const CefString& method,
                       const void* params,
                       size_t size) override {
    if (method == "Media.playerEventsAdded") {
      ObserveMediaPlayback(browser, params, size);
      return;
    }
    if (method != "Page.javascriptDialogClosed" || size > 4096)
      return;
    auto state = state_.lock();
    if (!state)
      return;
    auto it = state->entries.find(key_);
    if (it == state->entries.end() || !it->second.request || !it->second.beforeunload)
      return;
    const auto json = CefParseJSON(CefString(std::string(static_cast<const char*>(params), size)),
                                   JSON_PARSER_RFC);
    if (!json || json->GetType() != VTYPE_DICTIONARY ||
        json->GetDictionary()->GetType("result") != VTYPE_BOOL)
      return;
    const bool accepted = json->GetDictionary()->GetBool("result");
    state->diagnostic("default_beforeunload_result", key_.first, key_.second, accepted ? 1 : 0);
    if (!accepted && !it->second.closing) {
      const auto request = std::exchange(it->second.request, 0);
      it->second.beforeunload = false;
      it->second.retaining_download = false;
      state->emit(EngineEventKind::CloseCancelled, key_, request);
      if (!it->second.find_active && it->second.find_pending) {
        const auto pending = *it->second.find_pending;
        state->find(key_, pending);
      }
      CefPostTask(
          TID_UI, new Task([state, key = key_, browser] {
            const auto found = state->entries.find(key);
            if (found != state->entries.end() && !found->second.request && !found->second.closing) {
              browser->GetHost()->ExecuteDevToolsMethod(0, "Page.disable", nullptr);
              found->second.registration = nullptr;
            }
          }));
    }
  }
  bool DoClose(CefRefPtr<CefBrowser> browser) override {
    if (auto state = state_.lock(); state && state->entries.count(key_)) {
      if (state->devtools_closed)
        state->devtools_closed(browser->GetIdentifier());
      state->diagnostic("cef_do_close", key_.first, key_.second, browser->GetIdentifier());
      state->entries.at(key_).closing = true;
      const auto request = state->entries.at(key_).request;
      // Queue successor presentation before the existing detach task, after close approval.
      if (request && state->close_presentation)
        state->close_presentation(key_.first, key_.second, request);
      CefPostTask(TID_UI, new Task([state, key = key_] { state->detach(key); }));
    }
    return true;  // A tab close must not send WM_CLOSE to the whole shared Window.
  }
  void OnBrowserDestroyed(CefRefPtr<CefBrowserView>, CefRefPtr<CefBrowser>) override {
    if (auto state = state_.lock()) {
      state->diagnostic("cef_view_browser_destroyed", key_.first, key_.second, 0);
      auto it = state->entries.find(key_);
      if (it != state->entries.end()) {
        it->second.browser = nullptr;
        it->second.destroyed = true;
      }
    }
  }
  void OnBeforeClose(CefRefPtr<CefBrowser> browser) override {
    if (auto state = state_.lock(); state && state->entries.count(key_)) {
      if (state->devtools_closed)
        state->devtools_closed(browser->GetIdentifier());
      std::vector<Key> children;
      for (const auto& [key, entry] : state->entries)
        if (!key.first && entry.opener == key_)
          children.push_back(key);
      for (const auto& key : children) {
        if (state->entries.at(key).browser)
          state->close(key, true);
        else
          state->entries.erase(key);
      }
      state->diagnostic("cef_closed", key_.first, key_.second, browser->GetIdentifier());
      if (state->downloads)
        state->downloads->source_closed(key_.first, key_.second);
      auto& entry = state->entries.at(key_);
      if (!entry.retaining_download || entry.request) {
        EngineEvent closed{EngineEventKind::Closed, key_.first, key_.second};
        closed.browser_id = browser->GetIdentifier();
        closed.close_request = entry.request;
        state->sink(std::move(closed));
      }
      entry.browser = nullptr;
      CefPostTask(TID_UI, new Task([state, key = key_] {
                    state->detach(key);
                    state->entries.erase(key);
                  }));
    }
  }
  void OnRenderProcessTerminated(CefRefPtr<CefBrowser>,
                                 TerminationStatus,
                                 int,
                                 const CefString&) override {
    if (auto state = state_.lock()) {
      state->diagnostic("cef_renderer_crashed", key_.first, key_.second, 0);
      if (CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("download-lifetime-test") ==
          "crash-only") {
        state->diagnostic("renderer_only_no_retirement_control", key_.first, key_.second, 0);
        return;  // Diagnostic differential only; normal crash recovery is unchanged.
      }
      const auto it = state->entries.find(key_);
      if (it == state->entries.end() || (it->second.retaining_download && it->second.closing))
        return;
      const bool pending_close = std::exchange(it->second.request, 0) != 0;
      it->second.retaining_download = false;
      it->second.waiting_for_destination = false;
      state->emit(EngineEventKind::Crashed, key_);
      CefPostTask(TID_UI, new Task([state, key = key_, pending_close] {
                    const auto entry = state->entries.find(key);
                    if (entry == state->entries.end())
                      return;  // A prior close continuation already retired this generation.
                    // Force first marks Alloy ACCEPTED and suppresses the detached View's
                    // destructor continuation. Retire only this crashed pending generation.
                    if (pending_close) {
                      state->diagnostic("crashed_pending_view_release", key.first, key.second, 0);
                      entry->second.closing = true;
                      state->detach(key);
                    } else {
                      state->close(key, true);
                    }
                  }));
    }
  }
  void OnAddressChange(CefRefPtr<CefBrowser> browser,
                       CefRefPtr<CefFrame> frame,
                       const CefString& url) override {
    // A same-document commit can occur between loading=true/false without OnLoadStart.
    // The callback address is authoritative even if the Frame wrapper still has its old URL.
    if (frame->IsMain())
      metadata(browser, true, false, url.ToString());
  }
  void OnTitleChange(CefRefPtr<CefBrowser> browser, const CefString& title) override {
    title_ = title.ToString();
    metadata(browser, browser->GetMainFrame() &&
                          browser->GetMainFrame()->GetURL().ToString() == committed_url_);
  }
  class IconResult final : public CefDownloadImageCallback {
   public:
    IconResult(CefRefPtr<Client> client, Key key, std::int64_t document)
        : client_(client), key_(key), document_(document) {}
    void OnDownloadImageFinished(const CefString& url,
                                 int status,
                                 CefRefPtr<CefImage> image) override {
      if (auto s = client_->state_.lock();
          s && s->icon && key_.first && s->entries.count(key_) && !s->entries.at(key_).closing &&
          s->entries.at(key_).document == document_ && status >= 200 && status < 400 && image &&
          image->GetWidth() <= 64 && image->GetHeight() <= 64)
        s->icon(key_.first, key_.second, url.ToString(), image);
    }

   private:
    CefRefPtr<Client> client_;
    Key key_;
    std::int64_t document_;
    IMPLEMENT_REFCOUNTING(IconResult);
  };
  void OnFaviconURLChange(CefRefPtr<CefBrowser> browser,
                          const std::vector<CefString>& urls) override {
    const auto previous = favicon_;
    favicon_ = urls.empty() ? "" : urls.front().ToString();
    metadata(browser, browser->GetMainFrame() &&
                          browser->GetMainFrame()->GetURL().ToString() == committed_url_);
    if (auto s = state_.lock(); s && s->icon && key_.first && previous != favicon_ &&
                                web_url(favicon_) && s->entries.count(key_))
      browser->GetHost()->DownloadImage(favicon_, true, 16, false,
                                        new IconResult(this, key_, s->entries.at(key_).document));
  }
  void OnLoadingStateChange(CefRefPtr<CefBrowser> browser,
                            bool loading,
                            bool back,
                            bool forward) override {
    loading_ = loading;
    back_ = back;
    forward_ = forward;
    if (!loading) {
      if (auto s = state_.lock()) {
        const auto it = s->entries.find(key_);
        if (it != s->entries.end() && it->second.browser && it->second.browser->IsSame(browser) &&
            browser->GetMainFrame() &&
            browser->GetMainFrame()->GetURL().ToString() == committed_url_) {
          it->second.navigation_pending = false;
          s->ready(key_);
        }
      }
    }
    metadata(browser);
  }
  bool OnBeforeBrowse(CefRefPtr<CefBrowser> browser,
                      CefRefPtr<CefFrame> frame,
                      CefRefPtr<CefRequest> request,
                      bool,
                      bool redirect) override {
    if (!frame->IsMain())
      return false;
    const auto url = request->GetURL().ToString();
    bool selected_file = false;
    if (auto s = state_.lock()) {
      const auto it = s->entries.find(key_);
      if (it != s->entries.end()) {
        if (it->second.retaining_download)
          return it->second.closing || url != download_document;
        // Only the document explicitly opened in this tab can be revisited or reloaded.
        selected_file = it->second.matches_local_document(url);
      }
    }
    if (!selected_file && !web_url(url) && url != "about:blank" && !internal_page(url) &&
        !view_source_url(url))
      return true;
    if (redirect && login_navigation_) {
      login_navigation_->success &= login_origin(url) == login_origin(login_navigation_->address);
    } else if (!redirect) {
      login_navigation_.reset();
      const auto origin = login_origin(url);
      if (request->GetMethod() == "POST" && !origin.empty() && origin == login_origin(frame->GetURL()))
        login_navigation_ = LoginPost{frame->GetIdentifier().ToString(), url, {}, GetTickCount64(),
                                      browser->GetIdentifier(), true, true};
    }
    pending_url_ = url;
    if (auto state = state_.lock()) {
      auto it = state->entries.find(key_);
      if (it != state->entries.end() && it->second.browser && it->second.browser->IsSame(browser)) {
        it->second.navigation_error = it->second.http_status = 0;
        it->second.stopped = false;
      }
    }
    return false;
  }
  CefRefPtr<CefResourceRequestHandler> GetResourceRequestHandler(
      CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
      bool navigation, bool download, const CefString& initiator, bool&) override {
    auto login = ObserveLoginRequest(browser, frame, request, navigation, download, initiator);
    const auto attempt = debug_capture_.load();
    if (!(attempt & 1) || !frame || !frame->IsMain() || !web_url(request->GetURL().ToString()))
      return login;
    CefRefPtr<Client> self = this;
    return new DebugRequest(login, [self, attempt](int status) {
      if (self->debug_capture_.load() != attempt)
        return;
      if (auto state = self->state_.lock())
        state->diagnostic("debug_http_response", self->key_.first, self->key_.second, status);
    });
  }
  CefRefPtr<CefResourceRequestHandler> ObserveLoginRequest(
      CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
      bool navigation, bool download, const CefString& initiator) {
    if (!browser || !frame || !frame->IsMain() || navigation || download || request->GetMethod() != "POST")
      return nullptr;
    const auto address = request->GetURL();
    auto origin = login_origin(initiator);
    const bool xhr = request->GetResourceType() == RT_XHR;
    if (origin.empty() || (!xhr && origin != login_origin(address)))
      return nullptr;
    CefRefPtr<Client> self = this;
    return new LoginRequest(
        {frame->GetIdentifier().ToString(), address.ToString(), {}, GetTickCount64(),
         browser->GetIdentifier(), navigation, false, xhr, ++login_post_order},
        std::move(origin), [self](const LoginPost& post) {
          if (auto s = self->state_.lock(); s && s->login_response)
            s->login_response(self->key_.first, self->key_.second, post);
        });
  }
  void OnLoadStart(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   TransitionType) override {
    if (!frame->IsMain())
      return;
    if (auto s = state_.lock()) {
      const auto it = s->entries.find(key_);
      if (it == s->entries.end() || !it->second.browser || !it->second.browser->IsSame(browser) ||
          it->second.destroyed || it->second.closing)
        return;
      auto& e = it->second;
      if (e.retaining_download && frame->GetURL() == download_document) {
        if (s->devtools_closed)
          s->devtools_closed(browser->GetIdentifier());
        const auto request = std::exchange(e.request, 0);
        e.closing = true;
        if (s->close_presentation)
          s->close_presentation(key_.first, key_.second, request);
        EngineEvent closed{EngineEventKind::Closed, key_.first, key_.second};
        closed.close_request = request;
        closed.browser_id = browser->GetIdentifier();
        closed.download_retained = true;
        s->diagnostic("download_host_retained", key_.first, key_.second, closed.browser_id);
        s->sink(std::move(closed));
        CefPostTask(TID_UI, new Task([s, key = key_] {
          const auto it = s->entries.find(key);
          if (it != s->entries.end() && it->second.retaining_download && it->second.browser &&
              it->second.view) {
            auto& entry = it->second;
            entry.view->SetVisible(false);
            entry.browser->GetHost()->ExecuteDevToolsMethod(0, "Page.resetNavigationHistory",
                                                              nullptr);
            entry.registration = nullptr;
          }
        }));
        s->release_download_host(key_);
        return;
      }
      s->stop_find(key_, true);
      e.document_ready = false;
      e.observed_zoom = std::numeric_limits<double>::quiet_NaN();
      EngineEvent event{EngineEventKind::PageDocument, key_.first, key_.second};
      event.browser_id = browser->GetIdentifier();
      event.document = ++e.document;
      s->sink(std::move(event));
    }
    title_.clear();
    favicon_.clear();
    playing_media_.clear();
    audible_ = false;
    visit_pending_ = true;
    metadata(browser, true);  // The public contract explicitly says committed.
  }
  void OnLoadEnd(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame, int status) override {
    if (!frame->IsMain() || frame->GetURL().ToString() != committed_url_)
      return;
    if (auto state = state_.lock()) {
      if (auto login = std::exchange(login_navigation_, {}); login && state->login_response) {
        login->result = frame->GetURL().ToString();
        login->success &= status >= 200 && status < 300 &&
                          login_origin(login->result) == login_origin(login->address);
        state->login_response(key_.first, key_.second, *login);
      }
      auto it = state->entries.find(key_);
      if (it != state->entries.end()) {
        it->second.navigation_pending = false;
        state->ready(key_);
        // Aborted loads can report a negative net error here, not an HTTP status.
        it->second.http_status = status >= 100 && status <= 599 ? status : 0;
        state->diagnostic("cef_main_load_end", key_.first, key_.second, status);
      }
    }
    const bool completed = std::exchange(visit_pending_, false);
    metadata(browser, true, completed);
  }
  void OnLoadError(CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame,
                   ErrorCode error,
                   const CefString&,
                   const CefString& failed_url) override {
    if (!frame->IsMain())
      return;
    if (auto state = state_.lock()) {
      auto it = state->entries.find(key_);
      if (it != state->entries.end() && it->second.retaining_download &&
          it->second.request && failed_url == download_document && error != ERR_ABORTED) {
        it->second.retaining_download = false;
        state->emit(EngineEventKind::CloseFailed, key_, std::exchange(it->second.request, 0));
        return;
      }
      if (it == state->entries.end() || failed_url.ToString() != pending_url_)
        return;  // A superseded URL's failure cannot overwrite the current state.
      if (error == ERR_ABORTED && !it->second.stopped)
        return;  // Supersession/download/beforeunload abort is not successful loading.
      if (it->second.attribution.uncertain(failed_url.ToString())) {
        it->second.navigation_error = 0;
        state->diagnostic("cef_navigation_error_ambiguous", key_.first, key_.second, 0);
      } else
        it->second.navigation_error = static_cast<int>(error);
      metadata(browser);
    }
  }
  bool OnConsoleMessage(CefRefPtr<CefBrowser>,
                        cef_log_severity_t severity,
                        const CefString& message,
                        const CefString&,
                        int) override {
    if (debug_capture_.load() & 1)
      if (auto state = state_.lock())
        state->diagnostic("debug_console_level", key_.first, key_.second, static_cast<int>(severity));
    // Fixture exports only counts/booleans, never user input or cookie contents.
    if (message.ToString().starts_with("P1_PROBE ")) {
      if (auto state = state_.lock())
        state->probe(key_.first, key_.second, message.ToString().substr(9));
    }
    return false;
  }
  bool OnBeforePopup(CefRefPtr<CefBrowser> browser,
                     CefRefPtr<CefFrame>,
                     int popup_id,
                     const CefString& url,
                     const CefString&,
                     cef_window_open_disposition_t disposition,
                     bool gesture,
                     const CefPopupFeatures&,
                     CefWindowInfo&,
                     CefRefPtr<CefClient>& client,
                     CefBrowserSettings&,
                     CefRefPtr<CefDictionaryValue>& extra_info,
                     bool*) override {
    auto s = state_.lock();
    if (!s || !s->page_tab || !key_.first || !gesture ||
        (!url.empty() && url != "about:blank" && !web_url(url.ToString())))
      return true;
    const auto it = s->entries.find(key_);
    if (it == s->entries.end() || it->second.closing || it->second.request || !it->second.browser ||
        !it->second.browser->IsSame(browser))
      return true;
    const auto pending = std::count_if(s->entries.begin(), s->entries.end(),
                                       [](const auto& pair) { return !pair.first.first; });
    if (pending >= 8)
      return true;
    if (s->browser_startup_info)
      extra_info = s->browser_startup_info->Copy(false);
    // Temporary adapter identity only; never reaches Domain or an untracked Window.
    const Key key{TabId{-s->next_popup++}, 1};
    auto& entry = s->entries[key];
    entry.opener = key_;
    entry.popup_id = popup_id;
    entry.foreground = disposition != CEF_WOD_NEW_BACKGROUND_TAB;
    entry.client = new Client(s, key);
    client = entry.client;
    s->diagnostic("cef_popup_pending", key_.first, key_.second, popup_id);
    return false;  // CEF retains the real request, opener and RequestContext.
  }
  CefRefPtr<CefBrowserViewDelegate> GetDelegateForPopupBrowserView(CefRefPtr<CefBrowserView>,
                                                                   const CefBrowserSettings&,
                                                                   CefRefPtr<CefClient> client,
                                                                   bool is_devtools) override {
    return is_devtools ? nullptr : static_cast<Client*>(client.get());
  }
  bool OnPopupBrowserViewCreated(CefRefPtr<CefBrowserView>,
                                 CefRefPtr<CefBrowserView> view,
                                 bool is_devtools) override {
    if (is_devtools)
      return false;
    auto s = state_.lock();
    if (!s)
      return true;
    const auto browser = view->GetBrowser();
    for (auto& [key, entry] : s->entries) {
      if (key.first || entry.client.get() != browser->GetHost()->GetClient().get())
        continue;
      entry.browser = browser;
      entry.view = view;
      view->SetVisible(false);
      s->host->AddChildView(view);
      s->diagnostic("cef_popup_view_attached", key.first, key.second, browser->GetIdentifier());
      const auto source = entry.opener;
      const auto foreground = entry.foreground;
      CefPostTask(TID_UI, new Task([s, key, source, foreground] {
                    if (s->entries.count(key) && s->page_tab)
                      s->page_tab(source.first, source.second, -key.first.value, foreground,
                                  "about:blank");
                    else
                      s->close(key, true);
                  }));
      return true;
    }
    browser->GetHost()->CloseBrowser(true);
    return true;
  }
  void OnBeforeDevToolsPopup(CefRefPtr<CefBrowser>, CefWindowInfo&, CefRefPtr<CefClient>& client,
                             CefBrowserSettings&, CefRefPtr<CefDictionaryValue>& extra_info,
                             bool* use_default_window) override {
    // Keep the Chromium frontend outside the Alloy tab's window and lifecycle callbacks.
    client = nullptr;
    extra_info = nullptr;
    *use_default_window = true;
  }
  void OnBeforePopupAborted(CefRefPtr<CefBrowser>, int popup_id) override {
    if (auto s = state_.lock())
      for (auto it = s->entries.begin(); it != s->entries.end(); ++it)
        if (!it->first.first && it->second.opener == key_ && it->second.popup_id == popup_id) {
          s->entries.erase(it);
          break;
        }
  }
  void Bind(Key key) { key_ = key; }
  void SetDebugCapture(bool enabled) {
    if (static_cast<bool>(debug_capture_.load() & 1) != enabled)
      ++debug_capture_;
  }
  void Rebind(std::shared_ptr<State> state) {
    SetDebugCapture(false);
    state_ = state;
  }
  void ReplayMetadata() {
    if (auto s = state_.lock()) {
      auto& e = s->entries.at(key_);
      if (e.document) {
        EngineEvent event{EngineEventKind::PageDocument, key_.first, key_.second};
        event.browser_id = e.browser->GetIdentifier();
        event.document = e.document;
        s->sink(std::move(event));
      }
      metadata(e.browser, true);
      if (!e.browser->IsLoading()) {
        e.document_ready = false;
        s->ready(key_);
      }
    }
  }
  void OnFullscreenModeChange(CefRefPtr<CefBrowser>, bool fullscreen) override {
    if (auto state = state_.lock())
      if (auto window = state->host->GetWindow())
        window->SetFullscreen(fullscreen);
  }
  bool OnPreKeyEvent(CefRefPtr<CefBrowser> browser,
                     const CefKeyEvent& event,
                     CefEventHandle,
                     bool*) override {
    if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == 27 &&
        browser->GetHost()->IsFullscreen()) {
      browser->GetHost()->ExitFullscreen(true);
      return true;
    }
    return false;
  }

 private:
  void ObserveMediaPlayback(CefRefPtr<CefBrowser> browser, const void* params, std::size_t size) {
    if (!params || size > 256 * 1024)
      return;
    const auto json = CefParseJSON(std::string(static_cast<const char*>(params), size),
                                   JSON_PARSER_RFC);
    if (!json || json->GetType() != VTYPE_DICTIONARY)
      return;
    const auto payload = json->GetDictionary();
    const auto id = payload->GetString("playerId").ToString();
    const auto events = payload->GetList("events");
    if (id.empty() || !events)
      return;
    double latest = -1, seek = -1;
    std::string latest_state;
    for (std::size_t i = 0; i < events->GetSize(); ++i) {
      const auto item = events->GetDictionary(i);
      if (!item)
        continue;
      const auto event = CefParseJSON(item->GetString("value"), JSON_PARSER_RFC);
      if (!event || event->GetType() != VTYPE_DICTIONARY)
        continue;
      const auto type = event->GetDictionary()->GetString("event").ToString();
      const double time = item->GetDouble("timestamp");
      if (type == "kSeek")
        seek = std::max(seek, time);
      if (time >= latest && (type == "kPlay" || type == "kPause" || type == "kEnded" ||
                             type == "kWebMediaPlayerDestroyed")) {
        latest = time;
        latest_state = type;
      }
    }
    if (latest_state == "kPlay")
      playing_media_.insert(id);
    // A looping player reports an end and immediately seeks back in the same batch.
    else if (!latest_state.empty() &&
             !(latest_state == "kEnded" && seek >= latest && seek - latest < .25))
      playing_media_.erase(id);
    if (audible_ != !playing_media_.empty()) {
      audible_ = !playing_media_.empty();
      metadata(browser);
    }
  }
  void metadata(CefRefPtr<CefBrowser> browser,
                bool committed = false,
                bool completed = false,
                const std::string& address = {}) {
    if (auto state = state_.lock()) {
      const auto entry = state->entries.find(key_);
      if (entry == state->entries.end() || entry->second.destroyed || entry->second.closing ||
          !entry->second.browser || !entry->second.browser->IsSame(browser))
        return;
      auto frame = browser->GetMainFrame();
      if (!frame)
        return;
      auto url = address.empty() ? frame->GetURL().ToString() : address;
      if (const auto navigation = browser->GetHost()->GetVisibleNavigationEntry();
          navigation && navigation->GetURL().ToString() == url) {
        if (auto display = navigation->GetDisplayURL().ToString(); view_source_url(display))
          url = std::move(display);
      }
      auto& e = entry->second;
      const bool uncertain = e.attribution.uncertain(url) || e.attribution.uncertain(pending_url_);
      const bool local_document = e.matches_local_document(url);
      committed = committed && !uncertain &&
                  (web_url(url) || url == "about:blank" || internal_page(url) ||
                   view_source_url(url) || local_document) &&
                  !e.navigation_error;
      // Pinned DidFinishNavigation calls OnLoadStart before OnAddressChange for
      // new documents. A ready document without that start is an address-only visit.
      completed |= !address.empty() && committed && url != committed_url_ && e.document_ready &&
                   !visit_pending_;
      if (committed)
        committed_url_ = url;
      if (!address.empty())
        state->diagnostic("cef_main_address_changed", key_.first, key_.second, committed ? 1 : 0);
      const auto title = local_document
          ? CefURIDecode(e.local_document.substr(e.local_document.find_last_of('/') + 1), true,
                         static_cast<cef_uri_unescape_rule_t>(
                             UU_NORMAL | UU_SPACES | UU_URL_SPECIAL_CHARS_EXCEPT_PATH_SEPARATORS))
                .ToString()
          : title_;
      EngineEvent event{EngineEventKind::Navigation,
                        key_.first,
                        key_.second,
                        url,
                        title,
                        favicon_,
                        loading_,
                        audible_};
      // shortcut: ambiguous same-URL callbacks stay uncertain until runtime retirement; no loader
      // ID.
      event.navigation_request = e.navigation_request;
      event.navigation_sequence = ++e.navigation_sequence;
      event.committed = committed;
      event.can_go_back = back_;
      event.can_go_forward = forward_;
      event.navigation_error = uncertain ? 0 : e.navigation_error;
      event.navigation_uncertain = uncertain;
      event.http_status = uncertain ? 0 : e.http_status;
      event.visit_completed = completed && committed && !e.stopped && !e.navigation_error &&
                              event.http_status >= 200 && event.http_status < 400;
      state->sink(std::move(event));
    }
  }
  std::weak_ptr<State> state_;
  std::atomic<std::uint64_t> debug_capture_{0};
  std::optional<LoginPost> login_navigation_;
  Key key_;
  bool visit_pending_ = false;
  std::string title_, favicon_, committed_url_, pending_url_;
  bool back_ = false, forward_ = false;
  bool loading_ = false, audible_ = false;
  std::set<std::string> playing_media_;
  IMPLEMENT_REFCOUNTING(Client);
};
CefEngineAdapter::CefEngineAdapter(CefRefPtr<CefPanel> host,
                                   CefRefPtr<CefRequestContext> context,
                                   ProfileId profile,
                                   Sink sink,
                                   Diagnostic diagnostic,
                                   Probe probe)
    : state_(std::make_shared<State>()) {
  owner_sequence();
  state_->host = host;
  state_->context = context;
  state_->profile = profile;
  state_->sink = [sink = std::move(sink)](EngineEvent event) {
    if (event.tab)
      sink(std::move(event));
  };
  state_->diagnostic = std::move(diagnostic);
  state_->probe = std::move(probe);
}
CefEngineAdapter::~CefEngineAdapter() = default;
bool CefEngineAdapter::owns(TabId tab, std::int64_t generation) const {
  owner_sequence();
  return state_->entries.count({tab, generation}) != 0;
}
std::string CefEngineAdapter::transfer_eligibility(const std::vector<Tab>& tabs,
                                                   const CefEngineAdapter& destination) const {
  owner_sequence();
  if (state_->profile != destination.state_->profile ||
      !state_->context->IsSame(destination.state_->context))
    return "Tabs can only move between windows in the same profile";
  for (const auto* s : {state_.get(), destination.state_.get()})
    for (const auto& [key, entry] : s->entries)
      if (!key.first || entry.request || entry.closing)
        return "Wait for the current popup or close operation";
  for (const auto& tab : tabs) {
    if (tab.runtime.state == RuntimeState::Dormant || tab.runtime.state == RuntimeState::Discarded)
      continue;
    if (tab.runtime.state != RuntimeState::LiveVisible &&
        tab.runtime.state != RuntimeState::LiveHidden)
      return "Tab is still restoring or closing; try again when it is ready";
    const auto it = state_->entries.find({tab.id, tab.runtime.generation});
    if (it == state_->entries.end())
      return "Tab is still restoring; try again when it is ready";
    const auto& e = it->second;
    if (!e.browser || !e.browser->IsValid() || !e.view || e.closing || e.destroyed || e.request ||
        e.browser->IsLoading() || !e.view->GetParentView() ||
        !e.view->GetParentView()->IsSame(state_->host) ||
        (state_ != destination.state_ && destination.owns(tab.id, tab.runtime.generation)))
      return "Tab is not ready for a live move";
    if (e.browser->GetHost()->HasDevTools() || e.browser->GetHost()->IsFullscreen())
      return "Close DevTools or leave fullscreen before moving this tab";
    if (e.find_active || e.find_pending)
      return "Wait for Find to finish before moving this tab";
  }
  return {};
}
bool CefEngineAdapter::transfer_views(const std::vector<Tab>& tabs,
                                      CefEngineAdapter& destination,
                                      int fail_after,
                                      bool rollback) {
  owner_sequence();
  if (state_ == destination.state_ || state_->profile != destination.state_->profile ||
      !state_->context->IsSame(destination.state_->context))
    return false;
  if (!rollback && !transfer_eligibility(tabs, destination).empty())
    return false;
  std::vector<Key> moved;
  const auto restore_moved = [&] {
    for (auto at = moved.rbegin(); at != moved.rend(); ++at) {
      auto node = destination.state_->entries.extract(*at);
      const auto view = node.mapped().view;
      destination.state_->host->RemoveChildView(view);
      static_cast<Client*>(node.mapped().browser->GetHost()->GetClient().get())->Rebind(state_);
      state_->entries.insert(std::move(node));
      state_->host->AddChildView(view);
    }
    layout();
    destination.layout();
  };
  for (const auto& tab : tabs) {
    const Key key{tab.id, tab.runtime.generation};
    const auto it = state_->entries.find(key);
    if (it == state_->entries.end()) {
      if (tab.runtime.state == RuntimeState::Dormant ||
          tab.runtime.state == RuntimeState::Discarded)
        continue;
      restore_moved();
      return false;
    }
    if (!it->second.view || !it->second.browser || !it->second.view->GetParentView() ||
        !it->second.view->GetParentView()->IsSame(state_->host)) {
      restore_moved();
      return false;
    }
    const auto retained = it->second.view;
    const auto browser = it->second.browser;
    const bool visible = retained->IsVisible();
    state_->host->RemoveChildView(retained);
    if (fail_after != static_cast<int>(moved.size()))
      destination.state_->host->AddChildView(retained);
    const auto parent = retained->GetParentView();
    const auto window = retained->GetWindow();
    if (!parent || !parent->IsSame(destination.state_->host) || !window ||
        !window->IsSame(destination.state_->host->GetWindow()) || !retained->GetBrowser() ||
        !browser->IsSame(retained->GetBrowser())) {
      if (parent && parent->AsPanel())
        parent->AsPanel()->RemoveChildView(retained);
      state_->host->AddChildView(retained);
      retained->SetVisible(visible);
      restore_moved();
      for (const auto& item : tabs) {
        const auto found = state_->entries.find({item.id, item.runtime.generation});
        if (found != state_->entries.end() &&
            (!found->second.view->GetParentView() ||
             !found->second.view->GetParentView()->IsSame(state_->host)))
          throw std::logic_error("Live transfer rollback parent mismatch");
      }
      layout();
      destination.layout();
      return false;
    }
    auto node = state_->entries.extract(key);
    static_cast<Client*>(browser->GetHost()->GetClient().get())->Rebind(destination.state_);
    destination.state_->entries.insert(std::move(node));
    retained->SetVisible(visible);
    moved.push_back(key);
  }
  return true;
}
void CefEngineAdapter::enable_icons(Icon icon) {
  owner_sequence();
  state_->icon = std::move(icon);
}
void CefEngineAdapter::enable_context_menu(ContextMenu menu) {
  owner_sequence();
  state_->context_menu = std::move(menu);
}

void CefEngineAdapter::enable_devtools(InspectElement inspect, std::function<void(int)> closed) {
  state_->inspect_element = std::move(inspect);
  state_->devtools_closed = std::move(closed);
}
void CefEngineAdapter::enable_login_messages(LoginMessage reply, LoginResponse response) {
  owner_sequence();
  state_->login_message = std::move(reply);
  state_->login_response = std::move(response);
}
bool CefEngineAdapter::trusted_login_page(TabId tab,
                                          std::int64_t generation,
                                          const std::string& url) const {
  owner_sequence();
  const auto it = state_->entries.find({tab, generation});
  if (!url.starts_with("https://") || it == state_->entries.end())
    return false;
  const auto& entry = it->second;
  if (!entry.browser || !entry.browser->IsValid() || entry.closing || entry.navigation_pending ||
      entry.navigation_error || !entry.document_ready || entry.browser->IsLoading())
    return false;
  const auto frame = entry.browser->GetMainFrame();
  const auto navigation = entry.browser->GetHost()->GetVisibleNavigationEntry();
  const auto ssl = navigation && navigation->IsValid() ? navigation->GetSSLStatus() : nullptr;
  constexpr auto certificate_information = CERT_STATUS_IS_EV | CERT_STATUS_REV_CHECKING_ENABLED;
  return frame && frame->IsValid() && frame->GetURL() == url && ssl &&
         navigation->GetURL() == url && ssl->IsSecureConnection() &&
         !(ssl->GetContentStatus() & SSL_CONTENT_RAN_INSECURE_CONTENT) &&
         !(ssl->GetCertStatus() & ~certificate_information);
}
void CefEngineAdapter::enable_close_presentation(ClosePresentation closing) {
  owner_sequence();
  state_->close_presentation = std::move(closing);
}
void CefEngineAdapter::set_browser_startup_info(CefRefPtr<CefDictionaryValue> extra) {
  owner_sequence();
  state_->browser_startup_info = extra;
}
bool CefEngineAdapter::set_debug_capture(TabId tab, std::int64_t generation, bool enabled) {
  owner_sequence();
  const auto entry = state_->entries.find({tab, generation});
  if (entry == state_->entries.end() || entry->second.closing || !entry->second.browser)
    return false;
  static_cast<Client*>(entry->second.browser->GetHost()->GetClient().get())->SetDebugCapture(enabled);
  return true;
}
void CefEngineAdapter::enable_page_tabs(PageTab ready) {
  owner_sequence();
  state_->page_tab = std::move(ready);
}
void CefEngineAdapter::reject_page_tab(std::int64_t token) {
  owner_sequence();
  if (token > 0)
    state_->close({TabId{-token}, 1}, true);
}
std::uint64_t CefEngineAdapter::enable_downloads(CefDownloadBridge::Sink sink) {
  owner_sequence();
  state_->downloads = std::make_shared<CefDownloadBridge>(
      state_->profile, [weak = std::weak_ptr<State>(state_), sink = std::move(sink)](DownloadEvent event) {
        const Key key{event.item.originating_tab, event.item.id.runtime};
        sink(std::move(event));
        if (const auto state = weak.lock()) {
          const auto it = state->entries.find(key);
          if (it != state->entries.end() && it->second.waiting_for_destination &&
              it->second.browser && it->second.request)
            state->continue_close(key);
        }
      });
  return state_->downloads->session();
}
void CefEngineAdapter::download_command(const DownloadCommand& command) {
  owner_sequence();
  if (state_->downloads)
    state_->downloads->download_command(command);
}
void CefEngineAdapter::shutdown_downloads() {
  owner_sequence();
  if (state_->downloads)
    state_->downloads->shutdown();
}
void CefEngineAdapter::submit(const EngineRequest& request) {
  owner_sequence();
  const Key key{request.tab, request.generation};
  auto& s = *state_;
  if (!request.tab || request.generation <= 0 || request.profile != s.profile)
    throw std::invalid_argument("Invalid adapter identity/profile");
  s.diagnostic("engine_request", request.tab, request.generation, static_cast<int>(request.action));
  if (request.action == EngineAction::Create) {
    if (request.creation_token) {
      auto node = s.entries.extract({TabId{-request.creation_token}, 1});
      if (node.empty()) {
        s.emit(EngineEventKind::CreationFailed, key);
        return;
      }
      auto& e = node.mapped();
      if (!e.browser || !e.view || !e.browser->GetHost()->GetRequestContext()->IsSame(s.context))
        throw std::logic_error("Popup adoption context/view mismatch");
      auto client = static_cast<Client*>(e.client.get());
      node.key() = key;
      client->Bind(key);
      s.entries.insert(std::move(node));
      if (!s.entries.at(key).view->GetParentView())
        s.host->AddChildView(s.entries.at(key).view);
      layout();
      s.diagnostic("cef_popup_adopted", key.first, key.second,
                   s.entries.at(key).browser->GetIdentifier());
      s.emit(EngineEventKind::Created, key);
      client->ReplayMetadata();
      return;
    }
    if (s.entries.count(key))
      throw std::logic_error("Duplicate native creation");
    if (s.fail_next) {
      s.fail_next = false;
      s.diagnostic("injected_creation_failure", request.tab, request.generation, 0);
      s.emit(EngineEventKind::CreationFailed, key);
      return;
    }
    s.entries.emplace(key, State::Entry{});
    s.entries.at(key).attribution.request(request.url, false);
    s.entries.at(key).navigation_pending = true;
    if (local_document_url(request.url))
      s.entries.at(key).local_document = request.url.substr(0, request.url.find('#'));
    CefRefPtr<Client> client = new Client(state_, key);
    CefBrowserSettings settings;
    if (request.url == newtab_url)
      settings.background_color = view_background(s.host, true);
    auto view = CefBrowserView::CreateBrowserView(
        client, request.url, settings,
        s.browser_startup_info ? s.browser_startup_info->Copy(false) : nullptr, s.context, client);
    if (!view) {
      s.entries.erase(key);
      s.emit(EngineEventKind::CreationFailed, key);
      return;
    }
    s.entries.at(key).view = view;
    view->SetVisible(false);
    const auto size = s.host->GetSize();
    view->SetBounds(CefRect(0, 0, size.width, size.height));
    s.host->AddChildView(view);
    // Created is posted by the callback before metadata. Visibility waits for Domain.
    return;
  }
  auto it = s.entries.find(key);
  if (it == s.entries.end())
    throw std::logic_error("Native runtime missing for committed request");
  auto& entry = it->second;
  if (entry.closing && request.action == EngineAction::Hide) {
    // Approved close already owns removal; a successor switch must not refocus this Browser.
    s.diagnostic("cef_retiring_hide_skipped", request.tab, request.generation, 0);
    return;
  }
  if (request.action >= EngineAction::Find) {
    if (request.action > EngineAction::ObserveZoom)
      throw std::invalid_argument("Unknown page tools action");
    if (!entry.browser || entry.destroyed || entry.closing || entry.request)
      return;  // A queued intent cannot revive a retiring Browser.
    if (request.action == EngineAction::Find) {
      if (request.page_request <= 0 || request.find_text.empty() || request.find_text.size() > 4096)
        throw std::invalid_argument("Invalid Find request");
      s.find(key, request);
    } else if (request.action == EngineAction::StopFind) {
      s.stop_find(key, request.find_text.empty());
    } else {
      if (request.action != EngineAction::ObserveZoom) {
        const auto command = request.action == EngineAction::ZoomIn    ? CEF_ZOOM_COMMAND_IN
                             : request.action == EngineAction::ZoomOut ? CEF_ZOOM_COMMAND_OUT
                                                                       : CEF_ZOOM_COMMAND_RESET;
        if (entry.browser->GetHost()->CanZoom(command))
          entry.browser->GetHost()->Zoom(command);
      }
      s.zoom(key);
    }
    return;
  }
  if (request.action >= EngineAction::Navigate && request.action <= EngineAction::StopLoading) {
    if (!entry.browser || entry.destroyed || entry.closing || entry.request ||
        request.navigation_request <= entry.navigation_request)
      throw std::logic_error("Invalid native navigation identity/state");
    entry.navigation_request = request.navigation_request;
    entry.navigation_error = entry.http_status = 0;
    entry.stopped = request.action == EngineAction::StopLoading;
    auto browser = entry.browser;
    if (request.action == EngineAction::Navigate) {
      CefURLParts parts;
      const bool source = view_source_url(request.url);
      const auto target = source ? request.url.substr(view_source_prefix.size()) : request.url;
      if ((!web_url(target) && !internal_page(target)) ||
          !CefParseURL(target, parts) || CefString(&parts.host).empty() ||
          !CefString(&parts.username).empty() || !CefString(&parts.password).empty()) {
        entry.navigation_error = ERR_INVALID_URL;
        EngineEvent event{EngineEventKind::Navigation, request.tab, request.generation};
        event.navigation_request = entry.navigation_request;
        event.navigation_sequence = ++entry.navigation_sequence;
        event.navigation_error = ERR_INVALID_URL;
        event.can_go_back = browser->CanGoBack();
        event.can_go_forward = browser->CanGoForward();
        state_->sink(std::move(event));
      } else {
        auto canonical = CefString(&parts.spec).ToString();
        if (source)
          canonical.insert(0, view_source_prefix);
        entry.attribution.request(canonical, entry.navigation_pending || browser->IsLoading());
        entry.navigation_pending = true;
        browser->GetMainFrame()->LoadURL(canonical);
      }
    } else if (request.action == EngineAction::GoBack) {
      browser->GoBack();
    } else if (request.action == EngineAction::GoForward) {
      browser->GoForward();
    } else if (request.action == EngineAction::Reload) {
      entry.attribution.request(browser->GetMainFrame()->GetURL().ToString(),
                                entry.navigation_pending || browser->IsLoading());
      entry.navigation_pending = true;
      browser->Reload();
    } else {
      entry.navigation_error = ERR_ABORTED;
      browser->StopLoad();
    }
  } else if (request.action == EngineAction::RequestClose) {
    if (entry.closing || request.close_request <= 0 || entry.request)
      throw std::logic_error("Invalid or duplicate graceful close");
    entry.request = request.close_request;
    entry.keep_downloads = request.keep_downloads;
    entry.beforeunload = false;
    s.prepare(key);
  } else if (request.action == EngineAction::Close) {
    s.close(key);
  } else if (request.action == EngineAction::Show && entry.view && !entry.closing) {
    layout();
    entry.view->SetVisible(true);
    s.diagnostic("cef_set_visible_true", key.first, key.second,
                 entry.browser ? entry.browser->GetIdentifier() : 0);
    if (s.production_layout)
      return;  // Projection knows which visible pane should receive focus.
    // Retiring Hide skips Browser focus APIs; its opaque View must still leave the successor.
    for (const auto& [other_key, other] : s.entries) {
      if (other.closing && other.view && other.view->IsVisible()) {
        other.view->SetVisible(false);
        s.diagnostic("cef_retiring_view_hidden", other_key.first, other_key.second, 0);
      }
    }
    if (!s.split_layout)
      entry.view->RequestFocus();
  } else if (request.action == EngineAction::Hide && entry.view && !entry.closing) {
    if (entry.browser)
      entry.browser->GetHost()->SetFocus(false);
    entry.view->SetVisible(false);
    s.diagnostic("cef_set_visible_false", key.first, key.second,
                 entry.browser ? entry.browser->GetIdentifier() : 0);
  } else if (request.action == EngineAction::SetMuted && entry.browser && !entry.closing) {
    entry.browser->GetHost()->SetAudioMuted(request.muted);
    if (entry.browser->GetHost()->IsAudioMuted() != request.muted)
      throw std::runtime_error("Native mute state mismatch");
    s.diagnostic("cef_muted", request.tab, request.generation, request.muted ? 1 : 0);
  } else {
    throw std::invalid_argument("Unsupported adapter request/state");
  }
}
CefRefPtr<CefBrowser> CefEngineAdapter::browser(TabId tab, std::int64_t generation) const {
  owner_sequence();
  const auto it = state_->entries.find({tab, generation});
  return it == state_->entries.end() || it->second.destroyed ? nullptr : it->second.browser;
}
CefRefPtr<CefBrowserView> CefEngineAdapter::view(TabId tab, std::int64_t generation) const {
  owner_sequence();
  const auto it = state_->entries.find({tab, generation});
  return it == state_->entries.end() ? nullptr : it->second.view;
}
void CefEngineAdapter::layout() {
  owner_sequence();
  if (state_->split_layout) {
    state_->host->Layout();
    return;
  }
  const auto size = state_->host->GetSize();
  for (const auto& [key, entry] : state_->entries) {
    if (entry.view && !entry.destroyed) {
      const CefRect bounds(0, 0, size.width, size.height);
      if (entry.view->GetBounds() != bounds)
        entry.view->SetBounds(bounds);
    }
  }
}
void CefEngineAdapter::enable_split_poc() {
  owner_sequence();
  CefBoxLayoutSettings settings;
  settings.horizontal = true;
  settings.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  settings.default_flex = 1;
  state_->split_layout = state_->host->SetToBoxLayout(settings);
}
void CefEngineAdapter::project_split_poc(const Snapshot& snapshot) {
  owner_sequence();
  if (!state_->split_layout)
    throw std::logic_error("Split projection needs diagnostic admission");
  if (!snapshot.workspaces.empty()) {
    const auto active = snapshot.workspaces.begin()->second.active_tab;
    const auto tab = snapshot.tabs.find(active);
    if (tab != snapshot.tabs.end() && tab->second.split_group) {
      const auto& group = snapshot.splits.at(*tab->second.split_group);
      const TabId panes[] = {group.first_tab, group.second_tab};
      const int first_weight =
          std::clamp(static_cast<int>(std::lround(group.ratio * 10000)), 1, 9999);
      for (int i = 0; i < 2; ++i) {
        const auto& t = snapshot.tabs.at(panes[i]);
        const auto entry = state_->entries.find({t.id, t.runtime.generation});
        if (entry != state_->entries.end() && entry->second.view && !entry->second.closing) {
          state_->host->ReorderChildView(entry->second.view, i);
          state_->split_layout->SetFlexForView(entry->second.view,
                                               i == 0 ? first_weight : 10000 - first_weight);
        }
      }
    }
  }
  state_->host->InvalidateLayout();
  layout();
}
void CefEngineAdapter::enable_split_layout(CefRefPtr<CefView> divider) {
  owner_sequence();
  if (!divider || !divider->GetParentView() || !divider->GetParentView()->IsSame(state_->host))
    throw std::logic_error("Divider must belong to the content host");
  CefBoxLayoutSettings settings;
  settings.horizontal = true;
  settings.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
  settings.default_flex = 0;
  state_->production_layout = true;
  state_->divider = divider;
  state_->split_layout = state_->host->SetToBoxLayout(settings);
}
void CefEngineAdapter::project_contents(const Snapshot& snapshot, WorkspaceId workspace) {
  owner_sequence();
  if (!state_->production_layout)
    return;
  const auto size = state_->host->GetSize();
  if (!workspace && !snapshot.workspaces.empty())
    workspace = snapshot.workspaces.begin()->first;
  const auto group = active_split(snapshot, workspace);
  bool pair = group != nullptr;
  if (group)
    for (const auto id : {group->first_tab, group->second_tab}) {
      const auto& tab = snapshot.tabs.at(id);
      const auto entry = state_->entries.find({id, tab.runtime.generation});
      if (tab.runtime.closed_for_suspend ||
          (entry != state_->entries.end() && entry->second.closing))
        pair = false;
    }
  const auto panes = split_pane_layout(size.width, size.height, pair ? group->ratio : .5);
  if (state_->split_insets != pair) {
    CefBoxLayoutSettings settings;
    settings.horizontal = true;
    settings.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
    if (pair) {
      settings.inside_border_insets =
          CefInsets(0, split_outer_inset, split_outer_inset, split_outer_inset);
    }
    state_->split_layout = state_->host->SetToBoxLayout(settings);
    state_->split_insets = pair;
  }
  state_->divider->SetVisible(pair);
  const auto place = [&](CefRefPtr<CefView> view, int index) {
    index = std::min(index, static_cast<int>(state_->host->GetChildViewCount()) - 1);
    const auto current = state_->host->GetChildViewAt(index);
    if (!current || !current->IsSame(view))
      state_->host->ReorderChildView(view, index);
  };
  const bool survivor =
      std::any_of(state_->entries.begin(), state_->entries.end(), [&](const auto& item) {
        const auto tab = snapshot.tabs.find(item.first.first);
        return tab != snapshot.tabs.end() && tab->second.runtime.generation == item.first.second &&
               tab->second.runtime.state == RuntimeState::LiveVisible && !item.second.closing &&
               item.second.view && item.second.view->IsVisible();
      });
  const auto active_workspace = snapshot.workspaces.find(workspace);
  for (auto& [key, entry] : state_->entries) {
    // Both split members were already visible: an approved close need not emit another Show.
    if (survivor && entry.closing && entry.view && entry.view->IsVisible()) {
      // Hiding a focused View advances focus to the browser chrome.
      if (entry.view->HasFocus() && active_workspace != snapshot.workspaces.end()) {
        const auto active = snapshot.tabs.find(active_workspace->second.active_tab);
        if (active != snapshot.tabs.end())
          focus(active->first, active->second.runtime.generation);
      }
      if (entry.view->HasFocus())
        continue;
      entry.view->SetVisible(false);
      state_->diagnostic("cef_retiring_view_hidden", key.first, key.second, 0);
    }
    if (!entry.view || entry.destroyed || entry.closing)
      continue;
    int width = size.width;
    const bool member = pair && (key.first == group->first_tab || key.first == group->second_tab);
    const auto insets = member ? CefInsets(5, 5, 5, 5) : CefInsets();
    if (entry.view->GetInsets() != insets)
      entry.view->SetInsets(insets);
    const auto tab = snapshot.tabs.find(key.first);
    const bool visible = tab != snapshot.tabs.end() && tab->second.workspace == workspace &&
                         tab->second.runtime.generation == key.second &&
                         tab->second.runtime.state == RuntimeState::LiveVisible &&
                         !tab->second.runtime.closed_for_suspend;
    if (entry.view->IsVisible() != visible)
      entry.view->SetVisible(visible);
    // Native resize gaps use the shell backing; the renderer owns document color.
    const bool newtab = tab != snapshot.tabs.end() && tab->second.url == newtab_url;
    entry.view->SetBackgroundColor(member ? state_->divider->GetBackgroundColor()
                                          : view_background(state_->host, newtab));
    if (pair && key.first == group->first_tab) {
      width = panes.containers[0].width;
      place(entry.view, 0);
    } else if (pair && key.first == group->second_tab) {
      width = panes.containers[1].width;
      place(entry.view, 2);
    }
    entry.preferred =
        CefSize(std::max(1, width), std::max(1, member ? panes.containers[0].height : size.height));
  }
  if (pair)
    place(state_->divider, 1);
  state_->host->InvalidateLayout();
  layout();
}
bool CefEngineAdapter::empty() const {
  owner_sequence();
  return state_->entries.empty();
}
void CefEngineAdapter::fail_next_creation() {
  owner_sequence();
  state_->fail_next = true;
}
bool CefEngineAdapter::toggle_fullscreen(TabId tab, std::int64_t generation) {
  auto current = browser(tab, generation);
  if (!current || !current->GetHost()->IsFullscreen())
    return false;
  current->GetHost()->ExitFullscreen(true);
  return true;
}
void CefEngineAdapter::focus(TabId tab, std::int64_t generation) {
  owner_sequence();
  const auto it = state_->entries.find({tab, generation});
  if (it != state_->entries.end() && it->second.view && it->second.view->IsVisible() &&
      !it->second.closing)
    it->second.view->RequestFocus();
}
}  // namespace browser
