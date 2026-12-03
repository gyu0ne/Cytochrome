#pragma once

#include <cmath>
#include "core/event_queue.h"
#include "core/navigation.h"
#include "engine/adapter.h"
#include "storage/store.h"

namespace browser {
inline std::optional<int> zoom_percent(double level) {
  if (!std::isfinite(level) || level < std::log(0.25) / std::log(1.2) - 0.000001 ||
      level > std::log(5.0) / std::log(1.2) + 0.000001)
    return std::nullopt;
  return static_cast<int>(std::lround(100 * std::pow(1.2, level)));
}
// Shared Domain/storage authority; native ownership stays in the Window coordinator.
class RuntimeService {
 public:
  RuntimeService(Snapshot initial,
                 EngineAdapter& engine,
                 AsyncStorage& storage,
                 SearchProvider provider = {});
  Outcome command(const Command& command);
  Outcome engine_event(const EngineEvent& event);
  Snapshot snapshot() const;
  std::optional<Event> take_event();
  std::shared_future<std::int64_t> save();
  std::size_t pending_closes() const;
  PageToolsState page_state(TabId tab) const;
  void observe_pages();
  Outcome prepare_move(const MoveTab& move);
  Outcome retarget_move(const MoveTab& move);
  Snapshot move_candidate() const;
  Outcome commit_move(std::int64_t persisted_revision);
  void cancel_move();
  bool moving() const { return move_.has_value(); }
  Outcome close_workspace(WorkspaceId workspace, bool sequential);
  Outcome reopen_tab(WorkspaceId workspace);
  void set_search_provider(SearchProvider provider) { provider_ = std::move(provider); }
  void set_find_case_default(bool enabled);

 private:
  struct PendingClose {
    std::int64_t request, generation;
    bool suspend;
  };
  Outcome request_close(TabId tab, bool suspend);
  void remember_closed_tab(const Snapshot& state, const Tab& tab);
  Outcome continue_sequential_close();
  bool sequential_close_ = false;
  TabId sequential_last_;
  WorkspaceId closing_workspace_;
  std::map<TabId, PendingClose> closes_;
  std::map<ProfileId, std::vector<std::string>> recently_closed_;
  std::int64_t next_close_ = 1;

  Outcome apply(Outcome outcome);
  Domain domain_;
  EngineAdapter& engine_;
  AsyncStorage& storage_;
  EventQueue events_;
  SearchProvider provider_;
  bool find_case_default_ = false;
  Outcome page_command(const PageCommand& command);
  void resume_page_searches();
  std::map<TabId, PageToolsState> pages_;
  std::int64_t next_page_request_ = 1;
  std::optional<MoveTab> move_;
  std::optional<Snapshot> move_candidate_;
  std::int64_t saving_revision_ = -1;
  std::shared_future<std::int64_t> saving_;
};
}  // namespace browser
