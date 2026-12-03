#include "core/navigation.h"

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace browser {
namespace {
bool control(unsigned char c) {
  return c < 32 || c == 127;
}
std::string lower(std::string s) {
  std::transform(s.begin(), s.end(), s.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}
}  // namespace
bool web_url(const std::string& url) {
  const auto end = url.find("://");
  if (end == std::string::npos ||
      (lower(url.substr(0, end)) != "http" && lower(url.substr(0, end)) != "https"))
    return false;
  const auto authority = url.substr(end + 3, url.find_first_of("/?#", end + 3) - (end + 3));
  return !authority.empty() && authority.find('@') == std::string::npos &&
         url.find('\\') == std::string::npos && std::none_of(url.begin(), url.end(), control);
}
bool view_source_url(std::string_view url) {
  return url.starts_with(view_source_prefix) && url.size() <= 16384 &&
         web_url(std::string(url.substr(view_source_prefix.size())));
}
bool local_document_url(std::string_view url) {
  const auto path = url.substr(0, url.find('#'));
  if (!path.starts_with("file:///") || path.size() < 16 || url.size() > 16384 ||
      std::string_view("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz").find(path[8]) ==
          std::string_view::npos || path.substr(9, 2) != ":/" ||
      path.find_first_of("\\?:", 11) != std::string_view::npos ||
      std::any_of(url.begin(), url.end(), control))
    return false;
  const auto dot = path.find_last_of('.');
  if (dot == std::string_view::npos || dot < path.find_last_of('/'))
    return false;
  const auto extension = lower(std::string(path.substr(dot)));
  return extension == ".pdf" || extension == ".htm" || extension == ".html";
}
bool local_pdf_url(std::string_view url) {
  const auto path = url.substr(0, url.find('#'));
  return local_document_url(url) && lower(std::string(path.substr(path.size() - 4))) == ".pdf";
}
NavigationInput classify_input(std::string input) {
  const auto first = input.find_first_not_of(" \t\r\n");
  if (first == std::string::npos)
    return {};
  input = input.substr(first, input.find_last_not_of(" \t\r\n") - first + 1);
  if (input.size() > 16384 || std::any_of(input.begin(), input.end(), control))
    return {};
  if (input == "browser://histroy" || input == "browser://histroy/")
    input = history_url;
  if (input == "browser://newtab" || input == "browser://settings" ||
      input == "browser://downloads" || input == "browser://userscripts" ||
      input == "browser://history" || input == "browser://bookmarks")
    input += '/';
  if (internal_page(input))
    return {InputKind::Url, input};
  const auto normalized = lower(input);
  if (normalized.starts_with(view_source_prefix)) {
    input.replace(0, view_source_prefix.size(), view_source_prefix);
    return view_source_url(input) ? NavigationInput{InputKind::Url, input} : NavigationInput{};
  }
  if (normalized.starts_with("http:") || normalized.starts_with("https:"))
    return web_url(input) ? NavigationInput{InputKind::Url, input} : NavigationInput{};
  if (input.find_first_of(" \t") != std::string::npos)
    return {InputKind::Search, input};
  const auto authority = input.substr(0, input.find_first_of("/?#"));
  const bool ipv6 = authority.starts_with('[') && authority.find(']') != std::string::npos;
  const auto colon = authority.find(':', ipv6 ? authority.find(']') + 1 : 0);
  const auto host = authority.substr(0, colon);
  const bool local = lower(host) == "localhost" || host == "[::1]";
  // Reject explicit non-web schemes, credentials, local paths and ambiguous backslashes.
  if (input.find_first_of("@\\") != std::string::npos || input.starts_with("/") ||
      (colon != std::string::npos &&
       ((!local && !ipv6 && host.find('.') == std::string::npos) || colon + 1 == authority.size() ||
        authority.substr(colon + 1).find_first_not_of("0123456789") != std::string::npos)))
    return {};
  if (local || ipv6 ||
      (host.find('.') != std::string::npos && !host.starts_with('.') && !host.ends_with('.')))
    return {InputKind::Url, std::string(local ? "http://" : "https://") + input};
  return {InputKind::Search, input};
}
std::string search_url(const SearchProvider& p, const std::string& query) {
  constexpr auto marker = "{searchTerms}";
  const auto pos = p.search_url.find(marker);
  const auto authority_end = p.search_url.find_first_of("/?#", p.search_url.find("://") + 3);
  if (p.name.empty() || !web_url(p.search_url) || pos == std::string::npos ||
      authority_end == std::string::npos || pos < authority_end ||
      p.search_url.find(marker, pos + 1) != std::string::npos || query.empty() ||
      query.size() > 16384 || std::any_of(query.begin(), query.end(), control))
    throw std::invalid_argument("Invalid SearchProvider template/query");
  std::string encoded;
  constexpr char hex[] = "0123456789ABCDEF";
  for (const unsigned char c : query) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ||
        c == '_' || c == '.' || c == '~')
      encoded += static_cast<char>(c);
    else {
      encoded += '%';
      encoded += hex[c >> 4];
      encoded += hex[c & 15];
    }
  }
  auto result = p.search_url;
  result.replace(pos, std::string(marker).size(), encoded);
  return result;
}
}  // namespace browser
