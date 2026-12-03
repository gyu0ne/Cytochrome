#pragma once

#include "include/cef_parser.h"

#include <algorithm>

namespace user_scripts {
inline constexpr char key[] = "user-scripts";
inline constexpr int max_count = 24;
inline constexpr int max_code = 8192;

inline bool ParseAddress(const std::string& address, CefURLParts& parts) {
  return CefParseURL(address, parts) &&
         (CefString(&parts.scheme) == "https" || CefString(&parts.scheme) == "http") &&
         parts.host.length && !parts.username.length && !parts.password.length;
}
inline std::string Pattern(std::string text) {
  const bool prefix = !text.empty() && text.back() == '*';
  if (prefix)
    text.pop_back();
  CefURLParts parts;
  if (text.empty() || text.size() > 2048 || text.find_first_of("*?#\\ \r\n\t") != std::string::npos ||
      !ParseAddress(text, parts))
    return {};
  return CefString(&parts.spec).ToString() + (prefix ? "*" : "");
}
inline bool Matches(const std::string& pattern, const std::string& url) {
  CefURLParts document;
  if (!ParseAddress(url, document))
    return false;
  std::string address = CefString(&document.spec).ToString();
  address.resize(std::min(address.size(), address.find_first_of("?#")));
  return !pattern.empty() && pattern.back() == '*'
             ? address.starts_with(pattern.substr(0, pattern.size() - 1))
             : address == pattern;
}
}  // namespace user_scripts
