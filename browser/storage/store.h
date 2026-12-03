#pragma once
#include "core/browsing_data.h"
#include "core/domain.h"

#include <condition_variable>
#include <filesystem>
#include <functional>
#include <future>
#include <mutex>
#include <queue>

struct sqlite3;
namespace browser {
class Store {
 public:
  explicit Store(const std::filesystem::path& path);
  ~Store();
  Store(const Store&) = delete;
  Store& operator=(const Store&) = delete;
  void save(const Snapshot& snapshot);
  Snapshot load();
  HistoryRecord visit(ProfileId profile,
                      const std::string& url,
                      const std::string& title,
                      std::int64_t time);
  std::vector<HistoryRecord> history(ProfileId profile,
                                     const std::string& query = "",
                                     std::size_t limit = 64, std::size_t offset = 0);
  void erase_history(ProfileId profile, HistoryId id);
  void erase_search(ProfileId profile, const SearchProvider& provider, const std::string& term);
  void erase_history(ProfileId profile, const std::vector<HistoryId>& ids);
  void clear_history(ProfileId profile);
  Bookmark put_bookmark(ProfileId profile,
                        BookmarkId id,
                        const std::string& url,
                        const std::string& title,
                        std::int64_t time);
  std::vector<Bookmark> bookmarks(ProfileId profile,
                                  const std::string& query = "",
                                  std::size_t limit = 64, std::size_t offset = 0);
  void erase_bookmark(ProfileId profile, BookmarkId id);
  std::optional<Bookmark> bookmark_url(ProfileId profile, const std::string& url);
  std::optional<HistoryRecord> history_url(ProfileId profile, const std::string& url);
  std::vector<Shortcut> shortcuts(ProfileId profile);
  void save_shortcuts(ProfileId profile, const std::vector<Shortcut>& items);
  std::vector<Favicon> favicons(ProfileId profile, std::int64_t now);
  void put_favicon(ProfileId profile,
                   const std::string& page,
                   const Favicon& icon,
                   std::int64_t now);
  void erase_favicon(ProfileId profile, const std::string& url);

 private:
  void check_sequence() const;
  sqlite3* db_ = nullptr;
  std::thread::id owner_ = std::this_thread::get_id();
};

// Owned immutable snapshots cross this boundary; no Domain or UI reference does.
class AsyncStorage {
 public:
  explicit AsyncStorage(std::filesystem::path path);
  ~AsyncStorage();
  AsyncStorage(const AsyncStorage&) = delete;
  AsyncStorage& operator=(const AsyncStorage&) = delete;
  std::future<std::int64_t> save(Snapshot snapshot);
  std::future<Snapshot> load();
  template <class Fn>
  auto browsing(Fn fn) -> std::future<std::invoke_result_t<Fn, Store&>> {
    using Result = std::invoke_result_t<Fn, Store&>;
    auto promise = std::make_shared<std::promise<Result>>();
    auto future = promise->get_future();
    enqueue([promise, fn = std::move(fn)](Store* store, std::exception_ptr error) {
      try {
        if (error)
          std::rethrow_exception(error);
        if constexpr (std::is_void_v<Result>) {
          fn(*store);
          promise->set_value();
        } else
          promise->set_value(fn(*store));
      } catch (...) {
        promise->set_exception(std::current_exception());
      }
    });
    return future;
  }

 private:
  void enqueue(std::function<void(Store*, std::exception_ptr)> task);
  std::mutex mutex_;
  std::condition_variable ready_;
  std::queue<std::function<void(Store*, std::exception_ptr)>> tasks_;
  bool stopping_ = false;
  std::thread worker_;
};
}  // namespace browser
