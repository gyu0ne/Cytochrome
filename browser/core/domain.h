#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace browser {
template <class Tag>
struct Id {
  std::int64_t value = 0;
  explicit operator bool() const { return value > 0; }
  friend bool operator==(Id a, Id b) { return a.value == b.value; }
  friend bool operator!=(Id a, Id b) { return !(a == b); }
  friend bool operator<(Id a, Id b) { return a.value < b.value; }
};
using WorkspaceId = Id<struct WorkspaceTag>;
using TabId = Id<struct TabTag>;
using SplitGroupId = Id<struct SplitTag>;
using ProfileId = Id<struct ProfileTag>;
using CommandId = Id<struct CommandTag>;

enum class WorkspaceState { Active, Suspended, Restoring, Deleted };
enum class RuntimeState { Dormant, Creating, LiveVisible, LiveHidden, Discarded, Closing };
enum class BrowserLifecycle { Running, ShuttingDown, Stopped };
enum class TabMode { Horizontal, Vertical };
enum class Orientation { Horizontal, Vertical };

struct Rect {
  int x = 0, y = 0, width = 1000, height = 750;
};
struct Profile {
  ProfileId id;
  std::string key;
  bool persist_session_cookies = true;
};
struct TabRuntime {
  RuntimeState state = RuntimeState::Dormant;
  std::int64_t generation = 0;
  bool loading = false, audible = false;
  bool discard_on_close = false;
  bool closed_for_suspend = false;
  std::int64_t navigation_request = 0, navigation_sequence = 0;
  std::int64_t navigation_observed_request = -1;
  bool can_go_back = false, can_go_forward = false;
  int navigation_error = 0, http_status = 0;
  bool navigation_uncertain = false;
  bool document_confirmed = false;
};
struct Tab {
  TabId id;
  WorkspaceId workspace;
  std::string url, title, favicon;
  bool pinned = false, muted = false;
  std::int64_t last_active_time = 0;
  std::optional<SplitGroupId> split_group;
  TabRuntime runtime;
};
struct Workspace {
  WorkspaceId id;
  ProfileId profile;
  WorkspaceState state = WorkspaceState::Restoring;
  std::int64_t restore_generation = 1;
  std::vector<TabId> tabs;
  TabId active_tab;
  Rect bounds;
  bool maximized = false;
  TabMode tab_mode = TabMode::Horizontal;
  std::string name;
};
struct SplitGroup {
  SplitGroupId id;
  WorkspaceId workspace;
  TabId first_tab, second_tab;
  Orientation orientation = Orientation::Horizontal;
  double ratio = 0.5;
  TabId active_tab;
};
struct Snapshot {
  std::int64_t revision = 0, next_id = 1;
  BrowserLifecycle lifecycle = BrowserLifecycle::Running;
  std::map<ProfileId, Profile> profiles;
  std::map<WorkspaceId, Workspace> workspaces;
  std::map<TabId, Tab> tabs;
  std::map<SplitGroupId, SplitGroup> splits;
  // Removed product tabs may still own an engine generation awaiting close ack.
  std::map<TabId, std::int64_t> retired_runtimes;
};

struct CreateProfile {
  std::string key;
};
struct CreateWorkspace {
  ProfileId profile;
  std::string initial_url;
  std::string name{};
};
struct NameWorkspace {
  WorkspaceId workspace;
  std::string name;
};
struct NewTab {
  WorkspaceId workspace;
  std::string url;
  bool select = true;
};
// Adopt an engine-created page without replaying its navigation request.
struct NewPageTab {
  TabId source;
  std::int64_t source_generation, creation_token;
  bool select;
  std::string url = "about:blank";
};
struct SelectTab {
  TabId tab;
  std::int64_t time;
};
struct CloseTab {
  TabId tab;
};
// Service-only acknowledgment after the engine Browser has actually closed.
struct FinalizeClose {
  TabId tab;
  std::int64_t generation;
  bool remove_tab;
};
struct ReorderTab {
  TabId tab;
  std::size_t position;
};
struct MoveTab {
  TabId tab;
  WorkspaceId destination;
  std::size_t position;
  std::optional<Rect> new_window_bounds = {};
};
struct CreateSplit {
  TabId first, second;
  Orientation orientation;
  double ratio;
  TabId anchor{};  // Existing target retains its position relative to unrelated tabs.
};
struct RemoveSplit {
  SplitGroupId split;
};
struct ResizeSplit {
  SplitGroupId split;
  double ratio;
};
struct FocusSplitPane {
  SplitGroupId split;
  TabId tab;
  std::int64_t time;
};
struct SwapSplitPanes {
  SplitGroupId split;
};
struct SetTabMode {
  WorkspaceId workspace;
  TabMode mode;
};
struct SetWindowState {
  WorkspaceId workspace;
  Rect bounds;
  bool maximized;
};
struct RestoreWorkspace {
  WorkspaceId workspace;
};
struct WorkspaceReady {
  WorkspaceId workspace;
  std::int64_t generation;
};
struct SuspendWorkspace {
  WorkspaceId workspace;
};
struct DiscardTab {
  TabId tab;
};
struct SetPinned {
  TabId tab;
  bool value;
};
struct SetMuted {
  TabId tab;
  bool value;
};
struct BeginShutdown {};
// Explicit non-atomic developer helper; RuntimeService owns its coordination.
struct SequentialShutdown {};
struct Navigate {
  TabId tab;
  std::int64_t generation;
  std::string url;
};
struct NavigateInput {
  TabId tab;
  std::int64_t generation;
  std::string input;
};
struct GoBack {
  TabId tab;
  std::int64_t generation;
};
struct GoForward {
  TabId tab;
  std::int64_t generation;
};
struct Reload {
  TabId tab;
  std::int64_t generation;
};
struct StopLoading {
  TabId tab;
  std::int64_t generation;
};
enum class PageAction {
  OpenFind,
  QueryFind,
  NextFind,
  PreviousFind,
  CloseFind,
  ToggleCase,
  ZoomIn,
  ZoomOut,
  ZoomReset
};
struct PageCommand {
  TabId tab;
  std::int64_t generation;
  PageAction action;
  std::string text = {};
  bool user_edit = false;
};
struct PageToolsState {
  std::int64_t generation = 0, document = 0, request = 0;
  int browser_id = 0, count = 0, ordinal = 0;
  bool visible = false, match_case = false, busy = false, zoom_known = false;
  bool document_ready = false;
  bool find_deferred = false;
  std::string query;
  double zoom_level = 0;
};
using Command = std::variant<CreateProfile,
                             CreateWorkspace,
                             NameWorkspace,
                             NewTab,
                             SelectTab,
                             CloseTab,
                             ReorderTab,
                             MoveTab,
                             CreateSplit,
                             RemoveSplit,
                             ResizeSplit,
                             FocusSplitPane,
                             SwapSplitPanes,
                             SetTabMode,
                             SetWindowState,
                             RestoreWorkspace,
                             WorkspaceReady,
                             SuspendWorkspace,
                             DiscardTab,
                             SetPinned,
                             SetMuted,
                             BeginShutdown,
                             FinalizeClose,
                             Navigate,
                             NavigateInput,
                             GoBack,
                             GoForward,
                             Reload,
                             StopLoading,
                             PageCommand,
                             SequentialShutdown,
                             NewPageTab>;

enum class EngineAction {
  Create,
  Show,
  Hide,
  Close,
  SetMuted,
  RequestClose,
  Navigate,
  GoBack,
  GoForward,
  Reload,
  StopLoading,
  Find,
  StopFind,
  ZoomIn,
  ZoomOut,
  ZoomReset,
  ObserveZoom
};
struct EngineRequest {
  EngineAction action;
  TabId tab;
  std::int64_t generation;
  ProfileId profile;
  std::string url;
  bool muted;
  std::int64_t close_request = 0;
  std::int64_t navigation_request = 0;
  std::int64_t page_request = 0;
  std::string find_text = {};
  bool find_forward = true, match_case = false, find_next = false;
  std::int64_t creation_token = 0;
  bool keep_downloads = false;
};
enum class EngineEventKind {
  Created,
  CreationFailed,
  Closed,
  Crashed,
  Metadata,
  CloseCancelled,
  CloseFailed,
  Navigation,
  FindResult,
  ZoomResult,
  PageDocument,
  PageReady,
  ContentFocused
};
struct EngineEvent {
  EngineEventKind kind;
  TabId tab;
  std::int64_t generation;
  std::string url, title, favicon;
  bool loading = false, audible = false;
  std::int64_t close_request = 0;
  std::int64_t navigation_request = 0, navigation_sequence = 0;
  bool committed = false, can_go_back = false, can_go_forward = false;
  int navigation_error = 0, http_status = 0;
  bool navigation_uncertain = false;
  bool visit_completed = false;
  std::int64_t page_request = 0, document = 0;
  int browser_id = 0, find_identifier = -1, find_count = 0, find_ordinal = 0;
  bool find_final = false;
  double zoom_level = 0;
  std::int64_t focus_time = 0;
  bool download_retained = false;
};
enum class EventKind {
  ProfileCreated,
  WorkspaceCreated,
  WorkspaceStateChanged,
  WorkspaceDeleted,
  TabCreated,
  TabSelected,
  TabClosed,
  TabMoved,
  TabReordered,
  TabChanged,
  SplitCreated,
  SplitRemoved,
  SplitChanged,
  ProjectionChanged,
  WindowStateChanged,
  RuntimeChanged,
  LifecycleChanged
};
struct Event {
  std::int64_t sequence;
  CommandId command;
  EventKind kind;
  WorkspaceId workspace;
  TabId tab;
  SplitGroupId split;
  ProfileId profile;
  WorkspaceId destination;
  std::int64_t revision;
};
enum class ResultStatus { Applied, Rejected, Cancelled, Stale };
struct Outcome {
  CommandId command;
  ResultStatus status = ResultStatus::Rejected;
  std::string reason;
  std::vector<Event> events;
  std::vector<EngineRequest> engine_requests;
};

// Throws for invalid snapshots at both the command and database trust boundaries.
void validate(const Snapshot& snapshot);
const SplitGroup* active_split(const Snapshot& snapshot, WorkspaceId workspace);
TabId close_successor(const Snapshot& snapshot, TabId tab);
// Requested position is the selected member's final slot; split pairs move together.
std::vector<TabId> reordered_tabs(const Snapshot& snapshot, TabId tab, std::size_t position);

class Domain {
 public:
  explicit Domain(Snapshot initial = {});
  Domain(const Domain&) = delete;
  Domain& operator=(const Domain&) = delete;
  Snapshot snapshot() const;
  Outcome dispatch(const Command& command,
                   bool cancelled = false,
                   std::optional<std::int64_t> expected_revision = std::nullopt);
  Outcome on_engine_event(const EngineEvent& event);

 private:
  void check_sequence() const;
  Outcome commit(Snapshot next, Outcome outcome);
  Snapshot state_;
  std::thread::id owner_ = std::this_thread::get_id();
  std::int64_t next_command_ = 1, next_event_ = 1;
};
}  // namespace browser
