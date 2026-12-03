#pragma once
#include "core/domain.h"

#include <compare>
#include <functional>

namespace browser {
struct DownloadId {
  std::uint64_t session = 0;
  std::int64_t profile = 0, tab = 0, runtime = 0;
  int browser = 0;
  std::uint32_t cef = 0;
  auto operator<=>(const DownloadId&) const = default;
};
enum class DownloadState { AwaitingDestination, InProgress, Completed, Cancelled, Interrupted };
struct DownloadItem {
  DownloadId id;
  ProfileId profile;
  TabId originating_tab;
  std::string url, suggested_name, destination;
  std::int64_t received = 0, total = -1;
  DownloadState state = DownloadState::AwaitingDestination;
  int interruption = 0;
  std::uint64_t sequence = 0;
  bool observable = true, cancel_requested = false;
  double started_ms = 0;
};
enum class DownloadEventKind { Update, Ready, SourceClosed };
struct DownloadEvent {
  DownloadItem item;
  DownloadEventKind kind = DownloadEventKind::Update;
};
enum class DownloadCommandKind { ChooseDestination, Cancel };
struct DownloadCommand {
  DownloadCommandKind kind;
  DownloadId id;
};
class DownloadEngine {
 public:
  virtual ~DownloadEngine() = default;
  virtual void download_command(const DownloadCommand& command) = 0;
};
bool download_terminal(DownloadState state);
std::string safe_download_name(std::string name);
bool valid_download_destination(const std::string& path);
std::string download_text(const DownloadItem& item);
std::string download_status(const DownloadItem& item);

// Session-only metadata. No Browser ownership, I/O, timer or persistence writes.
class DownloadController {
 public:
  DownloadController(std::uint64_t session, ProfileId profile, DownloadEngine& engine);
  bool event(const DownloadEvent& event);
  bool command(const DownloadCommand& command);
  std::vector<DownloadItem> items(ProfileId profile) const;
  std::size_t active() const;
  bool source_active(TabId source = {}) const;
  void shutdown();

 private:
  void owner() const;
  std::thread::id owner_ = std::this_thread::get_id();
  std::uint64_t session_;
  ProfileId profile_;
  DownloadEngine& engine_;
  std::map<DownloadId, DownloadItem> items_;
  bool running_ = true;
};
}  // namespace browser
