#pragma once
#include "include/cef_download_handler.h"
#include "services/downloads.h"

#include <memory>

namespace browser {
// Pinned public CEF boundary. Value snapshots only; CefDownloadItem never escapes callbacks.
class CefDownloadBridge : public DownloadEngine,
                          public std::enable_shared_from_this<CefDownloadBridge> {
 public:
  using Sink = std::function<void(DownloadEvent)>;
  CefDownloadBridge(ProfileId profile, Sink sink);
  std::uint64_t session() const { return session_; }
  bool can_download() const;
  bool active_from(TabId tab, std::int64_t runtime) const;
  bool choosing_destination_from(TabId tab, std::int64_t runtime) const;
  bool before(CefRefPtr<CefBrowser> browser,
              TabId tab,
              std::int64_t runtime,
              CefRefPtr<CefDownloadItem> item,
              const CefString& name,
              CefRefPtr<CefBeforeDownloadCallback> callback);
  void update(CefRefPtr<CefBrowser> browser,
              TabId tab,
              std::int64_t runtime,
              CefRefPtr<CefDownloadItem> item,
              CefRefPtr<CefDownloadItemCallback> callback);
  void source_closed(TabId tab, std::int64_t runtime);
  void download_command(const DownloadCommand& command) override;
  void shutdown();

 private:
  struct Transfer {
    DownloadItem item;
    std::string selected_path;
    CefRefPtr<CefBrowser> browser;
    CefRefPtr<CefBeforeDownloadCallback> before;
    CefRefPtr<CefDownloadItemCallback> control;
    bool dialog = false;
  };
  DownloadId id(CefRefPtr<CefBrowser>, TabId, std::int64_t, std::uint32_t) const;
  void emit(Transfer& transfer, DownloadEventKind kind);
  void selected(DownloadId id, const std::vector<CefString>& paths);
  ProfileId profile_;
  std::uint64_t session_, sequence_ = 0;
  Sink sink_;
  std::map<DownloadId, Transfer> transfers_;
  std::map<DownloadId, DownloadEvent> pending_;
  bool posted_ = false, running_ = true;
};
}  // namespace browser
