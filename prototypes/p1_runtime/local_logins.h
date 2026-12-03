#pragma once

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

struct sqlite3;
namespace local_logins {
struct Entry {
  std::int64_t id;
  std::string site, account;
};
// Canonical HTTPS origin with a trailing slash. Secret transfer uses an exact match.
std::optional<std::string> Origin(std::string_view address);

class Secret {
 public:
  std::vector<wchar_t> characters;
  Secret() = default;
  Secret(Secret&&) noexcept;
  Secret& operator=(Secret&&) noexcept;
  ~Secret();
};
struct Input {
  std::string account;
  Secret secret;
};
std::optional<Input> Prompt(HWND parent, const std::string& site);

class Vault {
 public:
  explicit Vault(const std::filesystem::path& file);
  ~Vault();
  Vault(const Vault&) = delete;
  Vault& operator=(const Vault&) = delete;
  std::vector<Entry> list(std::int64_t profile, std::string_view site = {});
  void save(std::int64_t profile, const std::string& site, const Input& input);
  void erase(std::int64_t profile, std::int64_t id);
  std::optional<Secret> read(std::int64_t profile, const Entry& entry);
  bool declined(std::int64_t profile, std::string_view site);
  std::vector<std::string> declined_sites(std::int64_t profile);
  void set_declined(std::int64_t profile, std::string_view site, bool declined);

 private:
  std::wstring scope(std::int64_t profile, std::string_view site, std::string_view account) const;
  sqlite3* db_ = nullptr;
  const std::wstring path_;
};
}  // namespace local_logins
