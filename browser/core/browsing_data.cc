#include "core/browsing_data.h"

#include <algorithm>
#include <charconv>
#include <tuple>

namespace browser {
std::string favicon_key(std::string url) {
  if (!web_url(url) || url.size() > 16384)
    return {};
  url.erase(url.find('#') == std::string::npos ? url.size() : url.find('#'));
  const auto authority_end = url.find_first_of("/?", url.find("://") + 3);
  const auto end = authority_end == std::string::npos ? url.size() : authority_end;
  std::transform(url.begin(), url.begin() + end, url.begin(), [](unsigned char c) {
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : static_cast<char>(c);
  });
  if (authority_end == std::string::npos)
    url += '/';
  else if (url[authority_end] == '?')
    url.insert(authority_end, "/");
  return url;
}
bool favicon_png(const std::string& bytes) {
  if (bytes.size() < 57 || bytes.size() > favicon_max_bytes ||
      bytes.compare(0, 8, "\x89PNG\r\n\x1a\n", 8) != 0)
    return false;
  const auto u32 = [&](std::size_t at) {
    std::uint32_t v = 0;
    for (int i = 0; i < 4; ++i)
      v = (v << 8) | static_cast<unsigned char>(bytes[at + i]);
    return v;
  };
  bool header = false, pixels = false;
  for (std::size_t at = 8; at + 12 <= bytes.size();) {
    const auto size = u32(at);
    if (size > bytes.size() - at - 12)
      return false;
    std::uint32_t crc = 0xffffffff;
    for (std::size_t i = at + 4; i < at + 8 + size; ++i) {
      crc ^= static_cast<unsigned char>(bytes[i]);
      for (int bit = 0; bit < 8; ++bit)
        crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
    if ((crc ^ 0xffffffff) != u32(at + 8 + size))
      return false;
    const auto type = bytes.substr(at + 4, 4);
    if (!header) {
      if (type != "IHDR" || size != 13 || !u32(at + 8) || u32(at + 8) > 64 || !u32(at + 12) ||
          u32(at + 12) > 64)
        return false;
      header = true;
    } else if (type == "IHDR")
      return false;
    if (type == "IDAT")
      pixels = true;
    if (type == "IEND")
      return pixels && size == 0 && at + 12 == bytes.size();
    at += size + 12;
  }
  return false;
}
std::string fold_ascii(std::string value) {
  for (char& c : value)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c + ('a' - 'A'));
  return value;
}
namespace {
std::string address(std::string value) {
  value = fold_ascii(std::move(value));
  if (value.starts_with("https://"))
    value.erase(0, 8);
  else if (value.starts_with("http://"))
    value.erase(0, 7);
  return value;
}
}  // namespace
std::string search_term(const SearchProvider& provider, const std::string& url) {
  constexpr std::string_view marker = "{searchTerms}";
  const auto pos = provider.search_url.find(marker);
  if (pos == std::string::npos || pos + marker.size() != provider.search_url.size() ||
      !url.starts_with(provider.search_url.substr(0, pos)))
    return {};
  const auto encoded = std::string_view(url).substr(pos, url.find_first_of("&#", pos) - pos);
  std::string decoded;
  for (std::size_t i = 0; i < encoded.size(); ++i) {
    if (encoded[i] == '%' && i + 2 < encoded.size()) {
      unsigned byte = 0;
      const auto end = encoded.data() + i + 3;
      if (std::from_chars(encoded.data() + i + 1, end, byte, 16).ptr != end)
        return {};
      decoded += static_cast<char>(byte);
      i += 2;
    } else {
      decoded += encoded[i] == '+' ? ' ' : encoded[i];
    }
  }
  return classify_input(decoded).kind == InputKind::Search ? decoded : std::string{};
}
std::vector<Suggestion> rank_suggestions(ProfileId profile,
                                         const std::string& input,
                                         const std::vector<HistoryRecord>& history,
                                         const std::vector<Bookmark>& bookmarks,
                                         const std::vector<OpenTabCandidate>& tabs,
                                         std::size_t limit,
                                         const SearchProvider& provider) {
  limit = std::min<std::size_t>(limit, 8);
  const auto parsed = classify_input(input);
  if (parsed.kind == InputKind::Invalid || !profile || !limit)
    return {};
  const auto needle = address(parsed.text);
  const bool explicit_query = needle.find_first_of("?#") != std::string::npos;
  const bool short_query = std::count_if(needle.begin(), needle.end(), [](unsigned char c) {
    return (c & 0xc0) != 0x80;
  }) == 1;
  std::map<std::string, Suggestion> unique;
  std::map<std::string, std::pair<std::int64_t, std::int64_t>> visits;
  std::vector<Suggestion> recent_searches;
  auto add = [&](const std::string& url, const std::string& title) -> Suggestion* {
    if (!web_url(url))
      return nullptr;
    const auto name = fold_ascii(title);
    const bool title_match = name.find(needle) != std::string::npos;
    auto& s = unique[url];
    s.identity = "url:" + url;
    s.text = url;
    if (!title.empty() && (s.title.empty() || title_match))
      s.title = title;
    return &s;
  };
  for (const auto& h : history)
    if (h.profile == profile) {
      if (const auto term = search_term(provider, h.url); !term.empty()) {
        const auto folded = fold_ascii(term);
        if (parsed.kind == InputKind::Search && folded != needle && folded.starts_with(needle))
          recent_searches.push_back({"search:" + folded, "최근 검색", term, true, false,
                                     false, true, 0, "recent-search", {}});
        continue;
      }
      if (auto* s = add(h.url, h.title)) {
        s->history = true;
        visits[h.url] = {h.visited, h.visits};
      }
    }
  for (const auto& b : bookmarks)
    if (b.profile == profile)
      if (auto* s = add(b.url, b.title))
        s->bookmark = true;
  for (const auto& t : tabs)
    if (t.profile == profile)
      if (auto* s = add(t.url, t.title)) {
        s->open_tab = true;
        if (!s->tab || t.tab < s->tab)
          s->tab = t.tab;
      }
  std::vector<Suggestion> result;
  for (auto& [url, s] : unique) {
    auto text = address(url);
    if (!explicit_query)
      text = text.substr(0, text.find_first_of("?#"));
    const auto host = text.substr(0, text.find_first_of("/:?#"));
    const auto title = fold_ascii(s.title);
    if (text == needle) {
      s.score = 1000;
      s.match = "exact";
    } else if (text.starts_with(needle)) {
      s.score = 700;
      s.match = "prefix";
    } else if (!short_query && host.find(needle) != std::string::npos) {
      s.score = 500;
      s.match = "hostname";
    } else if (title.starts_with(needle) || (!short_query && title.find(needle) != std::string::npos)) {
      s.score = 300;
      s.match = "title";
    } else if (!short_query && text.find(needle) != std::string::npos) {
      s.score = 100;
      s.match = "url";
    } else
      continue;
    s.score += (s.bookmark ? 40 : 0) + (s.open_tab ? 30 : 0) +
               static_cast<int>(std::min<std::int64_t>(20, visits[url].second));
    result.push_back(std::move(s));
  }
  std::sort(result.begin(), result.end(), [&](const Suggestion& a, const Suggestion& b) {
    return std::tuple{-a.score, -visits[a.text].first, a.identity} <
           std::tuple{-b.score, -visits[b.text].first, b.identity};
  });
  std::set<std::pair<std::string, std::string>> pages;
  std::vector<Suggestion> rows;
  const bool search = parsed.kind == InputKind::Search;
  const Suggestion direct{"input:" + parsed.text, search ? "검색" : "이동", parsed.text,
                          false, false, false, search, 0, "input", {}};
  if (search)
    rows.push_back(direct);
  std::set<std::string> terms;
  const std::size_t search_limit = short_query ? 2 : 3;
  for (auto& term : recent_searches) {
    if (rows.size() >= std::min(limit, search_limit))
      break;
    if (terms.insert(term.identity).second)
      rows.push_back(std::move(term));
  }
  const auto nav_limit = std::min(limit - !search, rows.size() + (short_query ? 2 : 5));
  for (auto& candidate : result) {
    if (rows.size() >= nav_limit)
      break;
    auto canonical = favicon_key(candidate.text);
    if (!explicit_query && !candidate.title.empty())
      canonical = canonical.substr(0, canonical.find('?'));
    if (pages.emplace(canonical, fold_ascii(candidate.title)).second)
      rows.push_back(std::move(candidate));
  }
  if (!search)
    rows.push_back(direct);
  return rows;
}
bool successful_visit(const EngineEvent& e) {
  return e.kind == EngineEventKind::Navigation && e.visit_completed && e.committed &&
         !e.navigation_uncertain && !e.navigation_error && web_url(e.url) && e.http_status >= 200 &&
         e.http_status < 400;
}
bool browsing_document(const Tab& t) {
  const auto& r = t.runtime;
  return (r.state == RuntimeState::LiveVisible || r.state == RuntimeState::LiveHidden) &&
         r.document_confirmed && !r.navigation_uncertain && !r.navigation_error && web_url(t.url);
}
}  // namespace browser
