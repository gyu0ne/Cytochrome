#include "runtime/service.h"

#include <limits>
#include <utility>

namespace browser {
RuntimeService::RuntimeService(Snapshot initial,
                               EngineAdapter& engine,
                               AsyncStorage& storage,
                               SearchProvider provider)
    : domain_(std::move(initial)),
      engine_(engine),
      storage_(storage),
      provider_(std::move(provider)) {}

Outcome RuntimeService::apply(Outcome outcome) {
  if (outcome.status == ResultStatus::Applied) {
    events_.publish(outcome);
    for (const auto& request : outcome.engine_requests)
      engine_.submit(request);
  }
  return outcome;
}
Outcome RuntimeService::command(const Command& command) {
  const auto snapshot = domain_.snapshot();  // Also enforces the Domain owner sequence.
  if (move_) {
    Outcome out;
    out.reason = "Tab transfer pending; try again after completion";
    return out;
  }
  if (sequential_close_ && !std::holds_alternative<SetWindowState>(command)) {
    Outcome out;
    out.reason = "Sequential close pending; answer the current page dialog";
    return out;
  }
  if (std::holds_alternative<SequentialShutdown>(command)) {
    Outcome out;
    if (snapshot.lifecycle != BrowserLifecycle::Running || !closes_.empty() ||
        snapshot.workspaces.size() != 1 || !snapshot.retired_runtimes.empty()) {
      out.reason = "Wait for current lifecycle operation before sequential close";
      return out;
    }
    for (const auto& [id, tab] : snapshot.tabs)
      if (tab.runtime.state == RuntimeState::Creating ||
          tab.runtime.state == RuntimeState::Closing) {
        out.reason = "Wait for Tab creation or teardown before sequential close";
        return out;
      }
    sequential_last_ = snapshot.workspaces.begin()->second.active_tab;
    sequential_close_ = true;
    return continue_sequential_close();
  }
  if (const auto page = std::get_if<PageCommand>(&command))
    return page_command(*page);
  if (std::holds_alternative<FinalizeClose>(command)) {
    Outcome out;
    out.reason = "Native close acknowledgment is not a UI command";
    return out;
  }
  if (const auto close = std::get_if<CloseTab>(&command))
    return request_close(close->tab, false);
  if (std::holds_alternative<SuspendWorkspace>(command) ||
      std::holds_alternative<DiscardTab>(command)) {
    Outcome out;
    out.reason = "Independent suspension/discard close transactions are unverified";
    return out;
  }
  if (std::holds_alternative<BeginShutdown>(command)) {
    std::vector<TabId> live;
    for (const auto& [id, tab] : snapshot.tabs)
      if (tab.runtime.state == RuntimeState::LiveVisible ||
          tab.runtime.state == RuntimeState::LiveHidden ||
          tab.runtime.state == RuntimeState::Creating)
        live.push_back(id);
    // shortcut: refuse multi-live shutdown until reversible Window preflight is validated.
    if (!closes_.empty() || live.size() > 1) {
      Outcome out;
      out.reason =
          "Multi-live Window cancellation transaction is unverified; close Tabs individually";
      return out;
    }
    if (!live.empty())
      return request_close(live.front(), true);
  }
  if (!closes_.empty()) {
    const bool window = closes_.begin()->second.suspend;
    const bool safe = std::holds_alternative<SelectTab>(command) ||
                      std::holds_alternative<FocusSplitPane>(command) ||
                      std::holds_alternative<SetWindowState>(command) ||
                      std::holds_alternative<SetMuted>(command);
    if (window || !safe) {
      Outcome out;
      out.reason = "Topology/lifecycle change waits for pending close";
      return out;
    }
  }
  const auto create_split = std::get_if<CreateSplit>(&command);
  if (std::holds_alternative<MoveTab>(command) ||
      (create_split && create_split->orientation != Orientation::Horizontal)) {
    Outcome result;
    result.reason = "Only same-Window side-by-side split presentation is supported";
    return result;
  }
  if (create_split) {
    for (const auto id : {create_split->first, create_split->second}) {
      const auto found = snapshot.tabs.find(id);
      if (found == snapshot.tabs.end() ||
          (found->second.runtime.state != RuntimeState::LiveVisible &&
           found->second.runtime.state != RuntimeState::LiveHidden)) {
        Outcome out;
        out.reason = "Split creation needs two existing live Tabs";
        return out;
      }
    }
  }
  if (const auto input = std::get_if<NavigateInput>(&command)) {
    const auto classified = classify_input(input->input);
    try {
      if (classified.kind == InputKind::Invalid)
        throw std::invalid_argument("Empty, invalid or unsupported Omnibox input");
      const auto url = classified.kind == InputKind::Search ? search_url(provider_, classified.text)
                                                            : classified.text;
      return apply(domain_.dispatch(Navigate{input->tab, input->generation, url}));
    } catch (const std::invalid_argument& e) {
      Outcome out;
      out.reason = e.what();
      return out;
    }
  }
  return apply(domain_.dispatch(command));
}
Outcome RuntimeService::prepare_move(const MoveTab& move) {
  const auto state = domain_.snapshot();
  Outcome out;
  if (move_ || sequential_close_ || !closes_.empty() || !state.retired_runtimes.empty() ||
      state.lifecycle != BrowserLifecycle::Running) {
    out.reason = "Wait for the current transfer or lifecycle operation";
    return out;
  }
  Domain candidate(state);
  out = candidate.dispatch(move);
  if (out.status == ResultStatus::Applied) {
    move_ = move;
    move_candidate_ = candidate.snapshot();
  }
  return out;
}
Snapshot RuntimeService::move_candidate() const {
  domain_.snapshot();
  if (!move_candidate_)
    throw std::logic_error("No prepared tab transfer");
  return *move_candidate_;
}
Outcome RuntimeService::retarget_move(const MoveTab& move) {
  if (!move_ || move_->tab != move.tab)
    return {};
  Domain candidate(domain_.snapshot());
  auto out = candidate.dispatch(move);
  if (out.status == ResultStatus::Applied) {
    move_ = move;
    move_candidate_ = candidate.snapshot();
  }
  return out;
}
Outcome RuntimeService::commit_move(std::int64_t persisted_revision) {
  if (!move_ || !move_candidate_)
    return {};
  if (persisted_revision != move_candidate_->revision) {
    Outcome out;
    out.reason = "Transfer requires its exact durable snapshot revision";
    return out;
  }
  const auto move = *move_;
  const auto revision = move_candidate_->revision - 1;
  auto out = domain_.dispatch(move, false, revision);
  if (out.status == ResultStatus::Applied) {
    std::promise<std::int64_t> saved;
    saving_revision_ = move_candidate_->revision;
    saved.set_value(saving_revision_);
    saving_ = saved.get_future().share();
    cancel_move();
    return apply(std::move(out));
  }
  return out;
}
void RuntimeService::cancel_move() {
  domain_.snapshot();
  move_.reset();
  move_candidate_.reset();
}
Outcome RuntimeService::close_workspace(WorkspaceId workspace, bool sequential) {
  const auto state = domain_.snapshot();
  Outcome out;
  const auto w = state.workspaces.find(workspace);
  if (move_ || sequential_close_ || !closes_.empty() || w == state.workspaces.end() ||
      w->second.state != WorkspaceState::Active || !state.retired_runtimes.empty()) {
    out.reason = "Wait for the current lifecycle operation";
    return out;
  }
  std::size_t live = 0;
  for (auto id : w->second.tabs) {
    const auto phase = state.tabs.at(id).runtime.state;
    if (phase == RuntimeState::Creating || phase == RuntimeState::Closing) {
      out.reason = "Wait for Tab creation or teardown";
      return out;
    }
    live += phase == RuntimeState::LiveVisible || phase == RuntimeState::LiveHidden;
  }
  if (live > 1 && !sequential) {
    out.reason = "Multi-live atomic Window close remains unverified";
    return out;
  }
  closing_workspace_ = workspace;
  sequential_last_ = w->second.active_tab;
  sequential_close_ = true;
  return continue_sequential_close();
}
Outcome RuntimeService::continue_sequential_close() {
  const auto state = domain_.snapshot();
  TabId next;
  for (const auto& [id, tab] : state.tabs)
    if ((!closing_workspace_ || tab.workspace == closing_workspace_) &&
        (tab.runtime.state == RuntimeState::LiveVisible ||
         tab.runtime.state == RuntimeState::LiveHidden)) {
      if (!next || next == sequential_last_)
        next = id;
    }
  if (!next) {
    sequential_close_ = false;
    if (closing_workspace_) {
      const auto workspace = std::exchange(closing_workspace_, {});
      return apply(domain_.dispatch(SuspendWorkspace{workspace}));
    }
    return apply(domain_.dispatch(BeginShutdown{}));
  }
  // Close the original active Tab last, retaining its selection for the next launch.
  apply(domain_.dispatch(SelectTab{next, state.tabs.at(next).last_active_time}));
  try {
    return request_close(next, true);
  } catch (...) {
    sequential_close_ = false;
    throw;
  }
}
void RuntimeService::remember_closed_tab(const Snapshot& state, const Tab& tab) {
  constexpr std::size_t limit = 25;
  auto& closed = recently_closed_[state.workspaces.at(tab.workspace).profile];
  if (closed.size() == limit)
    closed.erase(closed.begin());
  closed.push_back(tab.url);
}
Outcome RuntimeService::reopen_tab(WorkspaceId workspace) {
  const auto state = domain_.snapshot();
  const auto target = state.workspaces.find(workspace);
  if (target == state.workspaces.end())
    return {};
  const auto closed = recently_closed_.find(target->second.profile);
  if (closed == recently_closed_.end() || closed->second.empty())
    return {};
  auto outcome = command(NewTab{workspace, closed->second.back(), true});
  if (outcome.status == ResultStatus::Applied)
    closed->second.pop_back();
  return outcome;
}
Outcome RuntimeService::request_close(TabId id, bool suspend) {
  const auto snapshot = domain_.snapshot();
  Outcome out;
  const auto it = snapshot.tabs.find(id);
  if (snapshot.lifecycle != BrowserLifecycle::Running || it == snapshot.tabs.end()) {
    out.reason = "Close needs an existing running Tab";
    return out;
  }
  if (const auto pending = closes_.find(id); pending != closes_.end()) {
    out.status = ResultStatus::Applied;
    out.reason = "Existing close request retained";
    return out;
  }
  if (!closes_.empty() || next_close_ == std::numeric_limits<std::int64_t>::max()) {
    out.reason = "Another close request is pending or request IDs exhausted";
    return out;
  }
  const auto& tab = it->second;
  if (tab.runtime.state == RuntimeState::Dormant || tab.runtime.state == RuntimeState::Discarded) {
    auto outcome = apply(domain_.dispatch(CloseTab{id}));
    if (!suspend && outcome.status == ResultStatus::Applied)
      remember_closed_tab(snapshot, tab);
    return outcome;
  }
  if (tab.runtime.state == RuntimeState::Closing) {
    out.reason = "Runtime teardown already pending";
    return out;
  }
  const PendingClose pending{next_close_++, tab.runtime.generation, suspend};
  closes_.emplace(id, pending);
  EngineRequest request{EngineAction::RequestClose,
                        id,
                        pending.generation,
                        snapshot.workspaces.at(tab.workspace).profile,
                        tab.url,
                        tab.muted,
                        pending.request};
  request.keep_downloads = !suspend;
  try {
    engine_.submit(request);
  } catch (...) {
    closes_.erase(id);
    throw;
  }
  out.status = ResultStatus::Applied;
  out.engine_requests.push_back(request);
  return out;
}
Outcome RuntimeService::engine_event(const EngineEvent& event) {
  const auto current = domain_.snapshot();
  if (move_) {
    Outcome out;
    out.reason = "Transfer coordinator must retain and replay this callback";
    return out;
  }
  if (event.kind == EngineEventKind::ContentFocused) {
    Outcome out;
    out.status = ResultStatus::Stale;
    const auto tab = current.tabs.find(event.tab);
    const auto page = pages_.find(event.tab);
    if (sequential_close_ || tab == current.tabs.end() || page == pages_.end() ||
        closes_.count(event.tab) || event.browser_id <= 0 ||
        tab->second.runtime.state != RuntimeState::LiveVisible ||
        tab->second.runtime.generation != event.generation ||
        page->second.generation != event.generation ||
        page->second.browser_id != event.browser_id || !tab->second.split_group ||
        current.workspaces.at(tab->second.workspace).active_tab == event.tab)
      return out;
    return command(FocusSplitPane{*tab->second.split_group, event.tab, event.focus_time});
  }
  if (event.kind == EngineEventKind::FindResult || event.kind == EngineEventKind::ZoomResult ||
      event.kind == EngineEventKind::PageDocument || event.kind == EngineEventKind::PageReady) {
    Outcome out;
    out.status = ResultStatus::Stale;
    const auto tab = current.tabs.find(event.tab);
    auto page = pages_.find(event.tab);
    if (tab == current.tabs.end() || page == pages_.end() ||
        tab->second.runtime.generation != event.generation ||
        page->second.generation != event.generation ||
        page->second.browser_id != event.browser_id ||
        (tab->second.runtime.state != RuntimeState::LiveVisible &&
         tab->second.runtime.state != RuntimeState::LiveHidden))
      return out;
    auto& p = page->second;
    if (event.kind == EngineEventKind::PageDocument) {
      if (event.document <= p.document)
        return out;
      p.document = event.document;
      p.count = p.ordinal = 0;
      p.busy = p.visible && !p.query.empty();
      p.find_deferred = p.busy;
      p.document_ready = false;
      p.zoom_known = false;
    } else if (event.document != p.document) {
      return out;
    } else if (event.kind == EngineEventKind::PageReady) {
      if (p.document_ready)
        return out;
      p.document_ready = true;
      if (p.visible && !p.query.empty() && closes_.empty()) {
        const auto query = p.query;
        p.query.clear();
        page_command({event.tab, event.generation, PageAction::QueryFind, query});
      }
    } else if (event.kind == EngineEventKind::ZoomResult) {
      if (!zoom_percent(event.zoom_level))
        return out;
      p.zoom_known = true;
      p.zoom_level = event.zoom_level;
    } else {
      if (!p.visible || event.page_request != p.request || event.find_count < 0 ||
          event.find_ordinal < 0 || event.find_ordinal > event.find_count)
        return out;
      p.count = event.find_count;
      p.ordinal = event.find_ordinal;
      p.busy = !event.find_final;
    }
    out.status = ResultStatus::Applied;
    return out;  // Ephemeral projection only: no Domain revision or persistence write.
  }
  if (event.kind == EngineEventKind::Created) {
    const auto tab = current.tabs.find(event.tab);
    if (tab != current.tabs.end() && tab->second.runtime.generation == event.generation &&
        tab->second.runtime.state == RuntimeState::Creating) {
      auto& p = pages_[event.tab];
      p = {};
      p.match_case = find_case_default_;
      p.generation = event.generation;
      p.browser_id = event.browser_id;
    }
  }
  auto pending = closes_.find(event.tab);
  const bool match = pending != closes_.end() && pending->second.generation == event.generation;
  if (event.kind == EngineEventKind::Closed && !event.close_request && !match) {
    const auto tab = current.tabs.find(event.tab);
    const auto page = pages_.find(event.tab);
    if (tab != current.tabs.end() && page != pages_.end() && event.browser_id > 0 &&
        page->second.browser_id == event.browser_id &&
        tab->second.runtime.generation == event.generation &&
        (tab->second.runtime.state == RuntimeState::LiveVisible ||
         tab->second.runtime.state == RuntimeState::LiveHidden)) {
      // Chromium has already approved script window.close and retired this Browser.
      auto out = apply(domain_.dispatch(FinalizeClose{event.tab, event.generation, true}));
      if (out.status == ResultStatus::Applied) {
        pages_.erase(event.tab);
        resume_page_searches();
      }
      return out;
    }
  }
  if (event.kind == EngineEventKind::CloseCancelled || event.kind == EngineEventKind::CloseFailed ||
      (event.kind == EngineEventKind::Closed && event.close_request != 0)) {
    if (!match || pending->second.request != event.close_request) {
      Outcome out;
      out.status = ResultStatus::Stale;
      out.reason = "Stale close request identity";
      return out;
    }
    const auto intent = pending->second;
    closes_.erase(pending);
    if (event.kind == EngineEventKind::CloseCancelled ||
        event.kind == EngineEventKind::CloseFailed) {
      sequential_close_ = false;
      closing_workspace_ = {};
      Outcome out;
      out.status = event.kind == EngineEventKind::CloseCancelled ? ResultStatus::Cancelled
                                                                 : ResultStatus::Rejected;
      out.reason = event.kind == EngineEventKind::CloseCancelled
                       ? "Engine reports default beforeunload dialog rejection"
                       : "Close result observer failed; Browser preserved";
      resume_page_searches();
      return out;
    }
    const auto& tab = current.tabs.at(event.tab);
    const auto& workspace = current.workspaces.at(tab.workspace);
    if (!intent.suspend && event.download_retained && workspace.tabs.size() == 1) {
      const auto replacement = apply(domain_.dispatch(NewTab{tab.workspace, newtab_url, true}));
      if (replacement.status != ResultStatus::Applied)
        throw std::logic_error("Could not keep the download window open");
    }
    auto out = apply(domain_.dispatch(FinalizeClose{event.tab, event.generation, !intent.suspend}));
    if (out.status != ResultStatus::Applied)
      throw std::logic_error("Native Browser closed but logical commit failed");
    pages_.erase(event.tab);
    if (!intent.suspend) {
      remember_closed_tab(current, current.tabs.at(event.tab));
      resume_page_searches();
    }
    if (intent.suspend) {
      if (sequential_close_)
        return continue_sequential_close();
      auto shutdown = apply(domain_.dispatch(BeginShutdown{}));
      if (shutdown.status != ResultStatus::Applied)
        throw std::logic_error("Native Browser closed but Window suspension failed");
      return shutdown;
    }
    return out;
  }
  if (match &&
      (event.kind == EngineEventKind::Crashed || event.kind == EngineEventKind::CreationFailed)) {
    sequential_close_ = false;
    closing_workspace_ = {};
    closes_.erase(pending);  // Engine failure is not a user cancellation or Tab deletion.
  }
  auto outcome = apply(domain_.on_engine_event(event));
  if (outcome.status == ResultStatus::Applied &&
      (event.kind == EngineEventKind::Crashed || event.kind == EngineEventKind::Closed ||
       event.kind == EngineEventKind::CreationFailed) &&
      pages_.count(event.tab) && pages_.at(event.tab).generation == event.generation)
    pages_.erase(event.tab);
  return outcome;
}
std::size_t RuntimeService::pending_closes() const {
  domain_.snapshot();
  return closes_.size();
}
Snapshot RuntimeService::snapshot() const {
  return domain_.snapshot();
}
std::optional<Event> RuntimeService::take_event() {
  return events_.take();
}
std::shared_future<std::int64_t> RuntimeService::save() {
  const auto state = domain_.snapshot();
  if (move_)
    throw std::logic_error("Transfer owns snapshot persistence until completion");
  if (saving_.valid() && saving_revision_ == state.revision) {
    if (saving_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return saving_;
    try {
      saving_.get();
      return saving_;
    } catch (const std::exception&) {
      // Retry the same revision after a real storage failure.
    }
  }
  saving_revision_ = state.revision;
  saving_ = storage_.save(state).share();
  return saving_;
}
PageToolsState RuntimeService::page_state(TabId tab) const {
  domain_.snapshot();
  const auto it = pages_.find(tab);
  return it == pages_.end() ? PageToolsState{} : it->second;
}
void RuntimeService::set_find_case_default(bool enabled) {
  if (find_case_default_ == enabled)
    return;
  find_case_default_ = enabled;
  for (auto& [tab, page] : pages_)
    if (!page.visible)
      page.match_case = enabled;
}
Outcome RuntimeService::page_command(const PageCommand& c) {
  const auto state = domain_.snapshot();
  Outcome out;
  const auto t = state.tabs.find(c.tab);
  if (state.lifecycle != BrowserLifecycle::Running || !closes_.empty() || t == state.tabs.end() ||
      t->second.runtime.generation != c.generation ||
      (t->second.runtime.state != RuntimeState::LiveVisible &&
       t->second.runtime.state != RuntimeState::LiveHidden) ||
      !pages_.count(c.tab) || pages_.at(c.tab).generation != c.generation ||
      pages_.at(c.tab).browser_id <= 0 || c.action < PageAction::OpenFind ||
      c.action > PageAction::ZoomReset || c.text.size() > 4096 ||
      c.text.find('\0') != std::string::npos) {
    out.reason = "Page command requires a live matching runtime and no pending close";
    return out;
  }
  auto& p = pages_.at(c.tab);
  EngineRequest request{EngineAction::Find,
                        c.tab,
                        c.generation,
                        state.workspaces.at(t->second.workspace).profile,
                        {},
                        false};
  out.status = ResultStatus::Applied;
  if (c.action == PageAction::OpenFind && p.visible)
    return out;
  if (c.action >= PageAction::ZoomIn) {
    request.action = c.action == PageAction::ZoomIn    ? EngineAction::ZoomIn
                     : c.action == PageAction::ZoomOut ? EngineAction::ZoomOut
                                                       : EngineAction::ZoomReset;
  } else {
    if (next_page_request_ == std::numeric_limits<std::int64_t>::max()) {
      out.status = ResultStatus::Rejected;
      return out;
    }
    if (c.action == PageAction::QueryFind && p.visible && p.query == c.text && !c.user_edit)
      return out;  // Native Find ignores an unchanged query; do not wait for a nonexistent
                   // callback.
    if ((c.action == PageAction::NextFind || c.action == PageAction::PreviousFind) &&
        p.query.empty()) {
      out.status = ResultStatus::Rejected;
      return out;
    }
    p.request = next_page_request_++;
    if (c.action == PageAction::QueryFind)
      p.query = c.text;
    if (c.action == PageAction::ToggleCase)
      p.match_case = !p.match_case;
    p.visible = c.action != PageAction::CloseFind;
    p.count = p.ordinal = 0;
    p.busy = p.visible && !p.query.empty();
    request.page_request = p.request;
    request.find_text = p.query;
    request.match_case = p.match_case;
    request.find_forward = c.action != PageAction::PreviousFind;
    request.find_next = c.action == PageAction::NextFind || c.action == PageAction::PreviousFind;
    if (!p.busy)
      request.action = EngineAction::StopFind;
    p.find_deferred = p.busy && !p.document_ready;
  }
  out.engine_requests.push_back(request);
  if (request.action == EngineAction::Find && !p.document_ready)
    return out;  // Await actual document completion rather than a fixed delay.
  engine_.submit(request);
  return out;
}
void RuntimeService::resume_page_searches() {
  if (!closes_.empty())
    return;
  for (auto& [tab, p] : pages_)
    if (p.find_deferred && p.document_ready && p.visible && !p.query.empty()) {
      const auto query = p.query;
      p.query.clear();
      page_command({tab, p.generation, PageAction::QueryFind, query});
    }
}
void RuntimeService::observe_pages() {
  const auto state = domain_.snapshot();
  if (state.lifecycle != BrowserLifecycle::Running || !closes_.empty())
    return;
  for (const auto& [id, tab] : state.tabs)
    if ((tab.runtime.state == RuntimeState::LiveVisible ||
         tab.runtime.state == RuntimeState::LiveHidden) &&
        pages_.count(id) && pages_.at(id).generation == tab.runtime.generation)
      engine_.submit({EngineAction::ObserveZoom,
                      id,
                      tab.runtime.generation,
                      state.workspaces.at(tab.workspace).profile,
                      {},
                      false});
}
}  // namespace browser
