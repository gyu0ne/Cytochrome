#include "runtime/service.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <limits>
#include <stdexcept>

using namespace browser;
#define CHECK(x)                                     \
  do {                                               \
    if (!(x))                                        \
      throw std::runtime_error("Check failed: " #x); \
  } while (false)
class Engine : public EngineAdapter {
 public:
  std::vector<EngineRequest> requests;
  void submit(const EngineRequest& request) override { requests.push_back(request); }
};
int main() {
  const auto path =
      std::filesystem::temp_directory_path() /
      ("find-zoom-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()) +
       ".db");
  try {
    {
      AsyncStorage storage(path.string());
      Engine engine;
      RuntimeService s({}, engine, storage);
      auto command = [&](const Command& c) { CHECK(s.command(c).status == ResultStatus::Applied); };
      command(CreateProfile{"synthetic"});
      command(CreateWorkspace{s.snapshot().profiles.begin()->first, "http://fixture/one"});
      auto w = s.snapshot().workspaces.begin()->second;
      command(WorkspaceReady{w.id, w.restore_generation});
      const auto a = s.snapshot().workspaces.begin()->second.active_tab;
      auto created = [&](TabId t, int browser) {
        EngineEvent e{
            EngineEventKind::Created, t, s.snapshot().tabs.at(t).runtime.generation, {}, {}, {}};
        e.browser_id = browser;
        CHECK(s.engine_event(e).status == ResultStatus::Applied);
        e.kind = EngineEventKind::PageDocument;
        e.document = 1;
        CHECK(s.engine_event(e).status == ResultStatus::Applied);
        e.kind = EngineEventKind::PageReady;
        CHECK(s.engine_event(e).status == ResultStatus::Applied);
      };
      created(a, 11);
      auto page = [&](TabId t, PageAction action, const std::string& text = "") {
        return s.command(PageCommand{t, s.snapshot().tabs.at(t).runtime.generation, action, text});
      };
      auto find = [&](TabId t, std::int64_t request, int count, int ordinal, bool final = true) {
        const auto p = s.page_state(t);
        EngineEvent e{EngineEventKind::FindResult, t, p.generation, {}, {}, {}};
        e.browser_id = p.browser_id;
        e.document = p.document;
        e.page_request = request;
        e.find_count = count;
        e.find_ordinal = ordinal;
        e.find_final = final;
        return e;
      };
      const auto revision = s.snapshot().revision;
      CHECK(page(a, PageAction::OpenFind).status == ResultStatus::Applied);
      CHECK(page(a, PageAction::QueryFind, "alpha").status == ResultStatus::Applied);
      auto old = s.page_state(a).request;
      const auto n = engine.requests.size();
      CHECK(page(a, PageAction::QueryFind, "alpha").status == ResultStatus::Applied);
      CHECK(page(a, PageAction::OpenFind).status == ResultStatus::Applied);
      CHECK(engine.requests.size() == n);
      CHECK(s.engine_event(find(a, old, 3, 1, false)).status == ResultStatus::Applied);
      CHECK(s.page_state(a).busy);
      CHECK(page(a, PageAction::QueryFind, "한글").status == ResultStatus::Applied);
      CHECK(s.engine_event(find(a, old, 99, 2)).status == ResultStatus::Stale);
      CHECK(s.engine_event(find(a, s.page_state(a).request, 1, 1)).status == ResultStatus::Applied);
      CHECK(s.page_state(a).count == 1 && !s.page_state(a).busy);
      const auto pasted = s.page_state(a).request;
      CHECK(s.command(PageCommand{a, s.snapshot().tabs.at(a).runtime.generation,
                                  PageAction::QueryFind, "한글", true})
                .status == ResultStatus::Applied);
      CHECK(s.page_state(a).request > pasted && !engine.requests.back().find_next);
      CHECK(s.engine_event(find(a, pasted, 7, 1)).status == ResultStatus::Stale);
      CHECK(page(a, PageAction::ToggleCase).status == ResultStatus::Applied);
      CHECK(engine.requests.back().match_case);
      CHECK(page(a, PageAction::NextFind).status == ResultStatus::Applied);
      CHECK(engine.requests.back().find_next && engine.requests.back().find_forward);
      CHECK(page(a, PageAction::PreviousFind).status == ResultStatus::Applied);
      CHECK(!engine.requests.back().find_forward);
      CHECK(s.engine_event(find(a, s.page_state(a).request, 0, 0)).status == ResultStatus::Applied);
      CHECK(!s.page_state(a).count);
      CHECK(s.engine_event(find(a, s.page_state(a).request, 0, 1)).status == ResultStatus::Stale);
      const auto late = find(a, s.page_state(a).request, 3, 1);
      CHECK(page(a, PageAction::CloseFind).status == ResultStatus::Applied);
      CHECK(!s.page_state(a).visible && s.page_state(a).query == "한글");
      CHECK(s.engine_event(late).status == ResultStatus::Stale);
      CHECK(s.snapshot().revision == revision);  // Find/Zoom session state is never a DB mutation.
      CHECK(page(a, PageAction::OpenFind).status == ResultStatus::Applied);
      EngineEvent doc{EngineEventKind::PageDocument, a, s.page_state(a).generation, {}, {}, {}};
      doc.browser_id = 11;
      doc.document = 2;
      CHECK(s.engine_event(doc).status == ResultStatus::Applied);
      doc.kind = EngineEventKind::PageReady;
      CHECK(s.engine_event(doc).status == ResultStatus::Applied);
      CHECK(s.page_state(a).query == "한글" && s.page_state(a).busy);
      CHECK(s.engine_event(late).status == ResultStatus::Stale);
      CHECK(s.engine_event(doc).status == ResultStatus::Stale);
      command(NewTab{w.id, "http://other/two", true});
      const auto b = s.snapshot().workspaces.begin()->second.active_tab;
      created(b, 22);
      CHECK(!s.page_state(b).visible && s.page_state(b).query.empty());
      CHECK(page(b, PageAction::OpenFind).status == ResultStatus::Applied);
      CHECK(page(b, PageAction::QueryFind, "beta").status == ResultStatus::Applied);
      auto wrong = find(a, s.page_state(a).request, 4, 1);
      wrong.tab = b;
      CHECK(s.engine_event(wrong).status == ResultStatus::Stale);
      CHECK(s.page_state(b).busy && s.page_state(a).query == "한글");
      CHECK(page(b, PageAction::ZoomIn).status == ResultStatus::Applied);
      CHECK(engine.requests.back().action == EngineAction::ZoomIn);
      CHECK(page(b, PageAction::ZoomOut).status == ResultStatus::Applied);
      CHECK(engine.requests.back().action == EngineAction::ZoomOut);
      CHECK(page(b, PageAction::ZoomReset).status == ResultStatus::Applied);
      CHECK(engine.requests.back().action == EngineAction::ZoomReset);
      EngineEvent z{EngineEventKind::ZoomResult, b, s.page_state(b).generation, {}, {}, {}};
      z.browser_id = 22;
      z.document = s.page_state(b).document;
      z.zoom_level = std::log(1.25) / std::log(1.2);
      CHECK(s.engine_event(z).status == ResultStatus::Applied);
      CHECK(zoom_percent(s.page_state(b).zoom_level) == 125);
      CHECK(!s.page_state(a).zoom_known);
      z.browser_id = 11;
      CHECK(s.engine_event(z).status == ResultStatus::Stale);
      z.browser_id = 22;
      z.zoom_level = std::numeric_limits<double>::quiet_NaN();
      CHECK(s.engine_event(z).status == ResultStatus::Stale);
      CHECK(zoom_percent(std::log(.25) / std::log(1.2)) == 25);
      CHECK(zoom_percent(std::log(5.) / std::log(1.2)) == 500);
      CHECK(!zoom_percent(1000) && !zoom_percent(std::numeric_limits<double>::infinity()));
      CHECK(page(b, static_cast<PageAction>(99)).status == ResultStatus::Rejected);
      CHECK(page(b, PageAction::QueryFind, std::string(4097, 'x')).status ==
            ResultStatus::Rejected);
      CHECK(page(b, PageAction::QueryFind, std::string("a\0b", 3)).status ==
            ResultStatus::Rejected);
      command(CloseTab{b});
      const auto close_request = engine.requests.back().close_request;
      CHECK(page(b, PageAction::ZoomIn).status == ResultStatus::Rejected);
      CHECK(page(a, PageAction::QueryFind, "ignored").status == ResultStatus::Rejected);
      // A page that completes during another Tab's modal close must resume after veto.
      auto delayed = doc;
      delayed.kind = EngineEventKind::PageDocument;
      delayed.document = 3;
      CHECK(s.engine_event(delayed).status == ResultStatus::Applied);
      delayed.kind = EngineEventKind::PageReady;
      CHECK(s.engine_event(delayed).status == ResultStatus::Applied);
      CHECK(s.page_state(a).find_deferred);
      EngineEvent veto{EngineEventKind::CloseCancelled, b, s.page_state(b).generation, {}, {}, {}};
      veto.close_request = close_request;
      CHECK(s.engine_event(veto).status == ResultStatus::Cancelled);
      CHECK(!s.page_state(a).find_deferred && s.page_state(a).busy);
      CHECK(s.page_state(b).query == "beta");
      auto crash = EngineEvent{EngineEventKind::Crashed, a, s.page_state(a).generation, {}, {}, {}};
      CHECK(s.engine_event(crash).status == ResultStatus::Applied);
      CHECK(s.page_state(a).query.empty());
      CHECK(s.engine_event(late).status == ResultStatus::Stale);
      CHECK(page(a, PageAction::OpenFind).status == ResultStatus::Rejected);
      command(SelectTab{a, 1});
      created(a, 33);
      CHECK(s.page_state(a).browser_id == 33 && !s.page_state(a).visible);
      CHECK(s.engine_event(late).status == ResultStatus::Stale);
      s.observe_pages();
      CHECK(engine.requests.back().action == EngineAction::ObserveZoom);
      s.save().get();
    }
    std::filesystem::remove(path);
    std::cout << "PASS page request/document/browser/runtime isolation, lifecycle, zoom and no DB "
                 "revision\n";
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
