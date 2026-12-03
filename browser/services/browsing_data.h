#pragma once
#include <algorithm>
#include <set>

#include "storage/store.h"

namespace browser {
class BrowsingHistoryService {
 public:
  explicit BrowsingHistoryService(AsyncStorage& storage) : storage_(storage) {}
  auto add(ProfileId p, std::string url, std::string title, std::int64_t time) {
    return storage_.browsing([=](Store& s) { return s.visit(p, url, title, time); });
  }
  auto by_url(ProfileId p, std::string url) {
    return storage_.browsing([=](Store& s) { return s.history_url(p, url); });
  }
  auto search(ProfileId p, std::string query = "", std::size_t limit = 64) {
    return storage_.browsing([=](Store& s) { return s.history(p, query, limit); });
  }
  auto erase(ProfileId p, HistoryId id) {
    return storage_.browsing([=](Store& s) { s.erase_history(p, id); });
  }
  auto clear(ProfileId p) {
    return storage_.browsing([=](Store& s) { s.clear_history(p); });
  }

 private:
  AsyncStorage& storage_;
};
class BookmarkService {
 public:
  explicit BookmarkService(AsyncStorage& storage) : storage_(storage) {}
  auto put(ProfileId p, BookmarkId id, std::string url, std::string title, std::int64_t time) {
    return storage_.browsing([=](Store& s) { return s.put_bookmark(p, id, url, title, time); });
  }
  auto by_url(ProfileId p, std::string url) {
    return storage_.browsing([=](Store& s) { return s.bookmark_url(p, url); });
  }
  auto search(ProfileId p, std::string query = "", std::size_t limit = 64, std::size_t offset = 0) {
    return storage_.browsing([=](Store& s) { return s.bookmarks(p, query, limit, offset); });
  }
  auto erase(ProfileId p, BookmarkId id) {
    return storage_.browsing([=](Store& s) { s.erase_bookmark(p, id); });
  }

 private:
  AsyncStorage& storage_;
};
inline auto query_suggestions(AsyncStorage& storage,
                              ProfileId p,
                              std::string input,
                              std::vector<OpenTabCandidate> tabs,
                              SearchProvider provider = {}) {
  return storage.browsing([=](Store& s) {
    const auto parsed = classify_input(input);
    if (parsed.kind == InputKind::Invalid)
      return std::vector<Suggestion>{};
    auto query = parsed.text;
    const auto lower = fold_ascii(query);
    if (lower.starts_with("https://"))
      query.erase(0, 8);
    else if (lower.starts_with("http://"))
      query.erase(0, 7);
    auto history = s.history(p, query);
    auto bookmarks = s.bookmarks(p, query);
    // Fetch provenance by URL even when another source's title does not match.
    std::set<std::string> urls;
    for (const auto& h : history)
      urls.insert(h.url);
    for (const auto& b : bookmarks)
      urls.insert(b.url);
    for (const auto& t : tabs)
      if (t.profile == p)
        urls.insert(t.url);
    for (const auto& url : urls) {
      if (auto h = s.history_url(p, url))
        if (std::none_of(history.begin(), history.end(),
                         [&](const auto& row) { return row.url == url; }))
          history.push_back(*h);
      if (auto b = s.bookmark_url(p, url))
        if (std::none_of(bookmarks.begin(), bookmarks.end(),
                         [&](const auto& row) { return row.url == url; }))
          bookmarks.push_back(*b);
    }
    return rank_suggestions(p, input, history, bookmarks, tabs, 6, provider);
  });
}
}  // namespace browser
