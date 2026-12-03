#include "../../prototypes/p1_runtime/download_page.h"
#include "../../prototypes/p1_runtime/settings_page.h"
#include "runtime/service.h"

#include <sqlite3.h>

#include <algorithm>
#include <chrono>
#include <deque>
#include <filesystem>
#include <iostream>
#include <stdexcept>

using namespace browser;
namespace {
#define CHECK(x)                                     \
  do {                                               \
    if (!(x))                                        \
      throw std::runtime_error("Check failed: " #x); \
  } while (false)
class Engine : public EngineAdapter {
 public:
  std::deque<EngineEvent> callbacks;
  std::vector<EngineRequest> requests;
  bool fail = false;
  void submit(const EngineRequest& r) override {
    requests.push_back(r);
    if (r.action == EngineAction::Create) {
      callbacks.push_back({fail ? EngineEventKind::CreationFailed : EngineEventKind::Created,
                           r.tab,
                           r.generation,
                           {},
                           {},
                           {},
                           false,
                           false});
      fail = false;
      callbacks.back().browser_id = 1000 + static_cast<int>(r.tab.value);
    } else if (r.action == EngineAction::Close || r.action == EngineAction::RequestClose) {
      callbacks.push_back({EngineEventKind::Closed,
                           r.tab,
                           r.generation,
                           {},
                           {},
                           {},
                           false,
                           false,
                           r.close_request});
    }
  }
  void drain(RuntimeService& service) {
    int iterations = 0;
    while (!callbacks.empty()) {
      CHECK(++iterations < 100);
      auto event = callbacks.front();
      callbacks.pop_front();
      const auto result = service.engine_event(event);
      CHECK(result.status == ResultStatus::Applied || result.status == ResultStatus::Stale);
    }
  }
};
void applied(RuntimeService& s, const Command& c) {
  CHECK(s.command(c).status == ResultStatus::Applied);
}
void navigation(const std::filesystem::path& path) {
  using download_page::allowed;
  CHECK(allowed("GET", downloads_url, "", true, true, "https://example.com/"));
  CHECK(allowed("GET", "browser://downloads/state.json", "", true, true, downloads_url));
  CHECK(allowed("POST", "browser://downloads/cancel/1-2-3", "browser://downloads", true, true,
                downloads_url));
  CHECK(!allowed("GET", "browser://downloads/cancel/1-2-3", "browser://downloads", true, true,
                 downloads_url));
  CHECK(!allowed("POST", "browser://downloads/cancel/1", "https://example.com", true, true,
                 downloads_url));
  CHECK(!allowed("POST", "browser://downloads/cancel/1", "browser://downloads", false, true,
                 downloads_url));
  CHECK(!allowed("POST", "browser://downloads/cancel/1", "browser://downloads", true, false,
                 downloads_url));
  CHECK(!allowed("GET", "browser://downloads/state.json", "", true, true, "https://example.com/"));
  CHECK(!allowed("GET", "browser://downloads.evil/state.json", "", true, true, downloads_url));
  CHECK(!allowed("GET", "browser://downloads/style.css?x", "", true, true, downloads_url));
  CHECK(classify_input(downloads_url).kind == InputKind::Url);
  CHECK(classify_input("browser://settings").text == settings_url);
  CHECK(classify_input(settings_url).kind == InputKind::Url);
  CHECK(settings_document("browser://settings/#tabs"));
  CHECK(classify_input("browser://settings/site-permissions#site=https%3A%2F%2Fexample.com").kind ==
        InputKind::Url);
  CHECK(!internal_page(settings_page::site_request));
  CHECK(!settings_page::allowed("POST", settings_page::set, settings_page::origin, true,
                                site_permissions_url));
  CHECK(classify_input("browser://userscripts").text == userscripts_url);
  CHECK(classify_input(userscripts_url).kind == InputKind::Url);
  CHECK(!internal_page("browser://userscripts/extra"));
  CHECK(classify_input("View-Source:https://example.com/").text == "view-source:https://example.com/");
  CHECK(view_source_url("view-source:https://example.com/"));
  CHECK(local_pdf_url("file:///C:/Feather%20%231.PDF#page=2"));
  CHECK(local_document_url("file:///C:/Feather%20%231.HTML"));
  CHECK(!local_document_url("file:///C:/Feather.exe"));
  CHECK(!local_pdf_url("file:///C:/Feather.htm"));
  CHECK(!local_pdf_url("file://server/share/report.pdf"));
  CHECK(!local_pdf_url("file:///C:/report.html#.pdf"));
  CHECK(classify_input("file:///C:/private.pdf").kind == InputKind::Invalid);
  CHECK(!web_url("view-source:https://example.com/"));
  for (const auto* source : {"view-source:file:///C:/test", "view-source:javascript:alert(1)",
                             "view-source:view-source:https://example.com/",
                             "view-source:https://user:pass@example.com/"})
    CHECK(classify_input(source).kind == InputKind::Invalid);
  CHECK(settings_page::allowed("GET", settings_page::state, "", true, settings_url));
  CHECK(settings_page::allowed("POST", settings_page::add, settings_page::origin, true,
                               settings_url));
  CHECK(settings_page::allowed("POST", settings_page::allow, settings_page::origin, true,
                               settings_url));
  CHECK(!settings_page::allowed("POST", settings_page::allow, settings_page::origin, true,
                                downloads_url));
  CHECK(!settings_page::allowed("GET", settings_page::allow, settings_page::origin, true,
                                settings_url));
  CHECK(!settings_page::allowed("POST", settings_page::add, "https://example.com", true,
                                settings_url));
  CHECK(!settings_page::allowed("GET", settings_page::state, "", true, downloads_url));
  CHECK(!settings_page::allowed("GET", settings_page::state, "", false, settings_url));
  for (const auto* input : {"browser://settings.evil/", "browser://settings/state.json",
                            "browser://downloads.evil/",
                            "browser://downloads:80/", "browser://downloads/state.json"})
    CHECK(classify_input(input).kind == InputKind::Invalid);
  for (const auto* input : {"google.com", "localhost:3000", "192.168.0.1", "https://example.com",
                            "example.com/path?q=a%20b", "https://예시.한국/경로", "[::1]:8770/"})
    CHECK(classify_input(input).kind == InputKind::Url);
  for (const auto* input : {"hello world", "브라우저 만들기", "singleword"})
    CHECK(classify_input(input).kind == InputKind::Search);
  for (const auto* input : {"", " \t ", "javascript:alert(1)", "file:///c:/test", "https://",
                            "http:broken", "a\\b", "https://user:pass@host/"})
    CHECK(classify_input(input).kind == InputKind::Invalid);
  CHECK(classify_input(std::string("a\0b", 3)).kind == InputKind::Invalid);
  CHECK(classify_input("first line\nsecond line").kind == InputKind::Invalid);
  CHECK(classify_input("\r\n https://example.com/ \r\n").text == "https://example.com/");
  SearchProvider provider{"fixture", "http://127.0.0.1/search?q={searchTerms}", ""};
  CHECK(search_url(provider, "a &#+?") == "http://127.0.0.1/search?q=a%20%26%23%2B%3F");
  CHECK(search_url(provider, "한글") == "http://127.0.0.1/search?q=%ED%95%9C%EA%B8%80");
  bool invalid = false;
  try {
    search_url({"bad", "https://{searchTerms}.example/", ""}, "query");
  } catch (const std::invalid_argument&) {
    invalid = true;
  }
  CHECK(invalid);
  NavigationAttribution attribution;
  attribution.request("http://test/one", false);
  attribution.request("http://test/one", false);  // Completed Reload remains attributable.
  CHECK(!attribution.uncertain("http://test/one"));
  attribution.request("http://test/one", true);
  CHECK(attribution.uncertain("http://test/one"));
  attribution.request("http://test/two", true);
  CHECK(!attribution.uncertain("http://test/two"));
  CHECK(attribution.uncertain("http://test/one"));  // Late error cannot be relabelled.
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage, provider);
  applied(service, CreateProfile{"navigation"});
  applied(service,
          CreateWorkspace{service.snapshot().profiles.begin()->first, "http://127.0.0.1/one"});
  const auto w = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{w, service.snapshot().workspaces.at(w).restore_generation});
  engine.drain(service);
  const auto id = service.snapshot().workspaces.at(w).active_tab;
  const auto gen = service.snapshot().tabs.at(id).runtime.generation;
  CHECK(service.command(GoBack{id, gen}).status == ResultStatus::Rejected);
  CHECK(service.command(Navigate{id, gen + 1, "https://example.com"}).status ==
        ResultStatus::Rejected);
  applied(service, NavigateInput{id, gen, "브라우저 만들기"});
  CHECK(engine.requests.back().url == search_url(provider, "브라우저 만들기"));
  CHECK(service.snapshot().tabs.at(id).url == "http://127.0.0.1/one");
  CHECK(!service.snapshot().tabs.at(id).runtime.document_confirmed);
  EngineEvent observed{EngineEventKind::Navigation, id,           gen,
                       "http://127.0.0.1/final",    "Redirected", {}};
  observed.navigation_request = 1;
  observed.navigation_sequence = 1;
  observed.committed = true;
  observed.loading = true;
  observed.audible = true;
  observed.can_go_back = true;
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(id).url == observed.url);
  CHECK(service.snapshot().tabs.at(id).runtime.document_confirmed);
  CHECK(service.snapshot().tabs.at(id).runtime.audible);
  CHECK(service.engine_event(observed).status == ResultStatus::Stale);
  // An address commit needs neither a new document generation nor a load-end event.
  const auto requests_before_fragment = engine.requests.size();
  observed.url += "#section";
  observed.navigation_sequence = 2;
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(id).url == observed.url);
  CHECK(service.snapshot().tabs.at(id).runtime.generation == gen);
  CHECK(service.snapshot().tabs.at(id).runtime.loading);
  CHECK(engine.requests.size() == requests_before_fragment);
  service.save().get();
  CHECK(storage.load().get().tabs.at(id).url == observed.url);
  observed.url = "http://127.0.0.1/final";
  observed.navigation_sequence = 3;
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  applied(service, Reload{id, gen});
  CHECK(engine.requests.back().action == EngineAction::Reload);
  observed.navigation_sequence = 4;
  CHECK(service.engine_event(observed).status == ResultStatus::Stale);
  observed.navigation_request = 2;
  observed.committed = false;
  observed.navigation_error = -105;
  observed.loading = false;
  observed.url = "http://127.0.0.1/failed";
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(id).url == "http://127.0.0.1/final");
  CHECK(service.snapshot().tabs.at(id).runtime.navigation_error == -105);
  observed.navigation_sequence = 5;
  observed.navigation_uncertain = true;
  observed.committed = true;
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(id).url == "http://127.0.0.1/final");
  CHECK(service.snapshot().tabs.at(id).runtime.navigation_error == 0);
  CHECK(service.snapshot().tabs.at(id).runtime.navigation_uncertain);
  observed.navigation_uncertain = false;
  observed.committed = false;
  applied(service, GoBack{id, gen});
  CHECK(engine.requests.back().action == EngineAction::GoBack);
  observed.navigation_request = 3;
  observed.navigation_sequence = 6;
  observed.can_go_forward = true;
  observed.navigation_error = 0;
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  applied(service, GoForward{id, gen});
  CHECK(engine.requests.back().action == EngineAction::GoForward);
  applied(service, StopLoading{id, gen});
  CHECK(engine.requests.back().action == EngineAction::StopLoading);
  service.save().get();
  const auto saved = storage.load().get();
  CHECK(saved.tabs.at(id).url == "http://127.0.0.1/final");
  CHECK(saved.tabs.at(id).title == "Redirected");
  CHECK(saved.tabs.at(id).runtime.navigation_request == 0);
  sqlite3* raw = nullptr;
  CHECK(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
  CHECK(sqlite3_exec(raw,
                     "CREATE TRIGGER fail_nav BEFORE INSERT ON tabs BEGIN SELECT "
                     "RAISE(ABORT,'synthetic navigation save failure'); END",
                     nullptr, nullptr, nullptr) == SQLITE_OK);
  observed.navigation_request = service.snapshot().tabs.at(id).runtime.navigation_request;
  observed.navigation_sequence = 7;
  observed.committed = true;
  observed.url = "http://127.0.0.1/after";
  observed.title = "After";
  CHECK(service.engine_event(observed).status == ResultStatus::Applied);
  bool failed_save = false;
  try {
    service.save().get();
  } catch (const std::exception&) {
    failed_save = true;
  }
  CHECK(failed_save);
  CHECK(storage.load().get().tabs.at(id).url == saved.tabs.at(id).url);
  CHECK(storage.load().get().tabs.at(id).title == saved.tabs.at(id).title);
  CHECK(sqlite3_exec(raw, "DROP TRIGGER fail_nav", nullptr, nullptr, nullptr) == SQLITE_OK);
  CHECK(sqlite3_close(raw) == SQLITE_OK);
  service.save().get();
  CHECK(storage.load().get().tabs.at(id).url == observed.url);
  CHECK(storage.load().get().tabs.at(id).title == observed.title);
  applied(service, NewTab{w, "http://127.0.0.1/two", true});
  engine.drain(service);
  CHECK(service.snapshot().tabs.at(id).runtime.state == RuntimeState::LiveHidden);
  const auto foreground = service.snapshot().workspaces.at(w).active_tab;
  const auto requests_before_reload = engine.requests.size();
  applied(service, Reload{id, gen});
  CHECK(engine.requests.size() == requests_before_reload + 1);
  CHECK(engine.requests.back().action == EngineAction::Reload);
  CHECK(engine.requests.back().tab == id && engine.requests.back().generation == gen);
  CHECK(service.snapshot().workspaces.at(w).active_tab == foreground);
  CHECK(service.snapshot().tabs.at(id).runtime.state == RuntimeState::LiveHidden);
  CHECK(service.snapshot().tabs.at(id).url == observed.url);
  applied(service, Navigate{id, gen, "https://example.com/background"});
  CHECK(engine.requests.back().tab == id);
  CHECK(service.snapshot().workspaces.at(w).active_tab != id);
  applied(service, CloseTab{id});
  CHECK(service.command(Reload{id, gen}).status == ResultStatus::Rejected);
  engine.callbacks.clear();
  CHECK(service.engine_event({EngineEventKind::Crashed, id, gen, {}, {}, {}}).status ==
        ResultStatus::Applied);
  CHECK(service.engine_event(observed).status == ResultStatus::Stale);
  CHECK(service.command(Navigate{id, gen, "https://example.com"}).status == ResultStatus::Rejected);
  std::int64_t sequence = 0;
  while (auto event = service.take_event())
    CHECK(event->sequence == ++sequence);
}
void cancellation(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"close-test"});
  applied(service,
          CreateWorkspace{service.snapshot().profiles.begin()->first, "http://127.0.0.1/"});
  const auto wid = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{wid, service.snapshot().workspaces.at(wid).restore_generation});
  engine.drain(service);
  const auto tab = service.snapshot().workspaces.at(wid).active_tab;
  const auto before = service.snapshot();
  auto first_save = service.save();
  auto second_save = service.save();
  CHECK(first_save.get() == before.revision);
  CHECK(second_save.get() == before.revision);
  CHECK(service.command(SuspendWorkspace{wid}).status == ResultStatus::Rejected);
  CHECK(service.snapshot().revision == before.revision);
  applied(service, CloseTab{tab});
  const auto request = engine.requests.back();
  CHECK(request.action == EngineAction::RequestClose && request.close_request > 0);
  CHECK(service.snapshot().revision == before.revision && service.pending_closes() == 1);
  CHECK(service.snapshot().tabs.at(tab).runtime.generation == request.generation);
  const auto count = engine.requests.size();
  applied(service, CloseTab{tab});
  CHECK(engine.requests.size() == count);
  CHECK(service.save().get() == before.revision);
  CHECK(storage.load().get().tabs.count(tab));
  auto cancel = EngineEvent{
      EngineEventKind::CloseCancelled, tab, request.generation, {}, {}, {}, false, false,
      request.close_request + 1};
  CHECK(service.engine_event(cancel).status == ResultStatus::Stale);
  CHECK(service.pending_closes() == 1);
  cancel.close_request = request.close_request;
  CHECK(service.engine_event(cancel).status == ResultStatus::Cancelled);
  CHECK(service.pending_closes() == 0 && service.snapshot().revision == before.revision);
  CHECK(service.snapshot().workspaces.at(wid).state == WorkspaceState::Active);
  CHECK(service.snapshot().workspaces.at(wid).tabs == before.workspaces.at(wid).tabs);
  CHECK(service.reopen_tab(wid).status == ResultStatus::Rejected);
  CHECK(service.engine_event(cancel).status == ResultStatus::Stale);
  engine.callbacks.clear();  // The cancelled request never actually closed a Browser.
  applied(service, CloseTab{tab});
  CHECK(service
            .engine_event({EngineEventKind::CloseFailed,
                           tab,
                           request.generation,
                           {},
                           {},
                           {},
                           false,
                           false,
                           engine.requests.back().close_request})
            .status == ResultStatus::Rejected);
  CHECK(service.pending_closes() == 0 && service.snapshot().revision == before.revision);
  engine.callbacks.clear();
  applied(service, CloseTab{tab});
  CHECK(engine.requests.back().close_request > request.close_request);
  CHECK(service
            .engine_event({EngineEventKind::Closed,
                           tab,
                           request.generation,
                           {},
                           {},
                           {},
                           false,
                           false,
                           request.close_request})
            .status == ResultStatus::Stale);
  CHECK(service.snapshot().tabs.count(tab));
  engine.drain(service);
  CHECK(service.snapshot().tabs.empty() && service.snapshot().workspaces.empty());
  CHECK(service.save().get() == service.snapshot().revision);
  CHECK(storage.load().get().tabs.empty());
}
void reopen_closed_tabs(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"reopen"});
  const auto profile = service.snapshot().profiles.begin()->first;
  applied(service, CreateWorkspace{profile, "http://127.0.0.1/keep"});
  const auto workspace = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{workspace, 1});
  engine.drain(service);
  applied(service, CreateProfile{"isolated"});
  applied(service,
          CreateWorkspace{service.snapshot().profiles.rbegin()->first, "http://127.0.0.1/other"});
  const auto other = service.snapshot().workspaces.rbegin()->first;
  applied(service, WorkspaceReady{other, 1});
  engine.drain(service);
  for (bool live : {false, true}) {
    applied(service,
            NewTab{workspace, live ? "http://127.0.0.1/live" : "http://127.0.0.1/dormant", live});
    const auto tab = service.snapshot().tabs.rbegin()->first;
    engine.drain(service);
    applied(service, CloseTab{tab});
    if (live)
      CHECK(service.reopen_tab(workspace).status == ResultStatus::Rejected);
    engine.drain(service);
    CHECK(!service.snapshot().tabs.count(tab));
  }
  CHECK(service.reopen_tab(other).status == ResultStatus::Rejected);
  for (const auto url : {"http://127.0.0.1/live", "http://127.0.0.1/dormant"}) {
    CHECK(service.reopen_tab(workspace).status == ResultStatus::Applied);
    engine.drain(service);
    const auto state = service.snapshot();
    CHECK(state.tabs.at(state.workspaces.at(workspace).active_tab).url == url);
  }
  CHECK(service.reopen_tab(workspace).status == ResultStatus::Rejected);
}
void close_download_tab(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"download-test"});
  const std::string source = "https://example.invalid/downloads";
  applied(service, CreateWorkspace{service.snapshot().profiles.begin()->first, source});
  const auto window = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{window, 1});
  engine.drain(service);
  const auto tab = service.snapshot().workspaces.at(window).active_tab;

  applied(service, CloseTab{tab});
  auto closed = engine.callbacks.front();
  engine.callbacks.pop_front();
  CHECK(engine.requests.back().keep_downloads);
  closed.download_retained = true;
  CHECK(service.engine_event(closed).status == ResultStatus::Applied);
  engine.drain(service);
  const auto snapshot = service.snapshot();
  CHECK(snapshot.tabs.size() == 1 && !snapshot.tabs.count(tab));
  CHECK(snapshot.workspaces.size() == 1 && snapshot.workspaces.count(window));
  CHECK(snapshot.tabs.at(snapshot.workspaces.at(window).active_tab).url == newtab_url);
  CHECK(service.pending_closes() == 0);
  CHECK(service.engine_event(closed).status == ResultStatus::Stale);
  CHECK(service.reopen_tab(window).status == ResultStatus::Applied);
  engine.drain(service);
  const auto reopened = service.snapshot();
  CHECK(reopened.tabs.at(reopened.workspaces.at(window).active_tab).url == source);
}
void close_presentation(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"close-presentation"});
  applied(service,
          CreateWorkspace{service.snapshot().profiles.begin()->first, "http://127.0.0.1/one"});
  const auto wid = service.snapshot().workspaces.begin()->first;
  const auto first = service.snapshot().workspaces.at(wid).active_tab;
  applied(service, WorkspaceReady{wid, service.snapshot().workspaces.at(wid).restore_generation});
  engine.drain(service);
  applied(service, NewTab{wid, "http://127.0.0.1/two", true});
  const auto second = service.snapshot().workspaces.at(wid).active_tab;
  engine.drain(service);
  const auto generation = service.snapshot().tabs.at(first).runtime.generation;
  applied(service, CloseTab{second});
  auto veto = engine.callbacks.front();
  engine.callbacks.clear();
  veto.kind = EngineEventKind::CloseCancelled;
  CHECK(service.engine_event(veto).status == ResultStatus::Cancelled);
  CHECK(service.snapshot().workspaces.at(wid).active_tab == second);
  CHECK(service.snapshot().tabs.size() == 2 && service.pending_closes() == 0);

  applied(service, CloseTab{second});
  const auto requests = engine.requests.size();
  // After native approval, presentation can select the live successor before Closed.
  applied(service, SelectTab{first, 1});
  CHECK(service.pending_closes() == 1 && service.snapshot().tabs.count(second));
  CHECK(service.snapshot().workspaces.at(wid).active_tab == first);
  CHECK(service.snapshot().tabs.at(first).runtime.generation == generation);
  CHECK(std::none_of(engine.requests.begin() + requests, engine.requests.end(),
                     [](const auto& r) { return r.action == EngineAction::Create; }));
  engine.drain(service);
  CHECK(service.pending_closes() == 0 && service.snapshot().tabs.size() == 1);
  CHECK(service.snapshot().workspaces.at(wid).active_tab == first);
  CHECK(service.snapshot().tabs.at(first).runtime.generation == generation);
  CHECK(service.save().get() == service.snapshot().revision);
}
void races(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"races"});
  applied(service,
          CreateWorkspace{service.snapshot().profiles.begin()->first, "http://127.0.0.1/one"});
  const auto wid = service.snapshot().workspaces.begin()->first;
  const auto first = service.snapshot().workspaces.at(wid).active_tab;
  applied(service, WorkspaceReady{wid, service.snapshot().workspaces.at(wid).restore_generation});
  engine.drain(service);
  applied(service, NewTab{wid, "http://127.0.0.1/two", true});
  const auto second = service.snapshot().workspaces.at(wid).active_tab;
  engine.drain(service);
  const auto before = service.snapshot();
  CHECK(service.command(BeginShutdown{}).status == ResultStatus::Rejected);
  CHECK(service.command(DiscardTab{first}).status == ResultStatus::Rejected);
  CHECK(service.snapshot().revision == before.revision && service.pending_closes() == 0);
  applied(service, CloseTab{second});
  const auto request = engine.requests.back();
  applied(service, SelectTab{first, 1});
  CHECK(service.snapshot().tabs.at(second).runtime.state == RuntimeState::LiveHidden);
  CHECK(service.save().get() == service.snapshot().revision);
  CHECK(storage.load().get().tabs.size() == 2);
  CHECK(service.command(NewTab{wid, "http://127.0.0.1/late", true}).status ==
        ResultStatus::Rejected);
  CHECK(service.command(FinalizeClose{second, request.generation, true}).status ==
        ResultStatus::Rejected);
  CHECK(service
            .engine_event(
                {EngineEventKind::Crashed, second, request.generation, {}, {}, {}, false, false})
            .status == ResultStatus::Applied);
  CHECK(service.pending_closes() == 0 && service.snapshot().tabs.count(second));
  CHECK(service.snapshot().tabs.at(second).runtime.state == RuntimeState::Discarded);
  // Old close/cancel after a crash cannot delete or recreate the surviving logical Tab.
  engine.drain(service);
  CHECK(service.snapshot().tabs.count(second));
  CHECK(service
            .engine_event({EngineEventKind::CloseCancelled,
                           second,
                           request.generation,
                           {},
                           {},
                           {},
                           false,
                           false,
                           request.close_request})
            .status == ResultStatus::Stale);
  applied(service, SelectTab{second, 2});
  engine.drain(service);
  CHECK(service.snapshot().tabs.at(second).runtime.generation > request.generation);
  applied(service, CloseTab{second});
  engine.drain(service);
  applied(service, BeginShutdown{});
  const auto shutdown_request = engine.requests.back();
  engine.callbacks.clear();
  CHECK(service
            .engine_event({EngineEventKind::CloseCancelled,
                           first,
                           shutdown_request.generation,
                           {},
                           {},
                           {},
                           false,
                           false,
                           shutdown_request.close_request})
            .status == ResultStatus::Cancelled);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Running);
  CHECK(service.snapshot().workspaces.at(wid).state == WorkspaceState::Active);
  CHECK(service.snapshot().tabs.at(first).runtime.state == RuntimeState::LiveVisible);
  applied(service, BeginShutdown{});
  engine.drain(service);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Stopped);
  CHECK(service.save().get() == service.snapshot().revision);
  CHECK(storage.load().get().tabs.count(first));
}
void test(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service(storage.load().get(), engine, storage);
  applied(service, CreateProfile{"bridge-synthetic"});
  const auto profile = service.snapshot().profiles.begin()->first;
  applied(service, CreateWorkspace{profile, "http://127.0.0.1/one"});
  const auto workspace = service.snapshot().workspaces.begin()->first;
  const auto first = service.snapshot().workspaces.at(workspace).active_tab;
  applied(service, WorkspaceReady{workspace,
                                  service.snapshot().workspaces.at(workspace).restore_generation});
  // A native callback queues a value: neither adapter nor queue changes Domain.
  CHECK(service.snapshot().tabs.at(first).runtime.state == RuntimeState::Creating);
  engine.drain(service);
  const auto generation = service.snapshot().tabs.at(first).runtime.generation;
  applied(service, NewTab{workspace, "http://127.0.0.1/two", true});
  const auto second = service.snapshot().workspaces.at(workspace).active_tab;
  // Close a new tab before its queued creation callback; no leaked retired runtime.
  applied(service, CloseTab{second});
  engine.drain(service);
  CHECK(service.snapshot().retired_runtimes.empty());
  CHECK(service.snapshot().tabs.at(first).runtime.generation == generation);
  CHECK(service.snapshot().tabs.at(first).runtime.state == RuntimeState::LiveVisible);
  engine.fail = true;
  applied(service, NewTab{workspace, "http://127.0.0.1/failure", true});
  const auto failed = service.snapshot().workspaces.at(workspace).active_tab;
  const auto failed_generation = service.snapshot().tabs.at(failed).runtime.generation;
  engine.drain(service);
  CHECK(service.snapshot().tabs.at(failed).runtime.state == RuntimeState::Discarded);
  applied(service, SelectTab{failed, 1});
  engine.drain(service);
  CHECK(service
            .engine_event(
                {EngineEventKind::Created, failed, failed_generation, {}, {}, {}, false, false})
            .status == ResultStatus::Stale);
  const auto crashed_generation = service.snapshot().tabs.at(failed).runtime.generation;
  CHECK(service
            .engine_event(
                {EngineEventKind::Crashed, failed, crashed_generation, {}, {}, {}, false, false})
            .status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(failed).runtime.state == RuntimeState::Discarded);
  applied(service, SelectTab{failed, 2});
  engine.drain(service);
  CHECK(service
            .engine_event({EngineEventKind::Metadata,
                           failed,
                           crashed_generation,
                           "http://127.0.0.1/stale",
                           {},
                           {},
                           false,
                           false})
            .status == ResultStatus::Stale);
  const auto before = service.snapshot();
  CHECK(service.command(MoveTab{first, workspace, 0}).status == ResultStatus::Rejected);
  CHECK(service.command(CreateSplit{first, TabId{999999}, Orientation::Horizontal, 0.5}).status ==
        ResultStatus::Rejected);
  CHECK(service.snapshot().revision == before.revision);
  applied(service, SetMuted{failed, true});
  CHECK(engine.requests.back().action == EngineAction::SetMuted && engine.requests.back().muted);
  const auto reorder_before = service.snapshot();
  const auto request_count = engine.requests.size();
  applied(service, SetTabMode{workspace, TabMode::Vertical});
  CHECK(engine.requests.size() == request_count);
  CHECK(service.snapshot().workspaces.at(workspace).tabs ==
        reorder_before.workspaces.at(workspace).tabs);
  applied(service, SetTabMode{workspace, TabMode::Horizontal});
  CHECK(engine.requests.size() == request_count);
  applied(service, SetTabMode{workspace, TabMode::Vertical});
  applied(service, ReorderTab{failed, 0});
  CHECK(engine.requests.size() == request_count);
  CHECK(service.snapshot().workspaces.at(workspace).active_tab ==
        reorder_before.workspaces.at(workspace).active_tab);
  for (const auto& [id, tab] : reorder_before.tabs) {
    CHECK(service.snapshot().tabs.at(id).runtime.generation == tab.runtime.generation);
  }
  applied(service, SetWindowState{workspace, {123, 77, 1111, 777}, true});
  CHECK(service.save().get() == service.snapshot().revision);
  auto saved = storage.load().get();
  CHECK(saved.workspaces.at(workspace).tabs.front() == failed);
  CHECK(saved.workspaces.at(workspace).active_tab == failed);
  CHECK(saved.tabs.at(failed).muted);
  CHECK(saved.tabs.at(failed).runtime.state == RuntimeState::Dormant);
  CHECK(saved.workspaces.at(workspace).bounds.width == 1111);
  CHECK(saved.workspaces.at(workspace).tab_mode == TabMode::Vertical);
  // Failure on the storage worker must be observable and roll back the whole save.
  sqlite3* raw = nullptr;
  CHECK(sqlite3_open(path.string().c_str(), &raw) == SQLITE_OK);
  CHECK(sqlite3_exec(raw,
                     "CREATE TRIGGER fail_save BEFORE INSERT ON tabs BEGIN SELECT "
                     "RAISE(ABORT,'synthetic save failure'); END",
                     nullptr, nullptr, nullptr) == SQLITE_OK);
  applied(service, SetPinned{first, true});
  bool failed_save = false;
  try {
    service.save().get();
  } catch (const std::exception&) {
    failed_save = true;
  }
  CHECK(failed_save);
  CHECK(!storage.load().get().tabs.at(first).pinned);
  CHECK(sqlite3_exec(raw, "DROP TRIGGER fail_save", nullptr, nullptr, nullptr) == SQLITE_OK);
  CHECK(sqlite3_close(raw) == SQLITE_OK);
  CHECK(service.command(BeginShutdown{}).status == ResultStatus::Rejected);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Running);
  applied(service, CloseTab{failed});
  engine.drain(service);
  applied(service, BeginShutdown{});
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Running);
  CHECK(service.pending_closes() == 1);
  CHECK(service.command(NewTab{workspace, "http://127.0.0.1/late", true}).status ==
        ResultStatus::Rejected);
  engine.drain(service);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Stopped);
  CHECK(service.save().get() == service.snapshot().revision);
  std::int64_t sequence = 0;
  while (auto event = service.take_event())
    CHECK(event->sequence == ++sequence);
  CHECK(sequence > 20);
  Engine restored_engine;
  RuntimeService restored(storage.load().get(), restored_engine, storage);
  CHECK(restored_engine.requests.empty());
  applied(restored, RestoreWorkspace{workspace});
  applied(
      restored,
      WorkspaceReady{workspace, restored.snapshot().workspaces.at(workspace).restore_generation});
  CHECK(restored_engine.requests.size() == 1);
  CHECK(restored_engine.requests.front().url == saved.tabs.at(first).url);
  restored_engine.drain(restored);
  CHECK(restored.snapshot().tabs.at(first).runtime.state == RuntimeState::LiveVisible);
  applied(restored, CloseTab{first});
  restored_engine.drain(restored);
  CHECK(restored.snapshot().workspaces.empty());
  CHECK(restored.save().get() == restored.snapshot().revision);
  CHECK(storage.load().get().tabs.empty());
}
void sequential_close(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"dogfood-test"});
  const auto profile = service.snapshot().profiles.begin()->first;
  applied(service, CreateWorkspace{profile, "about:blank"});
  const auto wid = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{wid, service.snapshot().workspaces.at(wid).restore_generation});
  engine.drain(service);
  const auto first = service.snapshot().workspaces.at(wid).active_tab;
  applied(service, NewTab{wid, "https://example.com/second", true});
  engine.drain(service);
  const auto second = service.snapshot().workspaces.at(wid).active_tab;
  const auto order = service.snapshot().workspaces.at(wid).tabs;
  applied(service, CreateSplit{first, second, Orientation::Horizontal, .37});
  CHECK(service.command(BeginShutdown{}).status == ResultStatus::Rejected);
  applied(service, SequentialShutdown{});
  CHECK(engine.requests.back().tab == first);
  CHECK(service.command(NewTab{wid, "https://example.com/rejected", true}).status ==
        ResultStatus::Rejected);
  auto approved = engine.callbacks.front();
  engine.callbacks.pop_front();
  CHECK(service.engine_event(approved).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(first).runtime.state == RuntimeState::Dormant);
  CHECK(service.snapshot().tabs.at(first).runtime.closed_for_suspend);
  CHECK(engine.requests.back().tab == second);
  auto veto = engine.callbacks.front();
  engine.callbacks.clear();
  veto.kind = EngineEventKind::CloseCancelled;
  CHECK(service.engine_event(veto).status == ResultStatus::Cancelled);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Running);
  CHECK(service.snapshot().tabs.at(first).runtime.state == RuntimeState::Dormant);
  CHECK(service.snapshot().tabs.at(second).runtime.state == RuntimeState::LiveVisible);
  CHECK(service.snapshot().workspaces.at(wid).tabs == order);
  CHECK(service.snapshot().splits.size() == 1);
  CHECK(std::count_if(engine.requests.begin(), engine.requests.end(),
                      [](const auto& r) { return r.action == EngineAction::Create; }) == 2);
  applied(service, SelectTab{first, 10});
  engine.drain(service);
  CHECK(service.snapshot().tabs.at(first).runtime.state == RuntimeState::LiveVisible);
  applied(service, SequentialShutdown{});
  engine.drain(service);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Stopped);
  CHECK(service.snapshot().workspaces.at(wid).active_tab == first);
  service.save().get();
  const auto saved = storage.load().get();
  CHECK(saved.workspaces.at(wid).tabs == order && saved.tabs.size() == 2);
  CHECK(saved.workspaces.at(wid).state == WorkspaceState::Suspended);
  CHECK(saved.tabs.at(second).url == "https://example.com/second");
}
void internal_navigation(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"internal-navigation"});
  applied(service, CreateWorkspace{service.snapshot().profiles.begin()->first, downloads_url});
  const auto wid = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{wid, service.snapshot().workspaces.at(wid).restore_generation});
  engine.drain(service);
  const auto id = service.snapshot().workspaces.at(wid).active_tab;
  const auto gen = service.snapshot().tabs.at(id).runtime.generation;
  applied(service, NavigateInput{id, gen, downloads_url});
  CHECK(engine.requests.back().url == downloads_url);
  EngineEvent committed{EngineEventKind::Navigation, id, gen, downloads_url, "Downloads", {}};
  committed.navigation_request = service.snapshot().tabs.at(id).runtime.navigation_request;
  committed.navigation_sequence = 1;
  committed.committed = true;
  CHECK(service.engine_event(committed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(id).runtime.generation == gen);
  service.save().get();
  CHECK(storage.load().get().tabs.at(id).url == downloads_url);
  applied(service, NavigateInput{id, gen, "browser://newtab"});
  CHECK(engine.requests.back().url == newtab_url);
  committed.url = newtab_url;
  committed.navigation_request = service.snapshot().tabs.at(id).runtime.navigation_request;
  ++committed.navigation_sequence;
  CHECK(service.engine_event(committed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(id).runtime.generation == gen);
  service.save().get();
  CHECK(storage.load().get().tabs.at(id).url == newtab_url);
  applied(service, NavigateInput{id, gen, "browser://settings"});
  CHECK(engine.requests.back().url == settings_url);
  committed.url = settings_url;
  committed.navigation_request = service.snapshot().tabs.at(id).runtime.navigation_request;
  ++committed.navigation_sequence;
  CHECK(service.engine_event(committed).status == ResultStatus::Applied);
  service.save().get();
  CHECK(storage.load().get().tabs.at(id).url == settings_url);
  for (const auto* invalid : {"browser://settings/state.json", "browser://downloads/state.json",
                              "browser://newtab/state.json", "file:///secret"}) {
    CHECK(service.command(Navigate{id, gen, invalid}).status == ResultStatus::Rejected);
    committed.url = invalid;
    ++committed.navigation_sequence;
    CHECK(service.engine_event(committed).status == ResultStatus::Rejected);
  }
}
void script_close(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"script-close"});
  applied(service, CreateWorkspace{service.snapshot().profiles.begin()->first, "about:blank"});
  const auto wid = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{wid, service.snapshot().workspaces.at(wid).restore_generation});
  auto created = engine.callbacks.front();
  engine.callbacks.clear();
  created.browser_id = 71;
  CHECK(service.engine_event(created).status == ResultStatus::Applied);
  auto closed = created;
  closed.kind = EngineEventKind::Closed;
  closed.browser_id = 72;
  CHECK(service.engine_event(closed).status == ResultStatus::Stale);
  CHECK(service.snapshot().tabs.size() == 1);
  closed.browser_id = 71;
  CHECK(service.engine_event(closed).status == ResultStatus::Applied);
  CHECK(service.snapshot().tabs.empty());
  CHECK(service.engine_event(closed).status == ResultStatus::Stale);
}

void split_poc(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"split-poc"});
  applied(service, CreateWorkspace{service.snapshot().profiles.begin()->first, "https://test/a"});
  const auto w = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{w, service.snapshot().workspaces.at(w).restore_generation});
  engine.drain(service);
  const auto a = service.snapshot().workspaces.at(w).active_tab;
  applied(service, NewTab{w, "https://test/b", true});
  engine.drain(service);
  const auto b = service.snapshot().workspaces.at(w).active_tab;
  applied(service, NewTab{w, "https://test/c", true});
  engine.drain(service);
  const auto c = service.snapshot().workspaces.at(w).active_tab;
  const auto gen_a = service.snapshot().tabs.at(a).runtime.generation;
  const auto gen_b = service.snapshot().tabs.at(b).runtime.generation;
  applied(service, SelectTab{a, 1});
  engine.requests.clear();
  CHECK(service.command(CreateSplit{a, b, Orientation::Vertical, 0.5}).status ==
        ResultStatus::Rejected);
  applied(service, CreateSplit{a, b, Orientation::Horizontal, 0.5});
  const auto split = service.snapshot().splits.begin()->first;
  auto visible = [&](TabId tab) {
    return service.snapshot().tabs.at(tab).runtime.state == RuntimeState::LiveVisible;
  };
  CHECK(visible(a) && visible(b) && !visible(c));
  const auto stable_revision = service.snapshot().revision;
  EngineEvent focus{EngineEventKind::ContentFocused, b, gen_b};
  focus.browser_id = 1000 + static_cast<int>(b.value);
  focus.focus_time = 123;
  ++focus.generation;
  CHECK(service.engine_event(focus).status == ResultStatus::Stale);
  --focus.generation;
  ++focus.browser_id;
  CHECK(service.engine_event(focus).status == ResultStatus::Stale);
  --focus.browser_id;
  CHECK(service.snapshot().revision == stable_revision);
  CHECK(service.engine_event(focus).status == ResultStatus::Applied);
  CHECK(service.snapshot().splits.at(split).active_tab == b);
  CHECK(service.snapshot().tabs.at(b).last_active_time == 123);
  CHECK(service.engine_event(focus).status == ResultStatus::Stale);
  applied(service, SwapSplitPanes{split});
  CHECK(service.snapshot().splits.at(split).first_tab == b);
  CHECK(service.snapshot().splits.at(split).active_tab == b);
  applied(service, SwapSplitPanes{split});
  CHECK(service.command(CreateSplit{a, c, Orientation::Horizontal, 0.5}).status ==
        ResultStatus::Rejected);
  CHECK(service.command(FocusSplitPane{split, c, 1}).status == ResultStatus::Rejected);
  applied(service, SelectTab{b, 2});
  CHECK(visible(a) && visible(b) && service.snapshot().splits.at(split).active_tab == b);
  applied(service, ResizeSplit{split, 0.3});
  CHECK(service.snapshot().splits.at(split).ratio == 0.3);
  CHECK(service.command(ResizeSplit{split, 0.0}).status == ResultStatus::Rejected);
  applied(service, SelectTab{c, 3});
  CHECK(!visible(a) && !visible(b) && visible(c));
  CHECK(service.engine_event(focus).status == ResultStatus::Stale);
  CHECK(service.command(FocusSplitPane{split, a, 1}).status == ResultStatus::Rejected);
  applied(service, SelectTab{b, 4});
  CHECK(visible(a) && visible(b) && !visible(c));
  applied(service, RemoveSplit{split});
  CHECK(!visible(a) && visible(b) && service.snapshot().tabs.size() == 3);
  CHECK(service.snapshot().tabs.at(a).runtime.generation == gen_a);
  CHECK(service.snapshot().tabs.at(b).runtime.generation == gen_b);
  CHECK(std::none_of(engine.requests.begin(), engine.requests.end(), [](const auto& r) {
    return r.action == EngineAction::Create || r.action == EngineAction::Navigate ||
           r.action == EngineAction::Close;
  }));
  CHECK(service.command(MoveTab{a, w, 0}).status == ResultStatus::Rejected);
  applied(service, CreateSplit{a, b, Orientation::Horizontal, 0.5});
  const auto before_close = service.snapshot();
  applied(service, CloseTab{a});
  auto veto = engine.callbacks.front();
  engine.callbacks.clear();
  veto.kind = EngineEventKind::CloseCancelled;
  CHECK(service.engine_event(veto).status == ResultStatus::Cancelled);
  CHECK(service.snapshot().revision == before_close.revision);
  CHECK(service.snapshot().splits.size() == 1 && visible(a) && visible(b));
  CHECK(service.save().get() == service.snapshot().revision);
  const auto restored = storage.load().get();
  CHECK(restored.splits.at(before_close.splits.begin()->first).active_tab == b);
  CHECK(restored.tabs.at(a).runtime.state == RuntimeState::Dormant);
  applied(service, CloseTab{a});
  engine.drain(service);
  CHECK(!service.snapshot().tabs.count(a) && service.snapshot().splits.empty());
  CHECK(visible(b) && service.snapshot().tabs.at(b).runtime.generation == gen_b);
}
void live_transfer(const std::filesystem::path& path) {
  AsyncStorage storage(path);
  Engine engine;
  RuntimeService service({}, engine, storage);
  applied(service, CreateProfile{"transfer"});
  const auto profile = service.snapshot().profiles.begin()->first;
  applied(service, CreateWorkspace{profile, "https://example.invalid/a"});
  const auto source = service.snapshot().workspaces.begin()->first;
  applied(service, WorkspaceReady{source, 1});
  engine.drain(service);
  const auto tab = service.snapshot().workspaces.at(source).active_tab;
  applied(service, CreateWorkspace{profile, "https://example.invalid/b"});
  const auto destination = service.snapshot().workspaces.rbegin()->first;
  applied(service, WorkspaceReady{destination, 1});
  engine.drain(service);
  const auto before = service.snapshot();
  const auto count = engine.requests.size();
  CHECK(service.prepare_move({tab, destination, 0}).status == ResultStatus::Applied);
  CHECK(service.commit_move(before.revision).status == ResultStatus::Rejected);
  CHECK(service.snapshot().revision == before.revision);
  CHECK(service.move_candidate().tabs.at(tab).workspace == destination);
  CHECK(service.retarget_move({tab, {}, 0, Rect{100, 80, 1000, 750}}).status ==
        ResultStatus::Applied);
  CHECK(service.snapshot().tabs.at(tab).workspace == source);
  CHECK(service.move_candidate().tabs.at(tab).workspace != destination);
  CHECK(service.retarget_move({tab, destination, 0}).status == ResultStatus::Applied);
  CHECK(service.retarget_move({tab, WorkspaceId{99999}, 0}).status == ResultStatus::Rejected);
  CHECK(service.move_candidate().tabs.at(tab).workspace == destination);
  CHECK(service.command(CloseTab{tab}).status == ResultStatus::Rejected);
  CHECK(service.prepare_move({tab, destination, 0}).status == ResultStatus::Rejected);
  service.cancel_move();
  CHECK(service.snapshot().tabs.at(tab).workspace == source);
  CHECK(engine.requests.size() == count);
  CHECK(service.prepare_move({tab, destination, 0}).status == ResultStatus::Applied);
  CHECK(storage.save(service.move_candidate()).get() == before.revision + 1);
  CHECK(service.commit_move(before.revision + 1).status == ResultStatus::Applied);
  CHECK(service.commit_move(before.revision + 1).status == ResultStatus::Rejected);
  CHECK(!service.snapshot().workspaces.count(source));
  CHECK(service.snapshot().tabs.at(tab).runtime.generation ==
        before.tabs.at(tab).runtime.generation);
  for (std::size_t i = count; i < engine.requests.size(); ++i)
    CHECK(engine.requests[i].action != EngineAction::Create &&
          engine.requests[i].action != EngineAction::Close &&
          engine.requests[i].action != EngineAction::RequestClose &&
          engine.requests[i].action != EngineAction::Reload);
  CHECK(storage.load().get().workspaces.at(destination).tabs.front() == tab);
  CHECK(service.prepare_move({tab, {}, 0, Rect{100, 80, 1000, 750}}).status ==
        ResultStatus::Applied);
  const auto new_workspace = service.move_candidate().tabs.at(tab).workspace;
  CHECK(new_workspace != destination);
  service.cancel_move();
  CHECK(!service.snapshot().workspaces.count(new_workspace));
  applied(service, NewTab{destination, "https://example.invalid/dormant", false});
  const auto dormant = service.snapshot().tabs.rbegin()->first;
  const auto destination_active = service.snapshot().workspaces.at(destination).active_tab;
  CHECK(service.prepare_move({dormant, {}, 0, Rect{100, 80, 1000, 750}}).status ==
        ResultStatus::Applied);
  const auto detached = service.move_candidate().tabs.at(dormant).workspace;
  service.cancel_move();
  CHECK(!service.snapshot().workspaces.count(detached));
  CHECK(service.snapshot().workspaces.at(destination).active_tab == destination_active);
  applied(service, CreateWorkspace{profile, "https://example.invalid/survivor"});
  const auto survivor = service.snapshot().workspaces.rbegin()->first;
  applied(service, WorkspaceReady{survivor, 1});
  engine.drain(service);
  CHECK(service.close_workspace(destination, true).status == ResultStatus::Applied);
  engine.drain(service);
  CHECK(service.snapshot().workspaces.at(destination).state == WorkspaceState::Suspended);
  CHECK(service.snapshot().workspaces.at(survivor).state == WorkspaceState::Active);
  CHECK(service.snapshot().lifecycle == BrowserLifecycle::Running);
  const auto last = service.snapshot().workspaces.at(survivor).active_tab;
  applied(service, CloseTab{last});
  engine.drain(service);
  CHECK(!service.snapshot().workspaces.count(survivor));
  CHECK(service.snapshot().workspaces.count(destination));
}
}  // namespace
int main() {
  const auto directory =
      std::filesystem::temp_directory_path() /
      ("browser-bridge-" +
       std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  std::filesystem::create_directory(directory);
  try {
    navigation(directory / "navigation.db");
    cancellation(directory / "cancel.db");
    reopen_closed_tabs(directory / "reopen.db");
    close_download_tab(directory / "close-download-tab.db");
    close_presentation(directory / "close-presentation.db");
    races(directory / "races.db");
    test(directory / "state.db");
    sequential_close(directory / "sequential.db");
    script_close(directory / "script-close.db");
    internal_navigation(directory / "internal.db");
    split_poc(directory / "split.db");
    live_transfer(directory / "transfer.db");
    std::filesystem::remove_all(directory);
    std::cout << "PASS runtime service: queued callbacks, failure/crash/retry, stale generation, "
                 "switch/close, shutdown, save failure/rollback/retry, explicit lazy restore and "
                 "final deletion\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    std::filesystem::remove_all(directory);
    return 1;
  }
}
