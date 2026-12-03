#include "core/domain.h"
#include "core/navigation.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>
#include <stdexcept>

namespace browser {
namespace {
void require(bool condition, const char* message) {
  if (!condition)
    throw std::invalid_argument(message);
}
template <class E>
bool enum_in(E value, E last) {
  return static_cast<int>(value) >= 0 && value <= last;
}
bool live(RuntimeState s) {
  return s == RuntimeState::LiveVisible || s == RuntimeState::LiveHidden;
}
bool valid_url(const std::string& url) {
  // Persisted historical URLs are separate from the bounded HTTP(S) input policy.
  return !url.empty() && url.find('\0') == std::string::npos;
}
bool visible(const Snapshot& s, const Tab& tab) {
  const auto& w = s.workspaces.at(tab.workspace);
  if (w.state != WorkspaceState::Active)
    return false;
  if (w.active_tab == tab.id)
    return true;
  const auto& active = s.tabs.at(w.active_tab);
  return tab.split_group && active.split_group == tab.split_group;
}
struct Mutation {
  Snapshot& s;
  Outcome& out;
  void emit(EventKind kind,
            WorkspaceId w = {},
            TabId t = {},
            SplitGroupId split = {},
            ProfileId profile = {},
            WorkspaceId destination = {}) {
    out.events.push_back({0, out.command, kind, w, t, split, profile, destination, 0});
  }
  template <class T>
  T id() {
    require(s.next_id < std::numeric_limits<std::int64_t>::max(), "ID space exhausted");
    return T{s.next_id++};
  }
  void request(EngineAction action, const Tab& t) {
    out.engine_requests.push_back(
        {action, t.id, t.runtime.generation, s.workspaces.at(t.workspace).profile, t.url, t.muted});
  }
  void runtime_changed(const Tab& t) { emit(EventKind::RuntimeChanged, t.workspace, t.id); }
  void reconcile() {
    for (auto& [id_, t] : s.tabs) {
      const bool show = visible(s, t);
      if (show && !t.runtime.closed_for_suspend &&
          (t.runtime.state == RuntimeState::Dormant ||
           t.runtime.state == RuntimeState::Discarded)) {
        require(t.runtime.generation < std::numeric_limits<std::int64_t>::max(),
                "Generation space exhausted");
        ++t.runtime.generation;
        t.runtime.navigation_request = t.runtime.navigation_sequence = 0;
        t.runtime.navigation_observed_request = -1;
        t.runtime.can_go_back = t.runtime.can_go_forward = false;
        t.runtime.navigation_error = t.runtime.http_status = 0;
        t.runtime.navigation_uncertain = false;
        t.runtime.document_confirmed = false;
        t.runtime.state = RuntimeState::Creating;
        request(EngineAction::Create, t);
        runtime_changed(t);
      } else if (live(t.runtime.state)) {
        const auto desired = show ? RuntimeState::LiveVisible : RuntimeState::LiveHidden;
        if (t.runtime.state != desired) {
          t.runtime.state = desired;
          request(show ? EngineAction::Show : EngineAction::Hide, t);
          runtime_changed(t);
        }
      }
    }
    if (s.lifecycle == BrowserLifecycle::ShuttingDown && s.retired_runtimes.empty() &&
        std::none_of(s.tabs.begin(), s.tabs.end(), [](const auto& pair) {
          return pair.second.runtime.state == RuntimeState::Closing;
        })) {
      s.lifecycle = BrowserLifecycle::Stopped;
      emit(EventKind::LifecycleChanged);
    }
  }
  TabId new_tab(WorkspaceId workspace, std::string url, bool select) {
    require(valid_url(url), "Explicit non-empty URL required");
    auto& w = s.workspaces.at(workspace);
    const auto tid = id<TabId>();
    Tab t;
    t.id = tid;
    t.workspace = workspace;
    t.url = std::move(url);
    s.tabs.emplace(tid, std::move(t));
    w.tabs.push_back(tid);
    if (select || !w.active_tab)
      w.active_tab = tid;
    emit(EventKind::TabCreated, workspace, tid);
    return tid;
  }
  void remove_split(SplitGroupId id_) {
    const auto group = s.splits.at(id_);
    s.tabs.at(group.first_tab).split_group.reset();
    s.tabs.at(group.second_tab).split_group.reset();
    s.splits.erase(id_);
    emit(EventKind::SplitRemoved, group.workspace, {}, id_);
  }
  void remove_from_workspace(TabId tid) {
    const auto wid = s.tabs.at(tid).workspace;
    auto& w = s.workspaces.at(wid);
    const auto successor = close_successor(s, tid);
    if (s.tabs.at(tid).split_group)
      remove_split(*s.tabs.at(tid).split_group);
    auto pos = std::find(w.tabs.begin(), w.tabs.end(), tid);
    w.tabs.erase(pos);
    if (w.tabs.empty()) {
      s.workspaces.erase(wid);
      emit(EventKind::WorkspaceDeleted, wid);
    } else if (w.active_tab == tid) {
      w.active_tab = successor;
      if (auto group = s.tabs.at(w.active_tab).split_group)
        s.splits.at(*group).active_tab = w.active_tab;
      emit(EventKind::TabSelected, wid, w.active_tab);
    }
  }
  void suspend(WorkspaceId wid) {
    auto& w = s.workspaces.at(wid);
    require(w.state != WorkspaceState::Suspended, "Workspace already suspended");
    require(w.restore_generation < std::numeric_limits<std::int64_t>::max() - 1,
            "Restore generation exhausted");
    ++w.restore_generation;
    w.state = WorkspaceState::Suspended;
    emit(EventKind::WorkspaceStateChanged, wid);
    for (auto tid : w.tabs) {
      auto& t = s.tabs.at(tid);
      if (live(t.runtime.state) || t.runtime.state == RuntimeState::Creating) {
        t.runtime.state = RuntimeState::Closing;
        t.runtime.discard_on_close = false;
        request(EngineAction::Close, t);
        runtime_changed(t);
      }
    }
  }
  void operator()(const PageCommand&) { require(false, "Page tools require RuntimeService"); }
  void operator()(const CreateProfile& c) {
    require(!c.key.empty() && c.key.find('\0') == std::string::npos, "Invalid profile key");
    require(std::none_of(s.profiles.begin(), s.profiles.end(),
                         [&](const auto& p) { return p.second.key == c.key; }),
            "Duplicate profile key");
    auto pid = id<ProfileId>();
    s.profiles.emplace(pid, Profile{pid, c.key, true});
    emit(EventKind::ProfileCreated, {}, {}, {}, pid);
  }
  void operator()(const NameWorkspace& c) {
    auto& workspace = s.workspaces.at(c.workspace);
    require(workspace.state == WorkspaceState::Active, "Workspace is not active");
    require(c.name.size() <= 256, "Workspace name is too long");
    workspace.name = c.name;
    emit(EventKind::WorkspaceStateChanged, workspace.id);
  }
  void operator()(const CreateWorkspace& c) {
    require(c.name.size() <= 256, "Workspace name is too long");
    require(s.profiles.count(c.profile) == 1, "Profile not found");
    auto wid = id<WorkspaceId>();
    Workspace w;
    w.id = wid;
    w.profile = c.profile;
    w.name = c.name;
    s.workspaces.emplace(wid, w);
    emit(EventKind::WorkspaceCreated, wid);
    new_tab(wid, c.initial_url, true);
  }
  void operator()(const NewTab& c) { new_tab(c.workspace, c.url, c.select); }
  void operator()(const NewPageTab& c) {
    const auto source = s.tabs.at(c.source);
    require(live(source.runtime.state) && source.runtime.generation == c.source_generation &&
                s.workspaces.at(source.workspace).state == WorkspaceState::Active &&
                c.creation_token >= 0 && (c.creation_token || web_url(c.url) || view_source_url(c.url)),
            "Invalid page-created Tab source/token");
    const auto tid = new_tab(source.workspace, c.creation_token ? "about:blank" : c.url, c.select);
    auto& tab = s.tabs.at(tid);
    tab.runtime.state = RuntimeState::Creating;
    tab.runtime.generation = 1;
    request(EngineAction::Create, tab);
    out.engine_requests.back().creation_token = c.creation_token;
    runtime_changed(tab);
  }
  void operator()(const SelectTab& c) {
    require(c.time >= 0, "Invalid activation time");
    auto& t = s.tabs.at(c.tab);
    require(s.workspaces.at(t.workspace).state == WorkspaceState::Active,
            "Workspace is not active");
    require(t.runtime.state != RuntimeState::Closing, "Tab is closing");
    auto& w = s.workspaces.at(t.workspace);
    w.active_tab = c.tab;
    t.runtime.closed_for_suspend = false;
    t.last_active_time = c.time;
    if (t.split_group)
      s.splits.at(*t.split_group).active_tab = c.tab;
    emit(EventKind::TabSelected, w.id, c.tab);
  }
  void operator()(const CloseTab& c) {
    const auto t = s.tabs.at(c.tab);
    if (live(t.runtime.state) || t.runtime.state == RuntimeState::Creating) {
      request(EngineAction::Close, t);
      s.retired_runtimes.emplace(t.id, t.runtime.generation);
    } else if (t.runtime.state == RuntimeState::Closing)
      s.retired_runtimes.emplace(t.id, t.runtime.generation);
    emit(EventKind::TabClosed, t.workspace, t.id);
    remove_from_workspace(t.id);
    s.tabs.erase(t.id);
  }
  void operator()(const FinalizeClose& c) {
    auto& t = s.tabs.at(c.tab);
    require(t.runtime.generation == c.generation, "Stale close acknowledgment");
    require(live(t.runtime.state) || t.runtime.state == RuntimeState::Creating,
            "Close acknowledgment for unexpected phase");
    require(t.runtime.generation < std::numeric_limits<std::int64_t>::max() - 1,
            "Generation space exhausted");
    t.runtime.state = RuntimeState::Dormant;
    // A sequential Window close must not recreate a closed split partner.
    t.runtime.closed_for_suspend = !c.remove_tab;
    ++t.runtime.generation;
    t.runtime.loading = t.runtime.audible = false;
    runtime_changed(t);
    if (c.remove_tab) {
      const auto id = t.id;
      emit(EventKind::TabClosed, t.workspace, id);
      remove_from_workspace(id);
      s.tabs.erase(id);
    }
  }
  void operator()(const ReorderTab& c) {
    auto& w = s.workspaces.at(s.tabs.at(c.tab).workspace);
    w.tabs = reordered_tabs(s, c.tab, c.position);
    emit(EventKind::TabReordered, w.id, c.tab);
  }
  void operator()(const MoveTab& c) {
    auto& t = s.tabs.at(c.tab);
    const auto source_id = t.workspace;
    if (!c.destination) {
      require(c.new_window_bounds.has_value(), "New Window geometry required");
      auto w = s.workspaces.at(source_id);
      w.id = id<WorkspaceId>();
      w.tabs.clear();
      w.active_tab = {};
      w.bounds = *c.new_window_bounds;
      w.maximized = false;
      s.workspaces.emplace(w.id, w);
      emit(EventKind::WorkspaceCreated, w.id);
      auto move = c;
      move.destination = w.id;
      operator()(move);
      return;
    }
    auto& dest = s.workspaces.at(c.destination);
    const auto& source = s.workspaces.at(t.workspace);
    require(source.id != dest.id, "Use reorder within a Workspace");
    require(source.state == WorkspaceState::Active && dest.state == WorkspaceState::Active,
            "Move requires active Workspaces");
    require(source.profile == dest.profile, "Cross-profile live move rejected");
    require(t.runtime.state != RuntimeState::Creating && t.runtime.state != RuntimeState::Closing,
            "Runtime transition in progress");
    require(c.position <= dest.tabs.size(), "Invalid destination position");
    require(c.position == 0 || c.position == dest.tabs.size() ||
                !s.tabs.at(dest.tabs[c.position - 1]).split_group ||
                s.tabs.at(dest.tabs[c.position - 1]).split_group !=
                    s.tabs.at(dest.tabs[c.position]).split_group,
            "Move would separate a split");
    std::vector<TabId> members{t.id};
    if (t.split_group) {
      const auto& group = s.splits.at(*t.split_group);
      members = {group.first_tab, group.second_tab};
    }
    for (const auto member : members) {
      const auto phase = s.tabs.at(member).runtime.state;
      require(phase != RuntimeState::Creating && phase != RuntimeState::Closing,
              "Pair runtime transition in progress");
      require(!s.tabs.at(member).runtime.closed_for_suspend,
              "Select the suspended tab before moving it");
    }
    auto& from = s.workspaces.at(source_id);
    const auto first = std::find(from.tabs.begin(), from.tabs.end(), members.front());
    const auto index = static_cast<std::size_t>(first - from.tabs.begin());
    from.tabs.erase(first, first + static_cast<std::ptrdiff_t>(members.size()));
    const bool selected =
        std::find(members.begin(), members.end(), from.active_tab) != members.end();
    if (from.tabs.empty()) {
      s.workspaces.erase(source_id);
      emit(EventKind::WorkspaceDeleted, source_id);
    } else if (selected) {
      from.active_tab = from.tabs[std::min(index, from.tabs.size() - 1)];
      if (auto split = s.tabs.at(from.active_tab).split_group)
        s.splits.at(*split).active_tab = from.active_tab;
      emit(EventKind::TabSelected, source_id, from.active_tab);
    }
    dest.tabs.insert(dest.tabs.begin() + static_cast<std::ptrdiff_t>(c.position), members.begin(),
                     members.end());
    for (const auto member : members) {
      s.tabs.at(member).workspace = dest.id;
      emit(EventKind::TabMoved, source_id, member, {}, {}, dest.id);
    }
    if (t.split_group)
      s.splits.at(*t.split_group).workspace = dest.id;
    const bool dormant =
        t.runtime.state == RuntimeState::Dormant || t.runtime.state == RuntimeState::Discarded;
    if (!dormant || !dest.active_tab) {
      dest.active_tab = t.split_group ? s.splits.at(*t.split_group).active_tab : t.id;
      emit(EventKind::TabSelected, dest.id, dest.active_tab);
    }
  }
  void operator()(const CreateSplit& c) {
    auto& a = s.tabs.at(c.first);
    auto& b = s.tabs.at(c.second);
    require(a.id != b.id && a.workspace == b.workspace, "Split needs two distinct local tabs");
    require(!a.split_group && !b.split_group, "Tab already in a split");
    require(a.runtime.state != RuntimeState::Closing && b.runtime.state != RuntimeState::Closing,
            "Split member is closing");
    require(std::isfinite(c.ratio) && c.ratio > 0 && c.ratio < 1, "Invalid split ratio");
    require(enum_in(c.orientation, Orientation::Vertical), "Invalid orientation");
    auto& w = s.workspaces.at(a.workspace);
    require(w.state == WorkspaceState::Active, "Workspace is not active");
    const auto anchor = c.anchor ? c.anchor : c.first;
    require(anchor == a.id || anchor == b.id, "Invalid split anchor");
    const auto moving = anchor == a.id ? b.id : a.id;
    w.tabs.erase(std::find(w.tabs.begin(), w.tabs.end(), moving));
    const auto at = std::find(w.tabs.begin(), w.tabs.end(), anchor);
    w.tabs.insert(anchor == a.id ? at + 1 : at, moving);
    auto sid = id<SplitGroupId>();
    const auto active = w.active_tab == b.id ? b.id : a.id;
    s.splits.emplace(sid, SplitGroup{sid, w.id, a.id, b.id, c.orientation, c.ratio, active});
    a.split_group = sid;
    b.split_group = sid;
    w.active_tab = active;
    emit(EventKind::SplitCreated, w.id, active, sid);
  }
  void split_editable(const SplitGroup& group) {
    require(s.workspaces.at(group.workspace).state == WorkspaceState::Active,
            "Split Workspace is not active");
    require(s.tabs.at(group.first_tab).runtime.state != RuntimeState::Closing &&
                s.tabs.at(group.second_tab).runtime.state != RuntimeState::Closing,
            "Split member is closing");
  }
  void operator()(const RemoveSplit& c) {
    split_editable(s.splits.at(c.split));
    remove_split(c.split);
  }
  void operator()(const ResizeSplit& c) {
    require(std::isfinite(c.ratio) && c.ratio > 0 && c.ratio < 1, "Invalid split ratio");
    auto& g = s.splits.at(c.split);
    split_editable(g);
    g.ratio = c.ratio;
    emit(EventKind::SplitChanged, g.workspace, {}, g.id);
  }
  void operator()(const FocusSplitPane& c) {
    const auto& g = s.splits.at(c.split);
    split_editable(g);
    require((c.tab == g.first_tab || c.tab == g.second_tab) && active_split(s, g.workspace) == &g,
            "Focus needs a member of the presented split");
    (*this)(SelectTab{c.tab, c.time});
  }
  void operator()(const SwapSplitPanes& c) {
    auto& g = s.splits.at(c.split);
    split_editable(g);
    auto& order = s.workspaces.at(g.workspace).tabs;
    std::iter_swap(std::find(order.begin(), order.end(), g.first_tab),
                   std::find(order.begin(), order.end(), g.second_tab));
    std::swap(g.first_tab, g.second_tab);
    emit(EventKind::SplitChanged, g.workspace, g.active_tab, g.id);
  }
  void operator()(const SetTabMode& c) {
    require(enum_in(c.mode, TabMode::Vertical), "Invalid tab mode");
    s.workspaces.at(c.workspace).tab_mode = c.mode;
    emit(EventKind::ProjectionChanged, c.workspace);
  }
  void operator()(const SetWindowState& c) {
    require(c.bounds.width > 0 && c.bounds.height > 0, "Invalid window size");
    auto& w = s.workspaces.at(c.workspace);
    w.bounds = c.bounds;
    w.maximized = c.maximized;
    emit(EventKind::WindowStateChanged, w.id);
  }
  void operator()(const RestoreWorkspace& c) {
    auto& w = s.workspaces.at(c.workspace);
    require(w.state == WorkspaceState::Suspended, "Workspace is not suspended");
    for (auto tid : w.tabs)
      require(s.tabs.at(tid).runtime.state != RuntimeState::Closing, "Close not completed");
    require(w.restore_generation < std::numeric_limits<std::int64_t>::max() - 1,
            "Restore generation exhausted");
    ++w.restore_generation;
    w.state = WorkspaceState::Restoring;
    emit(EventKind::WorkspaceStateChanged, w.id);
  }
  void operator()(const WorkspaceReady& c) {
    auto& w = s.workspaces.at(c.workspace);
    require(w.state == WorkspaceState::Restoring, "Workspace is not restoring");
    require(w.restore_generation == c.generation, "Stale workspace restoration");
    w.state = WorkspaceState::Active;
    for (const auto id : w.tabs)
      s.tabs.at(id).runtime.closed_for_suspend = false;
    emit(EventKind::WorkspaceStateChanged, w.id);
  }
  void operator()(const SuspendWorkspace& c) { suspend(c.workspace); }
  void operator()(const DiscardTab& c) {
    auto& t = s.tabs.at(c.tab);
    require(t.runtime.state == RuntimeState::LiveHidden, "Only hidden live tabs may be discarded");
    t.runtime.state = RuntimeState::Closing;
    t.runtime.discard_on_close = true;
    request(EngineAction::Close, t);
    runtime_changed(t);
  }
  void operator()(const SetPinned& c) {
    auto& t = s.tabs.at(c.tab);
    t.pinned = c.value;
    emit(EventKind::TabChanged, t.workspace, t.id);
  }
  void operator()(const SetMuted& c) {
    auto& t = s.tabs.at(c.tab);
    t.muted = c.value;
    if (live(t.runtime.state))
      request(EngineAction::SetMuted, t);
    emit(EventKind::TabChanged, t.workspace, t.id);
  }
  void operator()(const BeginShutdown&) {
    s.lifecycle = BrowserLifecycle::ShuttingDown;
    emit(EventKind::LifecycleChanged);
    for (auto& [wid, w] : s.workspaces)
      if (w.state != WorkspaceState::Suspended)
        suspend(wid);
  }
  void navigation(TabId id,
                  std::int64_t generation,
                  EngineAction action,
                  const std::string& url = {}) {
    auto& t = s.tabs.at(id);
    auto& r = t.runtime;
    require(live(r.state) && r.generation == generation, "Navigation needs matching live runtime");
    require(s.workspaces.at(t.workspace).state == WorkspaceState::Active,
            "Navigation needs active Workspace");
    require(action != EngineAction::Navigate || web_url(url) || internal_page(url) || view_source_url(url),
            "HTTP(S) or registered internal page required");
    require(action != EngineAction::GoBack || r.can_go_back, "No back entry");
    require(action != EngineAction::GoForward || r.can_go_forward, "No forward entry");
    require(r.navigation_request < std::numeric_limits<std::int64_t>::max() - 1,
            "Navigation request space exhausted");
    ++r.navigation_request;
    r.navigation_error = r.http_status = 0;
    r.navigation_uncertain = false;
    EngineRequest request{action, id,     generation, s.workspaces.at(t.workspace).profile,
                          url,    t.muted};
    request.navigation_request = r.navigation_request;
    out.engine_requests.push_back(std::move(request));
    runtime_changed(t);  // Acceptance is not a committed URL or completed load.
  }
  void operator()(const Navigate& c) {
    navigation(c.tab, c.generation, EngineAction::Navigate, c.url);
  }
  void operator()(const NavigateInput&) {
    require(false, "Omnibox input must be resolved by RuntimeService");
  }
  void operator()(const GoBack& c) { navigation(c.tab, c.generation, EngineAction::GoBack); }
  void operator()(const GoForward& c) { navigation(c.tab, c.generation, EngineAction::GoForward); }
  void operator()(const Reload& c) { navigation(c.tab, c.generation, EngineAction::Reload); }
  void operator()(const StopLoading& c) {
    navigation(c.tab, c.generation, EngineAction::StopLoading);
  }
  void operator()(const SequentialShutdown&) {
    require(false, "Sequential shutdown must be coordinated by RuntimeService");
  }
};
}  // namespace

std::vector<TabId> reordered_tabs(const Snapshot& s, TabId tab, std::size_t position) {
  const auto& selected = s.tabs.at(tab);
  auto order = s.workspaces.at(selected.workspace).tabs;
  require(position < order.size(), "Invalid tab position");
  const auto original =
      static_cast<std::size_t>(std::find(order.begin(), order.end(), tab) - order.begin());
  std::vector<TabId> unit{tab};
  std::size_t offset = 0;
  if (selected.split_group) {
    const auto& group = s.splits.at(*selected.split_group);
    unit = {group.first_tab, group.second_tab};
    offset = tab == group.second_tab ? 1 : 0;
  }
  for (auto member : unit)
    order.erase(std::find(order.begin(), order.end(), member));
  auto at = std::min(position - std::min(position, offset), order.size());
  if (at > 0 && at < order.size() && s.tabs.at(order[at - 1]).split_group &&
      s.tabs.at(order[at - 1]).split_group == s.tabs.at(order[at]).split_group)
    at = position > original ? at + 1 : at - 1;
  order.insert(order.begin() + static_cast<std::ptrdiff_t>(at), unit.begin(), unit.end());
  return order;
}

const SplitGroup* active_split(const Snapshot& s, WorkspaceId workspace) {
  const auto w = s.workspaces.find(workspace);
  if (w == s.workspaces.end() || w->second.state != WorkspaceState::Active)
    return nullptr;
  const auto tab = s.tabs.find(w->second.active_tab);
  if (tab == s.tabs.end() || !tab->second.split_group)
    return nullptr;
  const auto group = s.splits.find(*tab->second.split_group);
  return group == s.splits.end() ? nullptr : &group->second;
}
TabId close_successor(const Snapshot& s, TabId tab) {
  const auto& t = s.tabs.at(tab);
  const auto& w = s.workspaces.at(t.workspace);
  if (w.active_tab != tab)
    return w.active_tab;
  if (t.split_group) {
    const auto& g = s.splits.at(*t.split_group);
    return g.first_tab == tab ? g.second_tab : g.first_tab;
  }
  const auto at = std::find(w.tabs.begin(), w.tabs.end(), tab);
  if (at + 1 != w.tabs.end())
    return *(at + 1);
  return at != w.tabs.begin() ? *(at - 1) : TabId{};
}

void validate(const Snapshot& s) {
  require(s.revision >= 0 && s.revision < std::numeric_limits<std::int64_t>::max() && s.next_id > 0,
          "Invalid snapshot counters");
  require(enum_in(s.lifecycle, BrowserLifecycle::Stopped), "Invalid browser lifecycle");
  std::set<std::int64_t> ids;
  auto check_id = [&](auto id) {
    require(id.value > 0 && id.value < s.next_id && ids.insert(id.value).second,
            "Invalid/duplicate ID");
  };
  std::set<std::string> keys;
  for (const auto& [pid, p] : s.profiles) {
    check_id(pid);
    require(pid == p.id && !p.key.empty() && p.key.find('\0') == std::string::npos &&
                keys.insert(p.key).second && p.persist_session_cookies,
            "Invalid profile");
  }
  std::set<TabId> owned;
  for (const auto& [wid, w] : s.workspaces) {
    check_id(wid);
    require(wid == w.id && s.profiles.count(w.profile) == 1 &&
                enum_in(w.state, WorkspaceState::Restoring) && !w.tabs.empty() &&
                w.restore_generation > 0 &&
                w.restore_generation < std::numeric_limits<std::int64_t>::max() &&
                enum_in(w.tab_mode, TabMode::Vertical) && w.bounds.width > 0 && w.bounds.height > 0,
            "Invalid workspace");
    require(std::find(w.tabs.begin(), w.tabs.end(), w.active_tab) != w.tabs.end(),
            "Invalid active tab");
    if (s.lifecycle != BrowserLifecycle::Running)
      require(w.state == WorkspaceState::Suspended, "Shutdown workspace must be suspended");
    for (auto tid : w.tabs) {
      require(s.tabs.count(tid) == 1 && s.tabs.at(tid).workspace == wid && owned.insert(tid).second,
              "Invalid tab ownership/order");
    }
  }
  require(owned.size() == s.tabs.size(), "Orphan tab");
  for (const auto& [tid, t] : s.tabs) {
    check_id(tid);
    require(t.id == tid && valid_url(t.url) && t.last_active_time >= 0 &&
                enum_in(t.runtime.state, RuntimeState::Closing) && t.runtime.generation >= 0 &&
                t.runtime.generation < std::numeric_limits<std::int64_t>::max(),
            "Invalid tab/runtime");
    require(t.runtime.navigation_request >= 0 && t.runtime.navigation_sequence >= 0 &&
                t.runtime.navigation_observed_request >= -1 &&
                t.runtime.navigation_observed_request <= t.runtime.navigation_request &&
                t.runtime.navigation_error <= 0 && t.runtime.http_status >= 0 &&
                t.runtime.http_status <= 599,
            "Invalid navigation state");
    if (live(t.runtime.state) || t.runtime.state == RuntimeState::Creating ||
        t.runtime.state == RuntimeState::Closing)
      require(t.runtime.generation > 0, "Missing runtime generation");
    if (live(t.runtime.state))
      require(visible(s, t) == (t.runtime.state == RuntimeState::LiveVisible),
              "Invalid visibility state");
    require(!t.runtime.closed_for_suspend || t.runtime.state == RuntimeState::Dormant,
            "Suspended close retained a live runtime");
    if (t.runtime.state == RuntimeState::Creating)
      require(s.workspaces.at(t.workspace).state == WorkspaceState::Active, "Inactive creation");
    if (s.lifecycle == BrowserLifecycle::Stopped)
      require(!live(t.runtime.state) && t.runtime.state != RuntimeState::Creating &&
                  t.runtime.state != RuntimeState::Closing,
              "Runtime remains at stop");
    if (t.split_group) {
      require(s.splits.count(*t.split_group) == 1, "Missing split");
      const auto& g = s.splits.at(*t.split_group);
      require(g.first_tab == tid || g.second_tab == tid, "Invalid split back reference");
    }
  }
  for (const auto& [sid, g] : s.splits) {
    check_id(sid);
    require(sid == g.id && g.first_tab != g.second_tab && s.tabs.count(g.first_tab) &&
                s.tabs.count(g.second_tab) && enum_in(g.orientation, Orientation::Vertical) &&
                std::isfinite(g.ratio) && g.ratio > 0 && g.ratio < 1 &&
                (g.active_tab == g.first_tab || g.active_tab == g.second_tab),
            "Invalid split");
    for (auto tid : {g.first_tab, g.second_tab})
      require(s.tabs.at(tid).workspace == g.workspace && s.tabs.at(tid).split_group == sid,
              "Invalid split ownership");
    const auto& order = s.workspaces.at(g.workspace).tabs;
    const auto first = std::find(order.begin(), order.end(), g.first_tab);
    require(first != order.end() && first + 1 != order.end() && *(first + 1) == g.second_tab,
            "Split tabs must be adjacent in pane order");
    const auto active = s.workspaces.at(g.workspace).active_tab;
    if (active == g.first_tab || active == g.second_tab)
      require(active == g.active_tab, "Split active tab mismatch");
  }
  for (const auto& [tid, generation] : s.retired_runtimes) {
    check_id(tid);
    require(generation > 0 && generation < std::numeric_limits<std::int64_t>::max(),
            "Invalid retired runtime generation");
  }
  if (s.lifecycle == BrowserLifecycle::Stopped)
    require(s.retired_runtimes.empty(), "Retired runtime remains at stop");
}

Domain::Domain(Snapshot initial) : state_(std::move(initial)) {
  validate(state_);
}
void Domain::check_sequence() const {
  if (owner_ != std::this_thread::get_id())
    throw std::logic_error("Domain sequence violation");
}
Snapshot Domain::snapshot() const {
  check_sequence();
  return state_;
}
Outcome Domain::commit(Snapshot next, Outcome out) {
  try {
    require(next.revision < std::numeric_limits<std::int64_t>::max() - 1,
            "Revision space exhausted");
    ++next.revision;
    validate(next);
    require(out.events.size() <=
                static_cast<std::size_t>(std::numeric_limits<std::int64_t>::max() - next_event_),
            "Event sequence space exhausted");
  } catch (const std::invalid_argument& e) {
    out.reason = e.what();
    out.events.clear();
    out.engine_requests.clear();
    return out;
  }
  state_ = std::move(next);
  out.status = ResultStatus::Applied;
  for (auto& event : out.events) {
    event.sequence = next_event_++;
    event.revision = state_.revision;
  }
  return out;
}
Outcome Domain::dispatch(const Command& command,
                         bool cancelled,
                         std::optional<std::int64_t> expected_revision) {
  check_sequence();
  Outcome out;
  if (next_command_ == std::numeric_limits<std::int64_t>::max()) {
    out.reason = "Command ID space exhausted";
    return out;
  }
  out.command = CommandId{next_command_++};
  if (cancelled) {
    out.status = ResultStatus::Cancelled;
    out.reason = "Cancelled before mutation";
    return out;
  }
  if (expected_revision && *expected_revision != state_.revision) {
    out.status = ResultStatus::Stale;
    out.reason = "Stale command revision";
    return out;
  }
  if (state_.lifecycle != BrowserLifecycle::Running) {
    out.reason = "Browser shutting down/stopped";
    return out;
  }
  auto next = state_;
  try {
    Mutation m{next, out};
    std::visit(m, command);
    const auto final = std::get_if<FinalizeClose>(&command);
    if (!final || final->remove_tab)
      m.reconcile();
    return commit(std::move(next), std::move(out));
  } catch (const std::invalid_argument& e) {
    out.reason = e.what();
    out.events.clear();
    out.engine_requests.clear();
  } catch (const std::out_of_range&) {
    out.reason = "Object not found";
    out.events.clear();
    out.engine_requests.clear();
  }
  return out;
}
Outcome Domain::on_engine_event(const EngineEvent& event) {
  check_sequence();
  Outcome out;
  if (!enum_in(event.kind, EngineEventKind::Navigation) ||
      event.kind == EngineEventKind::CloseCancelled || event.kind == EngineEventKind::CloseFailed) {
    out.reason = "Invalid engine event";
    return out;
  }
  if (state_.revision >= std::numeric_limits<std::int64_t>::max() - 1) {
    out.reason = "Revision space exhausted";
    return out;
  }
  auto found = state_.tabs.find(event.tab);
  if (found == state_.tabs.end()) {
    auto retired = state_.retired_runtimes.find(event.tab);
    if (retired != state_.retired_runtimes.end() && retired->second == event.generation &&
        (event.kind == EngineEventKind::Closed || event.kind == EngineEventKind::Crashed ||
         event.kind == EngineEventKind::CreationFailed)) {
      auto next = state_;
      next.retired_runtimes.erase(event.tab);
      Mutation m{next, out};
      m.emit(EventKind::RuntimeChanged, {}, event.tab);
      m.reconcile();
      return commit(std::move(next), std::move(out));
    }
  }
  if (found == state_.tabs.end() || found->second.runtime.generation != event.generation) {
    out.status = ResultStatus::Stale;
    out.reason = "Stale runtime identity";
    return out;
  }
  auto next = state_;
  if (next.revision >= std::numeric_limits<std::int64_t>::max() - 1 ||
      found->second.runtime.generation >= std::numeric_limits<std::int64_t>::max() - 1) {
    out.reason = "Runtime counter space exhausted";
    return out;
  }
  auto& t = next.tabs.at(event.tab);
  auto& r = t.runtime;
  const bool creating = r.state == RuntimeState::Creating;
  if ((event.kind == EngineEventKind::Created && !creating) ||
      (event.kind == EngineEventKind::CreationFailed && !creating &&
       r.state != RuntimeState::Closing) ||
      (event.kind == EngineEventKind::Closed && r.state != RuntimeState::Closing) ||
      ((event.kind == EngineEventKind::Metadata || event.kind == EngineEventKind::Navigation) &&
       !live(r.state)) ||
      (event.kind == EngineEventKind::Crashed && !live(r.state) && !creating &&
       r.state != RuntimeState::Closing)) {
    out.status = ResultStatus::Stale;
    out.reason = "Unexpected runtime phase";
    return out;
  }
  Mutation m{next, out};
  if (event.kind == EngineEventKind::Navigation) {
    if (event.navigation_request != r.navigation_request ||
        event.navigation_sequence <= r.navigation_sequence) {
      out.status = ResultStatus::Stale;
      out.reason = "Stale navigation observation";
      return out;
    }
    if (event.committed && !web_url(event.url) && !view_source_url(event.url) &&
        !local_document_url(event.url) && event.url != "about:blank" && !internal_page(event.url)) {
      out.reason = "Invalid committed URL";
      return out;
    }
    r.navigation_sequence = event.navigation_sequence;
    r.navigation_observed_request = event.navigation_request;
    r.loading = event.loading;
    r.audible = event.audible;
    r.can_go_back = event.can_go_back;
    r.can_go_forward = event.can_go_forward;
    r.navigation_error = event.navigation_uncertain ? 0 : event.navigation_error;
    r.navigation_uncertain = event.navigation_uncertain;
    r.http_status = event.navigation_uncertain ? 0 : event.http_status;
    if (event.committed && !event.navigation_uncertain) {
      r.document_confirmed = true;
      t.url = event.url;
      t.title = event.title;
      t.favicon = event.favicon;
    }
    m.emit(EventKind::TabChanged, t.workspace, t.id);
  } else if (event.kind == EngineEventKind::Metadata) {
    if (r.navigation_sequence != 0 || r.navigation_request != 0) {
      out.status = ResultStatus::Stale;
      out.reason = "Legacy metadata cannot bypass navigation ordering";
      return out;
    }
    if (!valid_url(event.url)) {
      out.reason = "Invalid metadata URL";
      return out;
    }
    t.url = event.url;
    t.title = event.title;
    t.favicon = event.favicon;
    r.loading = event.loading;
    r.audible = event.audible;
    m.emit(EventKind::TabChanged, t.workspace, t.id);
  } else {
    if (event.kind == EngineEventKind::Created) {
      r.state = RuntimeState::LiveHidden;
      m.request(EngineAction::SetMuted, t);
    } else {
      // Do not automatically retry a failed/crashed active renderer in this callback.
      r.state =
          ((event.kind == EngineEventKind::Closed ||
            (event.kind == EngineEventKind::CreationFailed && r.state == RuntimeState::Closing)) &&
           !r.discard_on_close)
              ? RuntimeState::Dormant
              : RuntimeState::Discarded;
      ++r.generation;
      r.loading = false;
      r.audible = false;
      r.discard_on_close = false;
    }
    m.runtime_changed(t);
  }
  if (event.kind == EngineEventKind::Created || event.kind == EngineEventKind::Closed)
    m.reconcile();
  else if (next.lifecycle == BrowserLifecycle::ShuttingDown)
    m.reconcile();
  return commit(std::move(next), std::move(out));
}
}  // namespace browser
