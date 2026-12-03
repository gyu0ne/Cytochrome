#include "../../prototypes/primary_shell/style.h"
#include "core/domain.h"
#include "core/event_queue.h"
#include "engine/adapter.h"
#include "storage/store.h"
#include "ui/split_layout.h"

#include <sqlite3.h>

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <type_traits>

using namespace browser;
namespace {
#define CHECK(condition)                                     \
  do {                                                       \
    if (!(condition))                                        \
      throw std::runtime_error("Check failed: " #condition); \
  } while (false)
void shell_palette_switch() {
  shell_style::SetDarkMode(true);
  CHECK(shell_style::frame == 0xff1f2020 && shell_style::surface == 0xff3c3c3c);
  CHECK(shell_style::ink == 0xffe3e3e3 && shell_style::field == 0xff282828);
  CHECK(shell_style::popup == 0xff282828 && shell_style::selection_text == 0xff000000);
  CHECK(shell_style::active_tab == shell_style::surface &&
        shell_style::split_background == shell_style::surface &&
        shell_style::suggestion_url == shell_style::focus);
  shell_style::SetDarkMode(false);
  CHECK(shell_style::frame == 0xffe3e3e3 && shell_style::surface == 0xffffffff);
  CHECK(shell_style::ink == 0xff1f1f1f && shell_style::field == 0xfff2f2f2);
  CHECK(shell_style::popup == 0xffffffff && shell_style::selection_text == shell_style::ink);
}
template <class Fn>
void throws(Fn fn) {
  bool caught = false;
  try {
    fn();
  } catch (const std::exception&) {
    caught = true;
  }
  CHECK(caught);
}
EngineEvent notification(EngineEventKind kind, TabId tid, std::int64_t generation) {
  return {kind, tid, generation, {}, {}, {}, false, false};
}
WorkspaceReady workspace_ready(const Snapshot& state, WorkspaceId wid) {
  return {wid, state.workspaces.at(wid).restore_generation};
}
class FakeEngine : public EngineAdapter {
 public:
  std::vector<EngineRequest> requests;
  std::deque<EngineEvent> pending;
  void submit(const EngineRequest& request) override {
    CHECK(request.tab && request.profile && request.generation > 0);
    requests.push_back(request);
    if (request.action == EngineAction::Create)
      pending.push_back(notification(EngineEventKind::Created, request.tab, request.generation));
    if (request.action == EngineAction::Close)
      pending.push_back(notification(EngineEventKind::Closed, request.tab, request.generation));
  }
};
struct Fixture {
  Domain domain;
  FakeEngine engine;
  EventQueue events;
  ProfileId profile;
  WorkspaceId workspace;
  TabId first;
  Fixture() {
    act(CreateProfile{"synthetic-profile"});
    profile = domain.snapshot().profiles.begin()->first;
    act(CreateWorkspace{profile, "https://example.invalid/one"});
    workspace = domain.snapshot().workspaces.begin()->first;
    first = domain.snapshot().workspaces.at(workspace).active_tab;
    act(workspace_ready(domain.snapshot(), workspace));
    settle();
  }
  void accept(const Outcome& out) {
    events.publish(out);
    for (const auto& request : out.engine_requests)
      engine.submit(request);
  }
  Outcome act(const Command& command) {
    auto out = domain.dispatch(command);
    CHECK(out.status == ResultStatus::Applied);
    accept(out);
    return out;
  }
  void settle() {
    int iterations = 0;
    while (!engine.pending.empty()) {
      CHECK(++iterations < 100);
      const auto event = engine.pending.front();
      engine.pending.pop_front();
      const auto out = domain.on_engine_event(event);
      CHECK(out.status == ResultStatus::Applied || out.status == ResultStatus::Stale);
      accept(out);
    }
  }
  TabId add(bool select = true) {
    act(NewTab{workspace, "https://example.invalid/two", select});
    return TabId{domain.snapshot().next_id - 1};
  }
  WorkspaceId other() {
    act(CreateWorkspace{profile, "https://example.invalid/other"});
    auto wid = domain.snapshot().workspaces.rbegin()->first;
    act(workspace_ready(domain.snapshot(), wid));
    settle();
    return wid;
  }
};
struct TestDir {
  std::filesystem::path path;
  explicit TestDir(const char* name)
      : path(std::filesystem::current_path() / (std::string("test-") + name)) {
    CHECK(!std::filesystem::exists(path));
    CHECK(std::filesystem::create_directory(path));
  }
  ~TestDir() {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
};
class RawDb {
 public:
  sqlite3* db = nullptr;
  explicit RawDb(const std::filesystem::path& path) {
    auto bytes = path.u8string();
    std::string name(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    CHECK(sqlite3_open(name.c_str(), &db) == SQLITE_OK);
  }
  ~RawDb() { sqlite3_close(db); }
  void exec(const char* text) {
    if (sqlite3_exec(db, text, nullptr, nullptr, nullptr) != SQLITE_OK)
      throw std::runtime_error(sqlite3_errmsg(db));
  }
  std::int64_t scalar(const char* text) {
    sqlite3_stmt* stmt = nullptr;
    CHECK(sqlite3_prepare_v2(db, text, -1, &stmt, nullptr) == SQLITE_OK);
    CHECK(sqlite3_step(stmt) == SQLITE_ROW);
    auto value = sqlite3_column_int64(stmt, 0);
    CHECK(sqlite3_finalize(stmt) == SQLITE_OK);
    return value;
  }
};
void identity_projection_and_lazy_selection() {
  static_assert(!std::is_convertible_v<TabId, WorkspaceId>);
  Fixture f;
  auto second = f.add(false);
  const auto initial = f.domain.snapshot();
  CHECK(initial.tabs.at(second).runtime.state == RuntimeState::Dormant);
  const auto generation = initial.tabs.at(f.first).runtime.generation;
  auto requests = f.engine.requests.size();
  f.act(ReorderTab{second, 0});
  f.act(SetTabMode{f.workspace, TabMode::Vertical});
  CHECK(f.engine.requests.size() == requests);
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.generation == generation);
  auto out = f.act(SelectTab{second, 123});
  CHECK(f.domain.snapshot().workspaces.at(f.workspace).active_tab == second);
  CHECK(f.domain.snapshot().tabs.at(second).runtime.state == RuntimeState::Creating);
  CHECK(!out.engine_requests.empty());
  f.settle();
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.state == RuntimeState::LiveHidden);
  f.act(SelectTab{f.first, 124});
  f.settle();
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.generation == generation);
}
void page_tab_adoption() {
  Fixture f;
  const auto before = f.domain.snapshot();
  const auto source = before.workspaces.begin()->second.active_tab;
  const auto generation = before.tabs.at(source).runtime.generation;
  auto out = f.domain.dispatch(NewPageTab{source, generation, 71, false});
  CHECK(out.status == ResultStatus::Applied);
  CHECK(out.engine_requests.size() == 1);
  const auto request = out.engine_requests.front();
  CHECK(request.action == EngineAction::Create && request.creation_token == 71);
  CHECK(request.tab != source && request.generation == 1);
  const auto now = f.domain.snapshot();
  CHECK(now.workspaces.begin()->second.active_tab == source);
  CHECK(now.tabs.at(request.tab).runtime.state == RuntimeState::Creating);
  CHECK(now.tabs.at(source).runtime.generation == generation);
  CHECK(f.domain.dispatch(NewPageTab{source, generation + 1, 72, true}).status ==
        ResultStatus::Rejected);
  CHECK(f.domain.dispatch(NewPageTab{source, generation, -1, true}).status ==
        ResultStatus::Rejected);
  const auto link =
      f.domain.dispatch(NewPageTab{source, generation, 0, false, "https://example.com/"});
  CHECK(link.status == ResultStatus::Applied && link.engine_requests.size() == 1);
  CHECK(link.engine_requests.front().creation_token == 0);
  CHECK(f.domain.snapshot().workspaces.at(f.workspace).active_tab == source);
}

void rejected_cancelled_atomic() {
  Fixture f;
  auto before = f.domain.snapshot();
  for (const Command& c :
       std::vector<Command>{CloseTab{TabId{999}}, ReorderTab{f.first, 99},
                            NewTab{f.workspace, "", true}, CreateProfile{"synthetic-profile"},
                            SetWindowState{f.workspace, {0, 0, 0, 100}, false}}) {
    auto out = f.domain.dispatch(c);
    CHECK(out.status == ResultStatus::Rejected && out.events.empty() &&
          out.engine_requests.empty());
    CHECK(f.domain.snapshot().revision == before.revision);
    CHECK(f.domain.snapshot().next_id == before.next_id);
  }
  CHECK(f.domain.dispatch(CloseTab{f.first}, true).status == ResultStatus::Cancelled);
  CHECK(f.domain.dispatch(CloseTab{f.first}, false, before.revision - 1).status ==
        ResultStatus::Stale);
  CHECK(f.domain.snapshot().tabs.size() == 1);
}
void live_move_and_final_source_deletion() {
  Fixture f;
  const auto dest = f.other();
  const auto generation = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  const auto count = f.engine.requests.size();
  auto out = f.act(MoveTab{f.first, dest, 0});
  f.settle();
  auto s = f.domain.snapshot();
  CHECK(!s.workspaces.count(f.workspace));
  CHECK(s.tabs.at(f.first).workspace == dest);
  CHECK(s.tabs.at(f.first).runtime.generation == generation);
  CHECK(std::none_of(out.events.begin(), out.events.end(),
                     [](const auto& e) { return e.kind == EventKind::TabClosed; }));
  CHECK(std::any_of(out.events.begin(), out.events.end(),
                    [](const auto& e) { return e.kind == EventKind::WorkspaceDeleted; }));
  for (std::size_t i = count; i < f.engine.requests.size(); ++i)
    CHECK(f.engine.requests[i].action != EngineAction::Create &&
          f.engine.requests[i].action != EngineAction::Close);
}
void split_rules_and_close() {
  Fixture f;
  auto second = f.add(false);
  CHECK(f.domain.dispatch(CreateSplit{f.first, f.first, Orientation::Horizontal, .5}).status ==
        ResultStatus::Rejected);
  CHECK(f.domain
            .dispatch(CreateSplit{f.first, second, Orientation::Horizontal,
                                  std::numeric_limits<double>::quiet_NaN()})
            .status == ResultStatus::Rejected);
  f.act(CreateSplit{f.first, second, Orientation::Vertical, .35});
  f.settle();
  auto sid = f.domain.snapshot().splits.begin()->first;
  CHECK(f.domain.snapshot().tabs.at(second).runtime.state == RuntimeState::LiveVisible);
  CHECK(f.domain.dispatch(CreateSplit{f.first, second, Orientation::Horizontal, .5}).status ==
        ResultStatus::Rejected);
  f.act(ResizeSplit{sid, .6});
  f.act(SelectTab{second, 10});
  CHECK(f.domain.snapshot().splits.at(sid).active_tab == second);
  f.act(CloseTab{second});
  f.settle();
  CHECK(f.domain.snapshot().splits.empty());
  CHECK(!f.domain.snapshot().tabs.at(f.first).split_group);
}
void dormant_move_and_detach() {
  Fixture f;
  const auto dormant = f.add(false);
  const auto dest = f.other();
  const auto before = f.domain.snapshot();
  const auto active = before.workspaces.at(dest).active_tab;
  const auto generation = before.tabs.at(dormant).runtime.generation;
  const auto out = f.act(MoveTab{dormant, dest, 0});
  CHECK(f.domain.snapshot().tabs.at(dormant).runtime.state == RuntimeState::Dormant);
  CHECK(f.domain.snapshot().tabs.at(dormant).runtime.generation == generation);
  CHECK(f.domain.snapshot().workspaces.at(dest).active_tab == active);
  CHECK(out.engine_requests.empty());
  const auto live_generation = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  const auto detached = f.act(MoveTab{f.first, {}, 0, Rect{100, 80, 1000, 750}});
  CHECK(!f.domain.snapshot().workspaces.count(f.workspace));
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.generation == live_generation);
  CHECK(std::none_of(detached.events.begin(), detached.events.end(), [](const auto& e) {
    return e.kind == EventKind::TabCreated || e.kind == EventKind::TabClosed;
  }));
  CHECK(std::none_of(detached.engine_requests.begin(), detached.engine_requests.end(),
                     [](const auto& r) {
                       return r.action == EngineAction::Create || r.action == EngineAction::Close;
                     }));
}
void move_units_indices_and_failures() {
  Fixture f;
  const auto second = f.add(true);
  f.act(CreateSplit{f.first, second, Orientation::Horizontal, .37});
  f.act(SelectTab{second, 19});
  f.settle();
  const auto source_group = *f.domain.snapshot().tabs.at(second).split_group;
  const auto destination = f.other();
  const auto dest_first = f.domain.snapshot().workspaces.at(destination).active_tab;
  const auto dest_second = TabId{f.domain.snapshot().next_id};
  f.act(NewTab{destination, "https://example.invalid/peer", false});
  f.act(CreateSplit{dest_first, dest_second, Orientation::Horizontal, .61});
  f.settle();
  const auto before = f.domain.snapshot();
  CHECK(f.domain.dispatch(MoveTab{second, destination, 1}).status == ResultStatus::Rejected);
  CHECK(f.domain.dispatch(MoveTab{second, destination, 99}).status == ResultStatus::Rejected);
  CHECK(f.domain.snapshot().revision == before.revision);
  auto transitioning = before;
  transitioning.tabs.at(f.first).runtime.state = RuntimeState::Closing;
  Domain closing(transitioning);
  CHECK(closing.dispatch(MoveTab{second, destination, 0}).status == ResultStatus::Rejected);
  CHECK(closing.snapshot().splits.at(source_group).workspace == f.workspace);
  f.act(MoveTab{second, destination, 0});
  f.settle();
  const auto moved = f.domain.snapshot();
  CHECK(moved.workspaces.at(destination).tabs ==
        std::vector<TabId>({f.first, second, dest_first, dest_second}));
  CHECK(moved.splits.size() == 2 && moved.splits.at(source_group).ratio == .37);
  CHECK(moved.splits.at(source_group).active_tab == second);
  CHECK(moved.tabs.at(second).runtime.generation == before.tabs.at(second).runtime.generation);
  const auto split_detach = f.act(MoveTab{second, {}, 0, Rect{-200, 80, 1000, 750}});
  CHECK(split_detach.status == ResultStatus::Applied);
  const auto detached = f.domain.snapshot().tabs.at(second).workspace;
  f.act(MoveTab{second, destination, 2});
  CHECK(!f.domain.snapshot().workspaces.count(detached));
  CHECK(f.domain.snapshot().workspaces.at(destination).tabs ==
        std::vector<TabId>({dest_first, dest_second, f.first, second}));
}
void split_presentation_geometry() {
  const auto equal = split_pane_layout(1180, 712, .5);
  CHECK(equal.containers[0].x == 8 && equal.containers[0].width == 577);
  CHECK(equal.divider.x == 585 && equal.divider.width == 10);
  CHECK(equal.contents[0].x == 13 && equal.contents[0].y == 5);
  CHECK(equal.contents[0].width == 567 && equal.contents[0].height == 694);
  CHECK(equal.contents[1].x == 600 && equal.contents[1].width == 567);
  CHECK(split_pane_ratio(1180, equal.divider.x + 5) == .5);
  for (int width = 0; width <= 1600; width += 7)
    for (double ratio : {.01, .3, .5, .7, .99}) {
      const auto layout = split_pane_layout(width, 400, ratio);
      for (int i = 0; i < 2; ++i) {
        const auto& pane = layout.containers[i];
        const auto& content = layout.contents[i];
        CHECK(pane.x >= 0 && pane.x + pane.width <= width);
        CHECK(content.x >= pane.x && content.x + content.width <= pane.x + pane.width);
        CHECK(content.y >= pane.y && content.y + content.height <= pane.y + pane.height);
        if (width >= 366)
          CHECK(content.width >= 160);
      }
    }
}
void split_adjacent_units() {
  Fixture f;
  const auto x = f.add(false), b = f.add(false), y = f.add(false), c = f.add(false),
             d = f.add(false);
  f.act(CreateSplit{b, f.first, Orientation::Horizontal, .4, f.first});
  f.settle();
  auto order = [&] { return f.domain.snapshot().workspaces.at(f.workspace).tabs; };
  CHECK(order() == (std::vector<TabId>{b, f.first, x, y, c, d}));
  const auto group = *f.domain.snapshot().tabs.at(b).split_group;
  const auto ga = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  const auto gb = f.domain.snapshot().tabs.at(b).runtime.generation;
  CHECK(f.act(ReorderTab{f.first, 5}).engine_requests.empty());
  CHECK(order() == (std::vector<TabId>{x, y, c, d, b, f.first}));
  f.act(ReorderTab{b, 0});
  f.act(ReorderTab{x, 1});
  CHECK(order() == (std::vector<TabId>{x, b, f.first, y, c, d}));
  f.act(CreateSplit{c, d, Orientation::Horizontal, .5});
  f.settle();
  f.act(ReorderTab{x, 4});
  CHECK(order() == (std::vector<TabId>{b, f.first, y, c, d, x}));
  f.act(ReorderTab{b, 4});
  f.act(ReorderTab{f.first, 2});
  CHECK(order() == (std::vector<TabId>{y, b, f.first, c, d, x}));
  f.act(ReorderTab{b, 2});
  CHECK(order() == (std::vector<TabId>{y, c, d, b, f.first, x}));
  auto invalid = f.domain.snapshot();
  std::swap(invalid.workspaces.at(f.workspace).tabs[4], invalid.workspaces.at(f.workspace).tabs[5]);
  throws([&] { validate(invalid); });
  invalid = f.domain.snapshot();
  std::swap(invalid.workspaces.at(f.workspace).tabs[3], invalid.workspaces.at(f.workspace).tabs[4]);
  throws([&] { validate(invalid); });
  f.act(SwapSplitPanes{group});
  CHECK(order() == (std::vector<TabId>{y, c, d, f.first, b, x}));
  CHECK(f.domain.snapshot().splits.at(group).active_tab == f.first);
  CHECK(f.domain.snapshot().splits.at(group).ratio == .4);
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.generation == ga);
  CHECK(f.domain.snapshot().tabs.at(b).runtime.generation == gb);
}
void split_legacy_adjacency() {
  TestDir dir("split-legacy-adjacency");
  Fixture f;
  const auto x = f.add(false), b = f.add(false), y = f.add(false);
  f.act(CreateSplit{f.first, b, Orientation::Horizontal, .3});
  f.settle();
  const auto group = *f.domain.snapshot().tabs.at(b).split_group;
  const auto file = dir.path / "legacy.sqlite";
  {
    Store store(file);
    store.save(f.domain.snapshot());
    store.visit(f.profile, "https://example.invalid/history", "History", 10);
    store.put_bookmark(f.profile, {}, "https://example.invalid/bookmark", "Bookmark", 10);
  }
  {
    RawDb db(file);
    db.exec("UPDATE tabs SET position=position+4");
    int position = 0;
    for (auto id : {f.first, x, b, y})
      db.exec(("UPDATE tabs SET position=" + std::to_string(position++) +
               " WHERE id=" + std::to_string(id.value))
                  .c_str());
    db.exec(("UPDATE splits SET first_tab=" + std::to_string(b.value) +
             ",second_tab=" + std::to_string(f.first.value))
                .c_str());
  }
  {
    Store store(file);
    const auto loaded = store.load();
    CHECK(loaded.workspaces.at(f.workspace).tabs == (std::vector<TabId>{b, f.first, x, y}));
    CHECK(loaded.splits.at(group).first_tab == b);
    CHECK(loaded.splits.at(group).active_tab == f.first);
    CHECK(loaded.splits.at(group).ratio == .3);
    CHECK(store.history(f.profile, "", 10).size() == 1);
    CHECK(store.bookmarks(f.profile, "", 10).size() == 1);
    CHECK(store.load().workspaces.at(f.workspace).tabs == loaded.workspaces.at(f.workspace).tabs);
  }
  RawDb db(file);
  CHECK(db.scalar(("SELECT position FROM tabs WHERE id=" + std::to_string(b.value)).c_str()) == 0);
  CHECK(db.scalar("SELECT count(*) FROM splits") == 1);
}
void split_layout_and_successor() {
  SplitPreviewDwell dwell;
  CHECK(!dwell.update(-1, 100, 100, 10));
  CHECK(!dwell.update(-1, 112, 116, 1009));  // Exactly20DIP preserves the timer.
  CHECK(dwell.update(-1, 100, 100, 1010));
  CHECK(!dwell.update(1, 121, 100, 1020));
  CHECK(!dwell.update(-1, 121, 100, 2019));  // Side alone does not reset dwell.
  CHECK(dwell.update(-1, 121, 100, 2020));
  CHECK(!dwell.update(0, 121, 100, 2021));
  CHECK(!dwell.update(1, 121, 100, 3021));  // Cancel requires a fresh dwell.
  CHECK(split_drop_side(1000, 600, 0, 0) == -1);
  CHECK(split_drop_side(1000, 600, 199, 599) == -1);
  CHECK(split_drop_side(1000, 600, 200, 300) == 0);
  CHECK(split_drop_side(1000, 600, 799, 300) == 0);
  CHECK(split_drop_side(1000, 600, 800, 300) == 1);
  CHECK(split_drop_side(1000, 600, 1000, 300) == 0);
  CHECK(split_drop_side(1000, 600, 900, -1) == 0);
  CHECK(split_drop_side(327, 600, 10, 300) == 0);
  CHECK(split_drop_side(328, 80, 119, 79) == -1);
  CHECK(split_drop_side(328, 79, 300, 40) == 0);
  CHECK(split_drop_side(3000, 600, 360, 20) == 0);
  CHECK(split_drop_side(3000, 600, 2640, 20) == 1);
  CHECK(split_widths(1000, .5).first == 496);
  CHECK(split_widths(1000, .5).second == 496);
  CHECK(split_widths(1000, .01).first == 160);
  CHECK(split_widths(200, .9).first == 96);
  CHECK(split_widths(1, .5).first + split_widths(1, .5).second == 1);
  CHECK(split_ratio(1000, -200) == 160.0 / 992);
  CHECK(split_ratio(0, 20) == .5);
  Fixture f;
  const auto middle = f.add(false), peer = f.add(false);
  f.settle();
  CHECK(!split_drop_eligible(f.domain.snapshot(), peer, f.first, 0,
                             f.domain.snapshot().tabs.at(f.first).runtime.generation));
  f.act(SelectTab{peer, 10});
  f.settle();
  f.act(SelectTab{f.first, 11});
  f.settle();
  const auto before = f.domain.snapshot();
  const auto ga = before.tabs.at(f.first).runtime.generation;
  const auto gb = before.tabs.at(peer).runtime.generation;
  CHECK(split_drop_eligible(before, peer, f.first, gb, ga));
  CHECK(!split_drop_eligible(before, peer, peer, gb, gb));
  CHECK(!split_drop_eligible(before, peer, f.first, gb + 1, ga));
  CHECK(!split_drop_eligible(before, TabId{9999}, f.first, gb, ga));
  auto invalid = before;
  invalid.tabs.at(peer).runtime.state = RuntimeState::Closing;
  CHECK(!split_drop_eligible(invalid, peer, f.first, gb, ga));
  invalid = before;
  invalid.tabs.at(peer).workspace = WorkspaceId{9999};
  CHECK(!split_drop_eligible(invalid, peer, f.first, gb, ga));
  f.act(CreateSplit{f.first, peer, Orientation::Horizontal, .3});
  f.settle();
  CHECK(!split_drop_eligible(f.domain.snapshot(), peer, f.first, gb, ga));
  const auto sid = f.domain.snapshot().splits.begin()->first;
  const auto generation = f.domain.snapshot().tabs.at(peer).runtime.generation;
  f.act(SwapSplitPanes{sid});
  CHECK(f.domain.snapshot().splits.at(sid).first_tab == peer);
  CHECK(f.domain.snapshot().splits.at(sid).ratio == .3);
  CHECK(close_successor(f.domain.snapshot(), f.first) == peer);
  f.act(CloseTab{f.first});
  f.settle();
  CHECK(f.domain.snapshot().workspaces.at(f.workspace).active_tab == peer);
  CHECK(f.domain.snapshot().tabs.at(peer).runtime.generation == generation);
  CHECK(f.domain.snapshot().tabs.at(middle).runtime.state == RuntimeState::Dormant);
}
void cross_profile_and_move_split_cleanup() {
  Fixture f;
  const auto second = f.add(false);
  f.act(CreateSplit{f.first, second, Orientation::Horizontal, .5});
  f.settle();
  const auto dest = f.other();
  f.act(MoveTab{second, dest, 0});
  f.settle();
  CHECK(f.domain.snapshot().splits.size() == 1);
  CHECK(!f.domain.snapshot().workspaces.count(f.workspace));
  CHECK(f.domain.snapshot().workspaces.at(dest).tabs[0] == f.first);
  CHECK(f.domain.snapshot().workspaces.at(dest).tabs[1] == second);
  CHECK(f.domain.snapshot().splits.begin()->second.workspace == dest);
  f.act(CreateProfile{"other-profile"});
  const auto profile = f.domain.snapshot().profiles.rbegin()->first;
  f.act(CreateWorkspace{profile, "https://example.invalid/"});
  const auto foreign = f.domain.snapshot().workspaces.rbegin()->first;
  f.act(workspace_ready(f.domain.snapshot(), foreign));
  f.settle();
  CHECK(f.domain.dispatch(MoveTab{second, foreign, 0}).status == ResultStatus::Rejected);
}
void suspend_restore_lazy() {
  Fixture f;
  const auto second = f.add(false);
  const auto third = f.add(false);
  f.act(CreateSplit{f.first, second, Orientation::Horizontal, .5});
  f.settle();
  f.act(SuspendWorkspace{f.workspace});
  CHECK(f.domain.snapshot().tabs.size() == 3);
  CHECK(f.domain.dispatch(RestoreWorkspace{f.workspace}).status == ResultStatus::Rejected);
  f.settle();
  f.act(RestoreWorkspace{f.workspace});
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.state == RuntimeState::Dormant);
  f.act(workspace_ready(f.domain.snapshot(), f.workspace));
  f.settle();
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.state == RuntimeState::LiveVisible);
  CHECK(f.domain.snapshot().tabs.at(second).runtime.state == RuntimeState::LiveVisible);
  CHECK(f.domain.snapshot().tabs.at(third).runtime.state == RuntimeState::Dormant);
}
void generation_failure_crash_discard() {
  Fixture f;
  const auto second = f.add();
  f.settle();
  const auto old = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  f.act(DiscardTab{f.first});
  f.settle();
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.state == RuntimeState::Discarded);
  CHECK(f.domain.on_engine_event(notification(EngineEventKind::Created, f.first, old)).status ==
        ResultStatus::Stale);
  f.act(SelectTab{f.first, 10});
  auto gen = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  auto failed =
      f.domain.on_engine_event(notification(EngineEventKind::CreationFailed, f.first, gen));
  CHECK(failed.status == ResultStatus::Applied);
  CHECK(failed.engine_requests.empty());
  f.accept(failed);
  f.engine.pending.clear();
  f.act(SelectTab{f.first, 11});
  f.settle();
  gen = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  auto crashed = f.domain.on_engine_event(notification(EngineEventKind::Crashed, f.first, gen));
  CHECK(crashed.status == ResultStatus::Applied && crashed.engine_requests.empty());
  f.accept(crashed);
  CHECK(f.domain.snapshot().tabs.at(f.first).runtime.state == RuntimeState::Discarded);
  f.act(SelectTab{second, 12});
  f.act(CloseTab{f.first});
  CHECK(f.domain.on_engine_event(notification(EngineEventKind::Metadata, f.first, gen)).status ==
        ResultStatus::Stale);
}
void metadata_and_shutdown() {
  Fixture f;
  auto gen = f.domain.snapshot().tabs.at(f.first).runtime.generation;
  auto event = notification(EngineEventKind::Metadata, f.first, gen);
  event.url = "https://example.invalid/updated";
  event.title = "Synthetic title";
  event.favicon = "synthetic-icon";
  event.loading = true;
  event.audible = true;
  auto out = f.domain.on_engine_event(event);
  CHECK(out.status == ResultStatus::Applied);
  f.accept(out);
  f.act(SetPinned{f.first, true});
  f.act(SetMuted{f.first, true});
  f.act(BeginShutdown{});
  CHECK(f.domain.snapshot().lifecycle == BrowserLifecycle::ShuttingDown);
  CHECK(f.domain.dispatch(NewTab{f.workspace, "https://example.invalid", true}).status ==
        ResultStatus::Rejected);
  f.settle();
  CHECK(f.domain.snapshot().lifecycle == BrowserLifecycle::Stopped);
  CHECK(f.domain.snapshot().workspaces.at(f.workspace).state == WorkspaceState::Suspended);
  CHECK(f.domain.snapshot().tabs.at(f.first).url == event.url);
  TestDir dir("orderly-shutdown");
  {
    Store store(dir.path / "state.sqlite");
    store.save(f.domain.snapshot());
  }
  Store reopened(dir.path / "state.sqlite");
  const auto restored = reopened.load();
  CHECK(restored.lifecycle == BrowserLifecycle::Running);
  CHECK(restored.workspaces.at(f.workspace).state == WorkspaceState::Suspended);
  CHECK(restored.tabs.at(f.first).runtime.state == RuntimeState::Dormant);
  CHECK(restored.tabs.at(f.first).url == event.url);
}
void event_order_and_sequence() {
  Fixture f;
  std::int64_t last = 0;
  while (auto event = f.events.take()) {
    CHECK(event->sequence == ++last);
  }
  auto out = f.act(CloseTab{f.first});
  CHECK(out.events.front().kind == EventKind::TabClosed);
  CHECK(out.events[1].kind == EventKind::WorkspaceDeleted);
  throws([&] { f.events.publish(out); });
  while (auto event = f.events.take())
    CHECK(event->sequence == ++last);
  bool rejected = false;
  std::thread thread([&] {
    try {
      f.domain.snapshot();
    } catch (const std::logic_error&) {
      rejected = true;
    }
  });
  thread.join();
  CHECK(rejected);
}
void shutdown_waits_for_removed_and_pending_runtime() {
  Fixture f;
  f.act(CloseTab{f.first});
  CHECK(f.domain.snapshot().tabs.empty() && !f.domain.snapshot().retired_runtimes.empty());
  f.act(BeginShutdown{});
  CHECK(f.domain.snapshot().lifecycle == BrowserLifecycle::ShuttingDown);
  f.settle();
  CHECK(f.domain.snapshot().lifecycle == BrowserLifecycle::Stopped);
  Fixture creating;
  auto second = creating.add();
  auto gen = creating.domain.snapshot().tabs.at(second).runtime.generation;
  creating.act(SuspendWorkspace{creating.workspace});
  auto failure =
      creating.domain.on_engine_event(notification(EngineEventKind::CreationFailed, second, gen));
  CHECK(failure.status == ResultStatus::Applied);
  creating.accept(failure);
  creating.settle();
  CHECK(creating.domain.snapshot().tabs.at(second).runtime.state == RuntimeState::Dormant);
  auto invalid =
      creating.domain.on_engine_event(notification(static_cast<EngineEventKind>(999), second, gen));
  CHECK(invalid.status == ResultStatus::Rejected);
}
void snapshot_validation() {
  Fixture f;
  auto bad = f.domain.snapshot();
  bad.workspaces.at(f.workspace).tabs.push_back(f.first);
  throws([&] { Domain d(bad); });
  bad = f.domain.snapshot();
  bad.tabs.at(f.first).workspace = WorkspaceId{999};
  throws([&] { validate(bad); });
  bad = f.domain.snapshot();
  bad.next_id = 1;
  throws([&] { validate(bad); });
}
void stale_workspace_restore_and_split_removal() {
  Fixture f;
  f.act(CreateWorkspace{f.profile, "https://example.invalid/restoring"});
  auto wid = f.domain.snapshot().workspaces.rbegin()->first;
  const auto old_ready = workspace_ready(f.domain.snapshot(), wid);
  f.act(SuspendWorkspace{wid});
  f.act(RestoreWorkspace{wid});
  CHECK(f.domain.dispatch(old_ready).status == ResultStatus::Rejected);
  CHECK(f.domain.snapshot().workspaces.at(wid).state == WorkspaceState::Restoring);
  f.act(workspace_ready(f.domain.snapshot(), wid));
  f.settle();
  const auto second = f.add(false);
  f.act(CreateSplit{f.first, second, Orientation::Horizontal, .5});
  f.settle();
  const auto split = f.domain.snapshot().splits.begin()->first;
  f.act(RemoveSplit{split});
  CHECK(f.domain.snapshot().splits.empty());
  CHECK(f.domain.snapshot().tabs.at(second).runtime.state == RuntimeState::LiveHidden);
}
void roundtrip_and_restore() {
  TestDir dir("roundtrip");
  Fixture f;
  const auto second = f.add(false);
  const auto dormant = f.add(false);
  f.act(CreateSplit{f.first, second, Orientation::Vertical, .38});
  f.settle();
  f.act(SetPinned{second, true});
  f.act(SetMuted{second, true});
  f.act(SelectTab{second, 1234});
  auto metadata = notification(EngineEventKind::Metadata, second,
                               f.domain.snapshot().tabs.at(second).runtime.generation);
  metadata.url = "https://example.invalid/saved";
  metadata.title = "테스트 title";
  metadata.favicon = "synthetic-favicon";
  auto updated = f.domain.on_engine_event(metadata);
  CHECK(updated.status == ResultStatus::Applied);
  f.accept(updated);
  f.act(SetTabMode{f.workspace, TabMode::Vertical});
  f.act(SetWindowState{f.workspace, {-40, 25, 900, 600}, true});
  f.act(NameWorkspace{f.workspace, "Research"});
  const auto before = f.domain.snapshot();
  {
    Store store(dir.path / "state.sqlite");
    store.save(before);
  }
  Store store(dir.path / "state.sqlite");
  auto loaded = store.load();
  CHECK(loaded.revision > before.revision);
  CHECK(loaded.next_id == before.next_id);
  CHECK(loaded.workspaces.at(f.workspace).name == "Research");
  CHECK(loaded.workspaces.at(f.workspace).tabs == before.workspaces.at(f.workspace).tabs);
  CHECK(loaded.workspaces.at(f.workspace).active_tab == second);
  CHECK(loaded.workspaces.at(f.workspace).bounds.x == -40 &&
        loaded.workspaces.at(f.workspace).maximized);
  CHECK(loaded.workspaces.at(f.workspace).tab_mode == TabMode::Vertical);
  CHECK(loaded.tabs.at(second).pinned && loaded.tabs.at(second).muted &&
        loaded.tabs.at(second).last_active_time == 1234);
  CHECK(loaded.splits.begin()->second.ratio == .38);
  CHECK(loaded.tabs.at(second).url == metadata.url &&
        loaded.tabs.at(second).title == metadata.title &&
        loaded.tabs.at(second).favicon == metadata.favicon);
  for (const auto& [tid, t] : loaded.tabs) {
    CHECK(t.runtime.state == RuntimeState::Dormant && !t.runtime.loading && !t.runtime.audible);
    CHECK(t.runtime.generation > before.tabs.at(tid).runtime.generation);
  }
  Domain restored(loaded);
  CHECK(restored.dispatch(RestoreWorkspace{f.workspace}).engine_requests.empty());
  auto ready = restored.dispatch(workspace_ready(restored.snapshot(), f.workspace));
  CHECK(ready.status == ResultStatus::Applied);
  CHECK(ready.engine_requests.size() == 2);
  CHECK(restored.snapshot().tabs.at(dormant).runtime.state == RuntimeState::Dormant);
}
void rollback_and_stale_storage() {
  TestDir dir("rollback");
  auto file = dir.path / "state.sqlite";
  Fixture f;
  Store store(file);
  auto initial = f.domain.snapshot();
  store.save(initial);
  RawDb db(file);
  db.exec(
      "CREATE TRIGGER fail_save BEFORE INSERT ON tabs BEGIN SELECT RAISE(ABORT,'injected save "
      "failure'); END");
  f.act(NewTab{f.workspace, "https://example.invalid/new", false});
  throws([&] { store.save(f.domain.snapshot()); });
  auto recovered = store.load();
  CHECK(recovered.tabs.size() == 1);
  CHECK(recovered.revision == initial.revision + 1);
  db.exec("DROP TRIGGER fail_save");
  store.save(f.domain.snapshot());
  throws([&] { store.save(initial); });
  CHECK(store.load().tabs.size() == 2);
  CHECK(db.scalar("PRAGMA foreign_keys") ==
        0);  // Separate connections require their own configuration.
  CHECK(db.scalar("PRAGMA user_version") == 6);
}
void migration_and_rejection() {
  TestDir dir("migration");
  auto file = dir.path / "state.sqlite";
  Fixture f;
  {
    Store store(file);
    store.save(f.domain.snapshot());
  }
  {
    RawDb db(file);
    db.exec(
        "DROP TABLE favicon_pages; DROP TABLE favicon_images; DROP TABLE shortcuts; DROP TABLE "
        "history; DROP TABLE bookmarks; ALTER TABLE tabs DROP "
        "COLUMN muted; PRAGMA "
        "user_version=1");
  }
  {
    Store store(file);
    auto loaded = store.load();
    CHECK(!loaded.tabs.at(f.first).muted);
  }
  {
    RawDb db(file);
    CHECK(db.scalar("PRAGMA user_version") == 6);
    db.exec("PRAGMA user_version=1");
    throws([&] { Store store(file); });
    CHECK(db.scalar("PRAGMA user_version") == 1);
    CHECK(db.scalar("SELECT count(*) FROM tabs") == 1);
    db.exec("PRAGMA user_version=999");
  }
  auto read = [&] {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), {});
  };
  const auto bytes = read();
  throws([&] { Store store(file); });
  CHECK(read() == bytes);
  auto foreign = dir.path / "foreign.sqlite";
  {
    RawDb db(foreign);
    db.exec("CREATE TABLE unrelated(data TEXT)");
  }
  throws([&] { Store store(foreign); });
}
void worker_fifo_and_error() {
  TestDir dir("worker");
  Fixture f;
  auto initial = f.domain.snapshot();
  AsyncStorage worker(dir.path / "state.sqlite");
  auto first = worker.save(initial);
  f.act(NewTab{f.workspace, "https://example.invalid/later", false});
  auto second = worker.save(f.domain.snapshot());
  auto loaded = worker.load();
  CHECK(first.get() == initial.revision);
  CHECK(second.get() == f.domain.snapshot().revision);
  CHECK(loaded.get().tabs.size() == 2);
  auto stale = worker.save(initial);
  throws([&] { stale.get(); });
  CHECK(worker.load().get().tabs.size() == 2);
  AsyncStorage bad(dir.path / "missing-parent" / "state.sqlite");
  auto failed = bad.load();
  throws([&] { failed.get(); });
}
void split_recovery() {
  TestDir dir("split-recovery");
  const std::vector<std::string> damages = {
      "UPDATE splits SET second_tab=99999,active_tab=first_tab",
      "UPDATE splits SET workspace=99999",
      "UPDATE splits SET id=1",
      "PRAGMA ignore_check_constraints=ON; UPDATE splits SET ratio=1.5",
      "UPDATE splits SET active_tab=first_tab",
      "PRAGMA ignore_check_constraints=ON; UPDATE splits SET first_tab=second_tab",
      "PRAGMA ignore_check_constraints=ON; UPDATE splits SET orientation=9",
      "INSERT INTO splits SELECT (SELECT next_id FROM "
      "metadata),workspace,first_tab,second_tab,orientation,ratio,active_tab FROM splits; UPDATE "
      "metadata SET next_id=next_id+1"};
  for (std::size_t i = 0; i < damages.size(); ++i) {
    Fixture f;
    const auto peer = f.add(false);
    f.act(CreateSplit{f.first, peer, Orientation::Horizontal, .38});
    f.settle();
    f.act(SelectTab{peer, 1});
    const auto file = dir.path / (std::to_string(i) + ".sqlite");
    {
      Store store(file);
      store.save(f.domain.snapshot());
      store.visit(f.profile, "https://example.invalid/history", "retained", 1);
      store.put_bookmark(f.profile, {}, "https://example.invalid/bookmark", "retained", 1);
    }
    {
      RawDb db(file);
      db.exec("PRAGMA foreign_keys=OFF");
      db.exec(damages[i].c_str());
    }
    Store store(file);
    const auto loaded = store.load();
    CHECK(loaded.splits.empty() && loaded.tabs.size() == 2);
    CHECK(loaded.workspaces.at(f.workspace).active_tab == peer);
    CHECK(!loaded.tabs.at(peer).split_group && !loaded.tabs.at(f.first).split_group);
    CHECK(store.history_url(f.profile, "https://example.invalid/history"));
    CHECK(store.bookmark_url(f.profile, "https://example.invalid/bookmark"));
    RawDb db(file);
    CHECK(db.scalar("SELECT count(*) FROM splits") == 0);
    CHECK(db.scalar("PRAGMA user_version") == 6);
  }
  Fixture f;
  const auto peer = f.add(false);
  f.act(CreateSplit{f.first, peer, Orientation::Horizontal, .4});
  f.settle();
  const auto file = dir.path / "rollback.sqlite";
  {
    Store store(file);
    store.save(f.domain.snapshot());
  }
  {
    RawDb db(file);
    db.exec("PRAGMA foreign_keys=OFF");
    db.exec("UPDATE splits SET second_tab=99999; UPDATE tabs SET position=100 WHERE position=0");
  }
  Store store(file);
  throws([&] { store.load(); });
  RawDb db(file);
  CHECK(db.scalar("SELECT count(*) FROM splits") == 1);
}
void database_contention_integrity_and_worker_drain() {
  TestDir dir("contention");
  Fixture f;
  auto file = dir.path / "state.sqlite";
  {
    Store store(file);
    store.save(f.domain.snapshot());
  }
  {
    RawDb lock(file);
    lock.exec("BEGIN IMMEDIATE");
    AsyncStorage worker(file);
    auto failed = worker.load();
    throws([&] { failed.get(); });
    lock.exec("ROLLBACK");
  }
  std::future<std::int64_t> completed;
  {
    AsyncStorage worker(file);
    auto loaded = worker.load().get();
    Domain restored(loaded);
    CHECK(restored.dispatch(NewTab{f.workspace, "https://example.invalid/drained", false}).status ==
          ResultStatus::Applied);
    completed = worker.save(restored.snapshot());
  }
  CHECK(completed.get() > 0);
  {
    Store store(file);
    CHECK(store.load().tabs.size() == 2);
  }
  {
    RawDb corrupt(file);
    corrupt.exec(
        "PRAGMA ignore_check_constraints=ON; UPDATE tabs SET position=100 WHERE position=0");
  }
  Store store(file);
  throws([&] { store.load(); });
  {
    RawDb corrupt(file);
    corrupt.exec(
        "UPDATE tabs SET position=0 WHERE position=100; UPDATE workspaces SET width=4294967396");
  }
  throws([&] { store.load(); });
}
void closed_workspace_persistence() {
  TestDir dir("close");
  Fixture f;
  f.act(CloseTab{f.first});
  f.settle();
  Store store(dir.path / "state.sqlite");
  store.save(f.domain.snapshot());
  auto loaded = store.load();
  CHECK(loaded.tabs.empty() && loaded.workspaces.empty());
  CHECK(loaded.profiles.size() == 1);
}
int child(const std::string& mode, const std::filesystem::path& file) {
  if (mode == "--seed") {
    Fixture f;
    f.other();
    Store store(file);
    store.save(f.domain.snapshot());
    return 0;
  }
  if (mode == "--crash-uncommitted") {
    RawDb db(file);
    db.exec("PRAGMA foreign_keys=ON; BEGIN IMMEDIATE; DELETE FROM tabs; DELETE FROM workspaces");
    CHECK(sqlite3_db_cacheflush(db.db) == SQLITE_OK);
    std::_Exit(73);
  }
  if (mode == "--crash-committed") {
    Store store(file);
    Domain d(store.load());
    const auto initial = d.snapshot();
    const auto source = initial.workspaces.begin()->first,
               destination = initial.workspaces.rbegin()->first;
    for (const auto& [wid, w] : initial.workspaces) {
      CHECK(d.dispatch(RestoreWorkspace{wid}).status == ResultStatus::Applied);
      auto out = d.dispatch(workspace_ready(d.snapshot(), wid));
      CHECK(out.status == ResultStatus::Applied);
      for (const auto& req : out.engine_requests)
        CHECK(d.on_engine_event(notification(EngineEventKind::Created, req.tab, req.generation))
                  .status == ResultStatus::Applied);
    }
    CHECK(d.dispatch(MoveTab{initial.workspaces.at(source).active_tab, destination, 0}).status ==
          ResultStatus::Applied);
    store.save(d.snapshot());
    std::_Exit(74);
  }
  if (mode == "--prepare-v1") {
    RawDb db(file);
    db.exec(
        "DROP TABLE favicon_pages; DROP TABLE favicon_images; DROP TABLE shortcuts; DROP TABLE "
        "history; DROP TABLE bookmarks; ALTER TABLE tabs DROP "
        "COLUMN muted; PRAGMA "
        "user_version=1");
    return 0;
  }
  if (mode == "--crash-migration") {
    RawDb db(file);
    db.exec(
        "BEGIN IMMEDIATE; ALTER TABLE tabs ADD COLUMN muted INTEGER NOT NULL DEFAULT 0 CHECK(muted "
        "IN(0,1)); PRAGMA user_version=2");
    std::_Exit(75);
  }
  Store store(file);
  const auto s = store.load();
  CHECK(s.tabs.size() == 2);
  if (mode == "--verify-new") {
    CHECK(s.workspaces.size() == 1);
    CHECK(s.workspaces.begin()->second.tabs == std::vector<TabId>({TabId{3}, TabId{5}}));
  } else {
    CHECK(mode == "--verify-old");
    CHECK(s.workspaces.size() == 2);
    CHECK(s.workspaces.at(WorkspaceId{2}).tabs == std::vector<TabId>({TabId{3}}));
    CHECK(s.workspaces.at(WorkspaceId{4}).tabs == std::vector<TabId>({TabId{5}}));
  }
  return 0;
}
}  // namespace
int main(int argc, char** argv) {
  try {
    if (argc == 3)
      return child(argv[1], argv[2]);
    const std::vector<std::pair<const char*, void (*)()>> tests = {
        {"shell_palette_switch", shell_palette_switch},
        {"identity_projection_and_lazy_selection", identity_projection_and_lazy_selection},
        {"page_tab_adoption", page_tab_adoption},
        {"rejected_cancelled_atomic", rejected_cancelled_atomic},
        {"live_move_and_final_source_deletion", live_move_and_final_source_deletion},
        {"dormant_move_and_detach", dormant_move_and_detach},
        {"move_units_indices_and_failures", move_units_indices_and_failures},
        {"split_rules_and_close", split_rules_and_close},
        {"split_layout_and_successor", split_layout_and_successor},
        {"split_adjacent_units", split_adjacent_units},
        {"split_presentation_geometry", split_presentation_geometry},
        {"split_legacy_adjacency", split_legacy_adjacency},
        {"cross_profile_and_move_split_cleanup", cross_profile_and_move_split_cleanup},
        {"suspend_restore_lazy", suspend_restore_lazy},
        {"generation_failure_crash_discard", generation_failure_crash_discard},
        {"metadata_and_shutdown", metadata_and_shutdown},
        {"event_order_and_sequence", event_order_and_sequence},
        {"shutdown_waits_for_removed_and_pending_runtime",
         shutdown_waits_for_removed_and_pending_runtime},
        {"snapshot_validation", snapshot_validation},
        {"roundtrip_and_restore", roundtrip_and_restore},
        {"stale_workspace_restore_and_split_removal", stale_workspace_restore_and_split_removal},
        {"rollback_and_stale_storage", rollback_and_stale_storage},
        {"migration_and_rejection", migration_and_rejection},
        {"worker_fifo_and_error", worker_fifo_and_error},
        {"split_recovery", split_recovery},
        {"database_contention_integrity_and_worker_drain",
         database_contention_integrity_and_worker_drain},
        {"closed_workspace_persistence", closed_workspace_persistence}};
    for (const auto& [name, test] : tests) {
      test();
      std::cout << "PASS " << name << '\n';
    }
    std::cout << "PASS " << tests.size() << " Foundation cases; SQLite " << sqlite3_libversion()
              << '\n';
    return 0;
  } catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
