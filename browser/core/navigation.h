#pragma once

#include <set>
#include <string>
#include <string_view>

namespace browser {
inline constexpr char downloads_url[] = "browser://downloads/";
inline constexpr char newtab_url[] = "browser://newtab/";
inline constexpr char settings_url[] = "browser://settings/";
inline constexpr char site_permissions_url[] = "browser://settings/site-permissions";
inline constexpr char userscripts_url[] = "browser://userscripts/";
inline constexpr char history_url[] = "browser://history/";
inline constexpr char bookmarks_url[] = "browser://bookmarks/";
inline constexpr std::string_view view_source_prefix = "view-source:";
constexpr bool settings_document(std::string_view url) {
  return url.substr(0, url.find('#')) == settings_url;
}
constexpr bool site_permissions_page(std::string_view url) {
  return url.substr(0, url.find('#')) == site_permissions_url;
}
constexpr bool internal_page(std::string_view url) {
  return url == downloads_url || url == newtab_url || settings_document(url) ||
         url == userscripts_url || url == history_url || url == bookmarks_url ||
         site_permissions_page(url);
}
struct SearchProvider {
  std::string name, search_url, suggestion_url;
};
enum class InputKind { Url, Search, Invalid };
struct NavigationInput {
  InputKind kind = InputKind::Invalid;
  std::string text;
};
// Classification produces a candidate; the engine parses/canonicalizes the URL.
NavigationInput classify_input(std::string input);
std::string search_url(const SearchProvider& provider, const std::string& query);
bool web_url(const std::string& url);
bool view_source_url(std::string_view url);
bool local_document_url(std::string_view url);
bool local_pdf_url(std::string_view url);
// Public callbacks have no loader ID. Remember overlapping addresses conservatively.
struct NavigationAttribution {
  std::string requested;
  std::set<std::string> ambiguous;
  void request(const std::string& url, bool in_flight) {
    if (in_flight && url == requested)
      ambiguous.insert(url);
    requested = url;
  }
  bool uncertain(const std::string& url) const { return ambiguous.count(url) != 0; }
};
}  // namespace browser
