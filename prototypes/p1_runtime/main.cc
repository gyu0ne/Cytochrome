// Native product Shell and retained CEF runtime integration.
#include <windows.h>
#include <shlwapi.h>

#include <imm.h>

#include "../primary_shell/native_chrome.h"
#include "../primary_shell/native_menu.h"
#include "../primary_shell/style.h"
#include "agent_snapshot.h"
#include "bookmarks_page.h"
#include "core/navigation.h"
#include "debug_bundle.h"
#include "devtools_dock.h"
#include "download_page.h"
#include "history_page.h"
#include "internal_page_style.h"
#include "include/cef_scheme.h"
#include "local_logins.h"
#include "login_fill.h"
#include "new_tab_page.h"
#include "new_tab_test.h"
#include "settings_page.h"
#include "tab_preview_probe.h"
#include "task_manager_window.h"
#include "user_scripts.h"
#include "user_scripts_page.h"
#include "workspace_memo.h"

#include <atomic>
#include <cstring>
#include <deque>
#include "runtime/cef_bridge.h"
#include "runtime/service.h"
#include "services/browsing_data.h"
#include "ui/split_layout.h"

#include "include/cef_app.h"
#include "include/cef_command_line.h"
#include "include/cef_dialog_handler.h"
#include "include/cef_parser.h"
#include "include/cef_sandbox_win.h"
#include "include/cef_task.h"
#include "include/cef_trace.h"
#include "include/cef_urlrequest.h"
#include "include/cef_version.h"
#include "include/views/cef_box_layout.h"
#include "include/views/cef_browser_view.h"
#include "include/views/cef_button_delegate.h"
#include "include/views/cef_display.h"
#include "include/views/cef_label_button.h"
#include "include/views/cef_textfield.h"
#include "include/views/cef_window.h"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sstream>

using namespace browser;
namespace {
std::ofstream log_file;
ULONGLONG epoch;
std::int64_t log_sequence = 0;
std::unique_ptr<AsyncStorage> storage;
Snapshot initial;
std::string start_url;
bool private_mode = false;
TabMode private_start_tab_mode = TabMode::Horizontal;
CefRefPtr<CefRequestContext> private_context;
std::optional<bool> private_cookie_blocking;
CefRefPtr<CefRequestContext> ShellRequestContext() {
  return private_mode ? private_context : CefRequestContext::GetGlobalContext();
}
bool primary_mode = false, restore_workspace = false;
bool dogfood_mode = false;
bool dogfood_focus_check = false;
std::string close_flicker_test;
bool split_poc = false;
bool split_exit_all = false;
bool split_v1_test = false;
std::filesystem::path split_control;
bool browsing_mode = false;
bool download_mode = false;
bool page_auto = false, page_restore = false, page_isolated = false;
std::string download_test;
std::filesystem::path download_trace;
bool trace_ready = false, trace_ending = false, trace_done = false;
bool navigation_mode = false;
bool navigation_auto = false;
SearchProvider search_provider;
SearchProvider configured_search_provider;
bool override_startup = false;
std::filesystem::path login_file;
std::unique_ptr<local_logins::Vault> login_vault;
CefRefPtr<CefDictionaryValue> browser_startup_info;
std::uint64_t next_login_request = 0;
bool automated = false, restore_run = false, final_close = false, pending_shutdown = false;
int crash_pending = 0;
int exit_result = 0;
class Session;
std::vector<CefRefPtr<Session>> windows;
CefRefPtr<CefTaskManager> task_metrics;
CefRefPtr<TaskManagerWindow> task_manager_window;
CefRefPtr<CefTaskManager> TaskMetrics() {
  if (!task_metrics)
    task_metrics = CefTaskManager::GetTaskManager();
  return task_metrics;
}
std::uint64_t history_revision = 1;
std::uint64_t bookmark_revision = 1;
std::map<int, CefRefPtr<devtools_dock::Dock>> devtools_docks;
std::shared_ptr<RuntimeService> runtime;
std::vector<EngineEvent> transfer_callbacks;
class WindowEngine final : public EngineAdapter {
 public:
  void submit(const EngineRequest& request) override;
} window_engine;

CefRefPtr<CefDictionaryValue> data() {
  return CefDictionaryValue::Create();
}
constexpr char kSettingsPreference[] = "feather.browser_settings";
std::deque<std::string> external_opens;
std::filesystem::path agent_directory;
std::filesystem::path agent_profile_root;
std::wstring agent_profile_name;

void AgentReply(int id, CefRefPtr<CefDictionaryValue> result, const char* error = nullptr) {
  auto response = CefDictionaryValue::Create();
  response->SetInt("id", id);
  if (error)
    response->SetString("error", error);
  else
    response->SetDictionary("result", result);
  auto value = CefValue::Create();
  value->SetDictionary(response);
  const auto staging = agent_directory / "response.tmp";
  {
    std::ofstream output(staging, std::ios::binary);
    output << CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString();
    if (!output)
      return;
  }
  std::error_code ignored;
  std::filesystem::rename(staging, agent_directory / "response.json", ignored);
}

std::string LocalDocumentAddress(const std::filesystem::path& path) {
  std::array<wchar_t, 32768> output{};
  DWORD length = static_cast<DWORD>(output.size());
  CefURLParts url;
  if (!path.is_absolute() ||
      UrlCreateFromPathW(path.c_str(), output.data(), &length, 0) != S_OK ||
      !CefParseURL(CefString(output.data()), url))
    return {};
  auto address = CefString(&url.spec).ToString();
  return local_document_url(address) ? address : std::string{};
}
std::string ExternalAddress(CefRefPtr<CefCommandLine> command) {
  CefCommandLine::ArgumentList args;
  command->GetArguments(args);
  if (args.size() != 1 || args.front().length() > 16384)
    return {};
  auto address = args.front().ToString();
  if (web_url(address)) {
    CefURLParts url;
    if (CefParseURL(args.front(), url) && url.host.length &&
        !url.username.length && !url.password.length)
      return CefString(&url.spec).ToString();
    return {};
  }
  return LocalDocumentAddress(args.front().ToWString());
}
constexpr char kCefFormSuggestions[] = "autofill.profile_enabled";
constexpr char kCookieControlsMode[] = "profile.cookie_controls_mode";
constexpr char kCookieExceptions[] = "profile.content_settings.exceptions.cookies";
constexpr int kSiteCookieException = 3;
constexpr cef_content_setting_values_t kSitePermissionValues[] = {
    CEF_CONTENT_SETTING_VALUE_DEFAULT, CEF_CONTENT_SETTING_VALUE_ALLOW,
    CEF_CONTENT_SETTING_VALUE_BLOCK};
constexpr struct {
  cef_content_setting_types_t type;
  const char* key;
  const char* title;
} kSitePermissions[] = {
    {CEF_CONTENT_SETTING_TYPE_GEOLOCATION, "location", "위치"},
    {CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_CAMERA, "camera", "카메라"},
    {CEF_CONTENT_SETTING_TYPE_MEDIASTREAM_MIC, "microphone", "마이크"},
    {CEF_CONTENT_SETTING_TYPE_NOTIFICATIONS, "notifications", "알림"},
    {CEF_CONTENT_SETTING_TYPE_JAVASCRIPT, "javascript", "자바스크립트"},
    {CEF_CONTENT_SETTING_TYPE_IMAGES, "images", "이미지"},
};

std::string SiteOrigin(const CefString& address, CefURLParts& parts) {
  if (!CefParseURL(address, parts) || !parts.host.length || parts.username.length ||
      parts.password.length)
    return {};
  const auto scheme = CefString(&parts.scheme).ToString();
  const auto host = CefString(&parts.host).ToString();
  if (host.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-._:[]") != std::string::npos)
    return {};
  return scheme == "https" || scheme == "http" ? CefString(&parts.origin).ToString() : "";
}
std::string SiteOrigin(CefRefPtr<CefBrowser> browser, CefURLParts& parts) {
  const auto frame = browser ? browser->GetMainFrame() : nullptr;
  return frame ? SiteOrigin(frame->GetURL(), parts) : std::string{};
}

CefRefPtr<CefDictionaryValue> PrivateCookieExceptions(CefRefPtr<CefRequestContext> context) {
  if (!private_context || !context->IsSame(private_context) ||
      !context->GetCachePath().empty() || !context->CanSetPreference(kCookieExceptions))
    return nullptr;
  const auto value = context->GetPreference(kCookieExceptions);
  return value && value->GetType() == VTYPE_DICTIONARY
             ? value->GetDictionary()->Copy(false) : nullptr;
}
bool SetPrivateCookieBlocking(bool block) {
  if (!private_context || !private_context->CanSetPreference(kCookieControlsMode))
    return false;
  // Chromium 154 CookieControlsMode: kBlockThirdParty and kOff.
  const auto value = CefValue::Create();
  const int mode = block ? 1 : 0;
  value->SetInt(mode);
  CefString error;
  if (!private_context->SetPreference(kCookieControlsMode, value, error))
    return false;
  const auto applied = private_context->GetPreference(kCookieControlsMode);
  if (!applied || applied->GetType() != VTYPE_INT || applied->GetInt() != mode)
    return false;
  private_cookie_blocking = block;
  return true;
}
CefRefPtr<CefDictionaryValue> BrowserSettings() {
  const auto value = ShellRequestContext()->GetPreference(kSettingsPreference);
  return value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary()->Copy(false)
                                                       : data();
}
bool SaveSettings(CefRefPtr<CefDictionaryValue> settings) {
  auto value = CefValue::Create();
  value->SetDictionary(settings);
  CefString error;
  return ShellRequestContext()->SetPreference(kSettingsPreference, value, error);
}
bool LoginFillEnabled(CefRefPtr<CefDictionaryValue> settings) {
  return !private_mode && (!settings->HasKey("fill") || settings->GetBool("fill"));
}
bool ApplyCefFormSuggestions(CefRefPtr<CefDictionaryValue> settings) {
  const auto context = ShellRequestContext();
  const auto current = context->GetPreference(kCefFormSuggestions);
  if (!current || current->GetType() != VTYPE_BOOL)
    return false;
  const bool enabled = !private_mode && (settings->HasKey("form-suggestions")
                           ? settings->GetBool("form-suggestions")
                           : !LoginFillEnabled(settings));
  if (current->GetBool() == enabled)
    return true;
  if (!context->CanSetPreference(kCefFormSuggestions))
    return false;
  auto value = CefValue::Create();
  value->SetBool(enabled);
  CefString error;
  return context->SetPreference(kCefFormSuggestions, value, error);
}
bool LoginOffersEnabled(CefRefPtr<CefDictionaryValue> settings) {
  return !private_mode && (!settings->HasKey("offer-login") || settings->GetBool("offer-login"));
}
SearchProvider ChosenSearchProvider(CefRefPtr<CefDictionaryValue> settings) {
  const auto engine = settings->GetString("search-engine");
  if (engine == "google")
    return {"Google", "https://www.google.com/search?q={searchTerms}",
            "https://suggestqueries.google.com/complete/search?client=chrome&hl=ko&ie=utf-8&oe=utf-8&q={searchTerms}"};
  if (engine == "naver")
    return {"네이버", "https://search.naver.com/search.naver?query={searchTerms}", ""};
  if (engine == "duckduckgo")
    return {"DuckDuckGo", "https://duckduckgo.com/?q={searchTerms}",
            "https://duckduckgo.com/ac/?q={searchTerms}&type=list"};
  return configured_search_provider;
}
void ApplyColorMode(CefRefPtr<CefDictionaryValue> settings) {
  const auto theme = settings->GetString("theme");
  auto context = ShellRequestContext();
  const auto mode = private_mode      ? CEF_COLOR_VARIANT_DARK
                    : theme == "light"  ? CEF_COLOR_VARIANT_LIGHT
                    : theme == "dark" ? CEF_COLOR_VARIANT_DARK
                                      : CEF_COLOR_VARIANT_SYSTEM;
  if (context->GetChromeColorSchemeMode() != mode)
    context->SetChromeColorScheme(mode, 0);
}
local_logins::Vault* OpenLoginVault() {
  if (private_mode)
    throw std::logic_error("Login vault unavailable in private windows");
  if (!login_vault)
    login_vault = std::make_unique<local_logins::Vault>(login_file);
  return login_vault.get();
}
void log(const char* name, CefRefPtr<CefDictionaryValue> fields = nullptr) {
  if (!log_file.is_open())
    return;
  if (!fields)
    fields = data();
  fields->SetString("event", name);
  fields->SetDouble("ms", static_cast<double>(GetTickCount64() - epoch));
  fields->SetDouble("qpc_us",
                    static_cast<double>(std::chrono::duration_cast<std::chrono::microseconds>(
                                            std::chrono::steady_clock::now().time_since_epoch())
                                            .count()));
  fields->SetDouble("sequence", static_cast<double>(++log_sequence));
  if (!download_test.empty()) {
    fields->SetDouble("utc_ms",
                      static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count()));
    fields->SetDouble("trace_us", static_cast<double>(CefNowFromSystemTraceTime()));
  }
  fields->SetBool("ui_sequence", CefCurrentlyOn(TID_UI));
  auto value = CefValue::Create();
  value->SetDictionary(fields);
  log_file << CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString() << '\n';
  log_file.flush();
}
void identity(CefRefPtr<CefDictionaryValue> d, TabId tab, std::int64_t generation) {
  d->SetDouble("tab", static_cast<double>(tab.value));
  d->SetDouble("generation", static_cast<double>(generation));
}
class Task final : public CefTask {
 public:
  explicit Task(std::function<void()> work) : work_(std::move(work)) {}
  void Execute() override {
    try {
      work_();
    } catch (const std::exception&) {
      exit_result = 9;
      log("unhandled_runtime_error");
    }
  }

 private:
  std::function<void()> work_;
  IMPLEMENT_REFCOUNTING(Task);
};
class TraceStarted final : public CefCompletionCallback {
 public:
  void OnComplete() override {
    trace_ready = true;
    log("download_trace_ready");
  }

 private:
  IMPLEMENT_REFCOUNTING(TraceStarted);
};
class TraceEnded final : public CefEndTracingCallback {
 public:
  void OnEndTracingComplete(const CefString&) override {
    trace_done = true;
    log("download_trace_complete");
  }

 private:
  IMPLEMENT_REFCOUNTING(TraceEnded);
};
// Disposable capability control, never attached by ordinary Shell execution.
class DownloadProbe final : public CefDevToolsMessageObserver {
 public:
  void OnDevToolsMethodResult(CefRefPtr<CefBrowser>,
                              int id,
                              bool success,
                              const void* result,
                              size_t size) override {
    auto d = data();
    d->SetInt("id", id);
    d->SetBool("success", success);
    if (size < 4096)
      d->SetString("result", std::string(static_cast<const char*>(result), size));
    log("download_protocol_result", d);
  }
  void OnDevToolsEvent(CefRefPtr<CefBrowser>,
                       const CefString& method,
                       const void* params,
                       size_t size) override {
    if (!method.ToString().starts_with("Browser.download") || size > 4096)
      return;
    auto d = data();
    d->SetString("method", method);
    d->SetString("params", std::string(static_cast<const char*>(params), size));
    log("download_protocol_event", d);
  }

 private:
  IMPLEMENT_REFCOUNTING(DownloadProbe);
};
struct InternalResponse {
  int status = 403;
  std::string mime = "text/plain", body = "Unavailable";
  std::string appearance;
};
std::string InternalHtml(const char* markup) {
  std::string html(markup);
  html.replace(html.find("THEME"), 5, shell_style::dark_mode ? "dark" : "light");
  return html;
}
InternalResponse InternalPage(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefFrame> frame,
                              const std::string& method,
                              const std::string& url,
                              const std::string& origin,
                              const std::string& body);
class InternalResource final : public CefResourceHandler {
 public:
  InternalResource(CefRefPtr<CefBrowser> browser, CefRefPtr<CefFrame> frame)
      : browser_(browser), frame_(frame) {}
  bool Open(CefRefPtr<CefRequest> request, bool& handle, CefRefPtr<CefCallback> callback) override {
    handle = false;
    CefRefPtr<InternalResource> self = this;
    auto browser = std::exchange(browser_, nullptr);
    auto frame = std::exchange(frame_, nullptr);
    const auto method = request->GetMethod().ToString(), url = request->GetURL().ToString();
    const auto origin = request->GetHeaderByName("Origin").ToString();
    newtab_ = url.starts_with("browser://newtab/");
    local_icons_ = url.starts_with(history_url) || url.starts_with(bookmarks_url);
    std::string body;
    const bool user_script = url.starts_with(userscripts_url);
    const bool history_request = url == history_page::state || url == history_page::remove;
    if ((newtab_ || user_script || history_request || url.starts_with(bookmarks_url) ||
         url.starts_with("browser://settings/")) &&
        method == "POST") {
      const auto post = request->GetPostData();
      CefPostData::ElementVector elements;
      if (post)
        post->GetElements(elements);
      if (request->GetHeaderByName("Content-Type") != "application/json" || elements.size() != 1 ||
          elements[0]->GetType() != PDE_TYPE_BYTES ||
          elements[0]->GetBytesCount() >
              (user_script ? 60000u : url == history_page::remove ? 46000u :
               history_request ? 4096u : 20000u)) {
        handle = true;
        response_ = {400, "text/plain", "요청 내용이 올바르지 않습니다."};
        return true;
      }
      body.resize(elements[0]->GetBytesCount());
      elements[0]->GetBytes(body.size(), body.data());
    }
    return CefPostTask(
        TID_UI,
        new Task([self, browser, frame, method, url, origin, body = std::move(body), callback] {
          if (self->cancelled_)
            return;
          auto response = InternalPage(browser, frame, method, url, origin, body);
          if (!CefPostTask(TID_IO,
                           new Task([self, response = std::move(response), callback]() mutable {
                             if (!self->cancelled_) {
                               self->response_ = std::move(response);
                               callback->Continue();
                             }
                           })))
            callback->Cancel();
        }));
  }
  void GetResponseHeaders(CefRefPtr<CefResponse> response, int64_t& length, CefString&) override {
    response->SetStatus(response_.status);
    response->SetMimeType(response_.mime);
    response->SetCharset("utf-8");
    response->SetHeaderByName("Cache-Control", "no-store", true);
    response->SetHeaderByName("X-Content-Type-Options", "nosniff", true);
    if (!response_.appearance.empty())
      response->SetHeaderByName("X-Cytochrome-Theme", response_.appearance, true);
    const std::string policy =
        "default-src 'none'; script-src 'self'; style-src 'self'; connect-src 'self'; "
        "frame-ancestors 'none'; base-uri 'none'; form-action 'none'; object-src 'none'";
    response->SetHeaderByName("Content-Security-Policy",
        policy + (newtab_ && !private_mode ? "; img-src 'self' data: https://ssl.gstatic.com "
                            "https://www.gstatic.com https://www.youtube.com"
                          : local_icons_ ? "; img-src data:" : ""), true);
    length = static_cast<int64_t>(response_.body.size());
  }
  bool Read(void* output, int length, int& read, CefRefPtr<CefResourceReadCallback>) override {
    read = static_cast<int>(
        std::min(static_cast<std::size_t>(std::max(0, length)), response_.body.size() - offset_));
    if (read > 0) {
      std::memcpy(output, response_.body.data() + offset_, read);
      offset_ += read;
    }
    return read > 0;
  }
  void Cancel() override { cancelled_ = true; }

 private:
  CefRefPtr<CefBrowser> browser_;
  CefRefPtr<CefFrame> frame_;
  InternalResponse response_;
  std::size_t offset_ = 0;
  std::atomic<bool> cancelled_{false};
  bool newtab_ = false;
  bool local_icons_ = false;
  IMPLEMENT_REFCOUNTING(InternalResource);
};
class InternalScheme final : public CefSchemeHandlerFactory {
 public:
  CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser> browser,
                                       CefRefPtr<CefFrame> frame,
                                       const CefString&,
                                       CefRefPtr<CefRequest>) override {
    return new InternalResource(browser, frame);
  }

 private:
  IMPLEMENT_REFCOUNTING(InternalScheme);
};
class FileDialogSelection final : public CefRunFileDialogCallback {
 public:
  explicit FileDialogSelection(std::function<void(const std::vector<CefString>&)> selected)
      : selected_(std::move(selected)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& paths) override { selected_(paths); }

 private:
  std::function<void(const std::vector<CefString>&)> selected_;
  IMPLEMENT_REFCOUNTING(FileDialogSelection);
};
class SearchCompletions final : public CefURLRequestClient {
 public:
  explicit SearchCompletions(std::function<void(CefRefPtr<CefListValue>)> ready)
      : ready_(std::move(ready)) {}
  void OnRequestComplete(CefRefPtr<CefURLRequest> request) override {
    const auto response = request->GetResponse();
    CefRefPtr<CefValue> json;
    CefRefPtr<CefListValue> envelope;
    CefRefPtr<CefListValue> terms;
    if (request->GetRequestStatus() == UR_SUCCESS && response && response->GetStatus() == 200) {
      json = CefParseJSON(body_, JSON_PARSER_RFC);
      if (json && json->GetType() == VTYPE_LIST) {
        envelope = json->GetList();
        if (envelope->GetSize() > 1 && envelope->GetType(1) == VTYPE_LIST)
          terms = envelope->GetList(1);
      }
    }
    auto detail = data();
    detail->SetInt("status", response ? response->GetStatus() : 0);
    detail->SetInt("error", request->GetRequestError());
    detail->SetInt("terms", terms ? static_cast<int>(terms->GetSize()) : 0);
    detail->SetInt("bytes", static_cast<int>(body_.size()));
    if (response)
      detail->SetString("mime", response->GetMimeType());
    log("suggestion_provider_complete", detail);
    ready_(terms);
  }
  void OnUploadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadProgress(CefRefPtr<CefURLRequest>, int64_t, int64_t) override {}
  void OnDownloadData(CefRefPtr<CefURLRequest> request, const void* bytes, size_t size) override {
    if (size > 32768 - body_.size())
      request->Cancel();
    else
      body_.append(static_cast<const char*>(bytes), size);
  }
  bool GetAuthCredentials(bool, const CefString&, int, const CefString&, const CefString&,
                          CefRefPtr<CefAuthCallback>) override {
    return false;
  }

 private:
  std::string body_;
  std::function<void(CefRefPtr<CefListValue>)> ready_;
  IMPLEMENT_REFCOUNTING(SearchCompletions);
};
class Session final : public CefWindowDelegate,
                      public CefButtonDelegate,
                      public CefTextfieldDelegate {
  struct CachedIcon {
    CefRefPtr<CefImage> image;
    std::string data;
  };

 public:
  explicit Session(WorkspaceId workspace = {}, bool prepared = false, CefRect bounds = CefRect())
      : workspace_(workspace),
        prepared_(prepared),
        prepared_bounds_(bounds),
        split_fixture_(split_poc && windows.empty()) {}
  static CefRefPtr<Session> ForWorkspace(WorkspaceId workspace) {
    for (const auto& owner : windows)
      if (owner->workspace_ == workspace && owner->window_ && !owner->window_->IsClosed())
        return owner;
    return nullptr;
  }
  static CefRefPtr<Session> ForTab(TabId tab) {
    if (!runtime)
      return nullptr;
    const auto state = runtime->snapshot();
    const auto it = state.tabs.find(tab);
    return it == state.tabs.end() ? nullptr : ForWorkspace(it->second.workspace);
  }
  CefEngineAdapter* adapter() const { return adapter_.get(); }
  bool OwnWorkspace() const {
    return service_ && service_->snapshot().workspaces.count(workspace_);
  }
  bool MoveEligibilityForTarget(ProfileId profile) const {
    return OwnWorkspace() && CurrentProfile() == profile && !stopping_ && !window_pending_ &&
           service_->snapshot().workspaces.at(workspace_).state == WorkspaceState::Active &&
           !prepared_ && window_ && window_->IsEnabled();
  }
  void NewWindow(std::string address = newtab_url, std::optional<TabMode> tab_mode = {},
                 std::string name = {}) {
    if (!agent_directory.empty()) {
      OpenInternalTab(address, false);
      return;
    }
    if ((!dogfood_mode && !split_v1_test) || !service_ || !OwnWorkspace() || service_->moving() ||
        stopping_ || window_pending_)
      return;
    const auto direction = tab_mode.value_or(service_->snapshot().workspaces.at(workspace_).tab_mode);
    auto result = service_->command(CreateWorkspace{CurrentProfile(), std::move(address), name});
    if (result.status != ResultStatus::Applied)
      return;
    WorkspaceId id;
    for (const auto& event : result.events)
      if (event.kind == EventKind::WorkspaceCreated)
        id = event.workspace;
    if (service_->snapshot().workspaces.at(id).tab_mode != direction)
      service_->command(SetTabMode{id, direction});
    auto owner = CefRefPtr<Session>(new Session(id));
    windows.push_back(owner);
    CefWindow::CreateTopLevelWindow(owner);
    if (service_->snapshot().workspaces.at(id).state == WorkspaceState::Restoring)
      owner->Ready();
    DrainEvents();
    Save();
  }
  void OpenWorkspace(WorkspaceId id) {
    if (!OwnWorkspace() || private_mode || stopping_ || window_pending_ || service_->moving())
      return;
    const auto state = service_->snapshot();
    const auto saved = state.workspaces.find(id);
    if (saved == state.workspaces.end() || saved->second.profile != CurrentProfile() ||
        saved->second.name.empty())
      return;
    if (auto owner = ForWorkspace(id)) {
      if (owner->window_->IsMinimized())
        owner->window_->Restore();
      owner->window_->Activate();
      return;
    }
    if (saved->second.state != WorkspaceState::Suspended || service_->pending_closes())
      return;
    auto owner = CefRefPtr<Session>(new Session(id));
    windows.push_back(owner);
    CefWindow::CreateTopLevelWindow(owner);
    if (owner->OwnWorkspace() && service_->snapshot().workspaces.at(id).state == WorkspaceState::Suspended)
      owner->Restore();
    owner->Refresh();
  }
  void EditWorkspaceName(bool create) {
    if (!OwnWorkspace() || private_mode || stopping_ || window_pending_)
      return;
    const auto name = service_->snapshot().workspaces.at(workspace_).name;
    CefRefPtr<Session> self = this;
    ShowShellNameDialog(window_, create ? "새 워크스페이스" : "워크스페이스 이름",
                        create ? "" : name, [self, create](std::string input) {
      const auto first = input.find_first_not_of(" \t\r\n");
      if (first != std::string::npos)
        input = input.substr(first, input.find_last_not_of(" \t\r\n") - first + 1);
      else
        input.clear();
      if (!self->OwnWorkspace() || self->stopping_ || self->window_pending_ ||
          input.size() > 256 ||
          std::any_of(input.begin(), input.end(), [](unsigned char c) { return c < 32 || c == 127; })) {
        if (self->chrome_ && input.size() > 256)
          self->Status("워크스페이스 이름이 너무 깁니다.");
        return;
      }
      if (create) {
        if (!input.empty())
          self->NewWindow(newtab_url, std::nullopt, std::move(input));
      } else if (self->Command(NameWorkspace{self->workspace_, std::move(input)}).status ==
                 ResultStatus::Applied) {
        self->Save();
      }
    });
  }
  void NewPrivateWindow() {
    if (!dogfood_mode || !service_ || !OwnWorkspace() || stopping_ || window_pending_)
      return;
    if (private_mode) {
      NewWindow();
      return;
    }
    const auto current = CefCommandLine::GetGlobalCommandLine();
    auto command = CefCommandLine::CreateCommandLine();
    std::wstring executable(32768, L'\0');
    const auto length = GetModuleFileNameW(nullptr, executable.data(),
                                          static_cast<DWORD>(executable.size()));
    if (!length || length >= executable.size())
      return;
    executable.resize(length);
    command->SetProgram(executable);
    for (const char* flag : {"dogfood", "primary-shell", "browsing-data", "downloads", "private-mode"})
      command->AppendSwitch(flag);
    auto profile = current->GetSwitchValue("profile-root").ToWString();
    profile += L".private-runtime";
    command->AppendSwitchWithValue("profile-root", profile);
    command->AppendSwitchWithValue("navigation-config", current->GetSwitchValue("navigation-config"));
    command->AppendSwitchWithValue("private-search-engine", BrowserSettings()->GetString("search-engine"));
    command->AppendSwitchWithValue(
        "private-tab-mode", service_->snapshot().workspaces.at(workspace_).tab_mode == TabMode::Vertical
                                ? "vertical" : "horizontal");
    command->AppendSwitchWithValue("url", newtab_url);
    auto arguments = command->GetCommandLineString().ToWString();
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (CreateProcessW(executable.c_str(), arguments.data(), nullptr, nullptr, FALSE, 0, nullptr,
                       nullptr, &startup, &process)) {
      CloseHandle(process.hThread);
      CloseHandle(process.hProcess);
    } else {
      Status("시크릿 창을 열지 못했습니다.");
    }
  }
  struct Transfer {
    CefRefPtr<Session> destination;
    CefRefPtr<Session> native_owner, floating;
    std::vector<Tab> members;
    TabId dragged;
    Snapshot original;
    std::future<std::int64_t> saved;
    bool provisional = false, new_window = false;
    bool released = false;
    bool attaching = true, source_window = false;
    bool diagnostic = false;
    WorkspaceId desired_preview, attached_preview;
    std::size_t preview_index = 0;
    std::uint64_t serial = 0;
    WorkspaceId drop_workspace;
    std::size_t drop_index = 0;
    POINT pointer{};
    int fail_after = -1;
  };
  void TransferIdentity(const char* phase) {
    if (!transfer_)
      return;
    for (const auto& tab : transfer_->members) {
      auto d = data();
      identity(d, tab.id, tab.runtime.generation);
      d->SetBool("retained_live", tab.runtime.state == RuntimeState::LiveVisible ||
                                      tab.runtime.state == RuntimeState::LiveHidden);
      d->SetDouble("source", static_cast<double>(workspace_.value));
      d->SetDouble("destination", static_cast<double>(transfer_->destination->workspace_.value));
      d->SetDouble("document", static_cast<double>(service_->page_state(tab.id).document));
      const auto state = service_->snapshot();
      d->SetDouble("logical_owner", state.tabs.count(tab.id)
                                        ? static_cast<double>(state.tabs.at(tab.id).workspace.value)
                                        : 0);
      d->SetDouble("native_workspace",
                   static_cast<double>(transfer_->native_owner->workspace_.value));
      auto browser = transfer_->native_owner->adapter_->browser(tab.id, tab.runtime.generation);
      if (browser) {
        auto view = transfer_->native_owner->adapter_->view(tab.id, tab.runtime.generation);
        std::ostringstream pointer;
        pointer << view.get();
        d->SetString("view_identity", pointer.str());
        d->SetInt("browser_id", browser->GetIdentifier());
        d->SetInt("source_parent",
                  view && view->GetParentView() && view->GetParentView()->IsSame(host_));
        d->SetInt("destination_parent",
                  view && view->GetParentView() &&
                      view->GetParentView()->IsSame(transfer_->destination->host_));
        d->SetBool("native_parent",
                   view && view->GetParentView() &&
                       view->GetParentView()->IsSame(transfer_->native_owner->host_));
      }
      d->SetInt("process_id", static_cast<int>(GetCurrentProcessId()));
      d->SetInt("thread_id", static_cast<int>(GetCurrentThreadId()));
      log(phase, d);
    }
  }
  std::vector<Tab> MoveMembers(TabId tab) const {
    const auto state = service_->snapshot();
    if (!state.tabs.count(tab) || state.tabs.at(tab).workspace != workspace_)
      return {};
    const auto& t = state.tabs.at(tab);
    if (t.split_group) {
      const auto& group = state.splits.at(*t.split_group);
      return {state.tabs.at(group.first_tab), state.tabs.at(group.second_tab)};
    }
    return {t};
  }
  std::string MoveEligibility(TabId tab, Session* destination) const {
    if (!agent_directory.empty())
      return "에이전트 창의 탭은 이 창에 유지됩니다.";
    if ((!dogfood_mode && !split_v1_test) || !service_ || service_->moving() ||
        service_->pending_closes() || stopping_ || window_pending_ || !window_ ||
        !window_->IsEnabled() || !OwnWorkspace())
      return "현재 창 작업이 끝날 때까지 기다려 주세요.";
    const auto members = MoveMembers(tab);
    if (members.empty())
      return "탭이 더 이상 이 창에 속하지 않습니다.";
    for (const auto& member : members)
      if (DownloadBusy(member.id))
        return "탭을 이동하려면 다운로드를 완료하거나 취소하세요.";
    if (DownloadBusy() &&
        members.size() == service_->snapshot().workspaces.at(workspace_).tabs.size())
      return "다운로드가 끝나면 이 창의 마지막 탭을 옮길 수 있습니다.";
    if (destination) {
      if (destination == this || !destination->MoveEligibilityForTarget(CurrentProfile()))
        return "대상 창을 사용할 수 없습니다.";
      return adapter_->transfer_eligibility(members, *destination->adapter_);
    }
    for (const auto& member : members) {
      const auto phase = member.runtime.state;
      if (phase == RuntimeState::Creating || phase == RuntimeState::Closing)
        return "탭을 복원하거나 닫는 중입니다. 작업이 끝나면 다시 시도하세요.";
    }
    return adapter_->transfer_eligibility(members, *adapter_);
  }
  std::string FloatingEligibility(TabId tab, Session* destination) const {
    if (!transfer_ || !transfer_->provisional)
      return MoveEligibility(tab, destination);
    if (destination && (!destination->MoveEligibilityForTarget(CurrentProfile()) ||
                        destination == transfer_->floating.get()))
      return "대상 창을 사용할 수 없습니다.";
    return {};
  }
  std::optional<Rect> DetachBounds(POINT physical) const {
    const auto p = CefDisplay::ConvertScreenPointFromPixels(CefPoint(physical.x, physical.y));
    const auto display = CefDisplay::GetDisplayNearestPoint(p, false);
    if (!display)
      return {};
    const auto work = display->GetWorkArea();
    const auto saved = Rect{normal_.x, normal_.y, normal_.width, normal_.height};
    const int width = std::clamp(saved.width, std::min(520, work.width), work.width);
    const int height = std::clamp(saved.height, std::min(360, work.height), work.height);
    return Rect{std::clamp(p.x - 120, work.x, work.x + work.width - width),
                std::clamp(p.y - 20, work.y, work.y + work.height - height), width, height};
  }
  void Move(TabId tab,
            CefRefPtr<Session> destination,
            std::size_t position,
            std::optional<Rect> bounds = {},
            int fail_after = -1,
            bool provisional = false,
            bool source_window = false) {
    const auto reason = MoveEligibility(tab, destination.get());
    if (!reason.empty()) {
      Status(reason);
      log("transfer_rejected");
      return;
    }
    const auto original = service_->snapshot();
    const auto members = MoveMembers(tab);
    const auto out = service_->prepare_move(
        MoveTab{tab, destination ? destination->workspace_ : WorkspaceId{}, position, bounds});
    if (out.status != ResultStatus::Applied) {
      Status("이 위치로 탭을 옮길 수 없습니다.");
      return;
    }
    if (!destination) {
      const auto candidate = service_->move_candidate();
      const auto wid = candidate.tabs.at(tab).workspace;
      const auto b = candidate.workspaces.at(wid).bounds;
      destination = new Session(wid, true, CefRect(b.x, b.y, b.width, b.height));
      windows.push_back(destination);
      CefWindow::CreateTopLevelWindow(destination);
      if (!destination->window_ || !destination->adapter_) {
        service_->cancel_move();
        if (destination->window_) {
          destination->allow_close_ = true;
          destination->window_->Close();
        } else {
          windows.erase(std::remove(windows.begin(), windows.end(), destination), windows.end());
        }
        ReplayTransferCallbacks();
        Status("새 창을 만들 수 없어 탭을 유지했습니다.");
        return;
      }
    }
    transfer_.emplace();
    transfer_->serial = ++move_serial_;
    transfer_->destination = destination;
    transfer_->native_owner = this;
    transfer_->provisional = provisional;
    transfer_->source_window = source_window;
    if (provisional)
      transfer_->floating = source_window ? CefRefPtr<Session>(this) : destination;
    transfer_->members = members;
    transfer_->dragged = tab;
    transfer_->original = original;
    transfer_->new_window = destination->prepared_;
    transfer_->fail_after = fail_after;
    if (source_window && chrome_->drag_active()) {
      chrome_->BeginAttachment();
      WindowDragIdentity("source_window_drag_handoff", tab);
      window_drag_handed_off_ = true;
    }
    CloseSuggestions();
    CloseDownloads(false);
    destination->CloseSuggestions();
    destination->CloseDownloads(false);
    TransferIdentity("transfer_before");
    window_->Deactivate();
    log("transfer_source_deactivated");
    CefRefPtr<Session> self = this;
    const auto serial = transfer_->serial;
    if (!CefPostTask(TID_UI, new Task([self, serial] {
                       if (self->transfer_ && self->transfer_->serial == serial)
                         self->AttachMove();
                     })))
      RollbackMove();
  }
  void AttachMove() {
    if (!transfer_)
      return;
    auto destination = transfer_->destination;
    log("transfer_deferred_ui_task");
    if (transfer_->source_window)
      window_->Hide();
    if (!window_ || !destination->window_ || destination->window_->IsClosed() ||
        destination->stopping_ || destination->host_->GetSize().IsEmpty() ||
        !transfer_->native_owner->adapter_->transfer_views(
            transfer_->members, *destination->adapter_, transfer_->fail_after)) {
      RollbackMove();
      return;
    }
    transfer_->native_owner = destination;
    TransferIdentity("transfer_attached");
    const auto candidate = service_->move_candidate();
    adapter_->project_contents(candidate, workspace_);
    destination->adapter_->project_contents(candidate, destination->workspace_);
    if (transfer_->provisional)
      Refresh();
    if (transfer_->provisional) {
      transfer_->attaching = false;
      if (transfer_->source_window) {
        transfer_->attached_preview = destination->workspace_;
        destination->drag_presentation_ = candidate;
        destination->chrome_->Project(candidate, destination->workspace_, false);
        destination->Layout();
        TransferIdentity("transfer_preview_attached");
        if (transfer_->released)
          Floating(NativeChrome::FloatingAction::Drop, transfer_->dragged,
                   transfer_->drop_workspace, transfer_->drop_index, transfer_->pointer);
        else if (!transfer_->diagnostic)
          chrome_->AttachmentReady(destination->chrome_);
        return;
      }
      destination->chrome_->Project(candidate, destination->workspace_, true);
      chrome_->PositionFloating(destination->window_);
      destination->Layout();
      TransferIdentity("transfer_floating");
      if (transfer_->released)
        Floating(NativeChrome::FloatingAction::Drop, transfer_->dragged, transfer_->drop_workspace,
                 transfer_->drop_index, transfer_->pointer);
      else {
        destination->window_->Show();
        if (!transfer_->diagnostic)
          chrome_->FloatingReady(destination->window_);
        if (transfer_)
          RequestDragPreview(transfer_->desired_preview, transfer_->preview_index);
      }
      return;
    }
    transfer_->saved = storage->save(candidate);
    PollMove();
  }
  bool Floating(NativeChrome::FloatingAction action,
                TabId tab,
                WorkspaceId target,
                std::size_t index,
                POINT point) {
    using Action = NativeChrome::FloatingAction;
    if (action == Action::WindowBegin || action == Action::WindowCancelled) {
      if (action == Action::WindowCancelled && transfer_)
        RollbackMove(MoveRollback::UserCancelled);
      if (action == Action::WindowBegin) {
        CloseSuggestions();
        CloseDownloads(false);
      }
      if (action == Action::WindowBegin || !window_drag_handed_off_)
        WindowDragIdentity(action == Action::WindowBegin ? "source_window_drag_before"
                                                         : "source_window_drag_cancelled",
                           tab);
      if (action == Action::WindowBegin)
        window_drag_handed_off_ = false;
      return true;
    }
    if (action == Action::WindowSettled) {
      if (transfer_ && transfer_->provisional) {
        return Floating(Action::Drop, tab, target, index, point);
      }
      if (!target || target == workspace_) {
        Geometry();
        Save();
      }
      if (!window_drag_handed_off_)
        WindowDragIdentity("source_window_drag_after", tab);
      log("source_window_drag_settled");
      return true;
    }
    if (action == Action::Begin) {
      Move(tab, nullptr, 0, DetachBounds(point), -1, true);
      if (transfer_)
        transfer_->pointer = point;
      return transfer_.has_value();
    }
    if (action == Action::Preview && !transfer_) {
      if (target == workspace_)
        return true;
      Move(tab, ForWorkspace(target), index, {}, -1, true, true);
      if (transfer_) {
        transfer_->pointer = point;
        transfer_->desired_preview = target;
        transfer_->preview_index = index;
      }
      return transfer_.has_value();
    }
    if (!transfer_ || !transfer_->provisional)
      return false;
    if (action == Action::Cancel) {
      RollbackMove(MoveRollback::UserCancelled);
      return true;
    }
    transfer_->pointer = point;
    if (action == Action::Move) {
      RequestDragPreview({}, 0);
      return true;
    }
    if (action == Action::Preview) {
      RequestDragPreview(target, index);
      return true;
    }
    if (transfer_->attaching) {
      transfer_->released = true;
      transfer_->drop_workspace = target;
      transfer_->drop_index = index;
      return true;
    }
    if (target == workspace_) {
      RollbackMove(MoveRollback::ReturnedToSource);
      Command(ReorderTab{tab, index});
      Save();
      return true;
    }
    if (!target && transfer_->source_window) {
      RollbackMove(MoveRollback::ReturnedToSource);
      Geometry();
      Save();
      return true;
    }
    transfer_->released = true;
    transfer_->drop_workspace = target;
    transfer_->drop_index = index;
    FinishFloating(target, index, point);
    return true;
  }
  void RequestDragPreview(WorkspaceId target, std::size_t index) {
    if (!transfer_ || !transfer_->provisional)
      return;
    transfer_->desired_preview = target;
    transfer_->preview_index = index;
    if (transfer_->attaching || transfer_->attached_preview == target)
      return;
    auto destination = target ? ForWorkspace(target) : transfer_->floating;
    if (!destination || (destination.get() != this && destination != transfer_->floating &&
                         !destination->MoveEligibilityForTarget(CurrentProfile())))
      return;
    if (!transfer_->diagnostic)
      chrome_->BeginAttachment();
    chrome_->ClearAttachedPreview();
    transfer_->attaching = true;
    transfer_->native_owner->window_->Deactivate();
    log("transfer_preview_deactivated");
    const auto serial = transfer_->serial;
    CefRefPtr<Session> self = this;
    if (!CefPostTask(TID_UI, new Task([self, serial, target, index, destination] {
                       if (!self->transfer_ || self->transfer_->serial != serial)
                         return;
                       self->ApplyDragPreview(target, index, destination);
                     })))
      RollbackMove();
  }
  void ApplyDragPreview(WorkspaceId target, std::size_t index, CefRefPtr<Session> destination) {
    log("transfer_preview_deferred_ui_task");
    if (!destination->window_ || destination->window_->IsClosed() || destination->stopping_) {
      RollbackMove(MoveRollback::InvalidTarget);
      return;
    }
    const auto previous = transfer_->native_owner;
    if (previous == transfer_->floating && previous != destination)
      previous->window_->Hide();
    if (target && target != workspace_ && destination != transfer_->floating &&
        !destination->MoveEligibilityForTarget(CurrentProfile())) {
      RollbackMove(MoveRollback::InvalidTarget);
      return;
    }
    if (target != workspace_ && !(transfer_->source_window && !target)) {
      const auto bounds = transfer_->floating->window_->GetBounds();
      const auto out = service_->retarget_move(MoveTab{
          transfer_->dragged, target, index,
          target ? std::optional<Rect>{} : Rect{bounds.x, bounds.y, bounds.width, bounds.height}});
      if (out.status != ResultStatus::Applied) {
        RollbackMove();
        return;
      }
    }
    if (previous != destination &&
        !previous->adapter_->transfer_views(transfer_->members, *destination->adapter_, -1,
                                            destination.get() == this)) {
      log("transfer_preview_attachment_failed");
      RollbackMove();
      return;
    }
    transfer_->native_owner = destination;
    const auto presentation = target == workspace_ || (transfer_->source_window && !target)
                                  ? transfer_->original
                                  : service_->move_candidate();
    transfer_->destination = destination;
    transfer_->new_window = destination == transfer_->floating && !transfer_->source_window;
    if (previous != destination && previous.get() != this) {
      previous->drag_presentation_.reset();
      previous->adapter_->project_contents(transfer_->original, previous->workspace_);
      previous->chrome_->Project(transfer_->original, previous->workspace_, false);
      previous->Layout();
    }
    destination->drag_presentation_ = presentation;
    destination->adapter_->project_contents(presentation, destination->workspace_);
    if (destination.get() != this)
      destination->chrome_->Project(presentation, destination->workspace_, false);
    destination->Layout();
    transfer_->attached_preview = target;
    transfer_->attaching = false;
    Refresh();
    // Domain ownership and storage remain unchanged until the final release.
    TransferIdentity(target ? "transfer_preview_attached" : "transfer_preview_floating");
    if (transfer_->released) {
      Floating(NativeChrome::FloatingAction::Drop, transfer_->dragged, transfer_->drop_workspace,
               transfer_->drop_index, transfer_->pointer);
      return;
    }
    if (!transfer_->diagnostic)
      chrome_->AttachmentReady(target ? destination->chrome_ : nullptr);
    if (transfer_)
      RequestDragPreview(transfer_->desired_preview, transfer_->preview_index);
  }
  void WindowDragIdentity(const char* phase, TabId moved) {
    for (const auto& tab : MoveMembers(moved)) {
      auto d = data();
      identity(d, tab.id, tab.runtime.generation);
      d->SetDouble("logical_owner", static_cast<double>(tab.workspace.value));
      d->SetInt("workspace_count", static_cast<int>(service_->snapshot().workspaces.size()));
      d->SetInt("window_count", static_cast<int>(windows.size()));
      d->SetDouble("document", static_cast<double>(service_->page_state(tab.id).document));
      d->SetString("window_hwnd",
                   std::to_string(reinterpret_cast<std::uintptr_t>(window_->GetWindowHandle())));
      d->SetBool("retained_live", tab.runtime.state == RuntimeState::LiveVisible ||
                                      tab.runtime.state == RuntimeState::LiveHidden);
      if (auto browser = adapter_->browser(tab.id, tab.runtime.generation)) {
        auto view = adapter_->view(tab.id, tab.runtime.generation);
        std::ostringstream pointer;
        pointer << view.get();
        d->SetString("view_identity", pointer.str());
        d->SetInt("browser_id", browser->GetIdentifier());
        d->SetBool("source_parent",
                   view && view->GetParentView() && view->GetParentView()->IsSame(host_));
      }
      const auto b = window_->GetBounds();
      d->SetInt("x", b.x);
      d->SetInt("y", b.y);
      d->SetInt("width", b.width);
      d->SetInt("height", b.height);
      d->SetBool("maximized", window_->IsMaximized());
      d->SetBool("native_maximized", IsZoomed(window_->GetWindowHandle()) != FALSE);
      RECT native_bounds{};
      if (GetWindowRect(window_->GetWindowHandle(), &native_bounds)) {
        d->SetInt("native_width", native_bounds.right - native_bounds.left);
        d->SetInt("native_height", native_bounds.bottom - native_bounds.top);
      }
      log(phase, d);
    }
  }
  void FinishFloating(WorkspaceId target, std::size_t index, POINT point) {
    auto drop = data();
    drop->SetInt("cursor_x", point.x);
    drop->SetInt("cursor_y", point.y);
    log("floating_drop_point", drop);
    auto destination = target ? ForWorkspace(target) : transfer_->floating;
    if (!destination || (target && !destination->MoveEligibilityForTarget(CurrentProfile()))) {
      RollbackMove(MoveRollback::InvalidTarget);
      return;
    }
    const auto tab = transfer_->dragged;
    const auto b = transfer_->floating->window_->GetBounds();
    const auto out = service_->retarget_move(MoveTab{
        tab, target, index, target ? std::optional<Rect>{} : Rect{b.x, b.y, b.width, b.height}});
    if (out.status != ResultStatus::Applied) {
      RollbackMove();
      return;
    }
    transfer_->provisional = false;
    transfer_->destination = destination;
    transfer_->new_window = !target;
    TransferIdentity("transfer_retargeted");
    if (destination == transfer_->native_owner) {
      transfer_->saved = storage->save(service_->move_candidate());
      PollMove();
    } else {
      transfer_->attaching = true;
      transfer_->native_owner->window_->Deactivate();
      CefRefPtr<Session> self = this;
      const auto serial = transfer_->serial;
      if (!CefPostTask(TID_UI, new Task([self, serial] {
                         if (self->transfer_ && self->transfer_->serial == serial)
                           self->AttachMove();
                       })))
        RollbackMove();
    }
  }
  void PollMove() {
    if (!transfer_ || !transfer_->saved.valid())
      return;
    if (transfer_->saved.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
      CefRefPtr<Session> self = this;
      CefPostDelayedTask(TID_UI, new Task([self] { self->PollMove(); }), 10);
      return;
    }
    auto destination = transfer_->destination;
    std::int64_t revision;
    try {
      revision = transfer_->saved.get();
    } catch (const std::exception&) {
      log("transfer_storage_failed");
      RollbackMove();
      return;
    }
    const auto out = service_->commit_move(revision);
    if (out.status != ResultStatus::Applied)
      throw std::logic_error(
          "Durable transfer commit revision mismatch; retain windows for recovery");
    saved_ = destination->saved_ = revision;
    submitted_ = destination->submitted_ = revision;
    save_error_ = destination->save_error_ = false;
    destination->prepared_ = false;
    destination->blank_focus_ = {};
    destination->focus_when_created_ = {};
    destination->editing_url_ = false;
    for (const auto& owner : windows)
      owner->drag_presentation_.reset();
    DrainEvents();
    Refresh();
    destination->Refresh();
    destination->window_->Layout();
    if (!destination->window_->IsVisible())
      destination->window_->Show();
    destination->window_->Activate();
    if (const auto active = destination->Active())
      destination->adapter_->focus(active, service_->snapshot().tabs.at(active).runtime.generation);
    TransferIdentity("transfer_committed");
    SnapshotLog("transfer_committed_state");
    const auto floating = transfer_->floating;
    transfer_.reset();
    if (floating && floating.get() != this && floating != destination) {
      floating->allow_close_ = true;
      floating->window_->Close();
    }
    ReplayTransferCallbacks();
    if (!OwnWorkspace()) {
      stopping_ = true;
      Save();
    }
  }
  enum class MoveRollback { UserCancelled, ReturnedToSource, InvalidTarget, TransferFailed };
  void RollbackMove(MoveRollback reason = MoveRollback::TransferFailed) {
    if (!transfer_)
      return;
    auto destination = transfer_->destination;
    const auto previous = transfer_->native_owner;
    chrome_->ClearAttachedPreview();
    if (transfer_->native_owner.get() != this &&
        !transfer_->native_owner->adapter_->transfer_views(transfer_->members, *adapter_, -1, true))
      throw std::logic_error("Live transfer rollback failed; retain both windows");
    transfer_->native_owner = this;
    for (const auto& owner : windows)
      owner->drag_presentation_.reset();
    service_->cancel_move();
    adapter_->project_contents(transfer_->original, workspace_);
    destination->adapter_->project_contents(transfer_->original, destination->workspace_);
    Refresh();
    destination->Refresh();
    if (previous != destination && previous.get() != this) {
      previous->adapter_->project_contents(transfer_->original, previous->workspace_);
      previous->Refresh();
    }
    window_->Layout();
    if (!window_->IsVisible())
      window_->Show();
    // Ownership rollback must not take focus back from an Alt+Tab destination.
    if (Active() && window_->IsActive())
      adapter_->focus(Active(), service_->snapshot().tabs.at(Active()).runtime.generation);
    TransferIdentity("transfer_rolled_back");
    auto result = data();
    result->SetString("reason", reason == MoveRollback::UserCancelled      ? "user_cancelled"
                                : reason == MoveRollback::ReturnedToSource ? "returned_to_source"
                                : reason == MoveRollback::InvalidTarget    ? "invalid_target"
                                                                           : "transfer_failed");
    result->SetBool(
        "failed", reason == MoveRollback::TransferFailed || reason == MoveRollback::InvalidTarget);
    log("transfer_rollback_result", result);
    const bool empty = transfer_->new_window;
    const auto floating = transfer_->floating;
    transfer_.reset();
    if (empty) {
      destination->allow_close_ = true;
      destination->window_->Close();
    }
    if (floating && floating.get() != this && floating != destination) {
      floating->allow_close_ = true;
      floating->window_->Close();
    }
    ReplayTransferCallbacks();
    if (reason == MoveRollback::TransferFailed)
      Status("탭을 이동하지 못해 원래 창에 유지했습니다.");
    else if (reason == MoveRollback::InvalidTarget)
      Status("이 위치에 탭을 놓을 수 없어 원래 창에 유지했습니다.");
    else
      Status("");
  }
  void ReplayTransferCallbacks() {
    auto callbacks = std::exchange(transfer_callbacks, {});
    for (auto& event : callbacks) {
      auto owner = ForTab(event.tab);
      (owner ? owner : CefRefPtr<Session>(this))->Queue(std::move(event));
    }
  }
  cef_runtime_style_t GetWindowRuntimeStyle() override { return CEF_RUNTIME_STYLE_ALLOY; }
  bool IsFrameless(CefRefPtr<CefWindow>) override { return primary_mode; }
  CefRect GetInitialBounds(CefRefPtr<CefWindow>) override {
    if (!prepared_bounds_.IsEmpty())
      return prepared_bounds_;
    const auto state = runtime ? runtime->snapshot() : initial;
    if (state.workspaces.count(workspace_)) {
      const auto& b = state.workspaces.at(workspace_).bounds;
      return CefRect(b.x, b.y, b.width, b.height);
    }
    return CefRect(100, 80, 1180, 800);
  }
  CefSize GetMinimumSize(CefRefPtr<CefView> view) override {
    const auto panel = view->AsPanel();
    return panel && panel->AsWindow() ? (primary_mode ? CefSize(520, 360) : CefSize(1050, 500))
                                      : CefSize();
  }
  CefSize GetPreferredSize(CefRefPtr<CefView> view) override {
    const int id = view->GetID();
    if (id == 11)
      return CefSize(0, 36);
    if (id == 12)
      return CefSize(0, navigation_mode ? 108 : 72);
    if (id == 30)
      return CefSize(0, 30);
    // A zero width makes CefSize empty, so CEF would discard the requested height.
    if (id == 31)
      return CefSize(1, shell_style::control - (primary_mode ? 4 : 0));
    if (id == 32)
      return CefSize(160, shell_style::control);
    if (id >= 100)
      return CefSize(160, 34);
    if ((id >= 1 && id <= 10) || (id >= 40 && id <= 44))
      return CefSize(100, 34);
    return CefSize();
  }
  void OnWindowCreated(CefRefPtr<CefWindow> window) override {
    log("shell_creation_begin");
    window_ = window;
    window->SetTitle(!agent_directory.empty() ? "Cytochrome · 에이전트" : dogfood_mode ? "Cytochrome"
                                  : "Limited CEF Runtime Bridge — disposable experiment");
    if (primary_mode) {
      if (dogfood_mode)
        window->SetAccelerator(18, 'R', true, true, false, true);
      CefRefPtr<Session> owner = this;
      chrome_ = new NativeChrome(
          window, this,
          [owner](int id) {
            CefPostTask(TID_UI, new Task([owner, id] { owner->ShellAction(id); }));
          },
          [owner](TabId tab, NativeChrome::TabIntent intent) {
            CefPostTask(
                TID_UI, new Task([owner, tab, intent] {
                  if (!owner->service_ || owner->stopping_ || owner->window_pending_)
                    return;
                  const auto state = owner->service_->snapshot();
                  if (!state.tabs.count(tab) || state.tabs.at(tab).workspace != owner->workspace_)
                    return;
                  using Intent = NativeChrome::TabIntent;
                  if (intent == Intent::Select) {
                    owner->Select(tab);
                    return;
                  }
                  if (intent == Intent::Close) {
                    owner->Command(CloseTab{tab});
                    owner->Save();
                    if (!owner->OwnWorkspace())
                      owner->Shutdown();
                    return;
                  }
                  if (intent == Intent::MoveWindow || intent == Intent::DetachWindow) {
                    if (intent == Intent::DetachWindow) {
                      const auto b = owner->window_->GetBoundsInScreen();
                      const auto p =
                          CefDisplay::ConvertScreenPointToPixels(CefPoint(b.x + 152, b.y + 52));
                      owner->Move(tab, nullptr, 0, owner->DetachBounds(POINT{p.x, p.y}));
                    } else {
                      for (const auto& target : windows)
                        if (target != owner && target->OwnWorkspace() &&
                            target->MoveEligibilityForTarget(owner->CurrentProfile())) {
                          owner->Move(tab, target,
                                      state.workspaces.at(target->workspace_).tabs.size());
                          return;
                        }
                      owner->Status("탭을 옮기려면 먼저 Ctrl+N으로 새 창을 여세요.");
                    }
                    return;
                  }
                  const auto& target = state.tabs.at(tab);
                  if (intent == Intent::Duplicate)
                    owner->OpenInternalTab(target.url.empty() ? newtab_url : target.url, false);
                  else if (intent == Intent::Reload)
                    owner->Command(Reload{tab, target.runtime.generation});
                  else if (intent == Intent::ToggleMuted)
                    owner->Command(SetMuted{tab, !target.muted});
                  else if (intent == Intent::RemoveSplit || intent == Intent::SwapSplit) {
                    if (target.split_group) {
                      if (intent == Intent::RemoveSplit)
                        owner->Command(RemoveSplit{*target.split_group});
                      else
                        owner->Command(SwapSplitPanes{*target.split_group});
                    }
                  } else {
                    const auto& tabs = state.workspaces.at(target.workspace).tabs;
                    const auto at = static_cast<std::size_t>(
                        std::find(tabs.begin(), tabs.end(), tab) - tabs.begin());
                    if (intent == Intent::MoveLeft && at > 0)
                      owner->Command(ReorderTab{tab, at - 1});
                    else if (intent == Intent::MoveRight && at + 1 < tabs.size())
                      owner->Command(ReorderTab{tab, at + 1});
                  }
                  owner->Save();
                }));
          },
          [owner](TabId tab, std::size_t position) {
            const auto state = owner->service_->snapshot();
            if (!state.tabs.count(tab))
              return;
            const auto order = state.workspaces.at(state.tabs.at(tab).workspace).tabs;
            CefPostTask(
                TID_UI, new Task([owner, tab, position, order] {
                  if (!owner->service_ || owner->stopping_ || owner->window_pending_)
                    return;
                  const auto state = owner->service_->snapshot();
                  if (!state.tabs.count(tab) ||
                      order != state.workspaces.at(state.tabs.at(tab).workspace).tabs ||
                      position >= state.workspaces.at(state.tabs.at(tab).workspace).tabs.size())
                    return;
                  owner->Command(ReorderTab{tab, position});
                  owner->Save();
                  owner->SnapshotLog("mouse_tab_reordered");
                }));
          },
          [owner](TabId tab, std::size_t position) {
            return reordered_tabs(owner->Presentation(), tab, position);
          },
          [owner](std::string input) {
            const auto tab = owner->Active();
            const auto generation = owner->service_->snapshot().tabs.at(tab).runtime.generation;
            CefPostTask(
                TID_UI, new Task([owner, tab, generation, input = std::move(input)] {
                  if (!owner->url_ || owner->stopping_ || owner->window_pending_)
                    return;
                  if (owner->Active() != tab ||
                      owner->service_->snapshot().tabs.at(tab).runtime.generation != generation)
                    return;
                  owner->CloseSuggestions();
                  owner->SetAddress(input);
                  owner->Navigation(40);
                  log("paste_navigation_requested");
                }));
          },
          [owner](const char* event) {
            if (std::string_view(event) == "shell_content_bounds_changed")
              CefPostTask(TID_UI, new Task([owner] { owner->Layout(); }));
            if (std::string_view(event) == "shell_motion_frame" && !split_poc)
              return;
            if (owner->chrome_ && (std::string_view(event) == "shell_content_bounds_changed" ||
                                   std::string_view(event) == "shell_frame_layout" ||
                                   std::string_view(event) == "shell_motion_frame"))
              log(event, owner->chrome_->Geometry());
            else
              log(event);
          }, private_mode, dogfood_mode);
      chrome_->SetPrivateCookieBlocking(private_cookie_blocking);
      if (dogfood_mode)
        chrome_->EnableTabPreview([owner](TabId id, NativeChrome::TabPreviewResult show) {
          owner->ReadTabPreview(id, std::move(show));
        });
      root_ = chrome_->root();
      host_ = chrome_->contents();
      url_ = chrome_->omnibox();
      if (!agent_directory.empty()) {
        agent_takeover_ = !agent_profile_root.empty();
        AgentActivity(agent_takeover_ ? L"연결 대기 중" : L"에이전트 연결됨",
                      agent_takeover_ ? L"프로필: " + agent_profile_name : L"임시 세션");
      }
      SetAddress(start_url);
    } else {
      tabs_ = CefPanel::CreatePanel(this);
      tabs_->SetID(11);
      toolbar_ = CefPanel::CreatePanel(this);
      toolbar_->SetID(12);
      host_ = CefPanel::CreatePanel(nullptr);
      status_ = CefLabelButton::CreateLabelButton(this, "Loading logical state");
      status_->SetID(30);
      status_->SetEnabled(false);
      root_ = CefPanel::CreatePanel(nullptr);
      CefBoxLayoutSettings vertical;
      vertical.horizontal = false;
      vertical.cross_axis_alignment = CEF_AXIS_ALIGNMENT_STRETCH;
      auto root_layout = root_->SetToBoxLayout(vertical);
      toolbar_->SetToBoxLayout(vertical);
      CefBoxLayoutSettings horizontal;
      horizontal.horizontal = true;
      horizontal.cross_axis_alignment = CEF_AXIS_ALIGNMENT_CENTER;
      tabs_->SetToBoxLayout(horizontal);
      auto actions_panel = CefPanel::CreatePanel(nullptr);
      actions_panel->SetToBoxLayout(horizontal);
      toolbar_->AddChildView(actions_panel);
      window->AddChildView(root_);
      for (auto panel : {tabs_, toolbar_})
        root_->AddChildView(panel);
      root_->AddChildView(status_);
      root_->AddChildView(host_);
      root_layout->SetFlexForView(host_, 1);
      const std::vector<std::pair<int, const char*>> actions = {
          {1, "New URL"},    {2, "Restore"},      {3, "Close tab"},  {4, "Save"},
          {5, "Move left"},  {6, "Mute"},         {7, "Crash test"}, {8, "Fail next"},
          {9, "Retry save"}, {10, "Suspend/Exit"}};
      for (const auto& [id, name] : actions) {
        auto button = CefLabelButton::CreateLabelButton(this, name);
        button->SetID(id);
        button->SetFocusable(true);
        actions_panel->AddChildView(button);
      }
      url_ = CefTextfield::CreateTextfield(this);
      url_->SetID(31);
      url_->SetAccessibleName("Explicit test URL, not a product Omnibox");
      SetAddress(start_url);
      toolbar_->AddChildView(url_);
      if (navigation_mode) {
        auto navigation_panel = CefPanel::CreatePanel(nullptr);
        navigation_panel->SetToBoxLayout(horizontal);
        for (const auto& [id, name] : std::vector<std::pair<int, const char*>>{{40, "Go / Search"},
                                                                               {41, "Back"},
                                                                               {42, "Forward"},
                                                                               {43, "Reload"},
                                                                               {44, "Stop"}}) {
          auto b = CefLabelButton::CreateLabelButton(this, name);
          b->SetID(id);
          b->SetFocusable(true);
          navigation_panel->AddChildView(b);
        }
        toolbar_->AddChildView(navigation_panel);
        url_->SetAccessibleName("Navigation URL or search terms");
      }
    }
    Layout();
    auto construction = data();
    construction->SetInt("thread_id", static_cast<int>(GetCurrentThreadId()));
    construction->SetInt("process_id", static_cast<int>(GetCurrentProcessId()));
    log("startup_shell_constructed", construction);
    ProfileId profile;
    const auto logical = runtime ? runtime->snapshot() : initial;
    if (!logical.profiles.empty())
      profile = logical.profiles.begin()->first;
    else
      profile = ProfileId{initial.next_id};
    CefRefPtr<Session> self = this;
    adapter_ = std::make_unique<CefEngineAdapter>(
        host_, ShellRequestContext(), profile,
        [self](EngineEvent event) { self->Queue(std::move(event)); },
        [self](const char* event, TabId tab, std::int64_t generation, int detail) {
          if (dogfood_mode && self->chrome_ &&
              std::string_view(event) == "default_beforeunload_requested")
            self->chrome_->SuppressPageExitFocus();
          if (std::string_view(event).starts_with("debug_")) {
            if (self->debug_tab_ == tab && self->debug_generation_ == generation && self->Active() == tab) {
              if (self->debug_details_.size() == 128)
                self->debug_details_.pop_front();
              self->debug_details_.push_back({event, detail, GetTickCount64() - epoch});
            }
            return;
          }
          auto d = data();
          identity(d, tab, generation);
          d->SetInt("detail", detail);
          if (!close_flicker_test.empty() && self->host_) {
            const auto bounds = self->host_->GetBoundsInScreen();
            d->SetInt("host_x", bounds.x);
            d->SetInt("host_y", bounds.y);
            d->SetInt("host_width", bounds.width);
            d->SetInt("host_height", bounds.height);
            auto children = CefListValue::Create();
            for (size_t i = 0; i < self->host_->GetChildViewCount(); ++i) {
              auto child = self->host_->GetChildViewAt(static_cast<int>(i));
              auto row = data();
              const auto b = child->GetBounds();
              row->SetInt("index", static_cast<int>(i));
              row->SetBool("visible", child->IsVisible());
              row->SetBool("drawn", child->IsDrawn());
              row->SetInt("x", b.x);
              row->SetInt("y", b.y);
              row->SetInt("width", b.width);
              row->SetInt("height", b.height);
              if (auto view = child->AsBrowserView())
                if (auto browser = view->GetBrowser())
                  row->SetInt("browser_id", browser->GetIdentifier());
              children->SetDictionary(i, row);
            }
            d->SetList("children", children);
            if (std::string(event) == "default_beforeunload_requested")
              self->flicker_dialog_pending_ = true;
          }
          log(event, d);
          if (split_poc && std::string_view(event) == "cef_do_close")
            self->split_identity_.erase(tab);
          if ((browsing_mode || download_mode || split_poc) &&
              std::string(event) == "cef_content_focused") {
            CefPostTask(
                TID_UI, new Task([self, tab, generation] {
                  if (!self->service_)
                    return;
                  const auto state = self->service_->snapshot();
                  const auto found = state.tabs.find(tab);
                  if (found == state.tabs.end() || found->second.runtime.generation != generation)
                    return;
                  if (self->Active() != tab)
                    return;
                  if (dogfood_mode && self->blank_focus_ == std::make_pair(tab, generation)) {
                    self->blank_focus_ = {};
                    self->editing_url_ = true;
                    self->url_->RequestFocus();
                    if (self->url_->GetText().ToString() == "about:blank") {
                      self->url_->SelectAll(false);
                      self->queries_.remember_selection(true);
                    }
                    auto d = data();
                    d->SetBool("address_focused", self->url_->HasFocus());
                    log("dogfood_initial_focus_restored", d);
                    return;
                  }
                  if (dogfood_mode && self->url_ && self->url_->HasFocus())
                    return;  // A later native address focus supersedes this queued page-focus
                             // event.
                  self->CloseSuggestions();
                  self->CloseDownloads(false);
                  self->editing_url_ = false;
                  self->Refresh();
                }));
          }
          if (crash_pending && std::string(event) == "graceful_close_started") {
            CefPostTask(TID_UI, new Task([self, tab, generation] {
                          auto browser = self->adapter_->browser(tab, generation);
                          if (browser) {
                            log("pending_close_crash_injected");
                            browser->GetHost()->ExecuteDevToolsMethod(0, "Page.crash", nullptr);
                          }
                        }));
          }
        },
        [self](TabId tab, std::int64_t gen, const std::string& json) {
          self->Probe(tab, gen, json);
        });
    adapter_->set_browser_startup_info(browser_startup_info);
    if (!runtime)
      runtime = std::make_shared<RuntimeService>(std::move(initial), window_engine, *storage,
                                                 search_provider);
    service_ = runtime;
    if (chrome_)
      ApplySettings();
    if (split_poc && !split_v1_test)
      adapter_->enable_split_poc();
    if (chrome_ && (!split_poc || split_v1_test)) {
      chrome_->EnableSplit(
          [self](TabId first, TabId second, TabId drag_source) {
            if (!self->CanSplitTabs(first, second))
              return;
            const auto admission = self->service_->snapshot();
            const auto ga = admission.tabs.at(first).runtime.generation;
            const auto gb = admission.tabs.at(second).runtime.generation;
            CefPostTask(
                TID_UI, new Task([self, first, second, drag_source, ga, gb] {
                  if (!self->CanSplitTabs(first, second) ||
                      !split_drop_eligible(self->service_->snapshot(), first, second, ga, gb) ||
                      (drag_source && self->Active() != (drag_source == first ? second : first)))
                    return;
                  const auto anchor = drag_source ? (drag_source == first ? second : first) : first;
                  if (self->Command(
                              CreateSplit{first, second, Orientation::Horizontal, 0.5, anchor})
                          .status == ResultStatus::Applied) {
                    if (drag_source && self->Active() != drag_source)
                      self->Command(SelectTab{drag_source, Now()});
                    const auto state = self->service_->snapshot();
                    const auto active = self->Active();
                    self->adapter_->focus(active, state.tabs.at(active).runtime.generation);
                    self->Save();
                    log(drag_source ? "split_created_from_drag" : "split_created_from_menu");
                  }
                }));
          },
          [self](SplitGroupId id, double ratio, bool commit) {
            CefPostTask(
                TID_UI, new Task([self, id, ratio, commit] {
                  if (self->stopping_ || self->window_pending_ || self->service_->pending_closes())
                    return;
                  const auto state = self->service_->snapshot();
                  const auto group = state.splits.find(id);
                  if (group == state.splits.end() ||
                      active_split(state, group->second.workspace) != &group->second)
                    return;
                  if (group->second.ratio != ratio)
                    self->Command(ResizeSplit{id, ratio});
                  if (commit)
                    self->Save();
                }));
          },
          [self]() -> std::optional<SplitGroup> {
            const auto state = self->service_->snapshot();
            const auto workspace =
                state.workspaces.count(self->workspace_) ? self->workspace_ : WorkspaceId{};
            const auto group = active_split(state, workspace);
            if (!group || state.tabs.at(group->first_tab).runtime.closed_for_suspend ||
                state.tabs.at(group->second_tab).runtime.closed_for_suspend)
              return {};
            return *group;
          },
          [self](TabId first, TabId second) { return self->CanSplitTabs(first, second); });
      adapter_->enable_split_layout(chrome_->divider());
      adapter_->enable_context_menu(
          [self](CefRefPtr<CefMenuModel> model, CefRefPtr<CefRunContextMenuCallback> callback,
                 CefPoint point) { self->chrome_->ShowPageMenu(model, callback, point); });
      adapter_->enable_devtools(
          [self](CefRefPtr<CefBrowser> browser, CefPoint point) {
            return self->OpenDevTools(browser, point);
          },
          [](int id) { CefPostTask(TID_UI, new Task([id] { CloseDevToolsDock(id); })); });
      adapter_->enable_login_messages(
          [self](TabId tab, std::int64_t generation, CefRefPtr<CefBrowser> browser,
                 CefRefPtr<CefFrame> frame, CefRefPtr<CefProcessMessage> message) {
            return self->LoginReply(tab, generation, browser, frame, message);
          },
          [self](TabId tab, std::int64_t generation, const CefEngineAdapter::LoginPost& post) {
            self->LoginPostFinished(tab, generation, post);
          });
    }
    if (chrome_)
      adapter_->enable_close_presentation(
          [self](TabId tab, std::int64_t generation, std::int64_t request) {
            auto d = data();
            identity(d, tab, generation);
            d->SetDouble("close_request", static_cast<double>(request));
            log("close_presentation_queued", d);
            CefPostTask(TID_UI, new Task([self, tab, generation, request] {
                          self->PresentCloseSuccessor(tab, generation, request);
                        }));
          });
    if (chrome_ && dogfood_mode) {
      chrome_->EnableTransfer(
          [self](TabId tab, WorkspaceId destination) {
            auto target = destination ? ForWorkspace(destination) : nullptr;
            if (destination && !target)
              return std::string("대상 창을 더 이상 사용할 수 없습니다.");
            return self->FloatingEligibility(tab, target.get());
          },
          [self](TabId tab, WorkspaceId destination, std::size_t index, POINT point) {
            const auto state = self->service_->snapshot();
            const auto members = self->MoveMembers(tab);
            const auto source_order = state.workspaces.at(self->workspace_).tabs;
            const auto target_order = destination && state.workspaces.count(destination)
                                          ? state.workspaces.at(destination).tabs
                                          : std::vector<TabId>{};
            CefPostTask(
                TID_UI, new Task([self, tab, destination, index, point, members, source_order,
                                  target_order] {
                  if (!self->OwnWorkspace() || self->service_->moving())
                    return;
                  const auto state = self->service_->snapshot();
                  if (state.workspaces.at(self->workspace_).tabs != source_order)
                    return;
                  for (const auto& member : members)
                    if (!state.tabs.count(member.id) ||
                        state.tabs.at(member.id).runtime.generation != member.runtime.generation)
                      return;
                  auto target = destination ? ForWorkspace(destination) : nullptr;
                  if (destination && (!target || !state.workspaces.count(destination) ||
                                      state.workspaces.at(destination).tabs != target_order))
                    return;
                  self->Move(tab, target, index,
                             destination ? std::optional<Rect>{} : self->DetachBounds(point));
                }));
          });
      chrome_->EnableFloating([self](NativeChrome::FloatingAction action, TabId tab,
                                     WorkspaceId target, std::size_t index, POINT point) {
        return self->Floating(action, tab, target, index, point);
      });
    }
    if (dogfood_mode) {
      adapter_->enable_icons([self](TabId tab, std::int64_t generation, const std::string& url,
                                    CefRefPtr<CefImage> image) {
        CefPostTask(TID_UI, new Task([self, tab, generation, url, image] {
                      if (!self->service_ || !self->window_)
                        return;
                      const auto state = self->service_->snapshot();
                      const auto it = state.tabs.find(tab);
                      if (self->chrome_ && it != state.tabs.end() &&
                          it->second.runtime.generation == generation &&
                          it->second.favicon == url) {
                        self->chrome_->Favicon(tab, url, image);
                        self->CacheFavicon(it->second, url, image);
                      }
                    }));
      });
      adapter_->enable_page_tabs([self](TabId source, std::int64_t generation, std::int64_t token,
                                        bool select, const std::string& url) {
        CefPostTask(
            TID_UI, new Task([self, source, generation, token, select, url] {
              if (!self->service_ || !self->window_)
                return;
              const auto state = self->service_->snapshot();
              const auto it = state.tabs.find(source);
              if (self->stopping_ || self->window_pending_ || it == state.tabs.end() ||
                  it->second.runtime.generation != generation ||
                  (it->second.runtime.state != RuntimeState::LiveVisible &&
                   it->second.runtime.state != RuntimeState::LiveHidden)) {
                self->adapter_->reject_page_tab(token);
                return;
              }
              const auto result = self->Command(NewPageTab{source, generation, token, select, url});
              if (result.status != ResultStatus::Applied)
                self->adapter_->reject_page_tab(token);
              else {
                for (const auto& event : result.events)
                  if (event.kind == EventKind::TabCreated)
                    self->page_creations_.insert(event.tab);
                if (select) {
                  self->editing_url_ = false;
                  const auto current = self->service_->snapshot();
                  self->focus_when_created_ = {self->Active(),
                                               current.tabs.at(self->Active()).runtime.generation};
                }
                self->blank_focus_ = {};
                self->Save();
                self->Refresh();
              }
            }));
      });
    }
    if (download_mode) {
      const auto session = adapter_->enable_downloads(
          [self](DownloadEvent event) { self->QueueDownload(std::move(event)); });
      downloads_ = std::make_unique<DownloadController>(session, profile, *adapter_);
    }
    if (browsing_mode && !private_mode) {
      history_ = std::make_unique<BrowsingHistoryService>(*storage);
      bookmarks_ = std::make_unique<BookmarkService>(*storage);
    }
    if (chrome_) {
      if (bookmarks_) {
        chrome_->EnableBookmarks([self](NativeChrome::BookmarkCommand command, Bookmark row) {
          CefPostTask(TID_UI, new Task([self, command, row = std::move(row)] {
            self->BookmarkAction(command, row);
          }));
        });
        const auto prefs = BrowserSettings();
        chrome_->SetBookmarkBar(!prefs->HasKey("bookmark-bar") || prefs->GetBool("bookmark-bar"));
      }
      if (dogfood_mode && !private_mode) {
        chrome_->EnableWorkspaces([self] {
          std::vector<std::pair<WorkspaceId, std::string>> named;
          if (!self->OwnWorkspace())
            return named;
          const auto profile = self->CurrentProfile();
          for (const auto& [id, workspace] : self->service_->snapshot().workspaces)
            if (workspace.profile == profile && !workspace.name.empty())
              named.emplace_back(id, workspace.name);
          std::stable_sort(named.begin(), named.end(),
                           [](const auto& a, const auto& b) { return a.second < b.second; });
          return named;
        }, [self](WorkspaceId id) { self->OpenWorkspace(id); },
           [self](bool create) { self->EditWorkspaceName(create); });
      }
      std::function<std::vector<HistoryRecord>()> recent;
      if (history_)
        recent = [self] { return self->recent_history_; };
      chrome_->EnableHistory(std::move(recent), [self](std::string address) {
        CefPostTask(TID_UI, new Task([self, address = std::move(address)] {
          self->OpenInternalTab(address);
        }));
      }, [self](const std::string& address) -> CefRefPtr<CefImage> {
        const auto* icon = self->HistoryIcon(address);
        return icon ? icon->image : nullptr;
      });
    }
    if (service_->snapshot().profiles.empty())
      Command(CreateProfile{dogfood_mode ? "dogfood" : "runtime-bridge-test"});
    if (OwnWorkspace() && service_->snapshot().workspaces.at(workspace_).maximized)
      window->Maximize();
    if (dogfood_mode) {
      window->SetAccelerator(32, 'N', false, true, false, true);
      window->SetAccelerator(NativeChrome::kNewPrivateWindow, 'N', true, true, false, true);
      window->SetAccelerator(NativeChrome::kTaskManager, VK_ESCAPE, true, false, false, true);
      window->SetAccelerator(NativeChrome::kOpenPdf, 'O', false, true, false, true);
    }
    window->SetAccelerator(1, 'T', false, true, false, true);
    window->SetAccelerator(2, 'W', false, true, false, true);
    window->SetAccelerator(3, VK_TAB, false, true, false, true);
    window->SetAccelerator(4, 'L', false, true, false, true);
    window->SetAccelerator(5, VK_F11, false, false, false, true);
    if (chrome_) {
      window->SetAccelerator(30, VK_F10, true, false, false, true);
      window->SetAccelerator(31, VK_APPS, false, false, false, true);
    }
    if (navigation_mode) {
      window->SetAccelerator(6, 'D', false, false, true, true);
      window->SetAccelerator(7, VK_F6, false, false, false, true);
      window->SetAccelerator(8, VK_LEFT, false, false, true, true);
      window->SetAccelerator(9, VK_RIGHT, false, false, true, true);
      window->SetAccelerator(10, 'R', false, true, false, true);
      window->SetAccelerator(11, VK_F5, false, false, false, true);
    }
    if (primary_mode) {
      window->SetAccelerator(12, VK_TAB, true, true, false, true);
      window->SetAccelerator(NativeChrome::kReopenTabAccelerator, 'T', true, true, false, true);
      for (int key = '1'; key <= '9'; ++key)
        window->SetAccelerator(NativeChrome::kFirstNumberedTabAccelerator + key - '1', key, false,
                               true, false, true);
      window->SetAccelerator(20, 'F', false, true, false, true);
      window->SetAccelerator(21, 'G', false, true, false, true);
      window->SetAccelerator(22, 'G', true, true, false, true);
      window->SetAccelerator(23, VK_OEM_PLUS, false, true, false, true);
      window->SetAccelerator(24, VK_OEM_MINUS, false, true, false, true);
      window->SetAccelerator(25, '0', false, true, false, true);
      window->SetAccelerator(26, VK_ADD, false, true, false, true);
      window->SetAccelerator(27, VK_SUBTRACT, false, true, false, true);
      window->SetAccelerator(29, VK_OEM_PLUS, true, true, false, true);
      window->SetAccelerator(60, 'M', true, true, false, true);
      window->SetAccelerator(61, VK_F12, true, true, false, true);
      window->SetAccelerator(62, VK_F12, false, false, false, true);
      window->SetAccelerator(63, 'I', true, true, false, true);
      window->SetAccelerator(64, 'H', false, true, false, true);
      window->SetAccelerator(65, 'P', false, true, false, true);
      if (bookmarks_)
        window->SetAccelerator(NativeChrome::kBookmarksManager, 'O', true, true, false, true);
      window->SetAccelerator(13, 'S', false, true, false, true);
      if (browsing_mode) {
        window->SetAccelerator(14, 'D', false, true, false, true);
      }
      if (download_mode) {
        window->SetAccelerator(15, 'J', false, true, false, true);
        // Disposable download protocol only: reuse the existing renderer-crash diagnostic.
        if (!dogfood_mode)
          window->SetAccelerator(17, 'K', true, true, false, true);
      }
      if (!prepared_ && close_flicker_test.empty() && !automated && !navigation_auto &&
          !page_auto && (download_test.empty() || download_test == "manual")) {
        if (!OwnWorkspace())
          New();
        else if (restore_workspace) {
          log("startup_restore_enter");
          Restore();
          log("startup_restore_return");
        } else
          Status(dogfood_mode
                     ? "저장된 탭을 열려면 Ctrl+Shift+R을 누르세요."
                     : "Saved Workspace requires explicit --restore-workspace launch selection");
      }
    }
    log("startup_show_enter");
    if (!prepared_)
      window->Show();
    log("startup_show_return");
    log("startup_refresh_enter");
    Refresh();
    log("startup_refresh_return");
    auto environment = data();
    environment->SetDouble("display_scale", window->GetDisplay()->GetDeviceScaleFactor());
    log("window_created", environment);
    startup_finished_ = true;
    SnapshotLog("loaded_logical_state");
    CefPostTask(TID_UI, new Task([self] { self->Tick(); }));
  }
  void PresentCloseSuccessor(TabId tab, std::int64_t generation, std::int64_t request) {
    auto d = data();
    identity(d, tab, generation);
    d->SetDouble("close_request", static_cast<double>(request));
    log("close_presentation_executing", d);
    if (!chrome_ || !service_ || stopping_ || window_pending_ || request <= 0 ||
        service_->pending_closes() != 1 || Active() != tab)
      return;
    const auto state = service_->snapshot();
    const auto found = state.tabs.find(tab);
    if (state.lifecycle != BrowserLifecycle::Running || found == state.tabs.end() ||
        found->second.runtime.generation != generation)
      return;
    const auto& workspace = state.workspaces.at(found->second.workspace);
    if (workspace.state != WorkspaceState::Active || workspace.tabs.size() < 2)
      return;
    const auto next = close_successor(state, tab);
    const auto& candidate = state.tabs.at(next);
    if (candidate.runtime.state != RuntimeState::LiveHidden &&
        candidate.runtime.state != RuntimeState::LiveVisible)
      return;
    const auto survivor = adapter_->browser(next, candidate.runtime.generation);
    if (!survivor || !survivor->IsValid() || survivor->GetHost()->IsReadyToBeClosed())
      return;
    // Match Domain's successor choice without deleting the closing Tab before Closed.
    // shortcut: selection has no frame-presented acknowledgment; replace only with a verified
    // signal.
    if (Command(SelectTab{next, Now()}).status == ResultStatus::Applied) {
      adapter_->focus(next, candidate.runtime.generation);
      SnapshotLog("close_successor_presented");
    }
  }
  void Queue(EngineEvent event) {
    if (service_ && service_->moving()) {
      transfer_callbacks.push_back(std::move(event));
      return;
    }
    if (const auto owner = ForTab(event.tab); owner && owner.get() != this) {
      owner->Queue(std::move(event));
      return;
    }
    if (event.kind == EngineEventKind::Navigation || event.kind == EngineEventKind::Crashed ||
        event.kind == EngineEventKind::Created || event.kind == EngineEventKind::Closed ||
        event.kind == EngineEventKind::CreationFailed || event.kind == EngineEventKind::CloseCancelled) {
      if (debug_events_.size() == 96)
        debug_events_.pop_front();
      debug_events_.push_back({event.kind, event.tab, event.generation,
                               GetTickCount64() - epoch, event.http_status, event.navigation_error});
    }
    auto d = data();
    identity(d, event.tab, event.generation);
    d->SetInt("kind", static_cast<int>(event.kind));
    d->SetDouble("close_request", static_cast<double>(event.close_request));
    d->SetBool("loading", event.loading);
    if (event.kind == EngineEventKind::FindResult || event.kind == EngineEventKind::ZoomResult ||
        event.kind == EngineEventKind::PageDocument || event.kind == EngineEventKind::PageReady) {
      d->SetInt("browser_id", event.browser_id);
      d->SetDouble("document", static_cast<double>(event.document));
      d->SetDouble("page_request", static_cast<double>(event.page_request));
      d->SetInt("find_identifier", event.find_identifier);
      d->SetInt("find_count", event.find_count);
      d->SetInt("find_ordinal", event.find_ordinal);
      d->SetBool("find_final", event.find_final);
      d->SetDouble("zoom_level", event.zoom_level);
    }
    if (event.kind == EngineEventKind::Navigation) {
      d->SetDouble("navigation_request", static_cast<double>(event.navigation_request));
      d->SetDouble("navigation_sequence", static_cast<double>(event.navigation_sequence));
      d->SetBool("committed", event.committed);
      d->SetBool("back", event.can_go_back);
      d->SetBool("forward", event.can_go_forward);
      d->SetInt("error", event.navigation_error);
      d->SetBool("uncertain", event.navigation_uncertain);
      d->SetInt("http_status", event.http_status);
      // Only deterministic loopback fixture addresses enter committed evidence.
      if (event.url.starts_with("http://127.0.0.1:8770/") ||
          event.url.starts_with("http://localhost:8770/")) {
        const auto path = event.url.substr(event.url.find('/', 7));
        d->SetString("fixture_url", path.substr(0, path.find_first_of("?#")));
      }
    }
    log("engine_callback_queued", d);
    CefRefPtr<Session> self = this;
    CefPostTask(
        TID_UI, new Task([self, event = std::move(event)] {
          if (!self->service_)
            return;
          if (self->service_->moving() ||
              (ForTab(event.tab) && ForTab(event.tab).get() != self.get())) {
            self->Queue(event);
            return;
          }
          bool accept = true;
          if (event.kind == EngineEventKind::ContentFocused) {
            const auto native = self->adapter_->browser(event.tab, event.generation);
            const auto view = native ? CefBrowserView::GetForBrowser(native) : nullptr;
            accept = view && view->IsDrawn() && view->HasFocus() && self->window_->IsActive() &&
                     self->window_->IsEnabled();
          }
          Outcome outcome;
          outcome.status = ResultStatus::Stale;
          if (accept)
            outcome = self->service_->engine_event(event);
          if (event.kind == EngineEventKind::ContentFocused &&
              outcome.status == ResultStatus::Applied) {
            auto focus = data();
            identity(focus, event.tab, event.generation);
            log(split_poc ? "split_poc_focus_selected" : "split_pane_focused", focus);
            self->Save();
          }
          auto d = data();
          identity(d, event.tab, event.generation);
          d->SetInt("kind", static_cast<int>(event.kind));
          d->SetInt("result", static_cast<int>(outcome.status));
          if (event.kind == EngineEventKind::Navigation) {
            d->SetDouble("navigation_request", static_cast<double>(event.navigation_request));
            d->SetDouble("navigation_sequence", static_cast<double>(event.navigation_sequence));
          }
          log("engine_event_processed", d);
          if (self->history_ && outcome.status == ResultStatus::Applied &&
              successful_visit(event)) {
            const auto state = self->service_->snapshot();
            const auto profile = state.workspaces.at(state.tabs.at(event.tab).workspace).profile;
            const auto time = self->Now();
            self->DataWrite([profile, event, time](Store& s) {
              s.visit(profile, event.url, event.title, time);
            });
            ++history_revision;
            log("history_visit_accepted");
          }
          self->DrainEvents();
          if (event.kind == EngineEventKind::CloseCancelled ||
              event.kind == EngineEventKind::CloseFailed ||
              event.kind == EngineEventKind::Crashed ||
              event.kind == EngineEventKind::CreationFailed)
            self->window_pending_ = false;
          if (self->service_->snapshot().lifecycle != BrowserLifecycle::Running) {
            self->window_pending_ = false;
            self->stopping_ = true;
          }
          if (event.kind == EngineEventKind::Closed ||
              event.kind == EngineEventKind::CloseCancelled ||
              event.kind == EngineEventKind::CloseFailed) {
            self->SnapshotLog("close_result_state");
            self->Save();
            if (!self->OwnWorkspace())
              self->Shutdown();
          }
          const bool page_created =
              event.kind == EngineEventKind::Created && self->page_creations_.erase(event.tab) != 0;
          const bool blank_focus =
              dogfood_mode && !page_created && event.kind == EngineEventKind::Created &&
              outcome.status == ResultStatus::Applied && self->Active() == event.tab &&
              (self->blank_focus_ == std::make_pair(event.tab, event.generation) ||
               self->service_->snapshot().tabs.at(event.tab).url == "about:blank" ||
               self->service_->snapshot().tabs.at(event.tab).url == newtab_url);
          if (blank_focus)
            self->editing_url_ = true;
          if (blank_focus)
            self->blank_focus_ = {event.tab, event.generation};
          self->Refresh();
          if (event.kind == EngineEventKind::Created &&
              self->focus_when_created_ == std::make_pair(event.tab, event.generation)) {
            self->focus_when_created_ = {};
            if (self->Active() == event.tab && !self->editing_url_)
              self->adapter_->focus(event.tab, event.generation);
          }
          if (blank_focus) {
            // Browser creation/Show has now completed; do not select a draft already being typed.
            self->url_->RequestFocus();
            if (self->url_->GetText().ToString() == "about:blank") {
              self->url_->SelectAll(false);
              self->queries_.remember_selection(true);
            }
            log("dogfood_blank_omnibox_focused");
          }
          if (dogfood_focus_check && event.kind == EngineEventKind::PageReady &&
              self->Active() == event.tab) {
            dogfood_focus_check = false;
            CefPostTask(TID_UI, new Task([self] {
                          auto d = data();
                          d->SetBool("address_focused", self->url_->HasFocus());
                          d->SetBool("window_active", self->window_->IsActive());
                          log("dogfood_focus_check", d);
                          if (!self->url_->HasFocus())
                            exit_result = 12;
                          self->Shutdown();
                        }));
          }
          if (event.kind == EngineEventKind::Navigation && event.committed &&
              outcome.status == ResultStatus::Applied)
            self->Save();
        }));
  }
  void Probe(TabId tab, std::int64_t gen, const std::string& json) {
    if (json.size() > 4096)
      return;
    auto parsed = CefParseJSON(json, JSON_PARSER_RFC);
    if (!parsed || parsed->GetType() != VTYPE_DICTIONARY)
      return;
    const auto input = parsed->GetDictionary();
    auto safe = data();
    identity(safe, tab, gen);
    if (split_v1_test && input->GetBool("newtab")) {
      for (const char* name :
           {"checks", "innerWidth", "innerHeight", "search_width", "search_height", "search_y",
            "tile_width", "tile_height", "circle_width", "items"})
        if (input->GetType(name) == VTYPE_INT || input->GetType(name) == VTYPE_DOUBLE)
          safe->SetDouble(name, input->GetType(name) == VTYPE_INT ? input->GetInt(name)
                                                                  : input->GetDouble(name));
      for (const char* name : {"passed", "no_overflow", "center_ok", "fallback", "dialog_open"})
        if (input->GetType(name) == VTYPE_BOOL)
          safe->SetBool(name, input->GetBool(name));
      log("newtab_test_probe", safe);
      return;
    }
    for (const char* name : {"counter", "ticks", "loads", "scrollY", "input_length", "probe_seq",
                             "innerWidth", "innerHeight", "resize_count", "keys", "scroll_events",
                             "history_moves", "raf_frames", "visibility_changes", "previous_loads",
                             "dom_initializations", "navigation_entries", "navigation_type"})
      if (input->GetType(name) == VTYPE_INT || input->GetType(name) == VTYPE_DOUBLE)
        safe->SetDouble(
            name, input->GetType(name) == VTYPE_INT ? input->GetInt(name) : input->GetDouble(name));
    for (const char* name : {"session_present", "persistent_present", "storage_present", "visible",
                             "focused", "guarded", "activation", "input_ok"})
      if (input->GetType(name) == VTYPE_BOOL)
        safe->SetBool(name, input->GetBool(name));
    const auto nonce = input->GetString("nonce").ToString();
    if (nonce.size() == 16 && nonce.find_first_not_of("0123456789abcdef") == std::string::npos)
      safe->SetString("nonce", nonce);
    probes_[tab] = {gen, safe->GetDouble("counter")};
    if (split_poc)
      split_probes_[tab] = safe->Copy(false);
    log("fixture_probe", safe);
  }
  Outcome Command(const browser::Command& command) {
    if (!service_ || fatal_)
      return {};
    if (const auto close = std::get_if<CloseTab>(&command);
        dogfood_mode && close && OwnWorkspace() && DownloadBusy() && !DownloadBusy(close->tab)) {
      const auto state = service_->snapshot();
      const auto& tabs = state.workspaces.at(workspace_).tabs;
      if (tabs.size() == 1 && tabs.front() == close->tab) {
        ShowDownloadWindowNotice();
        return {};
      }
    }
    const auto outcome = service_->command(command);
    if (!workspace_)
      for (const auto& event : outcome.events)
        if (event.kind == EventKind::WorkspaceCreated)
          workspace_ = event.workspace;
    auto d = data();
    d->SetInt("result", static_cast<int>(outcome.status));
    d->SetString("reason", outcome.reason);
    log("command_result", d);
    for (const auto& request : outcome.engine_requests) {
      if (request.action == EngineAction::RequestClose) {
        auto close = data();
        identity(close, request.tab, request.generation);
        close->SetDouble("close_request", static_cast<double>(request.close_request));
        log("close_requested", close);
        SnapshotLog("close_pending_state");
      }
    }
    DrainEvents();
    if (chrome_ && outcome.status == ResultStatus::Applied && !save_error_)
      chrome_->Notice("");
    Refresh();
    return outcome;
  }
  void DrainEvents() {
    while (auto event = service_->take_event()) {
      auto d = data();
      d->SetDouble("event_sequence", static_cast<double>(event->sequence));
      d->SetInt("kind", static_cast<int>(event->kind));
      d->SetDouble("revision", static_cast<double>(event->revision));
      d->SetDouble("workspace", static_cast<double>(event->workspace.value));
      d->SetDouble("tab", static_cast<double>(event->tab.value));
      log("domain_event", d);
    }
  }
  void New() {
    if (!service_ || stopping_)
      return;
    const auto state = service_->snapshot();
    const auto url = dogfood_mode && !state.workspaces.empty() ? std::string(newtab_url)
                     : primary_mode                            ? start_url
                                                               : url_->GetText().ToString();
    if (!OwnWorkspace()) {
      Command(CreateWorkspace{state.profiles.begin()->first, url});
      if (private_mode && private_start_tab_mode == TabMode::Vertical)
        Command(SetTabMode{workspace_, private_start_tab_mode});
      Ready();
    } else {
      const auto& w = state.workspaces.at(workspace_);
      if (w.state != WorkspaceState::Active) {
        Status(dogfood_mode ? "먼저 Ctrl+Shift+R로 저장된 탭을 복원하세요." : "Use Restore first");
        return;
      }
      Command(NewTab{w.id, url, true});
    }
    if (dogfood_mode && Active())
      blank_focus_ = {Active(), service_->snapshot().tabs.at(Active()).runtime.generation};
    else if (Active())
      focus_when_created_ = {Active(), service_->snapshot().tabs.at(Active()).runtime.generation};
    Save();
    if (dogfood_mode) {
      CloseSuggestions();
      SetAddress(url);
      editing_url_ = true;
      url_->RequestFocus();
      url_->SelectAll(false);
      queries_.remember_selection(true);
    }
  }
  void Ready() {
    const auto state = service_->snapshot();
    if (state.workspaces.empty())
      return;
    const auto& w = state.workspaces.at(workspace_);
    Command(WorkspaceReady{w.id, w.restore_generation});
    const auto ready = service_->snapshot();
    if (Active())
      focus_when_created_ = {Active(), ready.tabs.at(Active()).runtime.generation};
  }
  void Restore() {
    if (stopping_ || service_->snapshot().workspaces.empty())
      return;
    const auto w = service_->snapshot().workspaces.at(workspace_);
    Command(RestoreWorkspace{w.id});
    Ready();
    Save();
  }
  Snapshot Presentation() const {
    if (transfer_ && transfer_->provisional && transfer_->native_owner.get() != this) {
      auto source = transfer_->original;
      const auto& candidate = service_->move_candidate();
      if (candidate.workspaces.count(workspace_)) {
        source.workspaces.at(workspace_).active_tab =
            candidate.workspaces.at(workspace_).active_tab;
        for (auto& [id, tab] : source.tabs)
          if (candidate.tabs.count(id) && candidate.tabs.at(id).workspace == workspace_)
            tab.runtime = candidate.tabs.at(id).runtime;
      }
      return source;
    }
    if (drag_presentation_)
      return *drag_presentation_;
    return prepared_ && service_->moving() ? service_->move_candidate() : service_->snapshot();
  }
  TabId Active() const {
    const auto state = Presentation();
    const auto w = state.workspaces.find(workspace_);
    return w == state.workspaces.end() ? TabId{} : w->second.active_tab;
  }
  void Select(TabId tab, bool focus = true) {
    if (!service_ || !window_)
      return;
    if (const auto owner = ForTab(tab); owner && owner.get() != this) {
      CloseSuggestions();
      owner->window_->Activate();
      owner->Select(tab);
      return;
    }
    blank_focus_ = {};
    if (chrome_)
      chrome_->HideBookmarkEditor();
    CloseDownloads(false);
    CloseSuggestions();
    editing_url_ = false;
    Command(SelectTab{tab, static_cast<std::int64_t>(GetTickCount64() - epoch)});
    const auto state = service_->snapshot();
    if (focus && state.tabs.count(tab))
      adapter_->focus(tab, state.tabs.at(tab).runtime.generation);
    if (focus && state.tabs.count(tab) && state.tabs.at(tab).runtime.state == RuntimeState::Creating)
      focus_when_created_ = {tab, state.tabs.at(tab).runtime.generation};
    Save();
  }
  void CloseActive() {
    if (stopping_ || !Active())
      return;
    Command(CloseTab{Active()});
    Save();
    if (!OwnWorkspace())
      Shutdown();
  }
  void ReopenTab() {
    if (stopping_ || window_pending_ || !OwnWorkspace())
      return;
    if (service_->reopen_tab(workspace_).status != ResultStatus::Applied)
      return;
    CloseDownloads(false);
    CloseSuggestions();
    editing_url_ = false;
    const auto state = service_->snapshot();
    const auto tab = state.workspaces.at(workspace_).active_tab;
    focus_when_created_ = {tab, state.tabs.at(tab).runtime.generation};
    DrainEvents();
    Refresh();
    Save();
  }
  void Geometry() {
    if (!window_ || !OwnWorkspace() || stopping_ || service_->moving() ||
        (chrome_ && chrome_->drag_active()))
      return;
    if (!window_->IsMaximized() && !window_->IsMinimized() && !window_->IsFullscreen())
      normal_ = window_->GetBounds();
    const auto wid = workspace_;
    Command(SetWindowState{
        wid, {normal_.x, normal_.y, normal_.width, normal_.height}, window_->IsMaximized()});
  }
  void Save() {
    if (!service_ || service_->moving() || prepared_)
      return;
    const auto revision = service_->snapshot().revision;
    if (!save_error_ && revision <= submitted_)
      return;
    pending_.push_back({revision, service_->save()});
    submitted_ = revision;
    auto d = data();
    d->SetDouble("revision", static_cast<double>(revision));
    log("save_submitted", d);
  }
  void ShowDownloadWindowNotice() {
    if (close_confirmation_)
      return;
    close_confirmation_ = true;
    CefRefPtr<Session> self = this;
    if (!ShowShellDialog(window_, "다운로드 진행 중",
                         {"다운로드가 끝날 때까지 기다리거나 취소하세요."}, "확인", {},
                         [self](bool) { self->close_confirmation_ = false; }))
      close_confirmation_ = false;
  }
  void Shutdown() {
    RevokeLoginObservation();
    login_attempt_.reset();
    login_fill_.reset();
    if (chrome_)
      chrome_->HideLoginPanel();
    if (stopping_ || window_pending_ || close_confirmation_ || !service_)
      return;
    if (service_->moving()) {
      Status("탭 이동이 끝난 뒤 이 창을 닫으세요.");
      return;
    }
    if (!OwnWorkspace()) {
      stopping_ = true;
      Save();
      return;
    }
    CloseSuggestions();
    CloseDownloads(false);
    Geometry();
    if (dogfood_mode && DownloadBusy()) {
      ShowDownloadWindowNotice();
      return;
    }
    bool sequential = false;
    if (dogfood_mode) {
      const auto state = service_->snapshot();
      const auto live =
          std::count_if(state.tabs.begin(), state.tabs.end(), [this](const auto& pair) {
            const auto phase = pair.second.runtime.state;
            return pair.second.workspace == workspace_ &&
                   (phase == RuntimeState::LiveVisible || phase == RuntimeState::LiveHidden);
          });
      sequential = live > 1;
    }
    // Release the owned native editor before CEF starts closing the browser views.
    memo_close_suspended_ = CloseMemos(true);
    const auto outcome = service_->snapshot().workspaces.size() > 1
                             ? service_->close_workspace(workspace_, sequential)
                             : service_->command(sequential ? browser::Command{SequentialShutdown{}}
                                                            : browser::Command{BeginShutdown{}});
    auto d = data();
    d->SetInt("result", static_cast<int>(outcome.status));
    d->SetString("reason", outcome.reason);
    log("window_close_requested", d);
    DrainEvents();
    if (outcome.status != ResultStatus::Applied) {
      if (std::exchange(memo_close_suspended_, false))
        RestoreMemos();
      Status(dogfood_mode ? "창을 닫을 수 없습니다. 현재 탭 작업이 끝나면 다시 시도하세요."
                          : outcome.reason);
      SnapshotLog("window_close_refused");
      return;
    }
    window_pending_ = service_->pending_closes() != 0;
    const auto state = service_->snapshot();
    stopping_ = state.lifecycle != BrowserLifecycle::Running ||
                state.workspaces.at(workspace_).state == WorkspaceState::Suspended;
    Save();
    Refresh();
    if (stopping_ && !chrome_)
      Status("탭을 닫고 저장하는 중입니다.");
    SnapshotLog("shutdown_intent");
  }
  bool CanClose(CefRefPtr<CefWindow>) override {
    if (allow_close_) {
      if (chrome_)
        chrome_->RemoveCaptionHook();
      return true;
    }
    if (chrome_ && chrome_->drag_active())
      chrome_->CancelTabDrag();
    for (const auto& owner : windows)
      if (owner->transfer_ && owner->transfer_->provisional &&
          (owner.get() == this || owner->transfer_->floating.get() == this ||
           owner->transfer_->native_owner.get() == this ||
           owner->transfer_->destination.get() == this)) {
        owner->chrome_->CancelTabDrag();
        if (prepared_)
          return false;
        break;
      }
    CefRefPtr<Session> self = this;
    CefPostTask(TID_UI, new Task([self] { self->Shutdown(); }));
    return false;
  }
  void OnWindowDestroyed(CefRefPtr<CefWindow>) override {
    CloseMemos();
    RevokeLoginObservation();
    login_attempt_.reset();
    login_fill_.reset();
    if (downloads_) {
      downloads_->shutdown();
      adapter_->shutdown_downloads();
      downloads_.reset();
    }
    CloseSuggestions();
    log("window_destroyed");
    if (chrome_) {
      chrome_->HideLoginPanel();
      chrome_->Detach();
      chrome_ = nullptr;
    }
    window_ = nullptr;
    tabs_ = nullptr;
    toolbar_ = nullptr;
    host_ = nullptr;
    root_ = nullptr;
    status_ = nullptr;
    url_ = nullptr;
    service_.reset();
    adapter_.reset();
    windows.erase(std::remove_if(windows.begin(), windows.end(),
                                 [this](const auto& owner) { return owner.get() == this; }),
                  windows.end());
    if (windows.empty()) {
      while (!devtools_docks.empty())
        CloseDevToolsDock(devtools_docks.begin()->first);
      for (const char* host : {"downloads", "newtab", "settings", "userscripts", "history", "bookmarks"})
        ShellRequestContext()->RegisterSchemeHandlerFactory("browser", host, nullptr);
      runtime.reset();
      auto manager = std::exchange(task_manager_window, nullptr);
      task_metrics = nullptr;
      if (!manager || !manager->CloseForShutdown())
        CefQuitMessageLoop();
    }
  }
  void OnWindowBoundsChanged(CefRefPtr<CefWindow>, const CefRect&) override {
    if (!startup_finished_)
      log("startup_bounds_callback_enter");
    Layout();
    if (!startup_finished_)
      log("startup_bounds_callback_return");
  }
  void OnThemeColorsChanged(CefRefPtr<CefWindow>, bool) override {
    if (chrome_)
      chrome_->Theme();
  }
  void OnWindowFullscreenTransition(CefRefPtr<CefWindow>, bool completed) override {
    CloseDownloads(false);
    auto d = data();
    d->SetBool("completed", completed);
    d->SetBool("fullscreen", window_->IsFullscreen());
    log("fullscreen_transition", d);
    Layout();
  }
  void OnButtonPressed(CefRefPtr<CefButton> button) override {
    const int id = button->GetID();
    CefRefPtr<Session> self = this;
    CefPostTask(TID_UI, new Task([self, id] { self->Action(id); }));
  }
  bool OnAccelerator(CefRefPtr<CefWindow>, int id) override {
    if ((id == 30 || id == 31) && (!chrome_ || !url_ || !url_->HasFocus()))
      return false;
    if (id == 28 && (Composing() || (url_ && url_->HasFocus())))
      return false;
    CefRefPtr<Session> self = this;
    CefPostTask(TID_UI, new Task([self, id] {
                  if (!self->service_ || !self->window_)
                    return;
                  if (id == NativeChrome::kTaskManager || id == NativeChrome::kOpenPdf) {
                    self->ShellAction(id);
                    return;
                  }
                  if (id >= 60 && id <= 63) {
                    self->ShellAction(id == 60 ? 331 : id == 61 ? 332 : 334);
                    return;
                  }
                  if (id == 64 || id == 65) {
                    self->ShellAction(id == 64 ? 335 : 336);
                    return;
                  }
                  if (id == 4601) {
                    if (self->chrome_)
                      self->chrome_->CancelTabDrag();
                    return;
                  }
                  if (id == 30 || id == 31) {
                    self->CloseSuggestions();
                    if (self->chrome_)
                      self->chrome_->ShowAddressMenu();
                    return;
                  }
                  if (id >= 20 && id <= 29) {
                    self->FindAction(id == 20               ? PageAction::OpenFind
                                     : id == 21             ? PageAction::NextFind
                                     : id == 22             ? PageAction::PreviousFind
                                     : id == 24 || id == 27 ? PageAction::ZoomOut
                                     : id == 25             ? PageAction::ZoomReset
                                     : id == 28             ? PageAction::CloseFind
                                                            : PageAction::ZoomIn);
                    return;
                  }
                  if (id == 1)
                    self->New();
                  if (id == 32)
                    self->NewWindow();
                  if (id == NativeChrome::kNewPrivateWindow)
                    self->NewPrivateWindow();
                  if (id == 2)
                    self->CloseActive();
                  if (id == NativeChrome::kReopenTabAccelerator) {
                    self->ReopenTab();
                    return;
                  }
                  const int number = id - NativeChrome::kFirstNumberedTabAccelerator;
                  if (number >= 0 && number < 9) {
                    const auto state = self->service_->snapshot();
                    const auto workspace = state.workspaces.find(self->workspace_);
                    if (!self->stopping_ && !self->window_pending_ &&
                        workspace != state.workspaces.end() &&
                        workspace->second.state == WorkspaceState::Active) {
                      const auto& order = workspace->second.tabs;
                      if (!order.empty() &&
                          (number == 8 || static_cast<std::size_t>(number) < order.size()))
                        self->Select(number == 8 ? order.back() : order[number]);
                    }
                    return;
                  }
                  if ((id == 3 || id == 12) && self->Active()) {
                    const auto w = self->service_->snapshot().workspaces.at(self->workspace_);
                    auto it = std::find(w.tabs.begin(), w.tabs.end(), w.active_tab);
                    self->Select(w.tabs[(static_cast<std::size_t>(it - w.tabs.begin()) +
                                         (id == 12 ? w.tabs.size() - 1 : 1)) %
                                        w.tabs.size()]);
                  }
                  if (id == 4 || id == 6 || id == 7) {
                    self->FocusAddress();
                  }
                  if (id == 5)
                    self->Fullscreen();
                  if (id == 13) {
                    self->Geometry();
                    self->Save();
                    self->RetryData();
                    if (const auto owner = ShortcutDataOwner(self->CurrentProfile());
                        owner && owner.get() != self.get())
                      owner->RetryData();
                  }
                  if (id == 14)
                    self->BookmarkCurrentPage();
                  if (id == 15)
                    self->OpenDownloadsTab();
                  if (id == NativeChrome::kBookmarksManager)
                    self->ShellAction(id);
                  if (id == 16)
                    self->CloseDownloads(true);
                  if (id == 17 && download_mode)
                    self->Crash();
                  if (id == 18 && dogfood_mode)
                    self->Restore();
                  if (id == 8)
                    self->Navigation(41);
                  if (id == 9)
                    self->Navigation(42);
                  if (id == 10 || id == 11)
                    self->Navigation(43);
                }));
    return true;
  }
  bool Composing() const {
    const HWND focus = GetFocus();
    const HIMC context = focus ? ImmGetContext(focus) : nullptr;
    if (!context)
      return false;
    const auto size = ImmGetCompositionStringW(context, GCS_COMPSTR, nullptr, 0);
    ImmReleaseContext(focus, context);
    return size > 0;
  }
  void SetAddress(const std::string& text) {
    const auto display = text == newtab_url ? std::string{} : text;
    if (display.empty()) {
      // CEF154's SetText wrapper rejects empty strings; use its native edit command.
      setting_address_ = true;
      url_->SelectAll(false);
      url_->ExecuteCommand(CEF_TFC_DELETE);
      setting_address_ = false;
    } else
      url_->SetText(display);
    queries_.remember_input(display);
    suggestion_text_edit_ = false;
  }
  void FocusAddress() {
    CloseDownloads(false);
    window_->Activate();
    editing_url_ = true;
    url_->RequestFocus();
    url_->SelectAll(false);
    queries_.remember_selection(true);
  }
  void OnFocus(CefRefPtr<CefView> view) override {
    if (chrome_)
      chrome_->RefreshOmnibox();
    if (url_ && view.get() == url_.get()) {
      CloseDownloads(false);
      editing_url_ = true;
      queries_.remember_input(url_->GetText().ToString());
      suggestion_text_edit_ = false;
    }
  }
  void OnBlur(CefRefPtr<CefView> view) override {
    if (chrome_ && url_ && view.get() == url_.get()) {
      CefRefPtr<Session> self = this;
      CefPostTask(TID_UI, new Task([self] {
                    if (!self->url_ || self->url_->HasFocus())
                      return;
                    self->CloseSuggestions();
                    self->editing_url_ = false;
                    self->Refresh();
                    self->chrome_->RefreshOmnibox();
                  }));
    }
  }
  void OnAfterUserAction(CefRefPtr<CefTextfield> field) override {
    if (setting_address_)
      return;
    if (field->GetID() == 32) {
      if (!Composing())
        FindAction(PageAction::QueryFind, std::exchange(find_paste_, false));
      return;
    }
    editing_url_ = true;
    const auto input = url_->GetText().ToString();
    const auto range = url_->GetSelectedRange();
    if (browsing_mode && queries_.edited(input, std::exchange(suggestion_text_edit_, false),
                                         range.from != range.to)) {
      const bool composing = Composing();
      const bool retain_tail = !suggestions_result_.empty() && suggestions_result_.front().search;
      CloseSuggestions(input.empty() || composing);
      suggestion_editing_ = query_dirty_ = !input.empty();
      if (suggestion_editing_ && !composing) {
        suggestions_result_ = rank_suggestions(CurrentProfile(), input, {}, {}, {});
        query_result_generation_ = queries_.generation();
        ShowSuggestions(retain_tail && !suggestions_result_.empty() &&
                        suggestions_result_.front().search);
        if (!suggestions_result_.empty())
          log("suggestion_input_presented");
      }
    }
  }
  bool OnKeyEvent(CefRefPtr<CefTextfield> field, const CefKeyEvent& event) override {
    if (chrome_ && chrome_->menu_open())
      return false;
    if (field->GetID() == 31 && event.type == KEYEVENT_RAWKEYDOWN &&
        (event.windows_key_code == VK_LEFT || event.windows_key_code == VK_RIGHT ||
         event.windows_key_code == VK_HOME || event.windows_key_code == VK_END))
      queries_.remember_selection(false);
    if (field->GetID() == 31 &&
        ((event.type == KEYEVENT_CHAR && event.character >= 32 &&
          !(event.modifiers & (EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN))) ||
         (event.type == KEYEVENT_RAWKEYDOWN &&
          (event.windows_key_code == VK_BACK || event.windows_key_code == VK_DELETE ||
           ((event.modifiers & EVENTFLAG_CONTROL_DOWN) &&
            (event.windows_key_code == 'V' || event.windows_key_code == 'X'))))))
      suggestion_text_edit_ = true;
    if (field->GetID() == 32) {
      if (event.type != KEYEVENT_RAWKEYDOWN || Composing() ||
          event.windows_key_code == VK_PROCESSKEY)
        return false;
      if (event.windows_key_code == VK_RETURN || event.windows_key_code == VK_ESCAPE) {
        CefRefPtr<Session> self = this;
        const bool close = event.windows_key_code == VK_ESCAPE;
        const bool previous = event.modifiers & EVENTFLAG_SHIFT_DOWN;
        CefPostTask(TID_UI, new Task([self, close, previous] {
                      if (!close)
                        self->FindAction(PageAction::QueryFind);
                      self->FindAction(close      ? PageAction::CloseFind
                                       : previous ? PageAction::PreviousFind
                                                  : PageAction::NextFind);
                    }));
        return true;
      }
      return false;
    }
    if (!navigation_mode || event.type != KEYEVENT_RAWKEYDOWN || Composing() ||
        event.windows_key_code == VK_PROCESSKEY)
      return false;
    // Tab belongs to native focus traversal; Right completes only a selected row at the text end.
    if (browsing_mode && event.windows_key_code == VK_RIGHT && selected_suggestion_ >= 0 &&
        !suggestions_result_.empty() && queries_.accepts(query_result_generation_) &&
        !(event.modifiers & (EVENTFLAG_SHIFT_DOWN | EVENTFLAG_CONTROL_DOWN | EVENTFLAG_ALT_DOWN))) {
      const auto range = url_->GetSelectedRange();
      if (range.from == range.to && range.to == url_->GetText().length()) {
        CompleteSuggestion();
        return true;
      }
    }
    if (browsing_mode && !suggestions_result_.empty() &&
        (event.windows_key_code == VK_UP || event.windows_key_code == VK_DOWN)) {
      const auto count = static_cast<int>(suggestions_result_.size());
      selected_suggestion_ =
          event.windows_key_code == VK_DOWN
              ? (selected_suggestion_ + 1) % count
              : (selected_suggestion_ <= 0 ? count - 1 : selected_suggestion_ - 1);
      if (chrome_)
        chrome_->SelectSuggestion(selected_suggestion_);
      log("suggestion_keyboard_selected");
      return true;
    }
    if (event.windows_key_code == VK_RETURN || event.windows_key_code == VK_ESCAPE) {
      const bool enter = event.windows_key_code == VK_RETURN;
      CefRefPtr<Session> self = this;
      CefPostTask(TID_UI, new Task([self, enter] {
                    if (enter)
                      self->ExecuteSuggestion();
                    else
                      self->RevertOmnibox();
                  }));
      return true;
    }
    return false;
  }
  bool OnKeyEvent(CefRefPtr<CefWindow>, const CefKeyEvent& event) override {
    if (chrome_ && chrome_->menu_open())
      return false;
    if (event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == VK_F4)
      log((event.modifiers & EVENTFLAG_ALT_DOWN) ? "views_alt_f4" : "views_plain_f4");
    if (chrome_ && event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == VK_ESCAPE &&
        chrome_->CancelTabDrag())
      return true;
    if (chrome_ && Active() && service_->page_state(Active()).visible &&
        event.type == KEYEVENT_RAWKEYDOWN && event.windows_key_code == VK_ESCAPE && !Composing()) {
      FindAction(PageAction::CloseFind);
      return true;
    }
    if (navigation_mode && event.type == KEYEVENT_RAWKEYDOWN &&
        event.windows_key_code == VK_ESCAPE && !Composing()) {
      const auto state = service_->snapshot();
      const auto tab = state.tabs.find(Active());
      // Built-in pages own Escape for their dialogs, popovers and search suggestions.
      if (tab != state.tabs.end() && internal_page(tab->second.url))
        return false;
      CefRefPtr<Session> self = this;
      CefPostTask(TID_UI, new Task([self] { self->Navigation(44); }));
      return true;
    }
    return false;
  }
  void RevertOmnibox() {
    blank_focus_ = {};
    CloseSuggestions();
    editing_url_ = false;
    Refresh();
    const auto state = service_->snapshot();
    if (Active())
      adapter_->focus(Active(), state.tabs.at(Active()).runtime.generation);
    log("omnibox_reverted");
  }
  void Navigation(int id) {
    if (!Active() || stopping_)
      return;
    const auto t = service_->snapshot().tabs.at(Active());
    if (id == 40) {
      const auto input = url_->GetText().ToString();
      const auto result = Command(NavigateInput{t.id, t.runtime.generation, input});
      if (result.status == ResultStatus::Applied)
        RevertOmnibox();
      else
        Status(dogfood_mode ? "주소를 열 수 없습니다." : result.reason);
    } else if (id == 41)
      Command(GoBack{t.id, t.runtime.generation});
    else if (id == 42)
      Command(GoForward{t.id, t.runtime.generation});
    else if (id == 43)
      Command(Reload{t.id, t.runtime.generation});
    else if (id == 44)
      Command(StopLoading{t.id, t.runtime.generation});
  }
  void ShellAction(int id) {
    if (!window_ || !service_)
      return;
    if (!agent_directory.empty() && !agent_stopped_ &&
        (id == NativeChrome::kAgentTakeover || id == NativeChrome::kAgentStop)) {
      if (id == NativeChrome::kAgentStop && agent_navigation_ && adapter_) {
        const auto page = service_->page_state(agent_navigation_);
        if (const auto browser = adapter_->browser(agent_navigation_, page.generation))
          browser->StopLoad();
      }
      ++agent_control_;
      agent_navigation_ = {};
      agent_stopped_ = id == NativeChrome::kAgentStop;
      agent_takeover_ = !agent_takeover_;
      AgentActivity(agent_stopped_ ? L"에이전트 중지됨"
                    : agent_takeover_ ? L"직접 조작 중" : L"에이전트 연결됨",
                    agent_stopped_ ? L"이 창을 직접 사용할 수 있습니다."
                    : agent_takeover_ ? L"다시 맡기려면 계속하기를 누르세요."
                                      : L"다음 작업을 기다리는 중");
      return;
    }
    if (id == NativeChrome::kTaskManager) {
      CloseSuggestions();
      CloseDownloads(false);
      if (task_manager_window && task_manager_window->open()) {
        task_manager_window->Activate();
      } else if (const auto tasks = TaskMetrics()) {
        task_manager_window = new TaskManagerWindow(tasks);
        CefWindow::CreateTopLevelWindow(task_manager_window);
        log("task_manager_opened");
      }
      return;
    }
    if (id == NativeChrome::kNewPrivateWindow) {
      NewPrivateWindow();
      return;
    }
    if (id == NativeChrome::kNewBrowserWindow) {
      NewWindow();
      return;
    }
    if (id == NativeChrome::kOpenPdf) {
      OpenPdf();
      return;
    }
    if (id == NativeChrome::kSiteControls) {
      ShowSiteControls();
      return;
    }
    if (id == NativeChrome::kPrivateCookieBlocking && private_mode && private_cookie_blocking) {
      if (!SetPrivateCookieBlocking(!*private_cookie_blocking)) {
        Status("쿠키 설정을 변경하지 못했습니다.");
        return;
      }
      for (const auto& owner : windows)
        if (owner->chrome_)
          owner->chrome_->SetPrivateCookieBlocking(private_cookie_blocking);
      const auto state = service_->snapshot();
      for (const auto& [tab, entry] : state.tabs) {
        if (entry.url != newtab_url)
          continue;
        if (const auto owner = ForWorkspace(entry.workspace))
          if (const auto browser = owner->adapter_->browser(tab, entry.runtime.generation))
            if (const auto frame = browser->GetMainFrame(); frame && frame->GetURL() == newtab_url)
              browser->Reload();
      }
      return;
    }
    if (private_mode && (id == 318 || (id >= 330 && id <= 333)))
      return;
    if (id == NativeChrome::kBookmarksManager && bookmarks_) {
      OpenInternalTab(bookmarks_url);
      return;
    }
    if (id == NativeChrome::kToggleBookmarkBar && bookmarks_ && chrome_) {
      auto settings = BrowserSettings();
      settings->SetBool("bookmark-bar", !chrome_->bookmark_bar_visible());
      if (SaveSettings(settings)) {
        for (const auto& owner : windows)
          if (owner->chrome_ && owner->bookmarks_)
            owner->chrome_->SetBookmarkBar(settings->GetBool("bookmark-bar"));
      } else {
        Status("북마크바 설정을 저장하지 못했습니다.");
      }
      Layout();
      return;
    }
    if ((id >= 10001 && id <= 10029) ||
        (id >= 10000 + NativeChrome::kReopenTabAccelerator &&
         id <= 10000 + NativeChrome::kFirstNumberedTabAccelerator + 8)) {
      OnAccelerator(window_, id - 10000);
      return;
    }
    if (id == 204 || id == 28000) {
      auto settings = BrowserSettings();
      settings->SetBool(id == 204 ? "pin-rail" : "pin-split",
                        id == 204 ? chrome_->rail_pinned() : chrome_->split_pinned());
      if (SaveSettings(settings)) {
        for (const auto& owner : windows)
          owner->ApplySettings();
      } else {
        Status("설정을 저장하지 못했습니다.");
      }
      Layout();
      return;
    }
    if (id == 705 && chrome_) {
      find_paste_ = true;
      chrome_->find_field()->ExecuteCommand(CEF_TFC_PASTE);
      return;
    }
    if (id == 311 || id == 307 || id == 309 || id == 310 || (id >= 701 && id <= 704)) {
      FindAction(id == 311   ? PageAction::OpenFind
                 : id == 307 ? PageAction::ZoomOut
                 : id == 309 ? PageAction::ZoomReset
                 : id == 310 ? PageAction::ZoomIn
                 : id == 701 ? PageAction::PreviousFind
                 : id == 702 ? PageAction::NextFind
                 : id == 703 ? PageAction::CloseFind
                             : PageAction::ToggleCase);
      return;
    }
    if (!window_ || !service_)
      return;
    if (id == 203) {
      if (stopping_ || window_pending_ || !OwnWorkspace())
        return;
      const auto workspace = service_->snapshot().workspaces.at(workspace_);
      SnapshotLog("tab_mode_before");
      Command(SetTabMode{workspace.id, workspace.tab_mode == TabMode::Horizontal
                                           ? TabMode::Vertical
                                           : TabMode::Horizontal});
      Save();
      SnapshotLog("tab_mode_changed");
      if (chrome_)
        log("tab_mode_geometry", chrome_->Geometry());
      return;
    }
    if (id == 6002 || id == 6003) {
      CloseDownloads(id == 6002);
      return;
    }
    CloseSuggestions();
    if (id == 316) {
      OpenDownloadsTab();
      return;
    }
    if (id == 335) {
      if (history_)
        OpenInternalTab(history_url);
      return;
    }
    if (id == 336) {
      if (!stopping_ && !window_pending_ && !service_->moving() && !service_->pending_closes())
        if (const auto browser = CurrentBrowser()) {
          browser->GetHost()->Print();
          log("print_requested");
        }
      return;
    }
    if (id == 318 || id == 330) {
      OpenInternalTab(id == 318 ? settings_url : userscripts_url);
      return;
    }
    if (id == 331) {
      OpenOrAddMemo();
      return;
    }
    if (id == 332) {
      ExportDebugBundle();
      return;
    }
    if (id == 334) {
      if (!window_pending_ && !stopping_ && !service_->moving())
        if (const auto browser = CurrentBrowser(); browser && !OpenDevTools(browser))
          browser->GetHost()->ShowDevTools({}, nullptr, {}, {});
      return;
    }
    if (id == 333) {
      if (debug_tab_)
        StopDebugCapture();
      else if (const auto tab = Active()) {
        const auto generation = service_->snapshot().tabs.at(tab).runtime.generation;
        if (adapter_->set_debug_capture(tab, generation, true)) {
          debug_tab_ = tab;
          debug_generation_ = generation;
          debug_details_.clear();
          chrome_->SetDebugCapture(true);
        }
      }
      return;
    }
    if (id == 306) {
      chrome_->HideBookmarkEditor();
      ToggleDownloads();
      return;
    }
    CloseDownloads(false);
    auto diagnostic = data();
    diagnostic->SetInt("control", id);
    log("shell_control", diagnostic);
    if (id == 901)
      window_->Minimize();
    else if (id == 902)
      window_->IsMaximized() ? window_->Restore() : window_->Maximize();
    else if (id == 903)
      Shutdown();
    else if (id == 201)
      New();
    else if (id == 305)
      BookmarkCurrentPage();
    else {
      editing_url_ = false;
      Navigation(id == 301 ? 41 : id == 302 ? 42 : id == 308 ? 44 : 43);
      if (Active())
        adapter_->focus(Active(), service_->snapshot().tabs.at(Active()).runtime.generation);
    }
  }
  void Action(int id) {
    if (id >= 40 && id <= 44) {
      Navigation(id);
      return;
    }
    if (id == 9) {
      Save();
      return;
    }
    if (stopping_)
      return;
    if (tab_buttons_.count(id)) {
      Select(tab_buttons_.at(id));
      return;
    }
    if (id == 1)
      New();
    if (id == 2)
      Restore();
    if (id == 3)
      CloseActive();
    if (id == 4) {
      Geometry();
      Save();
    }
    if (id == 5 && Active()) {
      const auto w = service_->snapshot().workspaces.at(workspace_);
      const auto it = std::find(w.tabs.begin(), w.tabs.end(), w.active_tab);
      const auto index = static_cast<std::size_t>(it - w.tabs.begin());
      if (index > 0) {
        Command(ReorderTab{w.active_tab, index - 1});
        Save();
      }
    }
    if (id == 6 && Active()) {
      Command(SetMuted{Active(), !service_->snapshot().tabs.at(Active()).muted});
      Save();
    }
    if (id == 7)
      Crash();
    if (id == 8) {
      adapter_->fail_next_creation();
      Status("Next creation will fail (injected)");
    }
    if (id == 10)
      Shutdown();
  }
  void Crash() {
    if (dogfood_mode)
      return;
    auto browser = CurrentBrowser();
    if (browser) {
      log("diagnostic_crash_requested");
      auto d = data();
      d->SetInt("message_id", browser->GetHost()->ExecuteDevToolsMethod(0, "Page.crash", nullptr));
      log("diagnostic_crash_submitted", d);
    }
  }
  void FindAction(PageAction action, bool user_edit = false) {
    if (!chrome_ || !service_ || !Active() || stopping_)
      return;
    const auto tab = service_->snapshot().tabs.at(Active());
    if (action == PageAction::OpenFind) {
      chrome_->HideBookmarkEditor();
      CloseSuggestions();
      CloseDownloads(false);
      editing_url_ = false;
    }
    const auto result = Command(PageCommand{tab.id, tab.runtime.generation, action,
                                            action == PageAction::QueryFind
                                                ? chrome_->find_field()->GetText().ToString()
                                                : std::string{},
                                            user_edit});
    auto d = data();
    identity(d, tab.id, tab.runtime.generation);
    d->SetInt("action", static_cast<int>(action));
    d->SetBool("user_edit", user_edit);
    d->SetInt("result", static_cast<int>(result.status));
    log("page_command", d);  // No search text or hash is exported.
    Refresh();
    if (result.status != ResultStatus::Applied)
      return;
    if (action == PageAction::OpenFind) {
      chrome_->find_field()->RequestFocus();
      chrome_->find_field()->SelectAll(false);
    } else if (action == PageAction::CloseFind)
      adapter_->focus(tab.id, tab.runtime.generation);
  }
  CefRefPtr<CefBrowser> CurrentBrowser() const {
    const auto state = service_->snapshot();
    const auto active = Active();
    return active ? adapter_->browser(active, state.tabs.at(active).runtime.generation) : nullptr;
  }
  void ReadTabPreview(TabId id, NativeChrome::TabPreviewResult show) {
    const auto state = service_->snapshot();
    const auto entry = state.tabs.find(id);
    if (stopping_ || window_pending_ || service_->moving() || entry == state.tabs.end() ||
        entry->second.workspace != workspace_)
      return;
    const auto& tab = entry->second;
    const auto& tab_runtime = tab.runtime;
    const bool live = tab_runtime.state == RuntimeState::LiveVisible ||
                      tab_runtime.state == RuntimeState::LiveHidden;
    const auto native = live ? adapter_->browser(id, tab_runtime.generation) : nullptr;
    if (tab_runtime.loading || (native && native->IsLoading()))
      return;
    if (!native || tab_runtime.navigation_uncertain || tab_runtime.navigation_error) {
      show(nullptr, 0);
      return;
    }
    TaskMetrics();
    TabPreviewProbe::Read(native, [browser_id = native->GetIdentifier()]() -> std::int64_t {
        if (!task_metrics)
          return 0;
        const auto id = task_metrics->GetTaskIdForBrowserId(browser_id);
        CefTaskInfo task;
        return id >= 0 && task_metrics->GetTaskInfo(id, task) ? task.memory : 0;
        },
        [self = CefRefPtr<Session>(this), id, generation = tab_runtime.generation,
         request = tab_runtime.navigation_request, url = tab.url,
         show = std::move(show)](CefRefPtr<CefImage> image,
                                  std::int64_t memory_bytes) {
          if (!image || !self->service_ || self->stopping_ ||
              self->window_pending_ || self->service_->moving())
            return;
          const auto state = self->service_->snapshot();
          const auto entry = state.tabs.find(id);
          if (entry != state.tabs.end() && entry->second.workspace == self->workspace_ &&
              entry->second.runtime.generation == generation &&
              entry->second.runtime.navigation_request == request &&
              entry->second.url == url && !entry->second.runtime.loading)
            show(std::move(image), memory_bytes);
        });
  }
  void ShowSiteControls() {
    const auto browser = CurrentBrowser();
    CefURLParts parts;
    const auto origin = SiteOrigin(browser, parts);
    if (origin.empty() || !chrome_ || stopping_ || window_pending_)
      return;
    const auto host = browser->GetHost();
    const auto context = host->GetRequestContext();
    const auto scheme = CefString(&parts.scheme).ToString();
    const auto name = CefString(&parts.host).ToString();
    const auto port = CefString(&parts.port).ToString();
    const auto entry = host->GetVisibleNavigationEntry();
    const auto ssl = entry ? entry->GetSSLStatus() : nullptr;
    const bool verified_https = scheme == "https" && ssl && ssl->IsSecureConnection() &&
                                !ssl->GetCertStatus() &&
                                entry->GetURL() == browser->GetMainFrame()->GetURL();
    const bool secure = verified_https && ssl->GetContentStatus() == SSL_CONTENT_NORMAL_CONTENT;
    // CEF's default-scope cookie setter cannot create Chromium's wildcard primary pattern.
    // shortcut: exact scheme + host, until CEF exposes Chromium's schemeful-site setter.
    const auto cookie_key = "*," + scheme + "://" + name;
    const auto exceptions = PrivateCookieExceptions(context);
    const bool show_cookies = private_cookie_blocking.value_or(false) && exceptions;
    chrome_->ShowSiteMenu(secure,
        [&](CefRefPtr<CefMenuModel> model) {
          model->AddItem(1, name + (port.empty() ? "" : ":" + port));
          model->SetEnabled(1, false);
          model->SetColor(1, CEF_MENU_COLOR_TEXT, shell_style::ink);
          const int connection = NativeChrome::kSiteConnection;
          model->AddItem(connection, secure ? "연결이 안전합니다"
                                     : scheme == "http" ? "암호화되지 않은 연결"
                                                        : "연결 보안 확인 필요");
          model->SetEnabled(connection, false);
          model->SetColor(connection, CEF_MENU_COLOR_TEXT, shell_style::muted);
          model->AddSeparator();
          if (show_cookies) {
            model->AddCheckItem(kSiteCookieException, "서드 파티 쿠키 허용");
            model->SetChecked(kSiteCookieException, exceptions->HasKey(cookie_key));
            model->AddSeparator();
          }
          model->AddItem(NativeChrome::kOpenSiteSettings, "사이트 설정 열기");
        },
        [self = CefRefPtr<Session>(this), browser_id = browser->GetIdentifier(), origin,
         cookie_key, show_cookies](int command) {
          if (!self->window_ || self->stopping_ || self->window_pending_)
            return;
          const auto active = self->CurrentBrowser();
          CefURLParts current;
          if (!active || active->GetIdentifier() != browser_id || SiteOrigin(active, current) != origin)
            return;
          if (command == NativeChrome::kOpenSiteSettings) {
            self->OpenInternalTab(std::string(site_permissions_url) + "#site=" +
                                  CefURIEncode(origin, false).ToString());
            return;
          }
          const auto context = active->GetHost()->GetRequestContext();
          if (command == kSiteCookieException && show_cookies) {
            const auto rules = PrivateCookieExceptions(context);
            if (!rules || !private_cookie_blocking.value_or(false))
              return;
            if (rules->HasKey(cookie_key)) {
              rules->Remove(cookie_key);
            } else {
              const auto rule = data();
              rule->SetInt("setting", CEF_CONTENT_SETTING_VALUE_ALLOW);
              rules->SetDictionary(cookie_key, rule);
            }
            const auto value = CefValue::Create();
            value->SetDictionary(rules);
            CefString error;
            if (!context->SetPreference(kCookieExceptions, value, error))
              self->Status("쿠키 설정을 변경하지 못했습니다.");
            return;
          }
        });
  }
  bool OpenDevTools(CefRefPtr<CefBrowser> browser, std::optional<CefPoint> inspect = {}) {
    const auto active = CurrentBrowser();
    if (!chrome_ || !active || !active->IsSame(browser) || window_pending_ || stopping_)
      return false;
    const int id = browser->GetIdentifier();
    auto& dock = devtools_docks[id];
    if (!dock) {
      dock = new devtools_dock::Dock(browser, [] { ProjectDevToolsDocks(); }, [id] {
        CefPostTask(TID_UI, new Task([id] { CloseDevToolsDock(id); }));
      });
      if (!dock->Start()) {
        devtools_docks.erase(id);
        return false;
      }
      ProjectDevToolsDocks();
    }
    if (inspect)
      dock->Inspect(*inspect);
    dock->Focus();
    return true;
  }
  CefRefPtr<devtools_dock::Dock> VisibleDevToolsDock() const {
    if (!chrome_ || !adapter_ || !service_ || prepared_)
      return nullptr;
    const auto browser = CurrentBrowser();
    const auto found = browser ? devtools_docks.find(browser->GetIdentifier()) : devtools_docks.end();
    return found != devtools_docks.end() && !found->second->detached() ? found->second : nullptr;
  }
  static void ProjectDevToolsDocks() {
    // Relinquish an old parent before a transferred View joins its new window.
    for (const auto& window : windows) {
      if (!window->chrome_ || !window->chrome_->devtools_view())
        continue;
      const auto dock = window->VisibleDevToolsDock();
      if (!dock || window->chrome_->devtools_view() != dock->view()) {
        window->chrome_->SetDevToolsView(nullptr);
        if (window->adapter_)
          window->adapter_->layout();
      }
    }
    for (const auto& window : windows) {
      if (const auto dock = window->VisibleDevToolsDock()) {
        window->chrome_->SetDevToolsView(dock->view(), dock->side());
        window->adapter_->layout();
      }
    }
  }
  static void CloseDevToolsDock(int id) {
    const auto found = devtools_docks.find(id);
    if (found == devtools_docks.end())
      return;
    auto dock = found->second;
    devtools_docks.erase(found);
    ProjectDevToolsDocks();
    dock->Stop();
  }
  void Fullscreen() {
    const auto active = Active();
    if (!active || !adapter_->toggle_fullscreen(
                       active, service_->snapshot().tabs.at(active).runtime.generation))
      window_->SetFullscreen(!window_->IsFullscreen());
  }

  void Layout() {
    if (!window_ || !host_)
      return;
    const bool full = window_->IsFullscreen();
    if (chrome_)
      chrome_->Layout();
    else {
      tabs_->SetVisible(!full);
      toolbar_->SetVisible(!full);
      status_->SetVisible(!full);
      window_->Layout();
    }
    if (adapter_ && chrome_ && (!split_poc || split_v1_test) && service_)
      adapter_->project_contents(
          transfer_ && transfer_->provisional && transfer_->native_owner.get() != this
              ? service_->move_candidate()
              : Presentation(),
          workspace_);
    else if (adapter_)
      adapter_->layout();
    if (!window_->IsMaximized() && !window_->IsMinimized() && !full)
      normal_ = window_->GetBounds();
  }
  void Status(const std::string& message) {
    if (chrome_)
      chrome_->Notice(message);
    else if (status_)
      status_->SetText(message);
  }
  void Refresh() {
    if (!service_ || (!tabs_ && !chrome_))
      return;
    const auto state = Presentation();
    if (chrome_) {
      if (debug_tab_) {
        const auto captured = state.tabs.find(debug_tab_);
        if (captured == state.tabs.end() || captured->second.runtime.generation != debug_generation_)
          StopDebugCapture();
      }
      if (projected_active_ != Active()) {
        StopDebugCapture();
        CloseSuggestions();
        bookmark_key_.clear();
        projected_active_ = Active();
        editing_url_ = false;
      }
      if (!startup_finished_)
        log("startup_projection_enter");
      chrome_->Project(state, state.workspaces.count(workspace_) ? workspace_ : WorkspaceId{},
                       window_pending_ || stopping_ || prepared_);
      if (!devtools_docks.empty())
        ProjectDevToolsDocks();
      if (!startup_finished_)
        log("startup_projection_return");
      RestoreFavicons();
      if (dogfood_mode && Active()) {
        const auto& title = state.tabs.at(Active()).title;
        const auto& workspace = state.workspaces.at(workspace_);
        window_->SetTitle((workspace.name.empty() ? "" : workspace.name + " · ") +
                          (title.empty() ? "새 탭" : title) +
                          (!agent_directory.empty() ? " — Cytochrome · 에이전트" :
                           private_mode ? " — Cytochrome · 시크릿 모드" : " — Cytochrome"));
      }
      const auto active = Active();
      const auto p = service_->page_state(active);
      const bool page_controls = active && p.browser_id > 0 && !service_->pending_closes() &&
                                 !stopping_;
      chrome_->PageTools(active, p, page_controls);
      CefURLParts site_parts;
      chrome_->SetSiteControlsAvailable(
          page_controls && !window_pending_ &&
          !SiteOrigin(adapter_->browser(active, state.tabs.at(active).runtime.generation),
                      site_parts).empty());
      if (find_escape_ != p.visible) {
        find_escape_ = p.visible;
        if (p.visible)
          window_->SetAccelerator(28, VK_ESCAPE, false, false, false, true);
        else
          window_->RemoveAccelerator(28);
      }
      if (downloads_)
        chrome_->DownloadIndicator(downloads_->items(CurrentProfile()), true);
      UpdateBookmark();
      if (Active()) {
        const auto& tab = state.tabs.at(Active());
        const auto address = tab.url == newtab_url ? std::string{} : tab.url;
        if (!editing_url_ && url_->GetText().ToString() != address)
          SetAddress(address);
        if (!save_error_ && !window_pending_ && !stopping_)
          chrome_->NavigationNotice(tab.runtime.navigation_uncertain, tab.runtime.navigation_error);
      }
      if (adapter_) {
        if (split_poc && !split_v1_test)
          adapter_->project_split_poc(state);
        else
          adapter_->project_contents(state, workspace_);
      }
      const auto size = host_->GetSize();
      const auto key = std::to_string(state.revision) + "/" + std::to_string(size.width) + "/" +
                       std::to_string(size.height) + "/" + std::to_string(editing_url_);
      if (projection_ != key) {
        projection_ = key;
        auto d = data();
        d->SetDouble("active_tab", static_cast<double>(Active().value));
        d->SetInt("tabs", static_cast<int>(state.tabs.size()));
        d->SetBool("editing", editing_url_);
        d->SetInt("content_width", size.width);
        d->SetInt("content_height", size.height);
        d->SetBool("fullscreen", window_->IsFullscreen());
        d->SetBool("maximized", window_->IsMaximized());
        log("shell_projection", d);
      }
      return;
    }
    std::vector<TabId> ids;
    if (!state.workspaces.empty())
      ids = state.workspaces.at(workspace_).tabs;
    if (ids != displayed_) {
      tabs_->RemoveAllChildViews();
      tab_buttons_.clear();
      buttons_.clear();
      displayed_ = ids;
      int index = 0;
      for (const auto tab : ids) {
        auto b = CefLabelButton::CreateLabelButton(this, "");
        b->SetID(100 + index);
        b->SetFocusable(true);
        tabs_->AddChildView(b);
        tab_buttons_[100 + index] = tab;
        buttons_[tab] = b;
        ++index;
      }
    }
    for (const auto& [tab, b] : buttons_) {
      const auto& t = state.tabs.at(tab);
      b->SetText(std::string(Active() == tab ? "* " : "") + "Tab " + std::to_string(tab.value) +
                 (t.muted ? " [muted]" : "") + " / " +
                 std::to_string(static_cast<int>(t.runtime.state)));
    }
    if (navigation_mode && Active()) {
      const auto& t = state.tabs.at(Active());
      if (!editing_url_)
        SetAddress(t.url);
      if (!stopping_ && !save_error_)
        Status(t.title + (t.runtime.loading ? " / loading" : " / idle") + " / error " +
               std::to_string(t.runtime.navigation_error) +
               (t.runtime.can_go_back ? " / back" : "") +
               (t.runtime.can_go_forward ? " / forward" : ""));
      return;
    }
    if (!stopping_ && !save_error_)
      Status("Explicit URL + New URL; Restore saved workspace; Close tab deletes final workspace");
  }
  void SnapshotLog(const char* name) {
    auto d = data();
    const auto state = service_->snapshot();
    d->SetDouble("revision", static_cast<double>(state.revision));
    d->SetInt("lifecycle", static_cast<int>(state.lifecycle));
    d->SetInt("workspace_count", static_cast<int>(state.workspaces.size()));
    d->SetInt("tab_count", static_cast<int>(state.tabs.size()));
    d->SetInt("pending_closes", static_cast<int>(service_->pending_closes()));
    auto list = CefListValue::Create();
    std::size_t index = 0;
    for (const auto& [wid, w] : state.workspaces) {
      d->SetDouble("active_tab", static_cast<double>(w.active_tab.value));
      d->SetBool("maximized", w.maximized);
      d->SetInt("x", w.bounds.x);
      d->SetInt("y", w.bounds.y);
      d->SetInt("width", w.bounds.width);
      d->SetInt("height", w.bounds.height);
      for (auto tab : w.tabs) {
        const auto& t = state.tabs.at(tab);
        auto row = data();
        identity(row, tab, t.runtime.generation);
        row->SetInt("runtime", static_cast<int>(t.runtime.state));
        row->SetBool("muted", t.muted);
        list->SetDictionary(index++, row);
      }
    }
    d->SetList("tabs", list);
    log(name, d);
  }
  // SPLIT-TABS-P0: fresh loopback fixture and local integer step file only.
  void SplitPocSnapshot(int step) {
    const auto state = service_->snapshot();
    auto d = data();
    d->SetInt("step", step);
    d->SetBool("window_active", window_->IsActive());
    d->SetBool("window_visible", window_->IsVisible());
    d->SetBool("window_minimized", window_->IsMinimized());
    d->SetBool("window_maximized", window_->IsMaximized());
    d->SetDouble("active", static_cast<double>(Active().value));
    d->SetInt("split_count", static_cast<int>(state.splits.size()));
    auto order = CefListValue::Create();
    if (!state.workspaces.empty())
      for (auto tab : state.workspaces.at(workspace_).tabs)
        order->SetDouble(order->GetSize(), static_cast<double>(tab.value));
    d->SetList("tab_order", order);
    auto groups = CefListValue::Create();
    for (const auto& [id, group] : state.splits) {
      auto relation = data();
      relation->SetDouble("id", static_cast<double>(id.value));
      relation->SetDouble("first", static_cast<double>(group.first_tab.value));
      relation->SetDouble("second", static_cast<double>(group.second_tab.value));
      relation->SetDouble("focused", static_cast<double>(group.active_tab.value));
      relation->SetDouble("ratio", group.ratio);
      groups->SetDictionary(groups->GetSize(), relation);
    }
    d->SetList("groups", groups);
    if (!state.splits.empty())
      d->SetDouble("ratio", state.splits.begin()->second.ratio);
    const auto size = host_->GetSize();
    d->SetInt("host_width", size.width);
    d->SetInt("host_height", size.height);
    auto rows = CefListValue::Create();
    for (const auto tab : split_tabs_) {
      auto row = data();
      row->SetDouble("tab", static_cast<double>(tab.value));
      const auto found = state.tabs.find(tab);
      row->SetBool("exists", found != state.tabs.end());
      if (found != state.tabs.end()) {
        const auto gen = found->second.runtime.generation;
        row->SetDouble("generation", static_cast<double>(gen));
        row->SetInt("runtime", static_cast<int>(found->second.runtime.state));
        auto native = adapter_->browser(tab, gen);
        auto view = native ? CefBrowserView::GetForBrowser(native) : nullptr;
        if (native && view) {
          row->SetInt("browser_id", native->GetIdentifier());
          row->SetBool("visible", view->IsVisible());
          row->SetBool("drawn", view->IsDrawn());
          row->SetBool("native_focus", view->HasFocus());
          const auto parent = view->GetParentView();
          const auto native_window = view->GetWindow();
          row->SetBool("same_parent", parent && parent->IsSame(host_));
          row->SetBool("same_window", native_window && native_window->IsSame(window_));
          const auto old = split_identity_.find(tab);
          if (old != split_identity_.end()) {
            row->SetBool("same_browser", native->IsSame(old->second.first));
            row->SetBool("same_view", view->IsSame(old->second.second));
          }
          const auto bounds = view->GetBounds();
          row->SetInt("x", bounds.x);
          row->SetInt("y", bounds.y);
          row->SetInt("width", bounds.width);
          row->SetInt("height", bounds.height);
        }
      }
      if (split_probes_.count(tab))
        row->SetDictionary("page", split_probes_.at(tab)->Copy(false));
      rows->SetDictionary(rows->GetSize(), row);
    }
    d->SetList("tabs", rows);
    if (chrome_) {
      const auto shell = chrome_->Geometry();
      const auto client = window_->GetClientAreaBoundsInScreen();
      const auto views = shell->GetList("views");
      for (std::size_t i = 0; i < views->GetSize(); ++i) {
        const auto view = views->GetDictionary(i);
        if (view->GetString("name") != "caption_drag" || !view->GetBool("drawn"))
          continue;
        const auto point = CefDisplay::ConvertScreenPointToPixels(
            CefPoint(client.x + view->GetInt("x") + view->GetInt("width") / 2,
                     client.y + view->GetInt("y") + view->GetInt("height") / 2));
        d->SetInt("caption_hit",
                  static_cast<int>(SendMessage(window_->GetWindowHandle(), WM_NCHITTEST, 0,
                                               MAKELPARAM(point.x, point.y))));
      }
      // Keep the owning tree alive until its borrowed child wrappers leave scope.
      d->SetDictionary("shell", shell->Copy(false));
      if (split_v1_test)
        d->SetDictionary("caption_drop", chrome_->CaptionDropProbe());
      const auto bounds = window_->GetBounds();
      d->SetInt("window_x", bounds.x);
      d->SetInt("window_y", bounds.y);
      d->SetInt("window_width", bounds.width);
      d->SetInt("window_height", bounds.height);
    }
    log("split_poc_snapshot", d);
  }
  bool SplitDragTestMove(CefPoint point) {
    const auto hwnd = window_->GetWindowHandle();
    const auto pixel = CefDisplay::ConvertScreenPointToPixels(point);
    if (!window_->IsActive() || GetForegroundWindow() != hwnd ||
        GetAncestor(WindowFromPoint(POINT{pixel.x, pixel.y}), GA_ROOTOWNER) != hwnd) {
      log("split_drag_test_input_blocked");
      return false;
    }
    window_->SendMouseMove(point.x, point.y);  // Public CEF testing API uses screen DIP.
    return true;
  }
  void SplitDragTestControl(const std::string& operation, TabId source) {
    if (operation == "drag-capture-loss") {
      if (GetCapture() == window_->GetWindowHandle())
        ReleaseCapture();  // Explicit fresh-fixture capture-loss injection.
      return;
    }
    if (operation == "drag-release") {
      if (window_->IsActive() && GetForegroundWindow() == window_->GetWindowHandle())
        window_->SendMouseEvents(MBT_LEFT, false, true);
      return;
    }
    const auto content = host_->GetBoundsInScreen();
    const bool left = operation.ends_with("left");
    const auto destination = CefPoint(left ? content.x + 80 : content.x + content.width - 80,
                                      content.y + content.height / 2);
    if (operation.starts_with("drag-begin-")) {
      const auto target = Active();
      if (!CanSplitTabs(source, target))
        return;
      const auto client = window_->GetClientAreaBoundsInScreen();
      const auto geometry =
          chrome_->Geometry();  // Child CEF values require their owner to survive.
      auto views = geometry->GetList("views");
      for (std::size_t i = 0; i < views->GetSize(); ++i) {
        const auto view = views->GetDictionary(i);
        if (view->GetString("name") != "tab_select" || view->GetDouble("tab") != source.value)
          continue;
        if (!SplitDragTestMove(CefPoint(client.x + view->GetInt("x") + view->GetInt("width") / 2,
                                        client.y + view->GetInt("y") + view->GetInt("height") / 2)))
          return;
        CefRefPtr<Session> self = this;
        CefPostDelayedTask(TID_UI, new Task([self, source, target] {
                             if (self->window_ && self->window_->IsActive() &&
                                 self->Active() == target && self->CanSplitTabs(source, target))
                               self->window_->SendMouseEvents(MBT_LEFT, true, false);
                           }),
                           100);
        CefPostDelayedTask(TID_UI, new Task([self, destination] {
                             if (self->window_)
                               self->SplitDragTestMove(destination);
                           }),
                           250);
        return;
      }
    } else if (operation == "drag-move-center")
      SplitDragTestMove(CefPoint(content.x + content.width / 2, content.y + content.height / 2));
    else if (operation == "drag-move-outside")
      SplitDragTestMove(CefPoint(content.x + content.width / 2, content.y - 24));
    else if (operation == "drag-move-left" || operation == "drag-move-right")
      SplitDragTestMove(destination);
  }
  void SplitPocAuto() {
    // Explicit diagnostic control; no production policy or automatic Show retries.
    if (split_sweep_ >= 0 && GetTickCount64() >= split_sweep_next_) {
      split_sweep_next_ = GetTickCount64() + 40;
      const int frame = split_sweep_++;
      const auto state = service_->snapshot();
      if (state.splits.size() != 1 || service_->pending_closes()) {
        split_sweep_ = -1;
        return;
      }
      if (frame < 40) {
        const double ratio = 0.3 + 0.4 * (frame < 20 ? frame : 39 - frame) / 19.0;
        Command(ResizeSplit{state.splits.begin()->first, ratio});
      } else if (frame < 80) {
        const int width = 900 + 20 * (frame < 60 ? frame - 40 : 79 - frame);
        window_->SetBounds(CefRect(80, 60, width, 720));
        Layout();
      } else {
        split_sweep_ = -1;
      }
      SplitPocSnapshot(1000 + frame);
      return;
    }
    if (GetTickCount64() < split_next_)
      return;
    split_next_ = GetTickCount64() + 250;
    const auto state = service_->snapshot();
    if (state.workspaces.empty())
      return;
    const auto& workspace = state.workspaces.at(workspace_);
    if (split_step_ < 0) {
      split_tabs_ = workspace.tabs;
      if (split_tabs_.empty() || !split_probes_.count(split_tabs_.back()))
        return;
      if (split_tabs_.size() < 3) {
        const auto pane = split_tabs_.size() == 1 ? "b" : "c";
        Command(NewTab{workspace.id, std::string("http://127.0.0.1:8770/split/") + pane, true});
        return;
      }
      for (const auto id : split_tabs_) {
        const auto& tab = state.tabs.at(id);
        auto native = adapter_->browser(id, tab.runtime.generation);
        if (!native || !split_probes_.count(id))
          return;
        split_identity_[id] = {native, CefBrowserView::GetForBrowser(native)};
      }
      split_step_ = 0;
      SplitPocSnapshot(0);
      return;
    }
    if (split_pending_ >= 0) {
      if (service_->pending_closes())
        return;
      SplitPocSnapshot(split_pending_);
      split_step_ = split_pending_;
      split_pending_ = -1;
      return;
    }
    int step = -1;
    std::ifstream control(split_control);
    if (!(control >> step))
      return;
    std::string operation;
    if (control >> operation) {
      if (step <= split_diagnostic_serial_ || step > 999)
        return;
      split_diagnostic_serial_ = step;
      if (operation == "activate")
        window_->Activate();
      else if (operation == "minimize")
        window_->Minimize();
      else if (operation == "restore")
        window_->Restore();
      else if (operation == "sweep")
        split_sweep_ = 0;
      else if (split_v1_test && operation == "newtab-open") {
        const auto id = Active();
        Command(Navigate{id, state.tabs.at(id).runtime.generation, newtab_url});
      } else if (split_v1_test && operation == "newtab-new") {
        Command(NewTab{workspace.id, newtab_url, true});
      } else if (split_v1_test && operation == "newtab-size") {
        int width = 0, height = 0;
        if (!(control >> width >> height) || width < 520 || width > 1800 || height < 400 ||
            height > 1200)
          return;
        window_->SetBounds(CefRect(80, 60, width, height));
        Layout();
      } else if (split_v1_test && (operation == "newtab-check" || operation == "newtab-metrics" ||
                                   operation == "newtab-external")) {
        if (auto native = CurrentBrowser())
          native->GetMainFrame()->ExecuteJavaScript(
              operation == "newtab-check"     ? new_tab_test::check
              : operation == "newtab-metrics" ? new_tab_test::metrics
                                              : new_tab_test::external,
              native->GetMainFrame()->GetURL(), 0);
      } else if (split_v1_test && operation == "tabs-20") {
        const auto w = workspace.id;
        while (service_->snapshot().workspaces.at(w).tabs.size() < 20)
          Command(NewTab{w, "http://127.0.0.1:8770/split/a", false});
        Save();
      } else if (split_v1_test && operation == "close-tab") {
        std::int64_t tab = 0;
        if (control >> tab)
          Command(CloseTab{TabId{tab}});
      } else if (split_v1_test && operation == "close-pair-rapid") {
        std::int64_t first = 0, second = 0;
        if (!(control >> first >> second) || first == second || !state.tabs.count(TabId{first}) ||
            !state.tabs.count(TabId{second}))
          return;
        Command(CloseTab{TabId{first}});
        CefRefPtr<Session> self = this;
        CefPostDelayedTask(TID_UI, new Task([self, second] {
                             if (!self->stopping_)
                               self->Command(CloseTab{TabId{second}});
                           }),
                           50);
      } else if (split_v1_test && operation.starts_with("drag-")) {
        std::int64_t source = 0;
        control >> source;
        SplitDragTestControl(operation, TabId{source});
      } else if (split_v1_test && operation == "transfer-window") {
        NewWindow();
      } else if (split_v1_test && operation == "transfer-begin") {
        std::int64_t tab = 0;
        if (!(control >> tab) || service_->moving())
          return;
        Move(TabId{tab}, nullptr, 0, DetachBounds(POINT{600, 300}), -1, true);
        if (transfer_)
          transfer_->diagnostic = true;
      } else if (split_v1_test && operation == "transfer-preview") {
        std::int64_t target = 0;
        std::size_t index = 0;
        if (control >> target >> index)
          RequestDragPreview(WorkspaceId{target}, index);
      } else if (split_v1_test && operation == "transfer-release") {
        std::int64_t tab = 0, attach = 0, drop = 0;
        bool source_window = false, exit_after = false;
        if (!(control >> tab >> attach >> drop >> source_window >> exit_after) ||
            service_->moving() || (attach && !ForWorkspace(WorkspaceId{attach})) ||
            (source_window && (!attach || MoveMembers(TabId{tab}).size() != workspace.tabs.size())))
          return;
        Move(TabId{tab}, attach ? ForWorkspace(WorkspaceId{attach}) : nullptr, 0,
             attach ? std::optional<Rect>{} : DetachBounds(POINT{600, 300}), -1, true,
             source_window);
        if (transfer_) {
          transfer_->diagnostic = true;
          auto d = data();
          d->SetBool("source_window", source_window);
          d->SetBool("attaching", transfer_->attaching);
          d->SetDouble("drop_workspace", static_cast<double>(drop));
          d->SetInt("window_count", static_cast<int>(windows.size()));
          log("transfer_release_queued", d);
          Floating(NativeChrome::FloatingAction::Drop, TabId{tab}, WorkspaceId{drop}, 0,
                   POINT{600, 300});
          if (exit_after) {
            split_identity_.clear();
            split_exit_all = true;
          }
        }
      } else if (split_v1_test && operation == "transfer-drop" && transfer_) {
        std::int64_t target = 0;
        std::size_t index = 0;
        if (control >> target >> index)
          Floating(NativeChrome::FloatingAction::Drop, transfer_->dragged, WorkspaceId{target},
                   index, POINT{600, 300});
      } else if (split_v1_test && operation == "transfer-cancel") {
        RollbackMove(MoveRollback::UserCancelled);
      } else if (split_v1_test && operation == "persist-exit") {
        split_identity_.clear();
        if (state.workspaces.size() > 1) {
          split_exit_all = true;
          return;
        }
        const auto outcome = service_->command(SequentialShutdown{});
        if (outcome.status != ResultStatus::Applied)
          throw std::runtime_error("Split persistence shutdown refused");
        DrainEvents();
        window_pending_ = service_->pending_closes() != 0;
        stopping_ = service_->snapshot().lifecycle != BrowserLifecycle::Running;
        Save();
        Refresh();
      } else if (operation == "focus-a" || operation == "focus-b") {
        const auto id = split_tabs_.at(operation == "focus-a" ? 0 : 1);
        adapter_->focus(id, state.tabs.at(id).runtime.generation);
      } else if (operation != "observe")
        return;
      SplitPocSnapshot(100 + step);
      return;
    }
    if (step != split_step_ + 1 || step > 13)
      return;
    const auto a = split_tabs_[0], b = split_tabs_[1], c = split_tabs_[2];
    auto apply = [&](const browser::Command& command) {
      if (Command(command).status != ResultStatus::Applied)
        throw std::runtime_error("Split diagnostic command rejected");
    };
    if (step == 1 || step == 10) {
      Select(a);
      if (!split_v1_test || state.splits.empty())
        apply(CreateSplit{a, b, Orientation::Horizontal, 0.5});
      adapter_->focus(a, service_->snapshot().tabs.at(a).runtime.generation);
    } else if (step == 2) {
      apply(ResizeSplit{state.splits.begin()->first, 0.3});
    } else if (step == 3 || step == 4) {
      window_->SetBounds(step == 3 ? CefRect(80, 60, 1000, 700) : CefRect(80, 60, 1280, 820));
      Layout();
    } else if (step == 5 || step == 6 || step == 8 || step == 9) {
      Select(step == 5 ? c : step == 9 ? b : a);
    } else if (step == 7) {
      apply(RemoveSplit{state.splits.begin()->first});
      adapter_->focus(Active(), service_->snapshot().tabs.at(Active()).runtime.generation);
    } else if (step == 11 || step == 12) {
      const auto tab = step == 11 ? a : c;
      // Release diagnostic View references before exercising native close lifetime.
      split_identity_.erase(tab);
      apply(CloseTab{tab});
    } else if (step == 13) {
      SplitPocSnapshot(13);
      split_identity_.clear();
      log("split_poc_done");
      Shutdown();  // Only B remains live; use the ordinary shutdown contract.
      return;
    }
    split_pending_ = step;
    split_next_ = GetTickCount64() + 750;
  }
  void AgentActivity(const std::wstring& state, const std::wstring& detail, bool working = false) {
    if (chrome_)
      chrome_->AgentActivity(state, detail, agent_takeover_, agent_stopped_, working);
  }
  static std::wstring AgentHost(const std::string& url) {
    CefURLParts parts;
    return CefParseURL(url, parts) ? CefString(&parts.host).ToWString() : L"";
  }
  void PollAgentNavigation() {
    if (!agent_navigation_)
      return;
    const auto state = service_->snapshot();
    const auto tab = state.tabs.find(agent_navigation_);
    if (tab == state.tabs.end() || GetTickCount64() >= agent_navigation_deadline_ ||
        tab->second.runtime.navigation_error) {
      agent_navigation_ = {};
      AgentActivity(L"페이지를 열지 못했습니다", L"탭의 상태를 확인하세요.");
      return;
    }
    const auto page = service_->page_state(agent_navigation_);
    const auto browser = adapter_->browser(agent_navigation_, page.generation);
    if (browser && page.document_ready && !browser->IsLoading()) {
      agent_navigation_ = {};
      AgentActivity(L"페이지 열림", AgentHost(tab->second.url));
    }
  }
  void PollAgent() {
    if (!OwnWorkspace() || stopping_ || window_pending_ || agent_reading_)
      return;
    PollAgentNavigation();
    const auto path = agent_directory / "request.json";
    std::error_code error;
    const auto size = std::filesystem::file_size(path, error);
    if (error)
      return;
    CefRefPtr<CefValue> value;
    if (size <= 16384) {
      std::ifstream input(path, std::ios::binary);
      std::string bytes(static_cast<std::size_t>(size), '\0');
      if (input.read(bytes.data(), bytes.size()))
        value = CefParseJSON(bytes, JSON_PARSER_RFC);
    }
    if (!std::filesystem::remove(path, error))
      return;
    const auto input = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
    if (!input || input->GetType("id") != VTYPE_INT || input->GetInt("id") <= 0)
      return;
    const int id = input->GetInt("id");
    const auto action = input->GetString("method");
    auto result = data();
    const auto tab = Active();
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                         std::chrono::system_clock::now().time_since_epoch()).count();
    if (input->GetDouble("expires_ms") <= static_cast<double>(now)) {
      AgentReply(id, nullptr, "The request expired.");
      return;
    }
    if (action == "close") {
      AgentReply(id, result);
      window_->Close();
    } else if (action == "status") {
      result->SetString("control", std::to_string(agent_control_));
      result->SetString("state", agent_stopped_ ? "stopped" : agent_takeover_ ? "manual" : "ready");
      result->SetBool("loading", static_cast<bool>(agent_navigation_));
      AgentReply(id, result);
    } else if (agent_stopped_ || agent_takeover_) {
      AgentReply(id, nullptr, agent_stopped_ ? "The user stopped this agent session."
                                           : "The user has control of the browser. Wait for Continue.");
    } else if (input->GetString("control").ToString() != std::to_string(agent_control_)) {
      AgentReply(id, nullptr, "Browser control changed. Retry after checking the current page.");
    } else if (action == "handoff") {
      const auto reason = input->GetString("reason");
      if (reason != "sign_in" && reason != "review") {
        AgentReply(id, nullptr, "Choose sign_in or review.");
        return;
      }
      ++agent_control_;
      agent_takeover_ = true;
      agent_navigation_ = {};
      AgentActivity(reason == "sign_in" ? L"로그인이 필요합니다" : L"페이지를 확인해 주세요",
                    L"완료한 뒤 계속하기를 누르세요.");
      result->SetString("state", "manual");
      AgentReply(id, result);
    } else if (action == "downloads") {
      auto rows = CefListValue::Create();
      if (downloads_)
        for (const auto& item : downloads_->items(CurrentProfile())) {
          if (rows->GetSize() == 64)
            break;
          const auto row = data();
          row->SetString("name", safe_download_name(item.suggested_name));
          row->SetString("site", AgentHost(item.url));
          row->SetString("status", download_status(item));
          row->SetDouble("received", static_cast<double>(item.received));
          row->SetDouble("total", static_cast<double>(item.total));
          rows->SetDictionary(rows->GetSize(), row);
        }
      result->SetList("downloads", rows);
      AgentReply(id, result);
    } else if (action == "tabs") {
      const auto snapshot = service_->snapshot();
      auto rows = CefListValue::Create();
      for (const auto tid : snapshot.workspaces.at(workspace_).tabs) {
        const auto& entry = snapshot.tabs.at(tid);
        if (!web_url(entry.url) && entry.url != newtab_url)
          continue;
        auto row = data();
        row->SetString("id", std::to_string(tid.value));
        row->SetString("title", entry.title);
        row->SetString("url", entry.url);
        row->SetBool("active", tid == tab);
        rows->SetDictionary(rows->GetSize(), row);
      }
      result->SetList("tabs", rows);
      AgentReply(id, result);
    } else if (action == "select") {
      const auto text = input->GetString("tab").ToString();
      TabId target;
      const auto end = text.data() + text.size();
      const auto parsed = std::from_chars(text.data(), end, target.value);
      const auto state = service_->snapshot();
      const auto found = state.tabs.find(target);
      if (parsed.ec != std::errc{} || parsed.ptr != end || !target ||
          found == state.tabs.end() || found->second.workspace != workspace_ ||
          (!web_url(found->second.url) && found->second.url != newtab_url) ||
          service_->moving() || service_->pending_closes()) {
        AgentReply(id, nullptr, "Tab unavailable.");
        return;
      }
      Select(target, false);
      if (!agent_navigation_)
        AgentActivity(L"탭 전환", AgentHost(found->second.url));
      result->SetString("id", text);
      AgentReply(id, result);
    } else if (action == "open") {
      const auto url = input->GetString("url").ToString();
      CefURLParts parts;
      if (!web_url(url) || !CefParseURL(url, parts) || !parts.host.length ||
          parts.username.length || parts.password.length) {
        AgentReply(id, nullptr, "Use an HTTP or HTTPS URL without credentials.");
        return;
      }
      if (service_->moving() || service_->pending_closes() ||
          service_->snapshot().workspaces.at(workspace_).state != WorkspaceState::Active) {
        AgentReply(id, nullptr, "The window is busy. Try again.");
        return;
      }
      const auto address = CefString(&parts.spec).ToString();
      OpenInternalTab(address, true, false);
      agent_navigation_ = Active();
      agent_navigation_deadline_ = GetTickCount64() + 30000;
      AgentActivity(L"페이지를 여는 중", CefString(&parts.host).ToWString(), true);
      result->SetString("url", address);
      AgentReply(id, result);
    } else if (action == "snapshot") {
      const auto scope = input->GetString("scope").ToString();
      const int limit = input->HasKey("limit") ? input->GetInt("limit") : 256;
      if ((scope != "" && scope != "main" && scope != "navigation" && scope != "table" &&
           scope != "form" && scope != "dialog") || limit < 1 || limit > 256) {
        AgentReply(id, nullptr, "Invalid snapshot scope or limit.");
        return;
      }
      const auto browser = CurrentBrowser();
      if (!browser || browser->IsLoading() || !browser->GetMainFrame() ||
          !service_->page_state(tab).document) {
        AgentReply(id, nullptr, "The document is still loading. Try again.");
        return;
      }
      const auto url = browser->GetMainFrame()->GetURL().ToString();
      if (!web_url(url)) {
        AgentReply(id, nullptr, "Open a web page before requesting a snapshot.");
        return;
      }
      const auto page = service_->page_state(tab);
      const auto control = agent_control_;
      agent_reading_ = true;
      AgentActivity(L"페이지를 읽는 중", AgentHost(url), true);
      CefRefPtr<Session> self = this;
      AgentSnapshot::Read(browser, scope, limit, [self, id, tab, page, url, control](auto nodes, bool truncated) {
        self->agent_reading_ = false;
        if (control != self->agent_control_) {
          AgentReply(id, nullptr, "Browser control changed. Request a new snapshot.");
          return;
        }
        if (!nodes || !self->service_ || self->Active() != tab) {
          self->AgentActivity(L"페이지를 읽지 못했습니다", AgentHost(url));
          AgentReply(id, nullptr, "Snapshot unavailable. Try again.");
          return;
        }
        const auto current = self->service_->page_state(tab);
        const auto browser = self->CurrentBrowser();
        if (page.generation != current.generation || page.document != current.document ||
            !browser || browser->IsLoading() || !browser->GetMainFrame() ||
            browser->GetMainFrame()->GetURL() != url) {
          self->AgentActivity(L"페이지가 변경되었습니다", AgentHost(url));
          AgentReply(id, nullptr, "The document changed. Request a new snapshot.");
          return;
        }
        auto result = data();
        result->SetString("url", url);
        result->SetString("document", std::to_string(tab.value) + "/" +
                          std::to_string(current.generation) + "/" +
                          std::to_string(current.document) + "/" + std::to_string(control));
        result->SetBool("truncated", truncated);
        result->SetList("nodes", nodes);
        AgentReply(id, result);
        self->AgentActivity(L"페이지 읽음", AgentHost(url));
      });
    } else {
      AgentReply(id, nullptr, "Unknown agent tool.");
    }
  }
  void Tick() {
    if (!window_)
      return;
    if (!tick_started_) {
      tick_started_ = true;
      log("startup_first_tick");
    }
    try {
      if (debug_write_.valid() && debug_write_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
        const bool saved = debug_write_.get();
        if (!saved && !stopping_)
          Status("진단 파일을 저장하지 못했습니다.");
      }
      if ((!memo_restore_checked_ || memo_close_suspended_) && dogfood_mode && !prepared_ &&
          !window_pending_ && !stopping_ && OwnWorkspace() &&
          service_->snapshot().workspaces.at(workspace_).state == WorkspaceState::Active) {
        memo_restore_checked_ = true;
        memo_close_suspended_ = false;
        RestoreMemos();
      }
      if (!external_opens.empty() && OwnWorkspace() && !window_pending_ && !stopping_ &&
          !prepared_ && window_->IsEnabled() && !service_->moving() && !service_->pending_closes()) {
        const auto state = service_->snapshot().workspaces.at(workspace_).state;
        if (state == WorkspaceState::Active || state == WorkspaceState::Suspended) {
          auto address = std::move(external_opens.front());
          external_opens.pop_front();
          if (state == WorkspaceState::Suspended)
            NewWindow(std::move(address));
          else {
            window_->Activate();
            OpenInternalTab(address);
          }
        }
      }
      if (!agent_directory.empty() && !windows.empty() && windows.front().get() == this)
        PollAgent();
      PollLogin();
      if (split_exit_all && !stopping_ && !prepared_ && OwnWorkspace() &&
          !service_->pending_closes() && !service_->moving() &&
          service_->snapshot().workspaces.at(workspace_).state == WorkspaceState::Active) {
        const auto outcome = service_->close_workspace(workspace_, true);
        if (outcome.status != ResultStatus::Applied)
          throw std::runtime_error("Diagnostic sequential Workspace close refused");
        window_pending_ = service_->pending_closes() != 0;
        DrainEvents();
        Save();
        Refresh();
      }
      PollBrowsing();
      if (chrome_)
        chrome_->UpdatePageExitFocus();
      if (primary_mode && !stopping_ && GetTickCount64() >= next_page_poll_) {
        next_page_poll_ = GetTickCount64() + 250;
        if (log_file.is_open() && url_) {
          const auto bounds = url_->GetBoundsInScreen();
          const auto insets = url_->GetInsets();
          auto d = data();
          d->SetInt("x", bounds.x);
          d->SetInt("y", bounds.y);
          d->SetInt("width", bounds.width);
          d->SetInt("height", bounds.height);
          d->SetInt("inset_top", insets.top);
          d->SetInt("inset_bottom", insets.bottom);
          d->SetInt("inset_left", insets.left);
          d->SetInt("inset_right", insets.right);
          d->SetDouble("background", url_->GetBackgroundColor());
          d->SetDouble("layouts", static_cast<double>(chrome_->layout_count()));
          d->SetBool("focused", url_->HasFocus());
          d->SetBool("empty", url_->GetText().empty());
          d->SetDictionary("shell", chrome_->Geometry());
          log("omnibox_geometry", d);
        }
        service_->observe_pages();
        if (chrome_->find_field()->HasFocus() && !Composing() && Active() &&
            service_->page_state(Active()).visible &&
            service_->page_state(Active()).query != chrome_->find_field()->GetText().ToString())
          FindAction(PageAction::QueryFind);
      }
      for (auto it = pending_.begin(); it != pending_.end();) {
        if (it->second.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
          ++it;
          continue;
        }
        auto d = data();
        d->SetDouble("revision", static_cast<double>(it->first));
        try {
          saved_ = std::max(saved_, it->second.get());
          log("save_completed", d);
          if (saved_ >= service_->snapshot().revision) {
            const bool had_error = save_error_;
            save_error_ = false;
            if (chrome_ && had_error) {
              chrome_->Notice("");
              Refresh();
            }
          }
        } catch (const std::exception&) {
          save_error_ = true;
          log("save_failed", d);
          Status(primary_mode
                     ? "탭을 저장하지 못했습니다. Ctrl+S를 눌러 다시 시도하세요."
                     : "SAVE FAILED: window kept open. Remove cause, then Retry save");
        }
        it = pending_.erase(it);
      }
      if (automated && !stopping_)
        Auto();
      if (!close_flicker_test.empty() && !stopping_)
        CloseFlickerAuto();
      if (split_poc && !stopping_ && split_fixture_)
        SplitPocAuto();
      if (navigation_auto && !stopping_)
        NavigationAuto();
      if (page_auto && !stopping_)
        PageToolsAuto();
      if (!download_test.empty() && download_test != "manual" && !stopping_)
        DownloadLifetime();
      if (window_pending_ && OwnWorkspace() &&
          service_->snapshot().workspaces.at(workspace_).state == WorkspaceState::Suspended) {
        window_pending_ = false;
        stopping_ = true;
        Save();
      }
      if (stopping_ &&
          (!OwnWorkspace() ||
           service_->snapshot().workspaces.at(workspace_).state == WorkspaceState::Suspended ||
           service_->snapshot().lifecycle == BrowserLifecycle::Stopped) &&
          adapter_->empty()) {
        if (service_->snapshot().revision > submitted_)
          Save();
        if (pending_.empty() && !save_error_ && data_writes_.empty() && !data_error_ &&
            favicon_writes_.empty() && !favicon_read_.valid() && !debug_write_.valid() &&
            saved_ >= service_->snapshot().revision) {
          SnapshotLog("final_saved_state");
          log("shutdown_ready");
          if (!download_test.empty() && !trace_done) {
            if (!trace_ending) {
              trace_ending = true;
              if (!CefEndTracing(download_trace.wstring(), new TraceEnded)) {
                trace_done = true;
                exit_result = 11;
                log("download_trace_end_failed");
              }
            }
            CefRefPtr<Session> self = this;
            CefPostDelayedTask(TID_UI, new Task([self] { self->Tick(); }), 40);
            return;
          }
          allow_close_ = true;
          CloseMemos();
          window_->Close();
          return;
        }
      }
    } catch (const std::exception&) {
      fatal_ = true;
      exit_result = 9;
      log("runtime_failure");
      Status("브라우저 작업을 완료하지 못했습니다.");
    }
    CefRefPtr<Session> self = this;
    CefPostDelayedTask(TID_UI, new Task([self] { self->Tick(); }),
                       40);  // Future polling, not paint readiness.
  }
  void NavigationAuto() {
    if (GetTickCount64() - epoch > 60000) {
      log("navigation_timeout");
      exit_result = 10;
      navigation_auto = false;
      return;
    }
    auto mark = [&](const char* name) {
      auto d = data();
      d->SetInt("step", auto_step_);
      log(name, d);
      ++auto_step_;
    };
    if (auto_step_ == 0) {
      mark("navigation_begin");
      if (restore_run)
        Restore();
      else
        New();
      return;
    }
    const auto state = service_->snapshot();
    if (!Active())
      return;
    const auto t = state.tabs.at(Active());
    const bool ready = (t.runtime.state == RuntimeState::LiveVisible) && !t.runtime.loading &&
                       t.runtime.navigation_observed_request == t.runtime.navigation_request &&
                       t.runtime.navigation_error == 0;
    const auto gen = t.runtime.generation;
    auto go = [&](const char* path) {
      Command(Navigate{t.id, gen, std::string("http://127.0.0.1:8770") + path});
    };
    if (restore_run && ready) {
      mark("navigation_restart_restored");
      Shutdown();
      return;
    }
    if (auto_step_ == 1 && ready && t.url.ends_with("/one")) {
      first_ = t.id;
      navigation_browser_ = CurrentBrowser()->GetIdentifier();
      mark("navigation_initial");
      go("/two");
    } else if (auto_step_ == 2 && ready && t.url.ends_with("/two") && t.runtime.can_go_back) {
      mark("navigation_two");
      Command(GoBack{t.id, gen});
    } else if (auto_step_ == 3 && ready && t.url.ends_with("/one") && t.runtime.can_go_forward) {
      mark("navigation_back");
      Command(GoForward{t.id, gen});
    } else if (auto_step_ == 4 && ready && t.url.ends_with("/two")) {
      mark("navigation_forward");
      Command(Reload{t.id, gen});
    } else if (auto_step_ == 5 && ready) {
      mark("navigation_reload");
      go("/redirect");
    } else if (auto_step_ == 6 && ready && t.url.ends_with("/three")) {
      mark("navigation_redirect");
      go("/drop");
    } else if (auto_step_ == 7 && !t.runtime.loading && t.runtime.navigation_error < 0) {
      if (!t.url.ends_with("/three"))
        throw std::logic_error("Failure overwrote committed address");
      mark("navigation_failure_preserved");
      go("/slow");
    } else if (auto_step_ == 8 && t.runtime.loading) {
      mark("navigation_loading");
      Command(StopLoading{t.id, gen});
    } else if (auto_step_ == 9 && !t.runtime.loading && t.runtime.navigation_error == -3) {
      mark("navigation_stopped");
      go("/one");
      go("/two");
      go("/three");
    } else if (auto_step_ == 10 && ready && t.url.ends_with("/three")) {
      if (CurrentBrowser()->GetIdentifier() != navigation_browser_)
        throw std::logic_error("Ordinary navigation changed Browser identity");
      mark("navigation_rapid_same_browser");
      Command(NewTab{t.workspace, "http://127.0.0.1:8770/one", true});
      second_ = Active();
    } else if (auto_step_ == 11 && ready && t.id == second_) {
      mark("navigation_background_begin");
      Command(NavigateInput{first_, state.tabs.at(first_).runtime.generation, "브라우저 만들기"});
    } else if (auto_step_ == 12 &&
               state.tabs.at(first_).url.find("/search?") != std::string::npos &&
               !state.tabs.at(first_).runtime.loading &&
               state.tabs.at(first_).runtime.navigation_observed_request ==
                   state.tabs.at(first_).runtime.navigation_request) {
      mark("navigation_background_search");
      Select(first_);
      Command(Navigate{second_, state.tabs.at(second_).runtime.generation,
                       "http://127.0.0.1:8770/slow"});
    } else if (auto_step_ == 13 && state.tabs.at(second_).runtime.loading) {
      mark("navigation_close_loading");
      Command(CloseTab{second_});
    } else if (auto_step_ == 14 && !state.tabs.count(second_)) {
      crash_generation_ = gen;
      mark("navigation_crash_begin");
      Crash();
    } else if (auto_step_ == 15 && t.runtime.state == RuntimeState::Discarded) {
      EngineEvent stale{EngineEventKind::Navigation, t.id, crash_generation_,
                        "https://stale.invalid/"};
      stale.committed = true;
      stale.navigation_sequence = 9999;
      if (service_->engine_event(stale).status != ResultStatus::Stale)
        throw std::logic_error("Stale crashed navigation accepted");
      mark("navigation_stale_crash_rejected");
      Select(t.id);
    } else if (auto_step_ == 16 && ready && gen > crash_generation_) {
      mark("navigation_recovery");
      Save();
      Shutdown();
    }
  }
  void PageToolsAuto() {
    const auto elapsed = GetTickCount64() - epoch;
    if (elapsed > 60000) {
      log("page_tools_timeout");
      exit_result = 10;
      page_step_ = 100;
    }
    const auto state = service_->snapshot();
    const auto active = Active();
    const auto p = service_->page_state(active);
    auto mark = [&](const char* name) {
      log(name);
      ++page_step_;
    };
    auto query = [&](const char* text) {
      chrome_->find_field()->SetText(text);
      FindAction(PageAction::QueryFind);
    };
    auto found = [&](int count) { return !p.busy && p.count == count && p.request > 0; };
    if (page_step_ == 0) {
      if (state.workspaces.empty())
        New();
      else
        Restore();
      mark("page_tools_begin");
    } else if (page_step_ == 1 && active && !state.tabs.at(active).runtime.loading &&
               p.zoom_known && p.document) {
      if (page_restore || page_isolated) {
        const auto expected = page_restore ? 125 : 100;
        if (zoom_percent(p.zoom_level) != expected)
          throw std::runtime_error(
              "Observed native profile zoom differs from restart/isolation expectation");
        log(page_restore ? "page_tools_restart_zoom125" : "page_tools_isolated_zoom100");
        if (!p.query.empty() || p.visible)
          throw std::runtime_error("Find query unexpectedly restored");
        page_step_ = 100;
        return;
      }
      page_source_ = active;
      page_browser_ = p.browser_id;
      FindAction(PageAction::ZoomReset);
      FindAction(PageAction::OpenFind);
      query("FindAlpha");
      mark("page_tools_english_begin");
    } else if (page_step_ == 2 && found(3)) {
      FindAction(PageAction::NextFind);
      mark("page_tools_english_three");
    } else if (page_step_ == 3 && found(3) && p.ordinal == 2) {
      FindAction(PageAction::PreviousFind);
      mark("page_tools_next");
    } else if (page_step_ == 4 && found(3) && p.ordinal == 1) {
      FindAction(PageAction::ToggleCase);
      mark("page_tools_previous");
    } else if (page_step_ == 5 && found(2)) {
      query("noSuchFindToken");
      mark("page_tools_case_two");
    } else if (page_step_ == 6 && found(0)) {
      query("uniqueNeedle");
      mark("page_tools_zero");
    } else if (page_step_ == 7 && found(1)) {
      query("검색검증");
      mark("page_tools_one");
    } else if (page_step_ == 8 && found(3)) {
      const auto before = p.request;
      query("noSuchFindToken");
      query("FindAlpha");
      EngineEvent stale{EngineEventKind::FindResult, active, p.generation};
      stale.browser_id = p.browser_id;
      stale.document = p.document;
      stale.page_request = before;
      if (service_->engine_event(stale).status != ResultStatus::Stale)
        throw std::runtime_error("Old search was accepted");
      mark("page_tools_korean_and_stale");
    } else if (page_step_ == 9 && found(2)) {
      FindAction(PageAction::ToggleCase);
      Navigation(43);
      page_document_ = p.document;
      mark("page_tools_rapid_reload");
    } else if (page_step_ == 10 && p.document > page_document_ && found(3)) {
      if (p.browser_id != page_browser_)
        throw std::runtime_error("Find/reload recreated Browser");
      Command(Navigate{active, p.generation, "http://127.0.0.1:8770/three"});
      page_document_ = p.document;
      mark("page_tools_reload_retained");
    } else if (page_step_ == 11 && p.document > page_document_ && found(3)) {
      FindAction(PageAction::CloseFind);
      FindAction(PageAction::ZoomIn);
      mark("page_tools_navigation_retained");
    } else if (page_step_ == 12 && p.zoom_known && zoom_percent(p.zoom_level) == 110) {
      FindAction(PageAction::ZoomIn);
      mark("page_tools_zoom110");
    } else if (page_step_ == 13 && zoom_percent(p.zoom_level) == 125) {
      New();
      mark("page_tools_zoom125");
    } else if (page_step_ == 14 && active != page_source_ &&
               !state.tabs.at(active).runtime.loading && p.zoom_known) {
      if (zoom_percent(p.zoom_level) != 125 || p.visible || !p.query.empty())
        throw std::runtime_error("Same-origin new Browser sharing or Find isolation failed");
      page_other_ = active;
      Command(Navigate{active, p.generation, "http://localhost:8770/one"});
      page_document_ = p.document;
      mark("page_tools_same_origin125");
    } else if (page_step_ == 15 && p.document > page_document_ &&
               !state.tabs.at(active).runtime.loading && p.zoom_known) {
      if (zoom_percent(p.zoom_level) != 100)
        throw std::runtime_error("Distinct host inherited zoom");
      Command(Navigate{active, p.generation, "http://127.0.0.1:8771/one"});
      page_document_ = p.document;
      mark("page_tools_other_host100");
    } else if (page_step_ == 16 && p.document > page_document_ &&
               !state.tabs.at(active).runtime.loading && p.zoom_known) {
      if (zoom_percent(p.zoom_level) != 125)
        throw std::runtime_error("Native host zoom port-sharing differs");
      Select(page_source_);
      mark("page_tools_other_port125");
    } else if (page_step_ == 17 && active == page_source_ && p.zoom_known) {
      if (p.query != "FindAlpha" || p.visible)
        throw std::runtime_error("Tab Find state changed");
      for (int i = 0; i < 28; ++i)
        FindAction(PageAction::ZoomIn);
      mark("page_tools_tab_state");
    } else if (page_step_ == 18 && zoom_percent(p.zoom_level) == 500) {
      FindAction(PageAction::ZoomReset);
      for (int i = 0; i < 28; ++i)
        FindAction(PageAction::ZoomOut);
      mark("page_tools_max500");
    } else if (page_step_ == 19 && zoom_percent(p.zoom_level) == 25) {
      FindAction(PageAction::ZoomReset);
      Crash();
      mark("page_tools_min25_crash");
    } else if (page_step_ == 20 &&
               state.tabs.at(page_source_).runtime.state == RuntimeState::Discarded) {
      if (!service_->page_state(page_source_).query.empty())
        throw std::runtime_error("Crash did not clear Find");
      Select(page_source_);
      mark("page_tools_crash_cleared");
    } else if (page_step_ == 21 && active == page_source_ && p.browser_id &&
               p.browser_id != page_browser_ && p.document &&
               !state.tabs.at(active).runtime.loading) {
      FindAction(PageAction::OpenFind);
      query("uniqueNeedle");
      mark("page_tools_crash_recreated");
    } else if (page_step_ == 22 && found(1)) {
      Command(CloseTab{page_other_});
      if (service_->command(PageCommand{active, p.generation, PageAction::ZoomIn}).status !=
          ResultStatus::Rejected)
        throw std::runtime_error("Pending close did not reject page intent");
      mark("page_tools_pending_close_rejected");
    } else if (page_step_ == 23 && !state.tabs.count(page_other_)) {
      FindAction(PageAction::CloseFind);
      FindAction(PageAction::ZoomReset);
      FindAction(PageAction::ZoomIn);
      FindAction(PageAction::ZoomIn);
      mark("page_tools_finalize");
    } else if (page_step_ == 24 && p.zoom_known && zoom_percent(p.zoom_level) == 125) {
      ToggleDownloads();
      const auto geometry = chrome_->Geometry();
      const auto views = geometry->GetList("views");
      bool empty_downloads_visible = false;
      for (std::size_t i = 0; i < views->GetSize(); ++i) {
        const auto view = views->GetDictionary(i);
        empty_downloads_visible |= view->GetString("name") == "downloads_empty" &&
                                   view->GetBool("drawn") && view->GetInt("width") > 0;
      }
      if (!empty_downloads_visible)
        throw std::runtime_error("Download bubble did not lay out its empty state");
      CloseDownloads(false);
      log("page_tools_download_bubble");
      Geometry();
      Save();
      page_step_ = 100;
      log("page_tools_complete");
    }
    if (page_step_ == 100 && !service_->pending_closes()) {
      if (state.tabs.size() > 1)
        Command(CloseTab{state.tabs.begin()->first});
      else
        Shutdown();
    }
  }
  void DownloadLifetime() {
    if (!trace_ready)
      return;
    const auto elapsed = GetTickCount64() - epoch;
    if (elapsed > 65000) {
      exit_result = 10;
      log("download_lifetime_timeout");
      test_step_ = 5;
    }
    auto state = service_->snapshot();
    auto usable = [&](TabId tab) {
      return state.tabs.count(tab) && !state.tabs.at(tab).runtime.loading &&
             adapter_->browser(tab, state.tabs.at(tab).runtime.generation);
    };
    if (test_step_ == 0) {
      New();
      test_step_ = 1;
      return;
    }
    if (test_step_ == 1 && usable(Active())) {
      test_source_ = Active();
      New();
      test_step_ = 2;
      return;
    }
    if (test_step_ == 2 && Active() != test_source_ && usable(Active())) {
      test_survivor_ = Active();
      auto contexts = data();
      const auto source_browser =
          adapter_->browser(test_source_, state.tabs.at(test_source_).runtime.generation);
      contexts->SetBool("same_context", source_browser->GetHost()->GetRequestContext()->IsSame(
                                            CurrentBrowser()->GetHost()->GetRequestContext()));
      log("download_context_control", contexts);
      if (download_test == "protocol") {
        test_probe_ = new DownloadProbe;
        auto browser = CurrentBrowser();
        test_registration_ = browser->GetHost()->AddDevToolsMessageObserver(test_probe_);
        auto params = data();
        params->SetString("behavior", "default");
        params->SetBool("eventsEnabled", true);
        browser->GetHost()->ExecuteDevToolsMethod(0, "Browser.setDownloadBehavior", params);
      }
      Select(test_source_);
      Command(Navigate{test_source_, state.tabs.at(test_source_).runtime.generation,
                       "http://127.0.0.1:8770/download/slow"});
      log("download_lifetime_started");
      test_step_ = 3;
      return;
    }
    const auto items = downloads_->items(CurrentProfile());
    const auto source = std::find_if(items.begin(), items.end(), [&](const auto& x) {
      return x.originating_tab == test_source_;
    });
    if (test_step_ == 3 && source != items.end() &&
        source->received >= (download_test.ends_with("-early") ? 1 : 65536)) {
      auto d = data();
      d->SetString("case", download_test);
      d->SetDouble("received", static_cast<double>(source->received));
      log("download_lifetime_action", d);
      test_action_ms_ = elapsed;
      test_step_ = 4;
      if (download_test.starts_with("close")) {
        Command(CloseTab{test_source_});
        Select(test_survivor_);
      } else if (download_test.starts_with("crash")) {
        Select(test_source_);
        Crash();
      } else if (download_test == "navigate") {
        Command(Navigate{test_source_, state.tabs.at(test_source_).runtime.generation,
                         "http://127.0.0.1:8770/three"});
      } else if (download_test == "reload") {
        Command(Reload{test_source_, state.tabs.at(test_source_).runtime.generation});
      } else if (download_test == "cancel") {
        downloads_->command({DownloadCommandKind::Cancel, source->id});
        log("download_cancel_requested");
      } else if (download_test == "exit") {
        Command(CloseTab{test_survivor_});
      }
      return;
    }
    if (test_step_ == 4) {
      if (download_test == "exit" && !state.tabs.count(test_survivor_)) {
        log("download_lifetime_app_exit");
        Shutdown();
        return;
      }
      if (download_test == "close-cancel" && source != items.end() && !source->observable &&
          !test_cancelled_) {
        test_cancelled_ = true;
        downloads_->command({DownloadCommandKind::Cancel, source->id});
        log("download_postclose_cancel_requested");
      }
      if (download_test == "close-followup" && source != items.end() && !source->observable &&
          !test_cancelled_) {
        test_cancelled_ = true;
        Command(Navigate{test_survivor_, state.tabs.at(test_survivor_).runtime.generation,
                         "http://127.0.0.1:8770/download/file"});
        log("download_followup_requested");
      }
      // Observation bound only: never turns elapsed time into a terminal state.
      if (elapsed - test_action_ms_ < 35000)
        return;
      auto d = data();
      d->SetInt("active", static_cast<int>(downloads_->active()));
      if (source != items.end()) {
        d->SetBool("observable", source->observable);
        d->SetInt("state", static_cast<int>(source->state));
        d->SetDouble("received", static_cast<double>(source->received));
      }
      log("download_lifetime_observation_end", d);
      if (download_test == "crash-only") {
        adapter_->browser(test_source_, state.tabs.at(test_source_).runtime.generation)->Reload();
        log("download_crash_control_reload_after_observation");
        test_step_ = 6;
        return;
      }
      test_step_ = 5;
    }
    if (test_step_ == 6 && usable(test_source_))
      test_step_ = 5;
    if (test_step_ == 5 && !service_->pending_closes()) {
      if (state.tabs.size() > 1) {
        Command(CloseTab{state.tabs.begin()->first});
      } else {
        test_registration_ = nullptr;
        test_probe_ = nullptr;
        Shutdown();
      }
    }
  }
  void CloseFlickerAuto() {
    const auto now = GetTickCount64();
    if (now - epoch > 120000)
      throw std::runtime_error("Close flicker scenario timeout");
    if (flicker_dialog_pending_) {
      flicker_dialog_pending_ = false;
      auto params = data();
      params->SetBool("accept", flicker_step_ == 16);
      CurrentBrowser()->GetHost()->ExecuteDevToolsMethod(0, "Page.handleJavaScriptDialog", params);
      log(flicker_step_ == 16 ? "flicker_dialog_accept" : "flicker_dialog_cancel");
    }
    if (now < flicker_next_)
      return;
    const auto state = service_->snapshot();
    const auto active = Active();
    const bool ready = active && state.tabs.at(active).runtime.state == RuntimeState::LiveVisible &&
                       !state.tabs.at(active).runtime.loading && probes_.count(active);
    auto mark = [&](const char* name) {
      auto d = data();
      d->SetInt("step", flicker_step_);
      d->SetInt("cycle", flicker_cycle_);
      d->SetInt("mode", flicker_mode_);
      identity(d, active, active ? state.tabs.at(active).runtime.generation : 0);
      log(name, d);
      flicker_next_ = now + 250;  // Fixture pacing only; never delays a close callback.
    };
    auto create = [&](const char* color, bool guard = false) {
      const auto url =
          std::string("http://127.0.0.1:8770/flicker?color=") + color + (guard ? "&guard" : "");
      Command(NewTab{workspace_, url, true});
      Save();
    };
    auto seed = [&] {
      CurrentBrowser()->GetMainFrame()->ExecuteJavaScript("p1Seed()", start_url, 1);
    };
    auto retained = [&] {
      if (probes_.at(active).second != 42)
        throw std::runtime_error("Fixture JS state lost on selection");
    };
    if (flicker_step_ == 0) {
      if (close_flicker_test == "restore")
        Restore();
      else
        New();
      mark("flicker_started");
      ++flicker_step_;
      return;
    }
    if (flicker_step_ == 1 && ready) {
      if (close_flicker_test == "restore") {
        SnapshotLog("flicker_restored");
        Shutdown();
        return;
      }
      first_ = active;
      seed();
      create("b");
      ++flicker_step_;
      mark("flicker_create");
    } else if (flicker_step_ == 2 && ready) {
      second_ = active;
      seed();
      create("c");
      ++flicker_step_;
      mark("flicker_create");
    } else if (flicker_step_ == 3 && ready) {
      flicker_third_ = active;
      seed();
      Select(first_);
      ++flicker_step_;
      mark("flicker_select");
    } else if (flicker_step_ == 4 && ready && active == first_) {
      retained();
      Select(second_);
      ++flicker_step_;
      mark("flicker_select");
    } else if (flicker_step_ == 5 && ready && active == second_) {
      retained();
      mark("flicker_background_close");
      Command(CloseTab{flicker_third_});
      Save();
      ++flicker_step_;
    } else if (flicker_step_ == 6 && !state.tabs.count(flicker_third_)) {
      Select(first_);
      ++flicker_step_;
      mark("flicker_select");
    } else if (flicker_step_ == 7 && ready && active == first_) {
      retained();
      mark("flicker_active_close_older");
      CloseActive();
      ++flicker_step_;
    } else if (flicker_step_ == 8 && !state.tabs.count(first_) && ready && active == second_) {
      retained();
      create("a");
      ++flicker_step_;
      mark("flicker_create");
    } else if (flicker_step_ == 9 && ready && active != second_) {
      flicker_third_ = active;
      seed();
      mark("flicker_active_close_newer");
      CloseActive();
      ++flicker_step_;
    } else if (flicker_step_ == 10 && !state.tabs.count(flicker_third_) && ready) {
      retained();
      SnapshotLog("flicker_cycle_complete");
      if (++flicker_cycle_ == 8) {
        flicker_cycle_ = 0;
        if (++flicker_mode_ == 2) {
          create("c", true);
          flicker_step_ = 11;
          mark("flicker_guard_create");
          return;
        }
        Command(SetTabMode{workspace_, TabMode::Vertical});
      }
      first_ = active;
      create("b");
      flicker_step_ = 2;
      mark("flicker_create");
    } else if (flicker_step_ == 11 && ready) {
      flicker_third_ = active;
      CefMouseEvent click;
      click.x = 60;
      click.y = 60;
      CurrentBrowser()->GetHost()->SendMouseClickEvent(click, MBT_LEFT, false, 1);
      CurrentBrowser()->GetHost()->SendMouseClickEvent(click, MBT_LEFT, true, 1);
      flicker_step_ = 12;
      mark("flicker_guard_activation");
    } else if (flicker_step_ == 12 && ready) {
      flicker_step_ = 14;
      mark("flicker_guard_close_cancel");
      CloseActive();
    } else if (flicker_step_ == 14 && service_->pending_closes() == 0) {
      if (active != flicker_third_ || !state.tabs.count(flicker_third_))
        throw std::runtime_error("Close veto lost the original Tab");
      SnapshotLog("flicker_veto_preserved");
      flicker_step_ = 16;
      mark("flicker_guard_close_accept");
      CloseActive();
    } else if (flicker_step_ == 16 && !state.tabs.count(flicker_third_) && ready) {
      SnapshotLog("flicker_finished");
      Shutdown();
    }
  }
  void Auto() {
    if (GetTickCount64() - epoch > 45000) {
      log("automated_timeout");
      exit_result = 10;
      Shutdown();
      return;
    }
    const auto state = service_->snapshot();
    if (auto_step_ == 0) {
      if (restore_run)
        Restore();
      else
        New();
      if (pending_shutdown)
        Shutdown();
      ++auto_step_;
      return;
    }
    const auto active = Active();
    if (!active)
      return;
    const auto& tab = state.tabs.at(active);
    const bool usable = tab.runtime.state == RuntimeState::LiveVisible && !tab.runtime.loading &&
                        probes_.count(active) && probes_[active].first == tab.runtime.generation;
    if (auto_step_ != logged_step_) {
      auto d = data();
      d->SetInt("step", auto_step_);
      d->SetInt("runtime", static_cast<int>(tab.runtime.state));
      d->SetBool("loading", tab.runtime.loading);
      log("automated_step", d);
      logged_step_ = auto_step_;
    }
    if (crash_pending && tab.runtime.state == RuntimeState::Discarded) {
      SnapshotLog("pending_crash_tab_preserved");
      --crash_pending;
      Select(active);
      return;
    }
    if (restore_run && usable) {
      SnapshotLog("restored_runtime_state");
      Shutdown();
      return;
    }
    if (final_close && usable) {
      CloseActive();
      return;
    }
    if (auto_step_ == 1 && usable) {
      first_ = active;
      CurrentBrowser()->GetMainFrame()->ExecuteJavaScript("p1Seed()", start_url, 1);
      SetAddress(start_url + "?tab=second");
      New();
      ++auto_step_;
      return;
    }
    if (auto_step_ == 2 && usable && active != first_) {
      second_ = active;
      Select(first_);
      ++auto_step_;
      return;
    }
    if (auto_step_ == 3 && usable && active == first_ && probes_[first_].second == 42) {
      Command(SetMuted{first_, true});
      Select(second_);
      CloseActive();
      Select(first_);  // Exercise background close and activation while acknowledgment is pending.
      Save();
      ++auto_step_;
      return;
    }
    if (auto_step_ == 4 && state.retired_runtimes.empty() && !adapter_->browser(second_, 1)) {
      // Finish the close control before injecting an unrelated creation failure.
      adapter_->fail_next_creation();
      SetAddress(start_url + "?tab=failure");
      New();
      ++auto_step_;
      return;
    }
    if (auto_step_ == 5 && tab.runtime.state == RuntimeState::Discarded) {
      Select(active);
      ++auto_step_;
      return;
    }
    if (auto_step_ == 6 && usable) {
      crashed_ = active;
      crash_generation_ = tab.runtime.generation;
      Crash();
      ++auto_step_;
      return;
    }
    if (auto_step_ == 7 && tab.runtime.state == RuntimeState::Discarded) {
      Select(active);
      ++auto_step_;
      return;
    }
    if (auto_step_ == 8 && usable) {
      Queue({EngineEventKind::Metadata,
             crashed_,
             crash_generation_,
             "http://127.0.0.1/stale",
             {},
             {},
             false,
             false});
      const auto w = state.workspaces.at(workspace_);
      Command(ReorderTab{crashed_, 0});
      Save();
      SnapshotLog("automated_runtime_state");
      ++auto_step_;
      return;
    }
    if (auto_step_ == 9) {
      if (state.tabs.size() > 1)
        CloseActive();
      else
        Shutdown();
    }
  }

  InternalResponse DownloadsRequest(CefRefPtr<CefBrowser> browser,
                                    CefRefPtr<CefFrame> frame,
                                    const std::string& method,
                                    const std::string& target,
                                    const std::string& origin) {
    if (stopping_ || !downloads_ || !service_ || !adapter_ || !browser || !frame ||
        !frame->IsValid() || !frame->IsMain())
      return {};
    const auto main = browser->GetMainFrame();
    if (!main || main->GetIdentifier() != frame->GetIdentifier())
      return {};
    const auto state = service_->snapshot();
    bool owned = false;
    ProfileId profile;
    for (const auto& [id, tab] : state.tabs) {
      if (tab.runtime.state == RuntimeState::Closing ||
          tab.runtime.state == RuntimeState::Discarded)
        continue;
      const auto actual = adapter_->browser(id, tab.runtime.generation);
      if (actual && actual->IsSame(browser)) {
        profile = state.workspaces.at(tab.workspace).profile;
        owned = true;
        break;
      }
    }
    if (!download_page::allowed(method, target, origin, true, owned, main->GetURL().ToString())) {
      log("internal_download_request_rejected");
      return {};
    }
    if (target == downloads_url)
      return {200, "text/html", InternalHtml(download_page::html)};
    const auto items = downloads_->items(profile);
    auto key = [](const DownloadId& id) {
      return std::to_string(id.session) + "-" + std::to_string(id.profile) + "-" +
             std::to_string(id.tab) + "-" + std::to_string(id.runtime) + "-" +
             std::to_string(id.browser) + "-" + std::to_string(id.cef);
    };
    if (method == "POST") {
      const auto id = target.substr(std::string("browser://downloads/cancel/").size());
      const auto it = std::find_if(items.begin(), items.end(),
                                   [&](const auto& item) { return key(item.id) == id; });
      if (it == items.end() || !downloads_->command({DownloadCommandKind::Cancel, it->id}))
        return {409, "text/plain", "이 다운로드는 더 이상 취소할 수 없습니다."};
      log("download_page_cancel_requested");
      DownloadProjection();
      return {200, "application/json", "{}"};
    }
    auto rows = CefListValue::Create();
    for (const auto& item : items) {
      auto row = CefDictionaryValue::Create();
      row->SetString("id", key(item.id));
      const auto name = item.destination.empty()
                            ? item.suggested_name
                            : item.destination.substr(item.destination.find_last_of("/\\") + 1);
      row->SetString("name", safe_download_name(name));
      row->SetString("status", download_status(item));
      row->SetDouble("started", item.started_ms);
      row->SetDouble("received", static_cast<double>(item.received));
      row->SetDouble("total", static_cast<double>(item.total));
      row->SetBool("active", !download_terminal(item.state));
      row->SetBool("cancel", !download_terminal(item.state) && !item.cancel_requested);
      rows->SetDictionary(rows->GetSize(), row);
    }
    auto value = CefValue::Create();
    value->SetList(rows);
    return {200, "application/json", CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString(),
            shell_style::dark_mode ? "dark" : "light"};
  }
  static CefRefPtr<Session> ShortcutDataOwner(ProfileId profile) {
    CefRefPtr<Session> available;
    for (const auto& window : windows) {
      if (!window->shortcuts_loaded_ || window->shortcuts_profile_ != profile)
        continue;
      if (window->shortcuts_writer_)
        return window;
      if (!available)
        available = window;
    }
    if (available)
      available->shortcuts_writer_ = true;
    return available;
  }
  InternalResponse NewTabRequest(CefRefPtr<CefBrowser> browser,
                                 CefRefPtr<CefFrame> frame,
                                 const std::string& method,
                                 const std::string& target,
                                 const std::string& origin,
                                 const std::string& body) {
    const bool public_asset = method == "GET" && new_tab_page::public_asset(target);
    if (public_asset && split_v1_test) {
      auto d = data();
      d->SetBool("browser", !!browser);
      d->SetBool("frame", !!frame);
      d->SetBool("main", frame && frame->IsMain());
      d->SetBool("valid", frame && frame->IsValid());
      log("newtab_asset_request", d);
    }
    if (stopping_ || !browsing_mode || !service_ || !adapter_ || !browser ||
        (!public_asset && (!frame || !frame->IsValid() || !frame->IsMain())))
      return {};
    const auto main = browser->GetMainFrame();
    if (!public_asset && (!main || main->GetIdentifier() != frame->GetIdentifier()))
      return {};
    const auto snapshot = service_->snapshot();
    TabId owner;
    ProfileId profile;
    for (const auto& [id, tab] : snapshot.tabs) {
      const auto actual = adapter_->browser(id, tab.runtime.generation);
      if (actual && actual->IsSame(browser) && tab.runtime.state != RuntimeState::Closing &&
          tab.runtime.state != RuntimeState::Discarded) {
        owner = id;
        profile = snapshot.workspaces.at(tab.workspace).profile;
        break;
      }
    }
    if (!new_tab_page::allowed(method, target, origin, true, !!owner,
                               main ? main->GetURL().ToString() : std::string{})) {
      log("internal_newtab_request_rejected");
      return {};
    }
    if (!agent_directory.empty() && target == newtab_url) {
      auto html = std::string(new_tab_page::agent_html);
      constexpr std::string_view marker = "PROFILE_NOTE";
      html.replace(html.find(marker), marker.size(), agent_profile_root.empty()
                       ? "창을 닫으면 쿠키와 사이트 데이터가 삭제됩니다."
                       : "사이트 로그인은 이 에이전트 프로필에 저장됩니다.");
      return {200, "text/html", std::move(html)};
    }
    if (private_mode && target == newtab_url) {
      auto html = std::string(new_tab_page::private_html);
      constexpr std::string_view marker = "COOKIE_MODE";
      html.replace(html.find(marker), marker.size(), !private_cookie_blocking ? "unavailable"
                   : *private_cookie_blocking ? "blocked" : "allowed");
      return {200, "text/html", std::move(html)};
    }
    if (private_mode && target == "browser://newtab/style.css")
      return {200, "text/css", internal_page_style::Styles(new_tab_page::private_css)};
    if (private_mode)
      return {};
    if (target == newtab_url) {
      auto html = std::string(new_tab_page::html);
      html.replace(html.find("THEME"), 5, shell_style::dark_mode ? "dark" : "light");
      return {200, "text/html", std::move(html)};
    }
    if (target == "browser://newtab/app.js")
      return {200, "text/javascript", new_tab_page::js};
    if (target == "browser://newtab/search.svg")
      return {200, "image/svg+xml", new_tab_page::search_icon};
    if (target == "browser://newtab/globe.svg")
      return {200, "image/svg+xml", new_tab_page::globe_icon};
    if (target == "browser://newtab/style.css") {
      auto hex = [](unsigned color) {
        char value[8];
        std::snprintf(value, sizeof(value), "#%06x", color & 0xffffff);
        return std::string(value);
      };
      std::string css = ":root{--font:'Segoe UI',Arial,sans-serif;}";
      for (const bool dark : {false, true}) {
        const auto& p = dark ? shell_style::dark : shell_style::light;
        css += std::string("html[data-theme=") + (dark ? "dark" : "light") + "]{";
        for (const auto& [name, color] : std::vector<std::pair<const char*, unsigned>>{
                 {"background", p.frame},
                 {"field", p.field},
                 {"tile", p.field},
                 {"popup", p.popup},
                 {"ink", p.ink},
                 {"muted", p.muted},
                 {"hover", p.hover},
                 {"focus", p.focus},
                 {"border", p.popup_border},
                 {"error", p.notice_text},
                 {"on-focus", dark ? shell_style::light.ink : shell_style::dark.ink}})
          css += std::string("--") + name + ":" + hex(color) + ";";
        css += dark ? "--tile-hover:#ffffff1a;" : "--tile-hover:#0000000d;";
        char shadow[10];
        std::snprintf(shadow, sizeof(shadow), "#%06x%02x", p.popup_shadow & 0xffffff,
                      p.popup_shadow >> 24);
        css += std::string("--shadow:") + shadow + ";--scrim:" + shadow + ";";
        css += std::string("color-scheme:") + (dark ? "dark" : "light") + "}";
      }
      return {200, "text/css", css + new_tab_page::css};
    }
    auto json = [](CefRefPtr<CefDictionaryValue> object) {
      const auto value = CefValue::Create();
      value->SetDictionary(object->Copy(false));
      return InternalResponse{200, "application/json",
                              CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString()};
    };
    if (method == "POST" &&
        (target == "browser://newtab/suggest" || target == "browser://newtab/navigate")) {
      const auto value = CefParseJSON(body, JSON_PARSER_RFC);
      if (!value || value->GetType() != VTYPE_DICTIONARY || owner != Active() ||
          service_->pending_closes() || service_->moving())
        return {409, "text/plain", "이 탭을 더 이상 사용할 수 없습니다."};
      const auto input = value->GetDictionary();
      if (input->GetType("text") != VTYPE_STRING)
        return {400, "text/plain", "텍스트를 입력하세요."};
      const auto text = input->GetString("text").ToString();
      if (text.size() > 4096 || classify_input(text).kind == InputKind::Invalid)
        return {400, "text/plain", "검색어 또는 주소를 확인하세요."};
      if (target == "browser://newtab/navigate") {
        const auto generation = snapshot.tabs.at(owner).runtime.generation;
        CefRefPtr<Session> self = this;
        CefPostTask(TID_UI, new Task([self, owner, generation, text] {
                      const auto state = self->service_->snapshot();
                      if (self->stopping_ || self->Active() != owner || !state.tabs.count(owner) ||
                          state.tabs.at(owner).runtime.generation != generation ||
                          state.tabs.at(owner).url != newtab_url)
                        return;
                      self->Command(NavigateInput{owner, generation, text});
                      log("newtab_realbox_navigation");
                    }));
        return {200, "application/json", "{}"};
      }
      // One bounded storage query per owned Tab; never wait for storage on the UI thread.
      for (auto it = realbox_queries_.begin(); it != realbox_queries_.end();)
        if (!snapshot.tabs.count(it->first) || snapshot.tabs.at(it->first).url != newtab_url)
          it = realbox_queries_.erase(it);
        else
          ++it;
      auto& query = realbox_queries_[owner];
      if (query.future.valid()) {
        if (query.future.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
          return {200, "application/json", "{\"pending\":true}"};
        try {
          query.rows = query.future.get();
        } catch (const std::exception&) {
          return {503, "text/plain", "추천 검색어를 불러오지 못했습니다."};
        }
      }
      const auto generation = snapshot.tabs.at(owner).runtime.generation;
      const auto document = service_->page_state(owner).document;
      if (query.input != text || query.profile != profile || query.generation != generation ||
          query.document != document) {
        query.input = text;
        query.profile = profile;
        query.generation = generation;
        query.document = document;
        std::vector<OpenTabCandidate> tabs;
        for (const auto& [id, tab] : snapshot.tabs)
          if (browsing_document(tab))
            tabs.push_back({snapshot.workspaces.at(tab.workspace).profile, id, tab.url, tab.title});
        query.future = query_suggestions(*storage, profile, text, std::move(tabs));
        return {200, "application/json", "{\"pending\":true}"};
      }
      auto result = CefDictionaryValue::Create();
      auto items = CefListValue::Create();
      for (std::size_t i = 0; i < std::min<std::size_t>(8, query.rows.size()); ++i) {
        const auto& item = query.rows[i];
        if (classify_input(item.text).kind == InputKind::Invalid)
          continue;
        auto row = CefDictionaryValue::Create();
        row->SetString("title", item.title);
        row->SetString("text", item.text);
        row->SetBool("search", item.search);
        row->SetBool("history", item.history);
        items->SetDictionary(items->GetSize(), row);
      }
      result->SetList("items", items);
      log("newtab_realbox_suggestions");
      return json(result);
    }
    if (method == "POST" && target == "browser://newtab/focus") {
      const auto value = CefParseJSON(body, JSON_PARSER_RFC);
      if (!value || value->GetType() != VTYPE_DICTIONARY || owner != Active() ||
          service_->pending_closes())
        return {409, "text/plain", "현재 선택된 탭이 아닙니다."};
      const auto input = value->GetDictionary()->GetString("text").ToString();
      if (input.size() > 16384)
        return {400, "text/plain", "입력 내용이 너무 깁니다."};
      FocusAddress();
      SetAddress(input);
      url_->ClearSelection();
      if (!input.empty()) {
        editing_url_ = suggestion_editing_ = query_dirty_ = true;
        queries_.edited(input, true);
      }
      log("newtab_omnibox_handoff");
      return {200, "application/json", "{}"};
    }
    const auto writer = ShortcutDataOwner(profile);
    if (!writer || !shortcuts_loaded_ || profile != shortcuts_profile_)
      return {503, "text/plain", "바로가기를 불러오는 중…"};
    if (method == "POST") {
      const auto value = CefParseJSON(body, JSON_PARSER_RFC);
      if (!value || value->GetType() != VTYPE_DICTIONARY || service_->pending_closes())
        return {400, "text/plain", "바로가기 요청이 올바르지 않습니다."};
      const auto input = value->GetDictionary();
      const auto read_id = [&](const char* key) -> std::int64_t {
        const auto type = input->GetType(key);
        const double value = type == VTYPE_INT ? static_cast<double>(input->GetInt(key))
                             : type == VTYPE_DOUBLE ? input->GetDouble(key) : -1.0;
        return value >= 0 && value < 9007199254740991.0 && std::floor(value) == value
                   ? static_cast<std::int64_t>(value) : -1;
      };
      const auto id = read_id("id");
      if (id < 0)
        return {400, "text/plain", "바로가기 식별자가 올바르지 않습니다."};
      auto items = shortcuts_;
      const auto find = [&](auto key) {
        return std::find_if(items.begin(), items.end(),
                            [key](const auto& item) { return item.id == key; });
      };
      const auto found = find(id);
      if (id && found == items.end())
        return {404, "text/plain", "바로가기가 삭제되었습니다."};
      const char* event = "newtab_shortcut_saved";
      if (target == "browser://newtab/reorder") {
        const auto destination = read_id("target");
        if (!id || destination <= 0)
          return {400, "text/plain", "바로가기 식별자가 올바르지 않습니다."};
        const auto to = find(destination);
        if (to == items.end())
          return {404, "text/plain", "바로가기가 삭제되었습니다."};
        if (to == found)
          return {200, "application/json", "{}"};
        if (found < to)
          std::rotate(found, found + 1, to + 1);
        else
          std::rotate(to, found, found + 1);
        event = "newtab_shortcut_reordered";
      } else if (target == "browser://newtab/remove") {
        if (!id)
          return {400, "text/plain", "바로가기 식별자가 필요합니다."};
        items.erase(found);
        event = "newtab_shortcut_removed";
      } else {
        if ((!id && items.size() >= 10) || shortcuts_next_ >= 9007199254740991LL)
          return {409, "text/plain", "바로가기 개수 한도에 도달했습니다."};
        const auto name = input->GetString("title").ToString();
        const auto parsed = classify_input(input->GetString("url").ToString());
        CefURLParts parts;
        if (name.empty() || name.size() > 512 ||
            std::any_of(name.begin(), name.end(),
                        [](unsigned char c) { return c < 32 || c == 127; }) ||
            parsed.kind != InputKind::Url || !web_url(parsed.text) ||
            !CefParseURL(parsed.text, parts) || parts.host.length == 0 || parts.username.length ||
            parts.password.length)
          return {400, "text/plain", "이름과 올바른 HTTP 또는 HTTPS 주소를 입력하세요."};
        const auto address = CefString(&parts.spec).ToString();
        const Shortcut item{id ? id : shortcuts_next_++, address, name};
        if (id)
          *found = item;
        else
          items.push_back(item);
      }
      // Queue profile-wide snapshots on one UI owner so SQLite sees the same order as each window.
      writer->DataWrite([profile, items](Store& s) { s.save_shortcuts(profile, items); });
      for (const auto& window : windows) {
        if (!window->shortcuts_loaded_ || window->shortcuts_profile_ != profile)
          continue;
        window->shortcuts_ = items;
        window->shortcuts_next_ = shortcuts_next_;
        ++window->shortcuts_revision_;
      }
      log(event);
      return {200, "application/json", "{}"};
    }
    auto result = CefDictionaryValue::Create();
    result->SetDouble("revision", static_cast<double>(shortcuts_revision_));
    result->SetBool("dark", shell_style::dark_mode);
    result->SetBool("saving", !writer->data_writes_.empty());
    result->SetBool("error", writer->data_error_);
    auto rows = CefListValue::Create();
    for (const auto& item : shortcuts_) {
      const auto row = CefDictionaryValue::Create();
      row->SetDouble("id", static_cast<double>(item.id));
      row->SetString("url", item.url);
      row->SetString("title", item.title);
      const auto page = favicon_pages_.find(favicon_key(item.url));
      if (page != favicon_pages_.end() && favicon_images_.count(page->second))
        row->SetString("icon", favicon_images_.at(page->second).data);
      rows->SetDictionary(rows->GetSize(), row);
    }
    result->SetList("items", rows);
    return json(result);
  }
  void OpenDownloadsTab() {
    if (downloads_)
      OpenInternalTab(downloads_url);
  }
  void OpenBookmark(const std::string& address, bool new_tab) {
    if (!bookmarks_ || stopping_ || window_pending_ || service_->moving() ||
        service_->pending_closes() || !web_url(address) || !Active())
      return;
    if (new_tab) {
      OpenInternalTab(address, false);
      return;
    }
    const auto active = Active();
    const auto tab = service_->snapshot().tabs.at(active);
    if (Command(NavigateInput{active, tab.runtime.generation, address}).status == ResultStatus::Applied)
      RevertOmnibox();
  }

  void OpenPdf() {
    if (stopping_ || window_pending_ || service_->moving() || service_->pending_closes())
      return;
    const auto browser = CurrentBrowser();
    if (!browser)
      return;
    CloseSuggestions();
    CloseDownloads(false);
    CefRefPtr<Session> self = this;
    browser->GetHost()->RunFileDialog(FILE_DIALOG_OPEN, "PDF 열기", {}, {".pdf"},
        new FileDialogSelection([self](const auto& paths) {
          if (paths.size() != 1 || !self->window_ || self->stopping_)
            return;
          const auto address = LocalDocumentAddress(paths.front().ToWString());
          if (local_pdf_url(address))
            self->OpenInternalTab(address);
          else
            self->Status("PDF 파일을 열 수 없습니다.");
        }));
  }

  void OpenInternalTab(const std::string& address, bool reuse = true, bool focus = true) {
    if (private_mode && (settings_document(address) || address == history_url ||
                         address == bookmarks_url || address == userscripts_url))
      return;
    if (!service_ || stopping_ || window_pending_ || service_->pending_closes() ||
        service_->moving())
      return;
    CloseDownloads(false);
    CloseSuggestions();
    if (chrome_)
      chrome_->HideBookmarkEditor();
    const auto state = service_->snapshot();
    const auto workspace = state.workspaces.find(workspace_);
    if (workspace == state.workspaces.end() || workspace->second.state != WorkspaceState::Active)
      return;
    if (reuse)
      for (const auto id : workspace->second.tabs)
        if (state.tabs.at(id).url == address) {
          Select(id, focus);
          return;
        }
    editing_url_ = false;
    blank_focus_ = {};
    if (Command(NewTab{workspace_, address, true}).status == ResultStatus::Applied) {
      const auto tab = Active();
      if (focus)
        focus_when_created_ = {tab, service_->snapshot().tabs.at(tab).runtime.generation};
      Save();
      log(address == downloads_url ? "download_page_opened" :
          address == userscripts_url ? "userscripts_page_opened" :
          address == history_url ? "history_page_opened" :
          address == settings_url ? "settings_page_opened" :
          local_pdf_url(address) ? "local_pdf_opened" : "shortcut_opened");
    }
  }

  static constexpr auto kMemoWhitespace = L" \t\r\n\v\f";
  static bool BlankMemo(const std::wstring& text) {
    return text.find_first_not_of(kMemoWhitespace) == std::wstring::npos;
  }
  CefRefPtr<CefListValue> MemoList(CefRefPtr<CefDictionaryValue> prefs, WorkspaceId workspace) const {
    const auto memos = prefs->GetDictionary("workspace-memos");
    const auto key = std::to_string(workspace.value);
    const auto list = memos && memos->GetType(key) == VTYPE_LIST
                          ? memos->GetList(key)->Copy() : CefListValue::Create();
    if (memos && memos->GetType(key) == VTYPE_DICTIONARY)
      list->SetDictionary(0, memos->GetDictionary(key)->Copy(false));
    for (std::size_t index = 0; index < list->GetSize(); ++index) {
      const auto note = list->GetDictionary(index);
      if (note && !note->GetBool("visible") && BlankMemo(note->GetString("text").ToWString()))
        list->SetNull(index);
    }
    return list;
  }
  static WorkspaceMemo::State MemoState(CefRefPtr<CefDictionaryValue> value) {
    if (!value)
      return {};
    return {value->GetString("text").ToWString(), value->GetInt("x"), value->GetInt("y"),
            value->GetInt("width"), value->GetInt("height"), value->GetBool("placed"),
            value->GetBool("visible")};
  }
  void StopDebugCapture() {
    if (!debug_tab_)
      return;
    adapter_->set_debug_capture(debug_tab_, debug_generation_, false);
    debug_tab_ = {};
    if (chrome_)
      chrome_->SetDebugCapture(false);
  }
  bool CloseMemos(bool restore_if_active = false) {
    bool active = false;
    for (const auto& [index, memo] : memos_) {
      active |= memo->open();
      memo->Close(true, restore_if_active);
    }
    return active;
  }
  void RestoreMemos() {
    const auto notes = MemoList(BrowserSettings(), workspace_);
    for (std::size_t index = 0; index < notes->GetSize(); ++index) {
      auto state = MemoState(notes->GetDictionary(index));
      if (state.visible)
        OpenMemo(index, state, false);
    }
  }
  void AddMemo() {
    const auto notes = MemoList(BrowserSettings(), workspace_);
    std::size_t next = 0;
    while ((next < notes->GetSize() && notes->GetType(next) == VTYPE_DICTIONARY) ||
           (memos_.count(next) && memos_.at(next)->open()))
      ++next;
    OpenMemo(next, {}, true);
  }
  void OpenOrAddMemo() {
    const auto notes = MemoList(BrowserSettings(), workspace_);
    for (std::size_t remaining = notes->GetSize(); remaining > 0; --remaining) {
      const auto index = remaining - 1;
      if (const auto item = notes->GetDictionary(index);
          item && (!memos_.count(index) || !memos_.at(index)->open())) {
        OpenMemo(index, MemoState(item), true);
        return;
      }
    }
    AddMemo();
  }
  void ShowMemoList(HWND anchor) {
    const auto notes = MemoList(BrowserSettings(), workspace_);
    const auto menu = CreatePopupMenu();
    if (!menu)
      return;
    for (std::size_t index = 0; index < notes->GetSize(); ++index) {
      const auto item = notes->GetDictionary(index);
      if (!item)
        continue;
      auto label = item->GetString("text").ToWString();
      label.erase(0, label.find_first_not_of(kMemoWhitespace));
      label = label.substr(0, label.find_first_of(L"\r\n\t"));
      if (label.size() > 38)
        label = label.substr(0, 38) + L"…";
      if (label.empty())
        label = L"빈 메모";
      for (std::size_t mark = 0; (mark = label.find(L'&', mark)) != std::wstring::npos; mark += 2)
        label.insert(mark, 1, L'&');
      const bool open = memos_.count(index) && memos_.at(index)->open();
      AppendMenuW(menu, MF_STRING | (open ? MF_CHECKED : 0), index + 1, label.c_str());
    }
    RECT position{};
    GetWindowRect(anchor, &position);
    const auto chosen = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTALIGN,
                                       position.right, position.bottom, 0, GetParent(anchor), nullptr);
    DestroyMenu(menu);
    if (chosen)
      OpenMemo(chosen - 1, MemoState(notes->GetDictionary(chosen - 1)), true);
  }
  void OpenMemo(std::size_t index, const WorkspaceMemo::State& state, bool activate) {
    if (!window_ || !OwnWorkspace() || prepared_ || stopping_ || window_pending_)
      return;
    auto& view = memos_[index];
    if (!view)
      view = std::make_unique<WorkspaceMemo>();
    if (view->open()) {
      if (activate)
        view->Focus();
      return;
    }
    const auto previous = window_->GetFocusedView();
    const auto source = Active();
    const auto workspace = workspace_;
    view->Show(window_->GetWindowHandle(), state, index, shell_style::dark_mode, activate,
        [this, workspace, index](WorkspaceMemo::State memo) {
          if (!service_)
            return;
          const auto prefs = BrowserSettings();
          auto memos = prefs->GetDictionary("workspace-memos");
          if (!memos)
            memos = data();
          const auto key = std::to_string(workspace.value);
          if (service_->snapshot().workspaces.count(workspace)) {
            const auto notes = MemoList(prefs, workspace);
            if (!memo.visible && BlankMemo(memo.text)) {
              // Keep the indices of the other live notes stable.
              notes->SetNull(index);
            } else {
              auto value = data();
              value->SetString("text", memo.text);
              value->SetInt("x", memo.x);
              value->SetInt("y", memo.y);
              value->SetInt("width", memo.width);
              value->SetInt("height", memo.height);
              value->SetBool("placed", memo.placed);
              value->SetBool("visible", memo.visible);
              notes->SetDictionary(index, value);
            }
            memos->SetList(key, notes);
          } else {
            memos->Remove(key);
          }
          if (!prefs->HasKey("workspace-memos"))
            prefs->SetDictionary("workspace-memos", memos);
          if (!SaveSettings(prefs) && !stopping_)
            Status("메모를 저장하지 못했습니다.");
        },
        [this, previous, source] {
          if (!window_ || stopping_)
            return;
          window_->Activate();
          if (previous && previous->IsValid() && previous->IsDrawn() && Active() == source)
            previous->RequestFocus();
          else if (const auto active = Active())
            adapter_->focus(active, service_->snapshot().tabs.at(active).runtime.generation);
        },
        [this] { AddMemo(); }, [this](HWND anchor) { ShowMemoList(anchor); });
  }

  void ExportDebugBundle() {
    if (!window_ || !service_ || stopping_ || window_pending_ || debug_picker_ || debug_write_.valid())
      return;
    const auto native = CurrentBrowser();
    if (!native)
      return;
    const auto state = service_->snapshot();
    const auto workspace = state.workspaces.find(workspace_);
    if (workspace == state.workspaces.end())
      return;
    debug_bundle::Files files;
    const auto add = [&files](std::string name, CefRefPtr<CefDictionaryValue> fields) {
      auto value = CefValue::Create();
      value->SetDictionary(fields);
      files.emplace_back(std::move(name), value);
    };
    auto manifest = data();
    manifest->SetInt("schema", 1);
    manifest->SetString("product", "Cytochrome");
    manifest->SetString("scope", "workspace metadata and recent browser events");
    manifest->SetBool("contains_urls", false);
    manifest->SetBool("contains_request_body", false);
    manifest->SetBool("contains_response_body", false);
    add("manifest.json", manifest);
    auto browser_info = data();
    browser_info->SetString("cef", CEF_VERSION);
    browser_info->SetInt("chromium_major", CHROME_VERSION_MAJOR);
    browser_info->SetDouble("uptime_ms", static_cast<double>(GetTickCount64() - epoch));
    browser_info->SetBool("dark", shell_style::dark_mode);
    browser_info->SetBool("maximized", window_->IsMaximized());
    add("browser.json", browser_info);
    auto performance = data();
    performance->SetDouble("shell_layouts", static_cast<double>(chrome_->layout_count()));
    const auto bounds = window_->GetBounds();
    performance->SetInt("window_width", bounds.width);
    performance->SetInt("window_height", bounds.height);
    add("performance.json", performance);
    auto workspace_info = data();
    workspace_info->SetString("id", std::to_string(workspace_.value));
    workspace_info->SetString("revision", std::to_string(state.revision));
    workspace_info->SetString("active_tab", std::to_string(workspace->second.active_tab.value));
    workspace_info->SetInt("tab_count", static_cast<int>(workspace->second.tabs.size()));
    workspace_info->SetInt("pending_closes", static_cast<int>(service_->pending_closes()));
    add("workspace.json", workspace_info);
    auto tabs = CefListValue::Create();
    for (const auto id : workspace->second.tabs) {
      const auto& tab = state.tabs.at(id);
      auto row = data();
      identity(row, id, tab.runtime.generation);
      row->SetInt("runtime", static_cast<int>(tab.runtime.state));
      row->SetBool("loading", tab.runtime.loading);
      row->SetBool("muted", tab.muted);
      tabs->SetDictionary(tabs->GetSize(), row);
    }
    auto tab_info = data();
    tab_info->SetList("tabs", tabs);
    add("tabs.json", tab_info);
    auto events = CefListValue::Create();
    for (const auto& event : debug_events_) {
      auto row = data();
      identity(row, event.tab, event.generation);
      row->SetInt("kind", static_cast<int>(event.kind));
      row->SetDouble("elapsed_ms", static_cast<double>(event.elapsed));
      row->SetInt("http_status", event.http);
      row->SetInt("navigation_error", event.error);
      events->SetDictionary(events->GetSize(), row);
    }
    auto history = data();
    history->SetList("events", events);
    add("navigation.json", history);
    if (!debug_details_.empty()) {
      auto details = CefListValue::Create();
      for (const auto& detail : debug_details_) {
        auto row = data();
        row->SetString("kind", detail.kind);
        row->SetInt("value", detail.value);
        row->SetDouble("elapsed_ms", static_cast<double>(detail.elapsed));
        details->SetDictionary(details->GetSize(), row);
      }
      auto capture = data();
      capture->SetList("events", details);
      add("capture.json", capture);
    }
    debug_picker_ = true;
    CefRefPtr<Session> self = this;
    native->GetHost()->RunFileDialog(FILE_DIALOG_SAVE, "진단 파일 저장", "cytochrome-debug.zip",
        {".zip"}, new FileDialogSelection([self, files = std::move(files)](const auto& paths) mutable {
          self->debug_picker_ = false;
          if (paths.size() != 1 || self->stopping_ || !self->window_)
            return;
          std::filesystem::path target(paths[0].ToWString());
          if (target.extension().empty())
            target += L".zip";
          self->debug_write_ = std::async(std::launch::async,
              [target = std::move(target), files = std::move(files)] {
                try {
                  return debug_bundle::Write(target, files);
                } catch (const std::exception&) {
                  return false;
                }
              });
        }));
  }

  void ApplySettings() {
    if (!chrome_ || !window_ || window_->IsClosed() || stopping_)
      return;
    const auto settings = BrowserSettings();
    if (!LoginOffersEnabled(settings))
      RevokeLoginObservation();
    const auto theme = settings->GetString("theme");
    std::optional<bool> dark;
    if (private_mode || theme == "dark" || theme == "light")
      dark = private_mode || theme == "dark";
    chrome_->ApplySettings(dark, settings->GetBool("reduce-motion"), settings->GetBool("pin-rail"),
                           settings->GetBool("pin-split"));
    for (const auto& [index, memo] : memos_)
      if (memo->open())
        memo->SetTheme(shell_style::dark_mode);
    if (service_) {
      service_->set_find_case_default(settings->GetBool("match-case"));
      service_->set_search_provider(ChosenSearchProvider(settings));
      if (!adapter_)
        return;
      const auto state = service_->snapshot();
      const auto workspace = state.workspaces.find(workspace_);
      if (workspace == state.workspaces.end())
        return;
      const std::string appearance = shell_style::dark_mode ? "dark" : "light";
      for (const auto tab : workspace->second.tabs) {
        const auto& entry = state.tabs.at(tab);
        if (entry.url != userscripts_url && !settings_document(entry.url) &&
            !site_permissions_page(entry.url))
          continue;
        const auto native = adapter_->browser(tab, entry.runtime.generation);
        const auto frame = native ? native->GetMainFrame() : nullptr;
        if (frame && frame->GetURL() == entry.url)
          frame->ExecuteJavaScript("if (location.protocol === 'browser:' && "
              "(location.hostname === 'settings' || location.hostname === 'userscripts')) "
              "document.documentElement.dataset.theme = '" + appearance + "';", entry.url, 1);
      }
    }
  }

  struct LoginPage {
    TabId tab;
    std::int64_t generation, document, profile;
    std::string address, site;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefFrame> frame;
  };
  std::optional<LoginPage> CurrentLoginPage() const {
    if (!chrome_ || !window_ || !window_->IsActive() || !window_->IsEnabled() ||
        (url_ && url_->HasFocus()) || stopping_ ||
        prepared_ || window_pending_ || !service_ || service_->moving() || service_->pending_closes())
      return {};
    const auto state = service_->snapshot();
    const auto tab = state.tabs.find(Active());
    if (tab == state.tabs.end() || tab->second.workspace != workspace_)
      return {};
    const auto& data = tab->second;
    const auto site = local_logins::Origin(data.url);
    if (!site || !adapter_->trusted_login_page(data.id, data.runtime.generation, data.url))
      return {};
    const auto browser = adapter_->browser(data.id, data.runtime.generation);
    const auto frame = browser ? browser->GetMainFrame() : nullptr;
    if (!frame)
      return {};
    return LoginPage{data.id, data.runtime.generation, service_->page_state(data.id).document,
                     state.workspaces.at(workspace_).profile.value, data.url, *site, browser, frame};
  }
  std::optional<CefRect> LoginFieldBounds(const LoginPage& page, CefRefPtr<CefListValue> args) const {
    const auto view = adapter_->view(page.tab, page.generation);
    if (!view || !view->IsDrawn())
      return {};
    const double left = args->GetDouble(2), top = args->GetDouble(3), right = args->GetDouble(4),
                 bottom = args->GetDouble(5), width = args->GetDouble(6), height = args->GetDouble(7);
    if (!std::isfinite(left) || !std::isfinite(top) || !std::isfinite(right) ||
        !std::isfinite(bottom) || !std::isfinite(width) || !std::isfinite(height) ||
        width < 1 || width > 32768 || height < 1 || height > 32768 ||
        left < 0 || top < 0 || right > width || bottom > height || right <= left || bottom <= top)
      return {};
    const auto bounds = view->GetBoundsInScreen();
    const double xscale = bounds.width / width, yscale = bounds.height / height;
    return CefRect(bounds.x + static_cast<int>(left * xscale),
                   bounds.y + static_cast<int>(top * yscale),
                   static_cast<int>((right - left) * xscale),
                   static_cast<int>((bottom - top) * yscale));
  }
  void FillSavedLogin(const LoginPage& page, const CefRect& anchor) {
    if (!LoginFillEnabled(BrowserSettings()) || login_attempt_ || chrome_->menu_open())
      return;
    try {
      LoginFill pending;
      pending.tab = page.tab;
      pending.generation = page.generation;
      pending.document = page.document;
      pending.browser_id = page.browser->GetIdentifier();
      pending.profile = page.profile;
      pending.frame = page.frame->GetIdentifier().ToString();
      pending.address = page.address;
      pending.site = page.site;
      pending.anchor = anchor;
      pending.request = std::to_string(++next_login_request);
      pending.deadline = GetTickCount64() + 3000;
      pending.accounts = OpenLoginVault()->list(page.profile, page.site);
      if (pending.accounts.empty())
        return;
      login_fill_ = std::move(pending);
      SendLoginMessage(page.frame, "feather.login.prepare");
    } catch (const std::exception&) {
      Status("저장한 로그인을 불러오지 못했습니다.");
    }
  }

  bool LoginReply(TabId tab,
                  std::int64_t generation,
                  CefRefPtr<CefBrowser> browser,
                  CefRefPtr<CefFrame> frame,
                  CefRefPtr<CefProcessMessage> message) {
    const auto type = message->GetName();
    if (type == "feather.login.focus" || type == "feather.login.watch" ||
        type == "feather.login.attempt" || type == "feather.login.dismiss" ||
        type == "feather.login.result") {
      LoginSignal(tab, generation, browser, frame, type.ToString(), message->GetArgumentList());
      return true;
    }
    if (type != "feather.login.prepared" && type != "feather.login.checked" &&
        type != "feather.login.done")
      return false;
    const auto args = message->GetArgumentList();
    if (!login_fill_ || login_fill_->request != args->GetString(0).ToString() ||
        login_fill_->tab != tab || login_fill_->generation != generation || !browser ||
        login_fill_->browser_id != browser->GetIdentifier() ||
        login_fill_->frame != frame->GetIdentifier().ToString())
      return true;
    const auto token = args->GetString(1).ToString();
    const auto expected = type == "feather.login.prepared"  ? LoginStage::Prepare
                          : type == "feather.login.checked" ? LoginStage::Check
                                                            : LoginStage::Fill;
    if (login_fill_->stage != expected)
      return true;
    if (!LoginFrame() || token.empty() || token.size() > 80 ||
        (expected != LoginStage::Prepare && login_fill_->token != token) || !args->GetBool(2)) {
      login_fill_.reset();
      log("local_login_fill_field_rejected");
      return true;
    }
    if (expected == LoginStage::Prepare) {
      const auto account = args->GetString(3).ToString();
      login_fill_->identifier_only = args->GetBool(4);
      if (!account.empty())
        std::erase_if(login_fill_->accounts, [&](const auto& entry) { return entry.account != account; });
      if (login_fill_->accounts.empty()) {
        login_fill_.reset();
        return true;
      }
      login_fill_->token = token;
      login_fill_->stage = LoginStage::Choose;
      login_fill_->deadline = GetTickCount64() + 45000;
      std::vector<std::string> accounts;
      for (const auto& entry : login_fill_->accounts)
        accounts.push_back(entry.account);
      CefRefPtr<Session> self = this;
      const auto id = login_fill_->request;
      if (!chrome_->ShowLoginPanel(
          login_fill_->anchor, "저장된 계정", {}, {}, accounts,
          [self, id](std::size_t index) {
            if (!self->login_fill_ || self->login_fill_->request != id ||
                self->login_fill_->stage != LoginStage::Choose ||
                index >= self->login_fill_->accounts.size())
              return;
            log("local_login_suggestion_selected");
            if (const auto frame = self->LoginFrame()) {
              self->login_fill_->chosen = index;
              self->login_fill_->stage = LoginStage::Check;
              self->login_fill_->deadline = GetTickCount64() + 3000;
              self->SendLoginMessage(frame, "feather.login.check", &self->login_fill_->accounts[index]);
            } else {
              self->login_fill_.reset();
              log("local_login_suggestion_expired");
              self->Status("페이지가 변경되어 채우기를 취소했습니다.");
            }
          }))
        login_fill_.reset();
      else
        log("local_login_suggestions_offered");
    } else if (expected == LoginStage::Check) {
      log("local_login_suggestion_checked");
      try {
        const auto& entry = login_fill_->accounts[login_fill_->chosen];
        login_fill_->stage = LoginStage::Fill;
        if (const auto safe = LoginFrame()) {
          if (login_fill_->identifier_only) {
            SendLoginMessage(safe, "feather.login.fill", &entry);
            return true;
          }
          const auto secret = OpenLoginVault()->read(login_fill_->profile, entry);
          if (!secret)
            throw std::runtime_error("Credential disappeared");
          SendLoginMessage(safe, "feather.login.fill", &entry, &*secret);
          return true;
        }
      } catch (const std::exception&) {
      }
      login_fill_.reset();
      Status("저장한 로그인을 채우지 못했습니다.");
    } else {
      login_fill_.reset();
      log("local_login_filled");
    }
    return true;
  }

  void LoginSignal(TabId tab, std::int64_t generation, CefRefPtr<CefBrowser> browser,
                   CefRefPtr<CefFrame> frame, const std::string& kind,
                   CefRefPtr<CefListValue> args) {
    if (!args || tab != Active() || !chrome_)
      return;
    if (kind == "feather.login.dismiss") {
      if (login_fill_ && login_fill_->stage == LoginStage::Choose) {
        login_fill_.reset();
        chrome_->HideLoginPanel();
      } else if (login_attempt_ && login_attempt_->offered) {
        login_attempt_.reset();
        chrome_->HideLoginPanel();
      }
      return;
    }
    const auto page = CurrentLoginPage();
    if (!page || page->tab != tab || page->generation != generation || !page->browser->IsSame(browser) ||
        page->frame->GetIdentifier() != frame->GetIdentifier())
      return;
    if (kind == "feather.login.result") {
      LoginResult(*page, args);
      return;
    }
    const auto token = args->GetString(0).ToString();
    if (token.empty() || token.size() > 80 || page->address != args->GetString(1))
      return;
    try {
      const bool offer = LoginOffersEnabled(BrowserSettings()) &&
                         !OpenLoginVault()->declined(page->profile, page->site);
      if (kind == "feather.login.focus" || kind == "feather.login.watch") {
        if (login_observation_ && (login_observation_->tab != tab ||
            login_observation_->token != token || login_observation_->address != page->address))
          RevokeLoginObservation();
        if (offer) {
          login_observation_ = LoginObservation{tab, page->document, frame, token, page->address};
          MonitorLogin(*login_observation_, true);
        } else {
          RevokeLoginObservation();
        }
        if (kind == "feather.login.focus" && !login_fill_) {
          if (const auto anchor = LoginFieldBounds(*page, args))
            FillSavedLogin(*page, *anchor);
        }
        return;
      }
      if (!offer || chrome_->menu_open() || args->GetSize() != 7)
        return;
      auto endpoint = args->GetString(2).ToString();
      auto account = args->GetString(3).ToString();
      const auto timestamp = args->GetDouble(6);
      const auto now = GetTickCount64();
      if (account.empty() || account.size() > 2048 ||
          (!endpoint.empty() && local_logins::Origin(endpoint) != page->site) ||
          !std::isfinite(timestamp) || timestamp < now - std::min<ULONGLONG>(now, 1500) || timestamp > now)
        return;
      const auto value = args->GetString(4);
      if (value.empty() || value.length() > 256)
        return;
      LoginAttempt next;
      next.input.secret.characters.assign(value.c_str(), value.c_str() + value.length());
      next.input.account = std::move(account);
      next.tab = tab;
      next.generation = generation;
      next.profile = page->profile;
      next.browser = browser->GetIdentifier();
      next.document = page->document;
      next.frame = frame->GetIdentifier().ToString();
      next.token = token;
      next.site = page->site;
      next.source_url = page->address;
      next.endpoint = std::move(endpoint);
      next.deferred_submit = !next.endpoint.empty() && args->GetDouble(5) == 1;
      next.started = static_cast<ULONGLONG>(timestamp);
      next.deadline = now + 14000;
      login_fill_.reset();
      chrome_->HideLoginPanel();
      login_attempt_ = std::move(next);
      RevokeLoginObservation();
      log("local_login_submission_observed");
    } catch (const std::exception&) {
      login_attempt_.reset();
    }
  }
  void LoginPostFinished(TabId tab, std::int64_t generation, const CefEngineAdapter::LoginPost& post) {
    if (!login_attempt_)
      return;
    auto& a = *login_attempt_;
    if (tab != a.tab || generation != a.generation || post.browser != a.browser ||
        post.frame != a.frame || post.started < a.started)
      return;
    const bool script = a.endpoint.empty();
    if (post.headers_only && !script)
      return;
    if (script ? (post.navigation || !post.xhr || post.started - a.started > 1100)
               : (post.address != a.endpoint || (a.deferred_submit && !post.navigation) ||
                  post.started - a.started > (a.deferred_submit ? 8500 : 2300)))
      return;
    if (script && a.post && (a.request_order == post.request_order ||
                            (a.response_order && post.request_order > a.response_order)))
      return;  // The page can start further requests after receiving the login reply.
    if (a.post || !post.success || local_logins::Origin(post.address) != a.site) {
      if (a.offered)
        chrome_->HideLoginPanel();
      login_attempt_.reset();
      log("local_login_post_rejected");
      return;
    }
    a.post = true;
    a.request_order = post.request_order;
    a.response_order = post.response_order;
    a.navigation = post.navigation;
    a.result_url = post.result;
    a.next_probe = GetTickCount64() + 630;
    log("local_login_post_confirmed");
  }
  void PollLogin() {
    if (!login_attempt_ && !login_fill_ && !login_observation_)
      return;
    const auto now = GetTickCount64();
    const bool active = window_->IsActive() && window_->IsEnabled() && service_ &&
                        !stopping_ && !window_pending_ && !service_->moving() && !service_->pending_closes();
    if (login_observation_ && (!active || Active() != login_observation_->tab ||
        service_->page_state(login_observation_->tab).document != login_observation_->document ||
        (url_ && url_->HasFocus())))
      RevokeLoginObservation();
    if (login_fill_ && (!active || login_fill_->tab != Active() || now > login_fill_->deadline ||
                        !LoginFrame() || (login_fill_->stage == LoginStage::Choose && !chrome_->login_panel_open()))) {
      login_fill_.reset();
      chrome_->HideLoginPanel();
    }
    if (!login_attempt_)
      return;
    auto& a = *login_attempt_;
    if (!active || Active() != a.tab || now > a.deadline || !LoginOffersEnabled(BrowserSettings()) ||
        (a.offered && !a.confirm && !chrome_->login_panel_open())) {
      login_attempt_.reset();
      chrome_->HideLoginPanel();
      return;
    }
    const auto browser = adapter_->browser(a.tab, a.generation);
    const auto frame = browser ? browser->GetMainFrame() : nullptr;
    if (!frame || browser->GetIdentifier() != a.browser ||
        local_logins::Origin(frame->GetURL().ToString()) != a.site) {
      login_attempt_.reset();
      chrome_->HideLoginPanel();
      return;
    }
    if (a.offered && (browser->IsLoading() || frame->GetURL() != a.probe_url ||
        service_->page_state(a.tab).document != a.probe_document)) {
      login_attempt_.reset();
      chrome_->HideLoginPanel();
      return;
    }
    if (!a.post || (a.offered && !a.confirm) || now < a.next_probe)
      return;
    const auto page = CurrentLoginPage();
    if (!page)
      return;
    const bool script = a.endpoint.empty();
    if ((a.navigation && (page->document != a.document + 1 || page->address != a.result_url)) ||
        (!a.navigation && !script && page->document != a.document) ||
        (script && (page->document < a.document || page->document > a.document + 1))) {
      login_attempt_.reset();
      chrome_->HideLoginPanel();
      return;
    }
    const std::string_view result = page->address, source = a.source_url;
    const bool stable_script = script &&
        result.substr(0, result.find('#')) == source.substr(0, source.find('#'));
    if (stable_script && page->document != a.document)
      return;
    if (page->document != a.probe_document || page->address != a.probe_url)
      a.positive = 0;
    a.probe_request = std::to_string(++next_login_request);
    a.probe_document = page->document;
    a.probe_url = page->address;
    a.next_probe = now + 620;
    auto probe = CefProcessMessage::Create("feather.login.probe");
    probe->GetArgumentList()->SetString(0, a.probe_request);
    probe->GetArgumentList()->SetString(1, page->address);
    probe->GetArgumentList()->SetBool(2, script);
    probe->GetArgumentList()->SetBool(3, stable_script);
    page->frame->SendProcessMessage(PID_RENDERER, probe);
  }
  void LoginResult(const LoginPage& page, CefRefPtr<CefListValue> args) {
    if (!login_attempt_)
      return;
    auto& a = *login_attempt_;
    if (page.tab != a.tab || page.generation != a.generation || page.profile != a.profile ||
        page.browser->GetIdentifier() != a.browser || page.document != a.probe_document ||
        page.address != a.probe_url || args->GetString(0) != a.probe_request ||
        (page.document == a.document && args->GetString(1) != a.token))
      return;
    a.probe_request.clear();
    if (args->GetInt(2) != 2) {
      a.positive = 0;
      if (a.confirm)
        login_attempt_.reset();
      return;
    }
    if (++a.positive < 2 || !LoginOffersEnabled(BrowserSettings()))
      return;
    try {
      auto vault = OpenLoginVault();
      if (vault->declined(a.profile, a.site)) {
        login_attempt_.reset();
        return;
      }
      if (a.confirm) {
        vault->save(a.profile, a.site, a.input);
        login_attempt_.reset();
        log("local_login_offer_accepted");
        return;
      }
      bool update = false;
      for (const auto& entry : vault->list(a.profile, a.site)) {
        if (entry.account != a.input.account)
          continue;
        update = true;
        const auto saved = vault->read(a.profile, entry);
        if (saved && saved->characters == a.input.secret.characters) {
          login_attempt_.reset();
          return;
        }
        break;
      }
      const auto started = a.started;
      CefRefPtr<Session> self = this;
      a.offered = chrome_->ShowLoginPanel({}, update ? "비밀번호 업데이트" : "비밀번호 저장",
          a.site, a.input.account,
          {update ? "업데이트" : "저장", "나중에", "이 사이트에서 묻지 않기"},
          [self, started](std::size_t choice) { self->LoginOfferChoice(started, choice); });
      if (a.offered) {
        a.deadline = GetTickCount64() + 30000;
        log(update ? "local_login_update_offered" : "local_login_save_offered");
      } else {
        login_attempt_.reset();
      }
    } catch (const std::exception&) {
      login_attempt_.reset();
      Status("로그인 정보를 저장하거나 불러오지 못했습니다.");
    }
  }
  void LoginOfferChoice(ULONGLONG started, std::size_t choice) {
    if (!login_attempt_ || login_attempt_->started != started || !login_attempt_->offered)
      return;
    const auto page = CurrentLoginPage();
    auto& a = *login_attempt_;
    if (!page || page->tab != a.tab || page->generation != a.generation || page->profile != a.profile ||
        page->document != a.probe_document || page->address != a.probe_url ||
        !LoginOffersEnabled(BrowserSettings()) || GetTickCount64() > a.deadline) {
      login_attempt_.reset();
      return;
    }
    if (choice == 0) {
      a.confirm = true;
      a.next_probe = 0;
      a.deadline = GetTickCount64() + 2400;
      return;
    }
    if (choice == 2) {
      try {
        OpenLoginVault()->set_declined(a.profile, a.site, true);
      } catch (const std::exception&) {
        Status("이 사이트의 설정을 저장하지 못했습니다.");
      }
    }
    login_attempt_.reset();
  }

  InternalResponse SitePermissionsRequest(CefRefPtr<CefRequestContext> context,
                                         const std::string& body,
                                         bool can_change) {
    const auto value = CefParseJSON(body, JSON_PARSER_RFC);
    const auto input = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
    CefURLParts parts;
    const auto address = input ? input->GetString("site") : CefString();
    const auto origin = address.length() <= 2048 ? SiteOrigin(address, parts) : std::string{};
    if (origin.empty())
      return {400, "text/plain", "올바른 웹사이트 주소를 입력하세요."};
    const auto operation = input->GetString("operation").ToString();
    if (operation != "read" && !can_change)
      return {409, "text/plain", "사이트 설정 탭을 다시 선택하세요."};
    const auto name = CefString(&parts.host).ToString();
    const bool secure_origin = CefString(&parts.scheme) == "https" ||
                               name == "localhost" || name == "127.0.0.1" || name == "[::1]";
    const auto key = input->GetString("permission").ToString();
    const auto choice = input->GetString("value").ToString();
    const int selected = choice == "default" ? 0 : choice == "allow" ? 1 : choice == "block" ? 2 : -1;
    if (operation != "read" && operation != "reset" &&
        (operation != "set" || selected < 0))
      return {400, "text/plain", "지원하지 않는 권한 설정입니다."};
    auto rows = CefListValue::Create();
    bool changed = false;
    for (const auto& permission : kSitePermissions) {
      if (!secure_origin && permission.type != CEF_CONTENT_SETTING_TYPE_JAVASCRIPT &&
          permission.type != CEF_CONTENT_SETTING_TYPE_IMAGES)
        continue;
      const auto fallback = context->GetContentSetting({}, {}, permission.type);
      if (operation == "reset" || (operation == "set" && key == permission.key)) {
        context->SetContentSetting(origin, origin, permission.type,
                                   operation == "reset" ? CEF_CONTENT_SETTING_VALUE_DEFAULT
                                                        : kSitePermissionValues[selected]);
        changed = true;
      }
      const auto effective = context->GetContentSetting(origin, origin, permission.type);
      const auto row = data();
      row->SetString("key", permission.key);
      row->SetString("title", permission.title);
      row->SetString("value", effective == fallback ? "default"
                             : effective == CEF_CONTENT_SETTING_VALUE_ALLOW ? "allow"
                             : effective == CEF_CONTENT_SETTING_VALUE_BLOCK ? "block" : "default");
      row->SetString("defaultValue", fallback == CEF_CONTENT_SETTING_VALUE_ALLOW ? "allow"
                                    : fallback == CEF_CONTENT_SETTING_VALUE_BLOCK ? "block" : "ask");
      rows->SetDictionary(rows->GetSize(), row);
    }
    if (operation == "set" && !changed)
      return {400, "text/plain", "이 사이트에서 사용할 수 없는 권한입니다."};
    const auto result = data();
    result->SetString("site", origin);
    result->SetList("permissions", rows);
    auto response = CefValue::Create();
    response->SetDictionary(result);
    return {200, "application/json", CefWriteJSON(response, JSON_WRITER_DEFAULT).ToString()};
  }

  InternalResponse SettingsRequest(CefRefPtr<CefBrowser> browser,
                                   CefRefPtr<CefFrame> frame,
                                   const std::string& method,
                                   const std::string& target,
                                   const std::string& origin,
                                   const std::string& body) {
    if (!chrome_ || !service_ || !window_ || stopping_ || prepared_ || !browser || !frame ||
        !frame->IsMain() || !frame->IsValid())
      return {};
    const auto frame_browser = frame->GetBrowser();
    const auto main_frame = browser->GetMainFrame();
    if (!frame_browser || !frame_browser->IsSame(browser) || !main_frame ||
        frame->GetIdentifier() != main_frame->GetIdentifier())
      return {};
    const auto snapshot = service_->snapshot();
    const auto workspace = snapshot.workspaces.find(workspace_);
    if (workspace == snapshot.workspaces.end() || workspace->second.state != WorkspaceState::Active)
      return {};
    TabId owner;
    for (const auto id : workspace->second.tabs) {
      const auto actual = adapter_->browser(id, snapshot.tabs.at(id).runtime.generation);
      if (actual && actual->IsSame(browser)) {
        owner = id;
        break;
      }
    }
    if (site_permissions_page(target) && method == "GET" && owner) {
      auto html = InternalHtml(settings_page::html);
      const auto marker = html.find("<html ");
      html.insert(marker + 6, private_mode ? "data-site-page data-private " : "data-site-page ");
      return {200, "text/html", std::move(html)};
    }
    if (target == settings_page::site_request && owner && method == "POST" &&
        origin == settings_page::origin && site_permissions_page(frame->GetURL().ToString())) {
      return SitePermissionsRequest(browser->GetHost()->GetRequestContext(), body,
                                    owner == Active() && !window_pending_ && !service_->moving() &&
                                        !service_->pending_closes());
    }
    if (private_mode)
      return {};
    if (target.starts_with(bookmarks_url)) {
      if (!owner || !bookmarks_)
        return {};
      if (method == "GET" && target == bookmarks_url)
        return {200, "text/html", InternalHtml(bookmarks_page::html)};
      if (method != "POST" || origin != bookmarks_page::origin || frame->GetURL() != bookmarks_url)
        return {};
      if (target != bookmarks_page::state &&
          (owner != Active() || window_pending_ || service_->moving() || service_->pending_closes()))
        return {409, "text/plain", "북마크 탭을 다시 선택하세요."};
      return BookmarksRequest(workspace->second.profile, target, body);
    }
    if (target.starts_with(history_url)) {
      if (!owner || !history_)
        return {};
      if (method == "GET" && target == history_url)
        return {200, "text/html", InternalHtml(history_page::html)};
      const bool removing = target == history_page::remove;
      if (method != "POST" || (!removing && target != history_page::state) ||
          origin != history_page::origin || frame->GetURL() != history_url ||
          body.size() > (removing ? 46000u : 4096u))
        return {};
      const auto value = CefParseJSON(body, JSON_PARSER_RFC);
      const auto input = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
      const auto profile = workspace->second.profile;
      if (removing) {
        const auto items = input ? input->GetList("ids") : nullptr;
        if (!items || items->GetSize() == 0 || items->GetSize() > 2048)
          return {400, "text/plain", "선택한 방문 기록을 확인할 수 없습니다."};
        std::vector<HistoryId> ids;
        for (std::size_t i = 0; i < items->GetSize(); ++i) {
          const auto id = items->GetString(i).ToString();
          std::int64_t parsed = 0;
          const auto end = id.data() + id.size();
          const auto result = std::from_chars(id.data(), end, parsed);
          if (result.ec != std::errc{} || result.ptr != end || parsed <= 0)
            return {400, "text/plain", "선택한 방문 기록을 확인할 수 없습니다."};
          ids.push_back(HistoryId{parsed});
        }
        try {
          storage->browsing([profile, &ids](Store& store) { store.erase_history(profile, ids); }).get();
          ++history_revision;
          for (const auto& [id, other] : snapshot.workspaces)
            if (other.profile == profile)
              if (const auto session = ForWorkspace(id))
                std::erase_if(session->recent_history_, [&](const HistoryRecord& record) {
                  return std::find(ids.begin(), ids.end(), record.id) != ids.end();
                });
          return {200, "application/json", "{}"};
        } catch (const std::exception&) {
          log("history_page_delete_failed");
          return {503, "text/plain", "방문 기록을 삭제하지 못했습니다."};
        }
      }
      if (!input || input->GetType("offset") != VTYPE_INT || input->GetType("query") != VTYPE_STRING)
        return {400, "text/plain", "요청을 확인할 수 없습니다."};
      const auto offset = input->GetInt("offset");
      const auto query = input->GetString("query").ToString();
      if (offset < 0 || query.size() > 800)
        return {400, "text/plain", "요청을 확인할 수 없습니다."};
      constexpr std::size_t page_size = 64;
      try {
        const auto records = storage->browsing(
            [profile = workspace->second.profile, query, offset](Store& store) {
              return store.history(profile, query, page_size + 1, offset);
            }).get();
        auto rows = CefListValue::Create();
        for (std::size_t index = 0; index < std::min(page_size, records.size()); ++index) {
          const auto& record = records[index];
          auto row = data();
          row->SetString("id", std::to_string(record.id.value));
          row->SetString("url", record.url);
          row->SetString("title", record.title);
          row->SetDouble("visited", static_cast<double>(record.visited));
          if (const auto* icon = HistoryIcon(record.url))
            row->SetString("icon", icon->data);
          rows->SetDictionary(index, row);
        }
        auto result = data();
        result->SetList("rows", rows);
        result->SetBool("more", records.size() > page_size);
        auto output = CefValue::Create();
        output->SetDictionary(result);
        return {200, "application/json", CefWriteJSON(output, JSON_WRITER_DEFAULT).ToString()};
      } catch (const std::exception&) {
        log("history_page_read_failed");
        return {503, "text/plain", "방문 기록을 불러오지 못했습니다."};
      }
    }
    if (target.starts_with(userscripts_url)) {
      using namespace user_scripts_page;
      if (!owner)
        return {};
      if (method == "GET" && target == userscripts_url)
        return {200, "text/html", InternalHtml(html)};
      const auto page = service_->page_state(owner);
      if (frame->GetURL() != userscripts_url || page.browser_id != browser->GetIdentifier() ||
          !page.document || (method == "POST" && origin != user_scripts_page::origin))
        return {};
      const std::string document = std::to_string(page.browser_id) + ":" +
                                   std::to_string(snapshot.tabs.at(owner).runtime.generation) +
                                   ":" + std::to_string(page.document);
      auto settings = BrowserSettings();
      const auto current_items = settings->GetList(user_scripts::key);
      auto items = current_items ? current_items->Copy() : CefListValue::Create();
      const auto revision = settings->GetInt("user-scripts-revision");
      int saved_revision = revision;
      if (method == "POST" && (target == save || target == user_scripts_page::remove)) {
        if (owner != Active() || window_pending_ || service_->moving() || service_->pending_closes())
          return {409, "text/plain", "현재 사용자 스크립트 탭을 다시 선택하세요."};
        const auto value = CefParseJSON(body, JSON_PARSER_RFC);
        const auto input = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
        if (!input || input->GetType("index") != VTYPE_INT)
          return {400, "text/plain", "요청을 확인할 수 없습니다."};
        if (input->GetType("revision") != VTYPE_INT || input->GetInt("revision") != revision ||
            input->GetString("document") != document)
          return {409, "text/plain", "목록이 변경되었습니다. 페이지를 새로고침하세요."};
        const int index = input->GetInt("index");
        if (index < -1 || (index >= 0 && static_cast<std::size_t>(index) >= items->GetSize()))
          return {400, "text/plain", "스크립트를 찾을 수 없습니다."};
        if (target == user_scripts_page::remove) {
          if (index < 0)
            return {400, "text/plain", "삭제할 스크립트를 선택하세요."};
          items->Remove(static_cast<std::size_t>(index));
        } else {
          if (index < 0 && items->GetSize() >= user_scripts::max_count)
            return {400, "text/plain", "스크립트는 최대 24개까지 저장할 수 있습니다."};
          const auto name = input->GetString("name");
          const auto pattern = user_scripts::Pattern(input->GetString("pattern").ToString());
          const auto code = input->GetString("code").ToString();
          const auto timing = input->GetInt("timing");
          if (name.empty() || name.length() > 80 || pattern.empty() || code.empty() ||
              code.size() > user_scripts::max_code || input->GetType("timing") != VTYPE_INT ||
              timing < 0 || timing > 2 || input->GetType("enabled") != VTYPE_BOOL)
            return {400, "text/plain", "이름, HTTP(S) 주소 패턴과 실행 시점을 확인하세요. 코드는 최대 8KB입니다."};
          auto item = data();
          item->SetString("name", name);
          item->SetString("pattern", pattern);
          item->SetString("code", code);
          item->SetInt("timing", timing);
          item->SetBool("enabled", input->GetBool("enabled"));
          items->SetDictionary(index < 0 ? items->GetSize() : static_cast<std::size_t>(index), item);
        }
        settings->SetList(user_scripts::key, items->Copy());
        saved_revision = revision == std::numeric_limits<int>::max() ? 0 : revision + 1;
        settings->SetInt("user-scripts-revision", saved_revision);
        if (!SaveSettings(settings))
          return {500, "text/plain", "스크립트를 저장하지 못했습니다."};
      } else if (method != "GET" || target != user_scripts_page::state) {
        return {};
      }
      const auto response = data();
      response->SetInt("revision", saved_revision);
      response->SetString("document", document);
      response->SetList("items", items->Copy());
      const auto wrapped = CefValue::Create();
      wrapped->SetDictionary(response);
      return {200, "application/json", CefWriteJSON(wrapped, JSON_WRITER_DEFAULT).ToString()};
    }
    if (!settings_page::allowed(method, target, origin, !!owner, frame->GetURL().ToString()))
      return {};
    if (settings_document(target))
      return {200, "text/html", InternalHtml(settings_page::html)};
    std::string message;
    auto settings = BrowserSettings();
    const auto profile = workspace->second.profile.value;
    if (method == "POST") {
      if (owner != Active() || window_pending_ || service_->moving() || service_->pending_closes())
        return {409, "text/plain", "현재 설정 탭을 다시 선택하세요."};
      const auto request = CefParseJSON(body, JSON_PARSER_RFC);
      if (!request || request->GetType() != VTYPE_DICTIONARY)
        return {400, "text/plain", "설정 요청의 형식이 올바르지 않습니다."};
      const auto input = request->GetDictionary();
      if (target == settings_page::set) {
        const auto key = input->GetString("key").ToString();
        const auto value = input->GetValue("value");
        const auto text = input->GetString("value").ToString();
        if (key == "tab-mode" && (text == "horizontal" || text == "vertical")) {
          const auto mode = text == "vertical" ? TabMode::Vertical : TabMode::Horizontal;
          if (workspace->second.tab_mode != mode &&
              Command(SetTabMode{workspace_, mode}).status != ResultStatus::Applied)
            return {409, "text/plain", "이 창의 탭 방향을 변경하지 못했습니다."};
          Save();
        } else if (value && ValidSetting(key, value)) {
          const bool updates_form_suggestions = key == "fill" || key == "form-suggestions";
          const auto previous = updates_form_suggestions ? settings->Copy(false) : nullptr;
          settings->SetValue(key, value->Copy());
          if (updates_form_suggestions && !ApplyCefFormSuggestions(settings))
            return {503, "text/plain", "웹 양식 추천 설정을 적용하지 못했습니다."};
          if (!SaveSettings(settings)) {
            if (previous)
              ApplyCefFormSuggestions(previous);
            return {503, "text/plain", "설정을 저장하지 못했습니다."};
          }
          settings = BrowserSettings();
          ApplyColorMode(settings);
          for (const auto& window : windows)
            window->ApplySettings();
          log("settings_changed");
        } else {
          return {400, "text/plain", "지원하지 않는 설정 값입니다."};
        }
      } else
        try {
          if (target == settings_page::add) {
            const auto site = local_logins::Origin(input->GetString("site").ToString());
            if (!site)
              return {400, "text/plain", "HTTPS 웹사이트 주소를 입력하세요."};
            if (login_prompt_)
              return {409, "text/plain", "이미 입력 창이 열려 있습니다."};
            OpenLoginVault();
            login_prompt_ = true;
            std::optional<local_logins::Input> login;
            try {
              login = local_logins::Prompt(window_->GetWindowHandle(), *site);
            } catch (...) {
              login_prompt_ = false;
              throw;
            }
            login_prompt_ = false;
            if (login) {
              if (!window_ || stopping_ || owner != Active() || !frame->IsValid() ||
                  !settings_document(frame->GetURL().ToString()) || service_->moving())
                return {409, "text/plain", "설정 탭이 변경되어 저장을 취소했습니다."};
              OpenLoginVault()->save(profile, *site, *login);
              message = "로그인을 저장했습니다.";
              log("local_login_saved");
            }
          } else if (target == settings_page::allow) {
            const auto site = local_logins::Origin(input->GetString("site").ToString());
            if (!site)
              return {400, "text/plain", "HTTPS 웹사이트 주소를 입력하세요."};
            OpenLoginVault()->set_declined(profile, *site, false);
            message = "이 사이트에서 비밀번호 저장 제안을 다시 표시합니다.";
          } else {
            const auto id = input->GetString("id").ToString();
            std::int64_t index = 0;
            const auto parsed = std::from_chars(id.data(), id.data() + id.size(), index);
            if (parsed.ec != std::errc{} || parsed.ptr != id.data() + id.size() || index <= 0)
              return {400, "text/plain", "로그인 항목을 찾을 수 없습니다."};
            OpenLoginVault()->erase(profile, index);
            message = "저장한 로그인을 삭제했습니다.";
            log("local_login_removed");
          }
        } catch (const std::exception&) {
          return {503, "text/plain", "로그인 정보를 저장하거나 불러오지 못했습니다."};
        }
    }
    auto result = data();
    for (auto key : {"reduce-motion", "pin-rail", "pin-split", "match-case", "search-suggestions"})
      result->SetBool(key, settings->GetBool(key));
    result->SetBool("fill", LoginFillEnabled(settings));
    result->SetBool("offer-login", LoginOffersEnabled(settings));
    const auto form_suggestions =
        ShellRequestContext()->GetPreference(kCefFormSuggestions);
    result->SetBool("form-suggestions", form_suggestions && form_suggestions->GetBool());
    result->SetString("theme", settings->HasKey("theme") ? settings->GetString("theme") : "system");
    result->SetString("appearance", shell_style::dark_mode ? "dark" : "light");
    result->SetString("search-engine", settings->HasKey("search-engine")
                                           ? settings->GetString("search-engine")
                                           : "configured");
    result->SetString("startup",
                      settings->HasKey("startup") ? settings->GetString("startup") : "launcher");
    result->SetString("tab-mode",
                      service_->snapshot().workspaces.at(workspace_).tab_mode == TabMode::Vertical
                          ? "vertical"
                          : "horizontal");
    result->SetBool("launcher", dogfood_mode);
    result->SetBool("downloads", !!downloads_);
    result->SetString("message", message);
    auto rows = CefListValue::Create();
    auto declined = CefListValue::Create();
    try {
      for (const auto& entry : OpenLoginVault()->list(profile)) {
        auto row = data();
        row->SetString("id", std::to_string(entry.id));
        row->SetString("site", entry.site);
        row->SetString("account", entry.account);
        rows->SetDictionary(rows->GetSize(), row);
      }
      for (const auto& site : OpenLoginVault()->declined_sites(profile))
        declined->SetString(declined->GetSize(), site);
      result->SetBool("vault", true);
    } catch (const std::exception&) {
      result->SetBool("vault", false);
    }
    result->SetList("logins", rows);
    result->SetList("declined", declined);
    auto value = CefValue::Create();
    value->SetDictionary(result);
    return {200, "application/json", CefWriteJSON(value, JSON_WRITER_DEFAULT).ToString()};
  }

 private:
  enum class LoginStage { Prepare, Choose, Check, Fill };
  struct LoginFill {
    TabId tab;
    std::int64_t generation = 0, document = 0, profile = 0;
    int browser_id = 0;
    std::string frame, address, site, request, token;
    CefRect anchor;
    std::vector<local_logins::Entry> accounts;
    std::size_t chosen = 0;
    LoginStage stage = LoginStage::Prepare;
    bool identifier_only = false;
    ULONGLONG deadline = 0;
  };
  struct LoginAttempt {
    TabId tab;
    std::int64_t generation = 0, document = 0, profile = 0, probe_document = 0;
    int browser = 0, positive = 0;
    ULONGLONG started = 0, deadline = 0, next_probe = 0;
    std::uint64_t request_order = 0, response_order = 0;
    std::string frame, token, site, source_url, endpoint, result_url, probe_url, probe_request;
    local_logins::Input input;
    bool post = false, navigation = false, offered = false, confirm = false;
    bool deferred_submit = false;
  };
  std::optional<LoginAttempt> login_attempt_;
  std::optional<LoginFill> login_fill_;
  struct LoginObservation {
    TabId tab;
    std::int64_t document;
    CefRefPtr<CefFrame> frame;
    std::string token, address;
  };
  std::optional<LoginObservation> login_observation_;
  static void MonitorLogin(const LoginObservation& observation, bool enabled) {
    if (!observation.frame || !observation.frame->IsValid())
      return;
    auto monitor = CefProcessMessage::Create("feather.login.monitor");
    auto values = monitor->GetArgumentList();
    values->SetString(0, observation.token);
    values->SetString(1, observation.address);
    values->SetBool(2, enabled);
    observation.frame->SendProcessMessage(PID_RENDERER, monitor);
  }
  void RevokeLoginObservation() {
    if (login_observation_) {
      MonitorLogin(*login_observation_, false);
      login_observation_.reset();
    }
  }
  CefRefPtr<CefFrame> LoginFrame() const {
    if (!login_fill_ || !window_ || !window_->IsActive() || !window_->IsEnabled() || !service_ ||
        (url_ && url_->HasFocus()) ||
        stopping_ || window_pending_ || service_->moving() || service_->pending_closes() ||
        !LoginFillEnabled(BrowserSettings()) || GetTickCount64() > login_fill_->deadline ||
        Active() != login_fill_->tab)
      return nullptr;
    const auto& pending = *login_fill_;
    const auto state = service_->snapshot();
    const auto tab = state.tabs.find(pending.tab);
    if (tab == state.tabs.end() || tab->second.workspace != workspace_ ||
        state.workspaces.at(workspace_).profile.value != pending.profile ||
        tab->second.runtime.generation != pending.generation ||
        tab->second.url != pending.address ||
        service_->page_state(pending.tab).document != pending.document ||
        !adapter_->trusted_login_page(pending.tab, pending.generation, pending.address))
      return nullptr;
    const auto browser = adapter_->browser(pending.tab, pending.generation);
    const auto frame = browser ? browser->GetMainFrame() : nullptr;
    if (!browser || browser->GetIdentifier() != pending.browser_id || !frame ||
        frame->GetIdentifier() != pending.frame)
      return nullptr;
    return frame;
  }
  void SendLoginMessage(CefRefPtr<CefFrame> frame,
                        const char* name,
                        const local_logins::Entry* entry = nullptr,
                        const local_logins::Secret* secret = nullptr) {
    auto message = CefProcessMessage::Create(name);
    auto args = message->GetArgumentList();
    args->SetString(0, login_fill_->request);
    args->SetString(1, login_fill_->address);
    args->SetString(2, login_fill_->token);
    if (entry)
      args->SetString(3, entry->account);
    if (secret)
      args->SetString(4, CefString(secret->characters.data(), secret->characters.size()));
    frame->SendProcessMessage(PID_RENDERER, message);
  }
  static bool ValidSetting(const std::string& key, CefRefPtr<CefValue> value) {
    if (key == "reduce-motion" || key == "pin-rail" || key == "pin-split" || key == "match-case" ||
        key == "fill" || key == "offer-login" || key == "form-suggestions" ||
        key == "search-suggestions")
      return value->GetType() == VTYPE_BOOL;
    if (value->GetType() != VTYPE_STRING)
      return false;
    const auto text = value->GetString();
    if (key == "theme")
      return text == "system" || text == "light" || text == "dark";
    if (key == "startup")
      return text == "launcher" || text == "restore" || text == "manual";
    return key == "search-engine" &&
           (text == "configured" || text == "google" || text == "naver" || text == "duckduckgo");
  }
  bool login_prompt_ = false;
  bool CanSplitTabs(TabId first, TabId second) const {
    if (stopping_ || window_pending_ || !service_ || service_->pending_closes() || !window_ ||
        !window_->IsValid() || !window_->IsEnabled())
      return false;
    const auto state = service_->snapshot();
    if (!state.tabs.count(first) || !state.tabs.count(second) ||
        !split_drop_eligible(state, first, second, state.tabs.at(first).runtime.generation,
                             state.tabs.at(second).runtime.generation))
      return false;
    for (auto id : {first, second}) {
      const auto browser = adapter_->browser(id, state.tabs.at(id).runtime.generation);
      const auto view = browser ? CefBrowserView::GetForBrowser(browser) : nullptr;
      if (!view || !view->IsValid() || !view->GetParentView() ||
          !view->GetParentView()->IsSame(chrome_->contents()) || !view->GetWindow() ||
          !view->GetWindow()->IsSame(window_))
        return false;
    }
    return true;
  }
  static std::int64_t Now() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }
  ProfileId CurrentProfile() const {
    const auto state = service_->snapshot();
    return state.profiles.empty() ? ProfileId{} : state.profiles.begin()->first;
  }
  void CloseSuggestions(bool hide_popup = true) {
    suggestion_editing_ = false;
    queries_.invalidate();
    if (auto request = std::exchange(suggest_request_, nullptr))
      request->Cancel();
    query_dirty_ = false;
    suggestions_result_.clear();
    selected_suggestion_ = -1;
    if (chrome_ && hide_popup)
      chrome_->HideSuggestions();
  }
  void ShowSuggestions(bool retain_tail = false) {
    if (!chrome_ || !editing_url_ || stopping_ || !url_->HasFocus())
      return;
    CloseDownloads(false);
    CefRefPtr<Session> self = this;
    const auto generation = query_result_generation_;
    chrome_->Suggestions(
        suggestions_result_, selected_suggestion_,
        [self, generation](std::size_t index, bool execute) {
          if (!self->queries_.accepts(generation) || index >= self->suggestions_result_.size())
            return;
          if (!execute) {
            CefPostTask(TID_UI, new Task([self, index, generation] {
                          if (self->queries_.accepts(generation))
                            self->RemoveSearchSuggestion(index);
                        }));
            return;
          }
          self->selected_suggestion_ = static_cast<int>(index);
          const auto candidate = self->suggestions_result_[index];
          CefPostTask(TID_UI, new Task([self, candidate, generation] {
                        if (self->queries_.accepts(generation))
                          self->ExecuteCandidate(candidate);
                      }));
        }, retain_tail);
  }
  void RemoveSearchSuggestion(std::size_t index) {
    if (!history_ || stopping_ || index >= suggestions_result_.size() ||
        suggestions_result_[index].match != "recent-search")
      return;
    if (Composing())
      return;
    const auto term = suggestions_result_[index].text;
    const auto profile = CurrentProfile();
    const auto provider = ChosenSearchProvider(BrowserSettings());
    if (auto request = std::exchange(suggest_request_, nullptr))
      request->Cancel();
    DataWrite([profile, provider, term](Store& store) { store.erase_search(profile, provider, term); });
    suggestions_result_.erase(suggestions_result_.begin() + static_cast<std::ptrdiff_t>(index));
    selected_suggestion_ = -1;
    query_result_generation_ = queries_.generation();
    ShowSuggestions();
    log("recent_search_removed");
  }
  void ExecuteCandidate(Suggestion candidate) {
    if (Composing() || stopping_)
      return;
    CloseSuggestions();
    if (candidate.open_tab && service_->snapshot().tabs.count(candidate.tab)) {
      Select(candidate.tab);
      log("suggestion_open_tab_executed");
    } else {
      SetAddress(candidate.text);
      Navigation(40);
      log("suggestion_navigation_executed");
    }
  }
  void CompleteSuggestion() {
    const auto index = selected_suggestion_ >= 0 ? selected_suggestion_ : 0;
    SetAddress(suggestions_result_.at(static_cast<std::size_t>(index)).text);
    url_->ClearSelection();
    CloseSuggestions();
    log("suggestion_inline_completed");
  }
  void ExecuteSuggestion() {
    if (selected_suggestion_ >= 0 && queries_.accepts(query_result_generation_) &&
        static_cast<std::size_t>(selected_suggestion_) < suggestions_result_.size())
      ExecuteCandidate(suggestions_result_.at(static_cast<std::size_t>(selected_suggestion_)));
    else {
      CloseSuggestions();
      Navigation(40);
    }
  }
  void QuerySuggestions() {
    if (!browsing_mode || !query_dirty_ || suggestion_future_.valid() || data_future_.valid() ||
        !url_->HasFocus() ||
        !editing_url_ || stopping_ || Composing() || (chrome_ && chrome_->menu_open()))
      return;
    query_dirty_ = false;
    const auto state = service_->snapshot();
    std::vector<OpenTabCandidate> tabs;
    for (const auto& [id, t] : state.tabs)
      if (browsing_document(t))
        tabs.push_back({state.workspaces.at(t.workspace).profile, id, t.url, t.title});
    query_generation_ = queries_.generation();
    if (auto request = std::exchange(suggest_request_, nullptr))
      request->Cancel();
    query_tab_ = Active();
    query_profile_ = CurrentProfile();
    query_input_ = url_->GetText().ToString();
    suggestion_future_ = query_suggestions(*storage, query_profile_, query_input_, std::move(tabs),
                                           ChosenSearchProvider(BrowserSettings()));
    log("suggestion_query_submitted");
  }
  bool SuggestionCurrent(std::uint64_t generation, const std::string& input) const {
    return queries_.accepts(generation) && editing_url_ && !stopping_ && !Composing() &&
           url_ && url_->HasFocus() && url_->GetText().ToString() == input;
  }
  void QuerySearchCompletions(std::uint64_t generation, std::string input) {
    if (private_mode || input.size() > 160 || CefString(input).ToWString().size() < 2 ||
        input.find_first_of("/@\\?#:=") != std::string::npos ||
        classify_input(input).kind != InputKind::Search ||
        !SuggestionCurrent(generation, input))
      return;
    const auto settings = BrowserSettings();
    const auto provider = ChosenSearchProvider(settings);
    if (!settings->GetBool("search-suggestions") || !provider.suggestion_url.starts_with("https://"))
      return;
    const SearchProvider endpoint{provider.name, provider.suggestion_url, {}};
    auto request = CefRequest::Create();
    try {
      request->SetURL(search_url(endpoint, input));
    } catch (const std::invalid_argument&) {
      return;
    }
    request->SetFlags(UR_FLAG_DISABLE_CACHE | UR_FLAG_STOP_ON_REDIRECT | UR_FLAG_NO_RETRY_ON_5XX);
    CefRefPtr<Session> self = this;
    suggest_request_ = CefURLRequest::Create(request, new SearchCompletions(
        [self, generation, input, endpoint](CefRefPtr<CefListValue> terms) {
          if (!self->SuggestionCurrent(generation, input) || self->selected_suggestion_ >= 0 ||
              !terms || !BrowserSettings()->GetBool("search-suggestions") ||
              ChosenSearchProvider(BrowserSettings()).suggestion_url != endpoint.search_url)
            return;
          auto& rows = self->suggestions_result_;
          const auto needle = fold_ascii(classify_input(input).text);
          auto insertion = std::find_if(rows.begin(), rows.end(),
                                       [](const Suggestion& row) { return !row.search; });
          auto index = static_cast<std::size_t>(insertion - rows.begin());
          const auto before = index;
          for (size_t i = 0; i < terms->GetSize() && i < 12 && index < 4 && index < before + 2; ++i) {
            if (terms->GetType(i) != VTYPE_STRING)
              continue;
            const auto parsed = classify_input(terms->GetString(i).ToString());
            const auto folded = fold_ascii(parsed.text);
            if (parsed.kind != InputKind::Search || parsed.text.size() > 160 || folded == needle ||
                std::any_of(rows.begin(), rows.end(), [&](const Suggestion& row) {
                  return row.search && fold_ascii(row.text) == folded;
                }))
              continue;
            rows.insert(rows.begin() + index++,
                        {"search:" + folded, {}, parsed.text, false, false, false, true, 0,
                         "provider-search", {}});
          }
          if (index != before) {
            rows.resize(std::min<std::size_t>(rows.size(), 6));
            self->ShowSuggestions();
            log("suggestion_provider_results");
          }
        }), CefRequestContext::GetGlobalContext());
    log(suggest_request_ ? "suggestion_provider_requested" : "suggestion_provider_request_failed");
    if (suggest_request_)
      CefPostDelayedTask(TID_UI, new Task([self, request = suggest_request_] {
                           if (self->suggest_request_ == request) {
                             self->suggest_request_ = nullptr;
                             if (request->GetRequestStatus() == UR_IO_PENDING)
                               request->Cancel();
                           }
                         }), 2400);
  }
  InternalResponse BookmarksRequest(ProfileId profile, const std::string& target,
                                    const std::string& body) {
    const auto value = CefParseJSON(body, JSON_PARSER_RFC);
    const auto input = value && value->GetType() == VTYPE_DICTIONARY ? value->GetDictionary() : nullptr;
    if (!input)
      return {400, "text/plain", "요청 내용을 확인하세요."};
    if (target == bookmarks_page::state) {
      const auto query = input->GetString("query").ToString();
      const auto offset = input->GetInt("offset");
      if (input->GetType("offset") != VTYPE_INT || input->GetType("query") != VTYPE_STRING ||
          offset < 0 || query.size() > 800)
        return {400, "text/plain", "검색 조건을 확인하세요."};
      try {
        constexpr std::size_t page_size = 64;
        const auto records = bookmarks_->search(profile, query, page_size + 1, offset).get();
        auto rows = CefListValue::Create();
        for (std::size_t i = 0; i < std::min(page_size, records.size()); ++i) {
          const auto& record = records[i];
          auto row = data();
          row->SetString("id", std::to_string(record.id.value));
          row->SetString("title", record.title);
          row->SetString("url", record.url);
          if (const auto* icon = HistoryIcon(record.url))
            row->SetString("icon", icon->data);
          rows->SetDictionary(i, row);
        }
        auto result = data();
        result->SetList("rows", rows);
        result->SetBool("more", records.size() > page_size);
        auto output = CefValue::Create();
        output->SetDictionary(result);
        return {200, "application/json", CefWriteJSON(output, JSON_WRITER_DEFAULT).ToString()};
      } catch (const std::exception&) {
        return {503, "text/plain", "북마크를 불러오지 못했습니다."};
      }
    }
    if (target != bookmarks_page::save && target != bookmarks_page::remove)
      return {};
    const auto text = input->GetString("id").ToString();
    BookmarkId id;
    const auto end = text.data() + text.size();
    const auto parsed = std::from_chars(text.data(), end, id.value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || id.value < 0 ||
        (target == bookmarks_page::remove && !id))
      return {400, "text/plain", "북마크를 확인하세요."};
    try {
      if (target == bookmarks_page::remove) {
        bookmarks_->erase(profile, id).get();
      } else {
        const auto title = input->GetString("title").ToString();
        const auto url = BookmarkAddress(input->GetString("url").ToString());
        if (title.empty() || title.size() > 1024 || url.empty())
          return {400, "text/plain", "이름과 웹 주소를 확인하세요."};
        bookmarks_->put(profile, id, url, title, Now()).get();
      }
      RefreshBookmarkData();
      return {200, "application/json", "{}"};
    } catch (const std::exception&) {
      return {409, "text/plain", "북마크를 저장하지 못했습니다. 같은 주소가 있는지 확인하세요."};
    }
  }
  void UpdateBookmark() {
    if (!bookmarks_ || !Active() || !chrome_)
      return;
    const auto t = service_->snapshot().tabs.at(Active());
    const bool usable = browsing_document(t) && !service_->pending_closes();
    const auto key = std::to_string(CurrentProfile().value) + "/" + t.url + "/" +
                     std::to_string(t.runtime.generation) + "/" + std::to_string(usable) +
                     "/" + std::to_string(bookmark_revision);
    if (key == bookmark_key_ || bookmark_future_.valid())
      return;
    bookmark_key_ = key;
    bookmark_query_mutation_ = browsing_mutation_;
    bookmark_query_revision_ = bookmark_revision;
    const bool same_page = bookmark_tab_ == t.id && bookmark_url_ == t.url;
    bookmark_tab_ = t.id;
    bookmark_url_ = t.url;
    if (!same_page || !usable)
      chrome_->BookmarkState(usable, false);
    if (usable)
      bookmark_future_ = bookmarks_->by_url(CurrentProfile(), t.url);
  }
  static std::string BookmarkAddress(const std::string& address) {
    const auto url = classify_input(address);
    CefURLParts parts;
    if (url.kind != InputKind::Url || !web_url(url.text) || !CefParseURL(url.text, parts) ||
        !parts.host.length || parts.username.length || parts.password.length)
      return {};
    return CefString(&parts.spec).ToString();
  }
  void RefreshBookmarkData() {
    ++bookmark_revision;
    queries_.invalidate();
    query_dirty_ = suggestion_editing_;
  }
  bool RemoveBookmark(const Bookmark& row) {
    try {
      bookmarks_->erase(row.profile, row.id).get();
      RefreshBookmarkData();
      return true;
    } catch (const std::exception&) {
      Status("북마크를 삭제하지 못했습니다.");
      return false;
    }
  }
  void EditBookmark(const Bookmark& row, bool added, bool edit_url) {
    CloseDownloads(false);
    CloseSuggestions();
    const auto* icon = HistoryIcon(row.url);
    CefRefPtr<Session> self = this;
    chrome_->ShowBookmarkEditor(row, added, edit_url, icon ? icon->image : nullptr,
        [self, row](std::string name, std::string address, bool remove) {
          if (self->stopping_ || self->CurrentProfile() != row.profile)
            return true;
          if (remove)
            return self->RemoveBookmark(row);
          const auto url = self->BookmarkAddress(address.empty() ? row.url : address);
          if (url.empty() || name.size() > 1024) {
            self->Status("북마크 이름과 주소를 확인하세요.");
            return false;
          }
          try {
            self->bookmarks_->put(row.profile, row.id, url, name.empty() ? url : name, Now()).get();
            self->RefreshBookmarkData();
            return true;
          } catch (const std::exception&) {
            self->Status("북마크를 저장하지 못했습니다.");
            return false;
          }
        });
  }
  void BookmarkAction(NativeChrome::BookmarkCommand command, const Bookmark& row) {
    using Kind = NativeChrome::BookmarkCommand;
    if (!chrome_ || !bookmarks_ || !Active() || stopping_ || window_pending_ ||
        service_->moving() || service_->pending_closes())
      return;
    if (command == Kind::Add) {
      const auto tab = service_->snapshot().tabs.at(Active());
      Bookmark draft;
      draft.profile = CurrentProfile();
      if (browsing_document(tab)) {
        draft.url = tab.url;
        draft.title = tab.title;
      }
      EditBookmark(draft, false, true);
      return;
    }
    if (!row.id || row.profile != CurrentProfile() || !web_url(row.url))
      return;
    switch (command) {
      case Kind::Open:
      case Kind::NewTab:
        OpenBookmark(row.url, command == Kind::NewTab);
        break;
      case Kind::NewWindow:
        NewWindow(row.url);
        break;
      case Kind::Edit:
        EditBookmark(row, false, true);
        break;
      case Kind::Remove:
        RemoveBookmark(row);
        break;
      case Kind::Add:
        break;
    }
  }
  void BookmarkCurrentPage() {
    if (!chrome_ || !bookmarks_ || !Active() || stopping_ || window_pending_ ||
        !window_ || window_->IsFullscreen() || service_->moving() || service_->pending_closes())
      return;
    const auto t = service_->snapshot().tabs.at(Active());
    if (!browsing_document(t))
      return;
    try {
      const auto p = CurrentProfile();
      auto existing = bookmarks_->by_url(p, t.url).get();
      const bool added = !existing;
      if (added) {
        existing = bookmarks_->put(p, {}, t.url, t.title, Now()).get();
        RefreshBookmarkData();
      }
      chrome_->BookmarkState(true, true);
      EditBookmark(*existing, added, false);
    } catch (const std::exception&) {
      Status("북마크를 저장하지 못했습니다.");
    }
  }
  void CacheFavicon(const Tab& tab, const std::string& url, CefRefPtr<CefImage> image) {
    if (!image || !browsing_mode || stopping_ || favicon_writes_.size() >= 32 ||
        service_->snapshot().workspaces.at(tab.workspace).profile != CurrentProfile())
      return;
    int width = 0, height = 0;
    const auto png = image->GetAsPNG(1, true, width, height);
    if (!png || !width || !height || width > 64 || height > 64 ||
        png->GetSize() > favicon_max_bytes || favicon_key(tab.url).empty())
      return;
    Favicon icon{favicon_key(url), std::string(png->GetSize(), '\0'), {}};
    png->GetData(icon.png.data(), icon.png.size(), 0);
    const auto profile = CurrentProfile();
    const auto now = Now();
    favicon_writes_.push_back(storage->browsing([profile, page = tab.url, icon, now](Store& s) {
      s.put_favicon(profile, page, icon, now);
    }));
    favicons_dirty_ = true;
  }
  void RestoreFavicons() {
    if (!chrome_ || !service_)
      return;
    const auto state = service_->snapshot();
    for (const auto& [id, tab] : state.tabs) {
      if (state.workspaces.at(tab.workspace).profile != CurrentProfile())
        continue;
      const auto page = favicon_pages_.find(favicon_key(tab.url));
      if (page == favicon_pages_.end() || !favicon_images_.count(page->second) ||
          (!tab.favicon.empty() && favicon_key(tab.favicon) != page->second))
        continue;
      chrome_->Favicon(id, tab.favicon, favicon_images_.at(page->second).image);
    }
  }
  void PollFavicons() {
    using namespace std::chrono_literals;
    if (!dogfood_mode || !browsing_mode || !CurrentProfile())
      return;
    while (!favicon_writes_.empty() &&
           favicon_writes_.front().wait_for(0s) == std::future_status::ready) {
      try {
        favicon_writes_.front().get();
        log("favicon_write_completed");
      } catch (const std::exception&) {
        // A disposable image cache failure must not block navigation or Window close.
        log("favicon_write_failed");
      }
      favicon_writes_.pop_front();
    }
    if (favicon_read_.valid() && favicon_read_.wait_for(0s) == std::future_status::ready) {
      try {
        const auto icons = favicon_read_.get();
        favicon_images_.clear();
        favicon_pages_.clear();
        for (const auto& icon : icons) {
          const auto image = CefImage::CreateImage();
          if (!image->AddPNG(1, icon.png.data(), icon.png.size()) || image->GetWidth() > 64 ||
              image->GetHeight() > 64) {
            favicon_writes_.push_back(storage->browsing(
                [p = CurrentProfile(), url = icon.url](Store& s) { s.erase_favicon(p, url); }));
            log("favicon_decode_rejected");
            continue;
          }
          favicon_images_[icon.url] = {
              image, "data:image/png;base64," +
                         CefBase64Encode(icon.png.data(), icon.png.size()).ToString()};
          for (const auto& page : icon.pages)
            favicon_pages_[page] = icon.url;
        }
        ++shortcuts_revision_;
        RestoreFavicons();
        if (!bookmark_bar_rows_.empty())
          ProjectBookmarks();
        log("favicon_cache_loaded");
      } catch (const std::exception&) {
        log("favicon_cache_load_failed");
      }
      favicons_loaded_ = true;
    }
    if (!favicon_read_.valid() && favicon_writes_.empty() &&
        (!favicons_loaded_ || favicons_dirty_)) {
      favicons_dirty_ = false;
      favicon_read_ = storage->browsing(
          [p = CurrentProfile(), now = Now()](Store& s) { return s.favicons(p, now); });
    }
  }
  void DataWrite(std::function<void(Store&)> write) {
    const bool restart = data_writes_.empty();
    data_writes_.push_back(std::move(write));
    ++browsing_mutation_;
    queries_.invalidate();
    query_dirty_ = suggestion_editing_;
    bookmark_key_.clear();
    if (restart && !data_error_)
      data_future_ = storage->browsing(data_writes_.front());
  }
  void RetryData() {
    if (data_error_ && !data_writes_.empty()) {
      data_error_ = false;
      data_future_ = storage->browsing(data_writes_.front());
      log("browsing_write_retried");
    }
  }
  const CachedIcon* HistoryIcon(const std::string& address) const {
    const auto key = favicon_key(address);
    const auto exact = favicon_pages_.find(key);
    if (exact != favicon_pages_.end()) {
      const auto image = favicon_images_.find(exact->second);
      if (image != favicon_images_.end())
        return &image->second;
    }
    const auto slash = key.find('/', key.find(':') + 3);
    if (slash != std::string::npos) {
      const auto root = key.substr(0, slash + 1);
      for (auto page = favicon_pages_.lower_bound(root);
           page != favicon_pages_.end() && page->first.starts_with(root); ++page) {
        const auto image = favicon_images_.find(page->second);
        if (image != favicon_images_.end())
          return &image->second;
      }
    }
    return nullptr;
  }
  void ProjectBookmarks() {
    if (chrome_ && !stopping_)
      chrome_->SetBookmarks(bookmark_bar_rows_, [this](const std::string& url) -> CefRefPtr<CefImage> {
        const auto* icon = HistoryIcon(url);
        return icon ? icon->image : nullptr;
      });
  }
  void PollBookmarks() {
    using namespace std::chrono_literals;
    if (!chrome_ || !bookmarks_ || stopping_ || !CurrentProfile())
      return;
    if (bookmark_bar_future_.valid() && bookmark_bar_future_.wait_for(0s) == std::future_status::ready) {
      try {
        auto rows = bookmark_bar_future_.get();
        if (bookmark_bar_revision_ == bookmark_revision && bookmark_bar_profile_ == CurrentProfile()) {
          bookmark_bar_rows_ = std::move(rows);
          ProjectBookmarks();
        }
      } catch (const std::exception&) {
        log("bookmark_bar_read_failed");
      }
    }
    if (!bookmark_bar_future_.valid() &&
        (bookmark_bar_revision_ != bookmark_revision || bookmark_bar_profile_ != CurrentProfile())) {
      bookmark_bar_revision_ = bookmark_revision;
      bookmark_bar_profile_ = CurrentProfile();
      bookmark_bar_future_ = bookmarks_->search(bookmark_bar_profile_);  // shortcut: first 64, paginate in the manager.
    }
  }
  void PollBrowsing() {
    using namespace std::chrono_literals;
    PollFavicons();
    if (!browsing_mode)
      return;
    if (history_ && recent_history_future_.valid() &&
        recent_history_future_.wait_for(0s) == std::future_status::ready) {
      try {
        auto records = recent_history_future_.get();
        if (recent_history_revision_ == history_revision)
          recent_history_ = std::move(records);
      } catch (const std::exception&) {
        log("recent_history_read_failed");
      }
    }
    if (history_ && !recent_history_future_.valid() && recent_history_revision_ != history_revision &&
        CurrentProfile()) {
      recent_history_revision_ = history_revision;
      recent_history_future_ = history_->search(CurrentProfile(), "", 8);
    }
    if (!shortcuts_loaded_ && !shortcuts_future_.valid() && CurrentProfile()) {
      shortcuts_profile_ = CurrentProfile();
      shortcuts_future_ =
          storage->browsing([p = shortcuts_profile_](Store& s) { return s.shortcuts(p); });
    }
    if (shortcuts_future_.valid() && shortcuts_future_.wait_for(0s) == std::future_status::ready) {
      try {
        shortcuts_ = shortcuts_future_.get();
        if (const auto owner = ShortcutDataOwner(shortcuts_profile_)) {
          // The existing window may have edits queued after this read began.
          shortcuts_ = owner->shortcuts_;
          shortcuts_next_ = owner->shortcuts_next_;
        }
        for (const auto& item : shortcuts_)
          shortcuts_next_ = std::max(shortcuts_next_, item.id + 1);
        shortcuts_loaded_ = true;
        ++shortcuts_revision_;
      } catch (const std::exception&) {
        log("newtab_shortcuts_load_failed");
      }
    }
    if (data_future_.valid() && data_future_.wait_for(0s) == std::future_status::ready) {
      try {
        data_future_.get();
        data_writes_.pop_front();
        bookmark_key_.clear();
        queries_.invalidate();
        query_dirty_ = suggestion_editing_ && !stopping_;
        log("browsing_write_completed");
        if (!data_writes_.empty())
          data_future_ = storage->browsing(data_writes_.front());
        ++history_revision;
      } catch (const std::exception&) {
        data_error_ = true;
        log("browsing_write_failed");
        Status("탐색 데이터를 저장하지 못했습니다. Ctrl+S로 다시 시도하세요.");
      }
    }
    if (bookmark_future_.valid() && bookmark_future_.wait_for(0s) == std::future_status::ready) {
      try {
        const auto b = bookmark_future_.get();
        if (bookmark_query_mutation_ == browsing_mutation_ && bookmark_query_revision_ == bookmark_revision &&
            Active() == bookmark_tab_ &&
            browsing_document(service_->snapshot().tabs.at(Active())) &&
            !service_->pending_closes() &&
            service_->snapshot().tabs.at(Active()).url == bookmark_url_)
          chrome_->BookmarkState(true, b.has_value());
      } catch (const std::exception&) {
        bookmark_key_.clear();
        log("bookmark_query_failed");
      }
    }
    if (suggestion_future_.valid() &&
        suggestion_future_.wait_for(0s) == std::future_status::ready) {
      try {
        auto rows = suggestion_future_.get();
        if (queries_.accepts(query_generation_) && Active() == query_tab_ &&
            CurrentProfile() == query_profile_ && editing_url_ && url_->HasFocus() &&
            url_->GetText().ToString() == query_input_ && !stopping_ && !Composing()) {
          suggestions_result_ = std::move(rows);
          selected_suggestion_ = -1;
          query_result_generation_ = query_generation_;
          ShowSuggestions();
          if (!private_mode && !suggestions_result_.empty() && suggestions_result_.front().search) {
            CefRefPtr<Session> self = this;
            CefPostDelayedTask(
                TID_UI, new Task([self, generation = query_generation_, input = query_input_] {
                  self->QuerySearchCompletions(generation, input);
                }), 240);
          }
          auto d = data();
          d->SetInt("rows", static_cast<int>(suggestions_result_.size()));
          for (const auto& r : suggestions_result_) {
            if (r.history)
              d->SetBool("history", true);
            if (r.bookmark)
              d->SetBool("bookmark", true);
            if (r.open_tab)
              d->SetBool("open_tab", true);
            if (r.search)
              d->SetBool("search", true);
          }
          log("suggestion_query_presented", d);
        } else
          log("suggestion_query_stale");
      } catch (const std::exception&) {
        log("suggestion_query_failed");
        CloseSuggestions();
      }
    }
    QuerySuggestions();
    UpdateBookmark();
    PollBookmarks();
  }
  std::unique_ptr<BrowsingHistoryService> history_;
  std::future<std::vector<HistoryRecord>> recent_history_future_;
  std::vector<HistoryRecord> recent_history_;
  std::uint64_t recent_history_revision_ = 0;
  std::future<std::vector<Shortcut>> shortcuts_future_;
  struct RealboxQuery {
    ProfileId profile;
    std::int64_t generation = 0;
    std::int64_t document = 0;
    std::string input;
    std::future<std::vector<Suggestion>> future;
    std::vector<Suggestion> rows;
  };
  std::map<TabId, RealboxQuery> realbox_queries_;
  std::vector<Shortcut> shortcuts_;
  std::map<std::string, CachedIcon> favicon_images_;
  std::map<std::string, std::string> favicon_pages_;
  std::future<std::vector<Favicon>> favicon_read_;
  std::deque<std::future<void>> favicon_writes_;
  bool favicons_loaded_ = false, favicons_dirty_ = false;
  ProfileId shortcuts_profile_;
  bool shortcuts_loaded_ = false;
  bool shortcuts_writer_ = false;
  std::int64_t shortcuts_next_ = 1;
  std::uint64_t shortcuts_revision_ = 0;
  void QueueDownload(DownloadEvent event) {
    auto d = data();
    const auto& item = event.item;
    identity(d, item.originating_tab, item.id.runtime);
    d->SetDouble("download", item.id.cef);
    d->SetDouble("download_sequence", static_cast<double>(item.sequence));
    d->SetDouble("download_session", static_cast<double>(item.id.session));
    d->SetDouble("profile", static_cast<double>(item.profile.value));
    d->SetInt("browser", item.id.browser);
    d->SetInt("state", static_cast<int>(item.state));
    d->SetInt("kind", static_cast<int>(event.kind));
    d->SetDouble("received", static_cast<double>(item.received));
    d->SetDouble("total", static_cast<double>(item.total));
    d->SetInt("interruption", item.interruption);
    d->SetBool("observable", item.observable);
    if (item.url.starts_with("http://127.0.0.1:8770/download/"))
      d->SetString("fixture", item.url.substr(item.url.find("/download/")));
    log("download_callback_queued", d);
    CefRefPtr<Session> self = this;
    CefPostTask(
        TID_UI, new Task([self, event = std::move(event)] {
          if (!self->downloads_)
            return;
          const bool accepted = self->downloads_->event(event);
          auto d = data();
          d->SetBool("accepted", accepted);
          d->SetDouble("download", event.item.id.cef);
          log("download_event_processed", d);
          if (event.kind == DownloadEventKind::Ready)
            self->downloads_->command({DownloadCommandKind::ChooseDestination, event.item.id});
          self->DownloadProjection();
        }));
  }
  void DownloadProjection() {
    if (!downloads_ || !chrome_)
      return;
    const auto items = downloads_->items(CurrentProfile());
    chrome_->DownloadIndicator(items, true);
    if (dogfood_mode && std::any_of(items.begin(), items.end(), [](const auto& item) {
          return !item.observable && !download_terminal(item.state);
        }))
      Status("다른 다운로드가 끝나면 브라우저를 다시 시작하세요.");
    if (download_open_) {
      CefRefPtr<Session> self = this;
      chrome_->Downloads(items, [self](DownloadId id) {
        CefPostTask(TID_UI, new Task([self, id] {
                      if (self->downloads_) {
                        self->downloads_->command({DownloadCommandKind::Cancel, id});
                        log("download_cancel_requested");
                        self->DownloadProjection();
                      }
                    }));
      });
    }
  }
  bool DownloadBusy(TabId source = {}) const {
    return downloads_ && downloads_->source_active(source);
  }
  void ToggleDownloads() {
    if (!downloads_ || !chrome_ || window_->IsFullscreen())
      return;
    if (download_open_) {
      CloseDownloads(true);
      return;
    }
    CloseSuggestions();
    editing_url_ = false;
    download_open_ = true;
    window_->SetAccelerator(16, VK_ESCAPE, false, false, false, true);
    DownloadProjection();
    log("download_bubble_opened");
  }
  void CloseDownloads(bool focus) {
    if (!download_open_)
      return;
    download_open_ = false;
    if (chrome_)
      chrome_->HideDownloads();
    if (window_)
      window_->RemoveAccelerator(16);
    if (focus && adapter_ && Active())
      adapter_->focus(Active(), service_->snapshot().tabs.at(Active()).runtime.generation);
    log("download_bubble_closed");
  }
  std::unique_ptr<DownloadController> downloads_;
  bool download_open_ = false;
  std::map<std::size_t, std::unique_ptr<WorkspaceMemo>> memos_;
  bool agent_reading_ = false;
  bool agent_takeover_ = false, agent_stopped_ = false;
  std::uint64_t agent_control_ = 0, agent_navigation_deadline_ = 0;
  TabId agent_navigation_{};
  bool memo_restore_checked_ = false, memo_close_suspended_ = false;
  bool debug_picker_ = false;
  std::future<bool> debug_write_;
  struct DebugEvent {
    EngineEventKind kind;
    TabId tab;
    std::int64_t generation;
    ULONGLONG elapsed;
    int http, error;
  };
  std::deque<DebugEvent> debug_events_;
  TabId debug_tab_;
  std::int64_t debug_generation_ = 0;
  struct DebugDetail {
    std::string kind;
    int value;
    ULONGLONG elapsed;
  };
  std::deque<DebugDetail> debug_details_;
  std::unique_ptr<BookmarkService> bookmarks_;
  SuggestionQueries queries_;
  std::future<std::vector<Suggestion>> suggestion_future_;
  CefRefPtr<CefURLRequest> suggest_request_;
  std::future<std::optional<Bookmark>> bookmark_future_;
  std::future<std::vector<Bookmark>> bookmark_bar_future_;
  std::vector<Bookmark> bookmark_bar_rows_;
  ProfileId bookmark_bar_profile_;
  std::uint64_t bookmark_bar_revision_ = 0, bookmark_query_revision_ = 0;
  std::future<void> data_future_;
  std::deque<std::function<void(Store&)>> data_writes_;
  std::vector<Suggestion> suggestions_result_;
  std::uint64_t query_generation_ = 0, query_result_generation_ = 0;
  std::uint64_t browsing_mutation_ = 0, bookmark_query_mutation_ = 0;
  TabId query_tab_, bookmark_tab_;
  ProfileId query_profile_;
  std::string query_input_, bookmark_key_, bookmark_url_;
  bool suggestion_text_edit_ = false, suggestion_editing_ = false;
  int selected_suggestion_ = -1;
  bool query_dirty_ = false, data_error_ = false;
  CefRefPtr<NativeChrome> chrome_;
  std::string projection_;
  CefRefPtr<CefWindow> window_;
  CefRefPtr<CefPanel> root_, tabs_, toolbar_, host_;
  CefRefPtr<CefLabelButton> status_;
  CefRefPtr<CefTextfield> url_;
  std::unique_ptr<CefEngineAdapter> adapter_;
  std::shared_ptr<RuntimeService> service_;
  std::optional<Transfer> transfer_;
  bool split_fixture_ = false;
  std::optional<Snapshot> drag_presentation_;
  std::uint64_t move_serial_ = 0;
  bool window_drag_handed_off_ = false;
  WorkspaceId workspace_;
  bool prepared_ = false;
  CefRect prepared_bounds_;
  std::vector<std::pair<std::int64_t, std::shared_future<std::int64_t>>> pending_;
  std::int64_t submitted_ = -1, saved_ = -1;
  bool window_pending_ = false, close_confirmation_ = false;
  bool startup_finished_ = false, tick_started_ = false;
  bool editing_url_ = false, setting_address_ = false;
  bool find_escape_ = false;
  bool find_paste_ = false;
  ULONGLONG next_page_poll_ = 0;
  TabId projected_active_;
  std::pair<TabId, std::int64_t> blank_focus_{};
  std::pair<TabId, std::int64_t> focus_when_created_{};
  std::set<TabId> page_creations_;
  bool stopping_ = false, allow_close_ = false, save_error_ = false, fatal_ = false;
  CefRect normal_{100, 80, 1180, 800};
  std::vector<TabId> displayed_;
  std::map<int, TabId> tab_buttons_;
  std::map<TabId, CefRefPtr<CefLabelButton>> buttons_;
  std::map<TabId, std::pair<std::int64_t, double>> probes_;
  std::map<TabId, CefRefPtr<CefDictionaryValue>> split_probes_;
  std::map<TabId, std::pair<CefRefPtr<CefBrowser>, CefRefPtr<CefBrowserView>>> split_identity_;
  std::vector<TabId> split_tabs_;
  int split_step_ = -1, split_pending_ = -1;
  ULONGLONG split_next_ = 0;
  int split_diagnostic_serial_ = 0, split_sweep_ = -1;
  ULONGLONG split_sweep_next_ = 0;
  int auto_step_ = 0, logged_step_ = -1;
  int flicker_step_ = 0, flicker_cycle_ = 0, flicker_mode_ = 0;
  ULONGLONG flicker_next_ = 0;
  TabId flicker_third_;
  bool flicker_dialog_pending_ = false;
  TabId first_, second_, crashed_;
  std::int64_t crash_generation_ = 0;
  int navigation_browser_ = 0;
  int page_step_ = 0, page_browser_ = 0;
  std::int64_t page_document_ = 0;
  TabId page_source_, page_other_;
  int test_step_ = 0;
  TabId test_source_, test_survivor_;
  ULONGLONG test_action_ms_ = 0;
  bool test_cancelled_ = false;
  CefRefPtr<CefDevToolsMessageObserver> test_probe_;
  CefRefPtr<CefRegistration> test_registration_;
  IMPLEMENT_REFCOUNTING(Session);
};
CefRefPtr<Session> session;
void WindowEngine::submit(const EngineRequest& request) {
  for (const auto& owner : windows)
    if (owner->adapter() && owner->adapter()->owns(request.tab, request.generation)) {
      owner->adapter()->submit(request);
      return;
    }
  auto owner = Session::ForTab(request.tab);
  if (!owner || !owner->adapter())
    throw std::logic_error("No native Window for committed engine request");
  owner->adapter()->submit(request);
}
InternalResponse InternalPage(CefRefPtr<CefBrowser> browser,
                              CefRefPtr<CefFrame> frame,
                              const std::string& method,
                              const std::string& url,
                              const std::string& origin,
                              const std::string& body) {
  if (!CefCurrentlyOn(TID_UI) || !session)
    return {};
  if (private_mode && url != newtab_url && url != "browser://newtab/style.css" &&
      !url.starts_with(downloads_url) && !site_permissions_page(url) &&
      url != settings_page::style && url != settings_page::script && url != settings_page::site_request)
    return {};
  // Static assets may load before the new main frame is attached on the UI thread.
  if (method == "GET") {
    for (const auto& [path, css] : {
             std::pair{settings_page::style, settings_page::css},
             std::pair{std::string_view("browser://downloads/style.css"), download_page::css},
             std::pair{history_page::style, history_page::css},
             std::pair{bookmarks_page::style, bookmarks_page::css},
             std::pair{user_scripts_page::style, user_scripts_page::css}})
      if (url == path)
        return {200, "text/css", internal_page_style::Styles(css)};
    for (const auto& [path, script] : {
             std::pair{settings_page::script, settings_page::js},
             std::pair{std::string_view("browser://downloads/app.js"), download_page::js},
             std::pair{history_page::script, history_page::js},
             std::pair{bookmarks_page::script, bookmarks_page::js},
             std::pair{user_scripts_page::script, user_scripts_page::js}})
      if (url == path)
        return {200, "text/javascript", script};
  }
  for (const auto& owner : windows) {
    const auto response = (url.starts_with("browser://settings/") || url.starts_with(userscripts_url) ||
                           url.starts_with(history_url) || url.starts_with(bookmarks_url))
                              ? owner->SettingsRequest(browser, frame, method, url, origin, body)
                          : url.starts_with("browser://newtab/")
                              ? owner->NewTabRequest(browser, frame, method, url, origin, body)
                              : owner->DownloadsRequest(browser, frame, method, url, origin);
    if (response.status != 403)
      return response;
  }
  if (method == "GET" && url == user_scripts_page::state)
    return {425, "text/plain", "페이지를 여는 중입니다."};
  return {};
}
class App final : public CefApp, public CefBrowserProcessHandler, public CefRequestContextHandler {
 public:
  void OnBeforeCommandLineProcessing(const CefString& process_type,
                                     CefRefPtr<CefCommandLine> command) override {
    // Alloy Views require CEF's opt-in for Chromium's built-in print preview.
    if (process_type.empty() && command->HasSwitch("primary-shell") &&
        !command->HasSwitch("disable-print-preview"))
      command->AppendSwitch("enable-print-preview");
  }
  void OnRegisterCustomSchemes(CefRawPtr<CefSchemeRegistrar> registrar) override {
    registrar->AddCustomScheme("browser", CEF_SCHEME_OPTION_STANDARD | CEF_SCHEME_OPTION_SECURE |
                                              CEF_SCHEME_OPTION_CORS_ENABLED |
                                              CEF_SCHEME_OPTION_FETCH_ENABLED);
  }
  CefRefPtr<CefBrowserProcessHandler> GetBrowserProcessHandler() override { return this; }
  CefRefPtr<CefRenderProcessHandler> GetRenderProcessHandler() override { return login_renderer_; }
  bool OnAlreadyRunningAppRelaunch(CefRefPtr<CefCommandLine> command,
                                   const CefString&) override {
    if (dogfood_mode && !private_mode && command->HasSwitch("external-open")) {
      const auto address = ExternalAddress(command);
      if (!address.empty() && external_opens.size() < 32)
        external_opens.push_back(address);
      return true;
    }
    if (!private_mode || !command->HasSwitch("private-mode"))
      return false;
    if (!windows.empty()) {
      auto owner = windows.back();
      const auto mode = command->GetSwitchValue("private-tab-mode");
      owner->NewWindow(newtab_url, mode == "vertical" ? std::optional(TabMode::Vertical)
                                  : mode == "horizontal" ? std::optional(TabMode::Horizontal)
                                                         : std::nullopt);
    }
    return true;
  }
  void OnRegisterCustomPreferences(cef_preferences_type_t type,
                                   CefRawPtr<CefPreferenceRegistrar> registrar) override {
    if (type == CEF_PREFERENCES_TYPE_REQUEST_CONTEXT) {
      auto value = CefValue::Create();
      value->SetDictionary(data());
      registrar->AddPreference(kSettingsPreference, value);
    }
  }
  void OnContextInitialized() override {
    if (private_mode) {
      CefRequestContextSettings context_settings;
      if (!agent_profile_root.empty()) {
        CefString(&context_settings.cache_path) = (agent_profile_root / "sites").wstring();
        context_settings.persist_session_cookies = true;
      }
      if (!CefRequestContext::CreateContext(context_settings, this)) {
        exit_result = 8;
        CefPostTask(TID_UI, new Task([] { CefQuitMessageLoop(); }));
      }
      return;
    }
    StartBrowser();
  }
  void OnRequestContextInitialized(CefRefPtr<CefRequestContext> context) override {
    const auto cache = std::filesystem::path(context->GetCachePath().ToWString());
    const auto expected = agent_profile_root.empty() ? std::filesystem::path{}
                                                     : agent_profile_root / "sites";
    if (!private_mode || cache.lexically_normal() != expected.lexically_normal() ||
        context->IsSharingWith(CefRequestContext::GetGlobalContext())) {
      exit_result = 8;
      CefPostTask(TID_UI, new Task([] { CefQuitMessageLoop(); }));
      return;
    }
    private_context = context;
    SetPrivateCookieBlocking(true);
    StartBrowser();
  }
  void StartBrowser() {
    const auto context = ShellRequestContext();
    if (primary_mode) {
      auto settings = BrowserSettings();
      if (private_mode) {
        settings->SetString("search-engine",
            CefCommandLine::GetGlobalCommandLine()->GetSwitchValue("private-search-engine"));
        SaveSettings(settings);
      }
      if (!context->RegisterSchemeHandlerFactory("browser", "settings", new InternalScheme) ||
          (!private_mode && !context->RegisterSchemeHandlerFactory("browser", "userscripts",
                                                                   new InternalScheme)))
        throw std::runtime_error("Internal scheme registration failed");
      browser_startup_info = data();
      if (auto scripts = settings->GetList(user_scripts::key))
        browser_startup_info->SetList(user_scripts::key, scripts->Copy());
      if (!ApplyCefFormSuggestions(settings))
        log("cef_form_suggestions_unavailable");
      ApplyColorMode(settings);
      search_provider = ChosenSearchProvider(settings);
      const auto startup = settings->GetString("startup");
      if (dogfood_mode && !override_startup && (startup == "restore" || startup == "manual"))
        restore_workspace = startup == "restore";
    }
    if (download_mode &&
        !context->RegisterSchemeHandlerFactory("browser", "downloads", new InternalScheme))
      throw std::runtime_error("Downloads scheme registration failed");
    if (browsing_mode && !context->RegisterSchemeHandlerFactory("browser", "newtab", new InternalScheme))
      throw std::runtime_error("New tab scheme registration failed");
    if (browsing_mode && !private_mode)
      for (const char* host : {"history", "bookmarks"})
        if (!context->RegisterSchemeHandlerFactory("browser", host, new InternalScheme))
          throw std::runtime_error("Browsing data scheme registration failed");
    if (!download_test.empty() && !CefBeginTracing("download", new TraceStarted)) {
      exit_result = 11;
      log("download_trace_start_failed");
      trace_ready = true;
      trace_done = true;
    }
    const auto state = initial;
    if (dogfood_mode && restore_workspace) {
      for (const auto& [id, workspace] : state.workspaces) {
        if (!workspace.name.empty())
          continue;
        auto owner = CefRefPtr<Session>(new Session(id));
        windows.push_back(owner);
        if (!session)
          session = owner;
        CefWindow::CreateTopLevelWindow(owner);
      }
    }
    if (!session) {
      const auto first = std::find_if(state.workspaces.begin(), state.workspaces.end(),
          [](const auto& entry) { return entry.second.name.empty(); });
      session = new Session(first == state.workspaces.end() ? WorkspaceId{} : first->first);
      windows.push_back(session);
      CefWindow::CreateTopLevelWindow(session);
    }
  }

 private:
  CefRefPtr<LoginFillRenderer> login_renderer_ = new LoginFillRenderer();
  IMPLEMENT_REFCOUNTING(App);
};
}  // namespace
CEF_BOOTSTRAP_EXPORT int RunWinMain(HINSTANCE instance,
                                    LPWSTR,
                                    int,
                                    void* sandbox_info,
                                    cef_version_info_t*) {
  if (!sandbox_info)
    return 2;
  CefMainArgs args(instance);
  CefRefPtr<App> app = new App;
  const auto child = CefExecuteProcess(args, app, sandbox_info);
  if (child >= 0)
    return child;
  auto c = CefCommandLine::CreateCommandLine();
  c->InitFromString(GetCommandLineW());
  dogfood_mode = c->HasSwitch("dogfood");
  private_mode = c->HasSwitch("private-mode");
  if (private_mode && c->GetSwitchValue("private-tab-mode") == "vertical")
    private_start_tab_mode = TabMode::Vertical;
  dogfood_focus_check = c->HasSwitch("dogfood-focus-check");
  if (c->HasSwitch("external-open")) {
    const auto address = ExternalAddress(c);
    if (!dogfood_mode || private_mode || address.empty())
      return 4;
    external_opens.push_back(address);
  }
  if (dogfood_mode) {
    for (const char* name :
         {"automated", "navigation-auto", "page-tools-auto", "page-tools-restore",
          "page-tools-isolated", "download-lifetime-test", "download-test-directory",
          "crash-pending", "restore-run", "final-close", "pending-shutdown"})
      if (c->HasSwitch(name))
        return 4;
  }
  if (c->HasSwitch("no-sandbox") || c->HasSwitch("disable-gpu-sandbox") ||
      c->HasSwitch("disable-web-security") || c->HasSwitch("ignore-certificate-errors"))
    return 3;
  if (private_mode &&
      (!dogfood_mode || c->HasSwitch("database") || c->HasSwitch("event-log") ||
       c->HasSwitch("restore-workspace") || c->GetSwitchValue("url") != newtab_url))
    return 4;
  for (const char* name : {"profile-root", "url"})
    if (!c->HasSwitch(name))
      return 4;
  const std::filesystem::path profile(c->GetSwitchValue("profile-root").ToWString());
  const std::filesystem::path database(c->GetSwitchValue("database").ToWString());
  const std::filesystem::path eventlog(c->GetSwitchValue("event-log").ToWString());
  if (!profile.is_absolute() || (!private_mode && !database.is_absolute()) ||
      (private_mode && !profile.filename().wstring().ends_with(L".private-runtime")) ||
      ((!dogfood_mode || c->HasSwitch("event-log")) && !eventlog.is_absolute()))
    return 4;
  if (c->HasSwitch("agent-profile") && !c->HasSwitch("agent-directory"))
    return 4;
  if (c->HasSwitch("agent-directory")) {
    const std::filesystem::path directory(c->GetSwitchValue("agent-directory").ToWString());
    std::error_code error;
    if (!private_mode || !directory.is_absolute() || !std::filesystem::is_directory(directory, error) ||
        c->HasSwitch("remote-debugging-port"))
      return 4;
    auto expected = directory / "session.private-runtime";
    if (c->HasSwitch("agent-profile")) {
      const auto name = c->GetSwitchValue("agent-profile").ToWString();
      const auto token = [](wchar_t ch) {
        return (ch >= L'a' && ch <= L'z') || (ch >= L'0' && ch <= L'9');
      };
      if (name.empty() || name.size() > 32 || !token(name.front()) ||
          !std::all_of(name.begin(), name.end(), [&](wchar_t ch) {
            return token(ch) || ch == L'_' || ch == L'-';
          }))
        return 4;
      std::array<wchar_t, 32768> local_data{};
      const auto length = GetEnvironmentVariableW(L"LOCALAPPDATA", local_data.data(),
                                                   static_cast<DWORD>(local_data.size()));
      if (!length || length >= local_data.size())
        return 4;
      expected = std::filesystem::path(local_data.data()) / "Feather" / "Agent Profiles" /
                 (L"profile-" + name + L".private-runtime");
      agent_profile_root = expected.lexically_normal();
      agent_profile_name = name;
    }
    if (profile.lexically_normal() != expected.lexically_normal())
      return 4;
    agent_directory = directory;
  }
  start_url = c->GetSwitchValue("url").ToString();
  split_poc = c->HasSwitch("split-poc");
  split_v1_test = c->HasSwitch("split-v1-test");
  if (split_v1_test && !split_poc)
    return 4;
  if (split_poc) {
    if (dogfood_mode || !c->HasSwitch("primary-shell") ||
        start_url != "http://127.0.0.1:8770/split/a" ||
        !database.parent_path().filename().wstring().starts_with(L"split-poc-") ||
        database.filename() != "state.db" || profile != database.parent_path() / "profile" ||
        eventlog != database.parent_path() / "native.ndjson" || std::filesystem::exists(database) ||
        std::filesystem::exists(profile) || std::filesystem::exists(eventlog))
      return 4;
    for (const char* name :
         {"automated", "navigation-auto", "page-tools-auto", "page-tools-restore",
          "page-tools-isolated", "restore-run", "restore-workspace", "final-close",
          "pending-shutdown", "close-flicker-test", "downloads", "download-lifetime-test",
          "download-test-directory", "crash-pending", "browsing-data"})
      if (c->HasSwitch(name) && !(split_v1_test && std::string_view(name) == "browsing-data"))
        return 4;
    split_control = database.parent_path() / "step.txt";
  }
  if (!dogfood_mode || c->HasSwitch("event-log")) {
    log_file.open(eventlog, std::ios::binary);
    if (!log_file)
      return 5;
  }
  epoch = GetTickCount64();
  close_flicker_test = c->GetSwitchValue("close-flicker-test").ToString();
  if (!close_flicker_test.empty() &&
      ((close_flicker_test != "run" && close_flicker_test != "restore") || !dogfood_mode ||
       !c->HasSwitch("primary-shell") || start_url != "http://127.0.0.1:8770/flicker?color=a" ||
       !database.parent_path().filename().wstring().starts_with(L"close-flicker-") ||
       database.filename() != "state.db" || profile != database.parent_path() / "profile" ||
       eventlog != database.parent_path() / "native.ndjson"))
    return 4;
  if (dogfood_focus_check &&
      (!dogfood_mode || !c->HasSwitch("event-log") || start_url != "about:blank" ||
       !database.parent_path().filename().wstring().starts_with(L"focus-check-")))
    return 4;
  primary_mode = c->HasSwitch("primary-shell");
  browsing_mode = c->HasSwitch("browsing-data");
  download_mode = c->HasSwitch("downloads");
  page_auto = c->HasSwitch("page-tools-auto");
  page_restore = c->HasSwitch("page-tools-restore");
  page_isolated = c->HasSwitch("page-tools-isolated");
  download_test = c->GetSwitchValue("download-lifetime-test").ToString();
  if (!download_test.empty()) {
    const std::vector<std::string> cases = {
        "retain", "close",  "close-early",  "crash",    "crash-early",    "navigate",   "reload",
        "exit",   "cancel", "close-cancel", "protocol", "close-followup", "crash-only", "manual"};
    const std::filesystem::path output(c->GetSwitchValue("download-test-directory").ToWString());
    const auto expected = (database.parent_path() / "outputs").lexically_normal();
    if (!download_mode || start_url != "http://127.0.0.1:8770/one" ||
        std::find(cases.begin(), cases.end(), download_test) == cases.end() ||
        !output.is_absolute() || output.lexically_normal() != expected ||
        !std::filesystem::is_directory(output) || !std::filesystem::is_empty(output) ||
        database.parent_path().filename().wstring().find(L"lifetime-") != 0)
      return 4;
    download_trace = database.parent_path() / "download-trace.json";
  }
  restore_workspace = c->HasSwitch("restore-workspace");
  override_startup = c->HasSwitch("startup-preference-override");
  automated = c->HasSwitch("automated");
  navigation_auto = c->HasSwitch("navigation-auto");
  crash_pending =
      c->HasSwitch("crash-pending") ? 3 : 0;  // Bounded same-process retirement control.
  restore_run = c->HasSwitch("restore-run");
  final_close = c->HasSwitch("final-close");
  pending_shutdown = c->HasSwitch("pending-shutdown");
  try {
    if (c->HasSwitch("navigation-config")) {
      const std::filesystem::path config(c->GetSwitchValue("navigation-config").ToWString());
      std::ifstream input(config, std::ios::binary);
      const std::string bytes((std::istreambuf_iterator<char>(input)), {});
      const auto value = CefParseJSON(bytes, JSON_PARSER_RFC);
      if (!input || bytes.size() > 16384 || !value || value->GetType() != VTYPE_DICTIONARY)
        return 4;
      const auto p = value->GetDictionary();
      if (c->HasSwitch("launcher-defaults")) {
        const auto startup = p->GetString("startup");
        if (startup != "restore" && startup != "manual")
          return 4;
        restore_workspace = startup == "restore";
        start_url = p->GetString("new_tab_url").ToString();
      }
      search_provider = {p->GetString("name").ToString(), p->GetString("search_url").ToString(),
                         p->GetString("suggestion_url").ToString()};
      search_url(search_provider, "configuration-check");
      navigation_mode = true;
    }
    if ((primary_mode && !navigation_mode) || (browsing_mode && !primary_mode) ||
        (download_mode && !browsing_mode) ||
        (dogfood_mode &&
         (!primary_mode || !browsing_mode || !download_mode ||
          (start_url != "about:blank" && !internal_page(start_url) && !web_url(start_url)))))
      return 4;
    configured_search_provider = search_provider;
    if (!private_mode)
      login_file = database.parent_path() / "logins.db";
    storage = std::make_unique<AsyncStorage>(
        private_mode ? std::filesystem::path(":memory:") : database);
    initial = storage->load().get();  // Before the CEF UI loop, never inside a callback.
    // Restored internal tabs can display their stored titles before the document loads.
    for (auto& [id, tab] : initial.tabs) {
      if (!settings_document(tab.url) && tab.url != userscripts_url)
        continue;
      for (const std::string_view suffix : {" · Feather", " · Cytochrome"}) {
        if (tab.title.ends_with(suffix))
          tab.title.resize(tab.title.size() - suffix.size());
      }
    }
    if (initial.workspaces.empty() && !external_opens.empty()) {
      start_url = std::move(external_opens.front());
      external_opens.pop_front();
    }
    if ((!dogfood_mode && initial.workspaces.size() > 1) || initial.profiles.size() > 1 ||
        (!initial.splits.empty() && !primary_mode) ||
        std::any_of(initial.splits.begin(), initial.splits.end(), [](const auto& entry) {
          return entry.second.orientation != Orientation::Horizontal;
        }))
      return 6;
    CefSettings settings;
    settings.no_sandbox = false;
    if (primary_mode)
      CefString(&settings.locale) = "ko";
    CefString(&settings.root_cache_path) = profile.wstring();
    if (!private_mode)
      CefString(&settings.cache_path) = profile.wstring();
    settings.persist_session_cookies = !private_mode;
    if (dogfood_mode)
      settings.log_severity = LOGSEVERITY_DISABLE;
    else {
      CefString(&settings.log_file) = (eventlog.parent_path() / "cef.log").wstring();
      settings.log_severity = LOGSEVERITY_WARNING;
    }
    const bool ok = CefInitialize(args, settings, app, sandbox_info);
    if (ok) {
      auto d = data();
      d->SetString("cef", CEF_VERSION);
      d->SetBool("sandbox_enabled", true);
      d->SetBool("persist_session_cookies", !private_mode);
      log("baseline", d);
      CefRunMessageLoop();
      session = nullptr;
      login_vault.reset();
      private_context = nullptr;
      CefShutdown();
    }
    storage.reset();
    log("process_shutdown");
    log_file.close();
    return ok ? exit_result : CefGetExitCode();
  } catch (const std::exception&) {
    storage.reset();
    log_file.close();
    return 8;
  }
}
