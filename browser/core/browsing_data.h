#pragma once
#include "core/domain.h"
#include "core/navigation.h"

namespace browser {
using HistoryId = Id<struct HistoryTag>;
using BookmarkId = Id<struct BookmarkTag>;
struct HistoryRecord {
  HistoryId id;
  ProfileId profile;
  std::string url, title;
  std::int64_t visited = 0, visits = 0;
};
struct Bookmark {
  BookmarkId id;
  ProfileId profile;
  std::string url, title;
  std::int64_t created = 0, modified = 0;
};
struct Shortcut {
  std::int64_t id = 0;
  std::string url, title;
};
struct Favicon {
  std::string url, png;
  std::vector<std::string> pages;
};
inline constexpr std::size_t favicon_max_bytes = 131072;
inline constexpr std::size_t favicon_cache_bytes = 4 * 1024 * 1024;
inline constexpr std::size_t favicon_cache_items = 256;
std::string favicon_key(std::string url);
bool favicon_png(const std::string& bytes);
struct OpenTabCandidate {
  ProfileId profile;
  TabId tab;
  std::string url, title;
};
struct Suggestion {
  std::string identity, title, text;
  bool history = false, bookmark = false, open_tab = false, search = false;
  int score = 0;
  std::string match;
  TabId tab;
};
std::string fold_ascii(std::string value);
std::string search_term(const SearchProvider& provider, const std::string& url);
std::vector<Suggestion> rank_suggestions(ProfileId profile,
                                         const std::string& input,
                                         const std::vector<HistoryRecord>& history,
                                         const std::vector<Bookmark>& bookmarks,
                                         const std::vector<OpenTabCandidate>& tabs,
                                         std::size_t limit = 6,
                                         const SearchProvider& provider = {});
// Query generations are local UI identities, never Browser/loader generations.
class SuggestionQueries {
 public:
  std::uint64_t invalidate() { return ++generation_; }
  std::uint64_t generation() const { return generation_; }
  bool accepts(std::uint64_t generation) const { return generation == generation_; }
  void remember_input(const std::string& input) {
    input_ = input;
    selected_ = false;
  }
  void remember_selection(bool selected) { selected_ = selected; }
  // Text equality is not edit equality (e.g. replacing a selection with the same text).
  bool edited(const std::string& input, bool content_action, bool selected = false) {
    const bool changed = input != input_;
    const bool replaced = selected_ && !selected;
    input_ = input;
    selected_ = selected;
    return changed || content_action || replaced;
  }

 private:
  std::uint64_t generation_ = 0;
  std::string input_;
  bool selected_ = false;
};
bool successful_visit(const EngineEvent& event);
bool browsing_document(const Tab& tab);
}  // namespace browser
