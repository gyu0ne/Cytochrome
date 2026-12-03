#include "runtime/download_bridge.h"

#include "include/cef_task.h"

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <stdexcept>
#include <utility>

namespace browser {
namespace {
std::atomic<std::uint64_t> next_session{0};
class Task final : public CefTask {
 public:
  explicit Task(std::function<void()> work) : work_(std::move(work)) {}
  void Execute() override { work_(); }

 private:
  std::function<void()> work_;
  IMPLEMENT_REFCOUNTING(Task);
};
void owner() {
  if (!CefCurrentlyOn(TID_UI))
    throw std::logic_error("Download adapter owner sequence violation");
}
class Selection final : public CefRunFileDialogCallback {
 public:
  explicit Selection(std::function<void(const std::vector<CefString>&)> work)
      : work_(std::move(work)) {}
  void OnFileDialogDismissed(const std::vector<CefString>& paths) override { work_(paths); }

 private:
  std::function<void(const std::vector<CefString>&)> work_;
  IMPLEMENT_REFCOUNTING(Selection);
};
}  // namespace
CefDownloadBridge::CefDownloadBridge(ProfileId profile, Sink sink)
    : profile_(profile), session_(++next_session), sink_(std::move(sink)) {
  owner();
}
DownloadId CefDownloadBridge::id(CefRefPtr<CefBrowser> browser,
                                 TabId tab,
                                 std::int64_t runtime,
                                 std::uint32_t cef) const {
  return {session_, profile_.value, tab.value, runtime, browser->GetIdentifier(), cef};
}
bool CefDownloadBridge::can_download() const {
  owner();
  return running_ && std::count_if(transfers_.begin(), transfers_.end(), [](const auto& x) {
                       return !download_terminal(x.second.item.state);
                     }) < 8;
}
bool CefDownloadBridge::before(CefRefPtr<CefBrowser> browser,
                               TabId tab,
                               std::int64_t runtime,
                               CefRefPtr<CefDownloadItem> item,
                               const CefString& name,
                               CefRefPtr<CefBeforeDownloadCallback> callback) {
  owner();
  if (!running_ || !item->IsValid())
    return false;
  const auto key = id(browser, tab, runtime, item->GetId());
  if (!transfers_.count(key))
    update(browser, tab, runtime, item, nullptr);
  auto it = transfers_.find(key);
  if (it == transfers_.end() || download_terminal(it->second.item.state))
    return false;
  auto& transfer = it->second;
  transfer.item.suggested_name = safe_download_name(name.ToString());
  // Chromium may request the target again for this same download after interruption.
  if (!transfer.selected_path.empty()) {
    callback->Continue(transfer.selected_path, false);
    return true;
  }
  transfer.before = callback;
  transfer.browser = browser;
  emit(transfer, DownloadEventKind::Ready);
  return true;
}
void CefDownloadBridge::update(CefRefPtr<CefBrowser> browser,
                               TabId tab,
                               std::int64_t runtime,
                               CefRefPtr<CefDownloadItem> item,
                               CefRefPtr<CefDownloadItemCallback> callback) {
  owner();
  if (!running_ || !item->IsValid())
    return;
  const auto key = id(browser, tab, runtime, item->GetId());
  if (!transfers_.count(key)) {
    if (item->IsComplete() || item->IsCanceled() || item->IsInterrupted())
      return;  // No resurrection of an evicted terminal observation.
    if (!can_download()) {
      if (callback)
        callback->Cancel();
      return;
    }
    if (transfers_.size() >= 128) {
      const auto old = std::find_if(transfers_.begin(), transfers_.end(), [](const auto& x) {
        return download_terminal(x.second.item.state);
      });
      if (old != transfers_.end())
        transfers_.erase(old);
    }
    auto& value = transfers_[key].item;
    value.id = key;
    value.profile = profile_;
    value.originating_tab = tab;
    value.url = item->GetURL().ToString().substr(0, 16384);
    value.suggested_name = safe_download_name(item->GetSuggestedFileName().ToString());
    CefTime started;
    if (cef_time_from_basetime(item->GetStartTime(), &started))
      value.started_ms = started.GetDoubleT() * 1000;
  }
  auto& transfer = transfers_.at(key);
  if (download_terminal(transfer.item.state) || !transfer.item.observable)
    return;
  auto& value = transfer.item;
  value.received = item->GetReceivedBytes();
  value.total = item->GetPercentComplete() < 0 ? -1 : item->GetTotalBytes();
  value.interruption = static_cast<int>(item->GetInterruptReason());
  const auto path = item->GetFullPath().ToString();
  if (!path.empty())
    value.destination = path;
  if (item->IsComplete())
    value.state = DownloadState::Completed;
  else if (item->IsCanceled())
    value.state = DownloadState::Cancelled;
  else if (item->IsInterrupted())
    value.state = DownloadState::Interrupted;
  else if (!value.destination.empty())
    value.state = DownloadState::InProgress;
  if (callback)
    transfer.control = callback;
  emit(transfer, DownloadEventKind::Update);
  if (download_terminal(value.state)) {
    transfer.before = nullptr;
    transfer.control = nullptr;
    transfer.browser = nullptr;
  }
}
void CefDownloadBridge::emit(Transfer& transfer, DownloadEventKind kind) {
  transfer.item.sequence = ++sequence_;
  DownloadEvent event{transfer.item, kind};
  if (kind != DownloadEventKind::Update) {
    auto pending = std::move(pending_);
    pending_.clear();
    for (auto& [key, value] : pending)
      sink_(std::move(value));
    sink_(std::move(event));
    return;
  }
  pending_[event.item.id] = std::move(event);
  if (posted_)
    return;
  posted_ = true;
  const auto weak = weak_from_this();
  CefPostTask(TID_UI, new Task([weak] {
                if (auto self = weak.lock()) {
                  self->posted_ = false;
                  auto pending = std::move(self->pending_);
                  self->pending_.clear();
                  if (self->running_)
                    for (auto& [key, value] : pending)
                      self->sink_(std::move(value));
                }
              }));
}
void CefDownloadBridge::selected(DownloadId key, const std::vector<CefString>& paths) {
  owner();
  auto it = transfers_.find(key);
  if (!running_ || it == transfers_.end())
    return;
  auto& transfer = it->second;
  transfer.dialog = false;
  auto before = std::exchange(transfer.before, nullptr);
  transfer.browser = nullptr;
  if (!before || download_terminal(transfer.item.state))
    return;
  if (paths.size() != 1 || !valid_download_destination(paths[0].ToString())) {
    if (transfer.control)
      transfer.control->Cancel();
    return;  // Releasing unexecuted continuation also cancels, including picker cancel.
  }
  const std::filesystem::path path(paths[0].ToWString());
  transfer.item.destination = CefString(path.lexically_normal().wstring()).ToString();
  transfer.selected_path = transfer.item.destination;
  transfer.item.state = DownloadState::InProgress;
  emit(transfer, DownloadEventKind::Update);
  before->Continue(transfer.item.destination, false);
}
void CefDownloadBridge::download_command(const DownloadCommand& command) {
  owner();
  const auto it = transfers_.find(command.id);
  if (!running_ || it == transfers_.end() || download_terminal(it->second.item.state))
    return;
  auto& transfer = it->second;
  if (command.kind == DownloadCommandKind::Cancel) {
    transfer.before = nullptr;
    if (transfer.control)
      transfer.control->Cancel();
    return;
  }
  if (!transfer.before || !transfer.browser || transfer.dialog)
    return;
  transfer.dialog = true;
  const auto weak = weak_from_this();
  transfer.browser->GetHost()->RunFileDialog(
      FILE_DIALOG_SAVE, "파일 저장", transfer.item.suggested_name, {},
      new Selection([weak, key = command.id](const auto& paths) {
        if (auto self = weak.lock())
          self->selected(key, paths);
      }));
}
bool CefDownloadBridge::active_from(TabId tab, std::int64_t runtime) const {
  owner();
  return std::any_of(transfers_.begin(), transfers_.end(), [&](const auto& item) {
    return item.first.tab == tab.value && item.first.runtime == runtime &&
           !download_terminal(item.second.item.state);
  });
}
bool CefDownloadBridge::choosing_destination_from(TabId tab, std::int64_t runtime) const {
  owner();
  return std::any_of(transfers_.begin(), transfers_.end(), [&](const auto& item) {
    return item.first.tab == tab.value && item.first.runtime == runtime &&
           item.second.item.state == DownloadState::AwaitingDestination;
  });
}
void CefDownloadBridge::source_closed(TabId tab, std::int64_t runtime) {
  owner();
  // shortcut: terminal state becomes unknown here; upgrade when source-independent
  // events are proved.
  for (auto& [key, transfer] : transfers_)
    if (key.tab == tab.value && key.runtime == runtime && !download_terminal(transfer.item.state)) {
      transfer.item.observable = false;
      transfer.browser = nullptr;
      transfer.before = nullptr;
      emit(transfer, DownloadEventKind::SourceClosed);
    }
}
void CefDownloadBridge::shutdown() {
  owner();
  running_ = false;
  for (auto& [key, transfer] : transfers_) {
    transfer.before = nullptr;
    if (!download_terminal(transfer.item.state) && transfer.control)
      transfer.control->Cancel();
  }
  transfers_.clear();
  pending_.clear();
  sink_ = {};
}
}  // namespace browser
