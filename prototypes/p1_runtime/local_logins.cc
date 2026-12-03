#include "local_logins.h"

#include <wincred.h>
#include <wincrypt.h>

#include <algorithm>
#include <array>
#include <stdexcept>

#include <sqlite3.h>

#include "include/cef_parser.h"

namespace local_logins {
namespace {
constexpr std::size_t kPasswordLimit = CREDUI_MAX_PASSWORD_LENGTH;

void Check(int result) {
  if (result != SQLITE_OK && result != SQLITE_ROW && result != SQLITE_DONE)
    throw std::runtime_error("Local credential database unavailable");
}

class Statement {
 public:
  Statement(sqlite3* db, const char* sql) {
    Check(sqlite3_prepare_v2(db, sql, -1, &value, nullptr));
  }
  ~Statement() { sqlite3_finalize(value); }
  void integer(int index, std::int64_t n) { Check(sqlite3_bind_int64(value, index, n)); }
  void text(int index, std::string_view text) {
    Check(sqlite3_bind_text(value, index, text.data(), static_cast<int>(text.size()),
                            SQLITE_TRANSIENT));
  }
  bool row() {
    const auto result = sqlite3_step(value);
    Check(result);
    return result == SQLITE_ROW;
  }
  std::string text(int index) const {
    const auto bytes = sqlite3_column_text(value, index);
    return bytes ? std::string(reinterpret_cast<const char*>(bytes),
                               sqlite3_column_bytes(value, index))
                 : std::string{};
  }
  sqlite3_stmt* value = nullptr;
};

struct ProtectedBlob : DATA_BLOB {
  ProtectedBlob() : DATA_BLOB{} {}
  ~ProtectedBlob() {
    if (pbData) {
      SecureZeroMemory(pbData, cbData);
      LocalFree(pbData);
    }
  }
};
DATA_BLOB Bytes(const void* data, std::size_t size) {
  return {static_cast<DWORD>(size), const_cast<BYTE*>(static_cast<const BYTE*>(data))};
}
}  // namespace

std::optional<std::string> Origin(std::string_view address) {
  if (address.size() > 2048 || std::any_of(address.begin(), address.end(), [](unsigned char c) {
        return c <= 32 || c == 127 || c == '\\';
      }))
    return std::nullopt;
  CefURLParts parts;
  if (!CefParseURL(std::string(address), parts) || CefString(&parts.scheme) != "https" ||
      !parts.host.length || parts.username.length || parts.password.length)
    return std::nullopt;
  const auto host = CefString(&parts.host).ToString(), port = CefString(&parts.port).ToString();
  return "https://" + host + (port.empty() || port == "443" ? std::string{} : ":" + port) + "/";
}

Secret::Secret(Secret&& from) noexcept : characters(std::move(from.characters)) {}
Secret& Secret::operator=(Secret&& from) noexcept {
  if (!characters.empty())
    SecureZeroMemory(characters.data(), characters.size() * sizeof(wchar_t));
  characters = std::move(from.characters);
  return *this;
}
Secret::~Secret() {
  if (!characters.empty())
    SecureZeroMemory(characters.data(), characters.size() * sizeof(wchar_t));
}

std::optional<Input> Prompt(HWND parent, const std::string& site) {
  std::array<wchar_t, CREDUI_MAX_USERNAME_LENGTH + 1> account{};
  Input result;
  result.secret.characters.resize(kPasswordLimit + 1);
  const auto caption = CefString(site).ToWString();
  const auto message = caption + L"\n이 웹사이트의 사용자 이름과 비밀번호를 입력하세요.";
  CREDUI_INFOW info{sizeof(info), parent, message.c_str(), L"Cytochrome · 로그인 저장", nullptr};
  BOOL save = FALSE;
  const auto code = CredUIPromptForCredentialsW(
      &info, caption.c_str(), nullptr, 0, account.data(), static_cast<ULONG>(account.size()),
      result.secret.characters.data(), static_cast<ULONG>(result.secret.characters.size()), &save,
      CREDUI_FLAGS_GENERIC_CREDENTIALS | CREDUI_FLAGS_ALWAYS_SHOW_UI | CREDUI_FLAGS_DO_NOT_PERSIST);
  if (code == ERROR_CANCELLED)
    return std::nullopt;
  if (code != ERROR_SUCCESS)
    throw std::runtime_error("Credential entry unavailable");
  result.account = CefString(account.data()).ToString();
  const auto end =
      std::find(result.secret.characters.begin(), result.secret.characters.end(), L'\0');
  result.secret.characters.resize(static_cast<std::size_t>(end - result.secret.characters.begin()));
  if (result.account.empty() || result.secret.characters.empty())
    throw std::runtime_error("Empty credential field");
  return result;
}

Vault::Vault(const std::filesystem::path& file)
    : path_(std::filesystem::absolute(file).lexically_normal().wstring()) {
  try {
    Check(sqlite3_open16(path_.c_str(), &db_));
    Check(sqlite3_exec(db_,
                       "PRAGMA journal_mode=WAL; PRAGMA synchronous=FULL;"
                       "CREATE TABLE IF NOT EXISTS logins(id INTEGER PRIMARY KEY AUTOINCREMENT,"
                       "profile INTEGER NOT NULL, site TEXT NOT NULL, account TEXT NOT NULL,"
                       "cipher BLOB NOT NULL, UNIQUE(profile,site,account));"
                       "CREATE TABLE IF NOT EXISTS declined(profile INTEGER NOT NULL,"
                       "site TEXT NOT NULL, PRIMARY KEY(profile,site));",
                       nullptr, nullptr, nullptr));
  } catch (...) {
    sqlite3_close(db_);
    throw;
  }
}
Vault::~Vault() {
  sqlite3_close(db_);
}

std::wstring Vault::scope(std::int64_t profile,
                          std::string_view site,
                          std::string_view account) const {
  auto value = path_ + L'\0' + std::to_wstring(profile) + L'\0';
  value += CefString(std::string(site)).ToWString() + L'\0';
  return value + CefString(std::string(account)).ToWString();
}
std::vector<Entry> Vault::list(std::int64_t profile, std::string_view site) {
  Statement stmt(
      db_, site.empty()
               ? "SELECT id,site,account FROM logins WHERE profile=? ORDER BY site,account"
               : "SELECT id,site,account FROM logins WHERE profile=? AND site=? ORDER BY account");
  stmt.integer(1, profile);
  if (!site.empty())
    stmt.text(2, site);
  std::vector<Entry> rows;
  while (stmt.row())
    rows.push_back({sqlite3_column_int64(stmt.value, 0), stmt.text(1), stmt.text(2)});
  return rows;
}
void Vault::save(std::int64_t profile, const std::string& site, const Input& input) {
  if (profile <= 0 || Origin(site) != site || input.account.empty() ||
      input.account.size() > 2048 || input.secret.characters.empty() ||
      input.secret.characters.size() > kPasswordLimit)
    throw std::runtime_error("Invalid local credential fields");
  const auto context = scope(profile, site, input.account);
  auto optional = Bytes(context.data(), context.size() * sizeof(wchar_t));
  auto clear =
      Bytes(input.secret.characters.data(), input.secret.characters.size() * sizeof(wchar_t));
  ProtectedBlob encrypted;
  if (!CryptProtectData(&clear, nullptr, &optional, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN,
                        &encrypted))
    throw std::runtime_error("Credential encryption failed");
  Statement stmt(db_,
                 "INSERT INTO logins(profile,site,account,cipher) VALUES(?,?,?,?) "
                 "ON CONFLICT(profile,site,account) DO UPDATE SET cipher=excluded.cipher");
  stmt.integer(1, profile);
  stmt.text(2, site);
  stmt.text(3, input.account);
  Check(sqlite3_bind_blob(stmt.value, 4, encrypted.pbData, static_cast<int>(encrypted.cbData),
                          SQLITE_TRANSIENT));
  stmt.row();
}
void Vault::erase(std::int64_t profile, std::int64_t id) {
  Statement stmt(db_, "DELETE FROM logins WHERE profile=? AND id=?");
  stmt.integer(1, profile);
  stmt.integer(2, id);
  stmt.row();
}
bool Vault::declined(std::int64_t profile, std::string_view site) {
  Statement stmt(db_, "SELECT 1 FROM declined WHERE profile=? AND site=?");
  stmt.integer(1, profile);
  stmt.text(2, site);
  return stmt.row();
}
std::vector<std::string> Vault::declined_sites(std::int64_t profile) {
  Statement stmt(db_, "SELECT site FROM declined WHERE profile=? ORDER BY site");
  stmt.integer(1, profile);
  std::vector<std::string> sites;
  while (stmt.row())
    sites.push_back(stmt.text(0));
  return sites;
}
void Vault::set_declined(std::int64_t profile, std::string_view site, bool declined) {
  Statement stmt(db_, declined ? "INSERT OR IGNORE INTO declined(profile,site) VALUES(?,?)"
                               : "DELETE FROM declined WHERE profile=? AND site=?");
  stmt.integer(1, profile);
  stmt.text(2, site);
  stmt.row();
}
std::optional<Secret> Vault::read(std::int64_t profile, const Entry& entry) {
  Statement stmt(db_,
                 "SELECT cipher FROM logins WHERE profile=? AND id=? AND site=? AND account=?");
  stmt.integer(1, profile);
  stmt.integer(2, entry.id);
  stmt.text(3, entry.site);
  stmt.text(4, entry.account);
  if (!stmt.row())
    return std::nullopt;
  const auto length = sqlite3_column_bytes(stmt.value, 0);
  if (length <= 0 || length > 16384)
    return std::nullopt;
  auto encrypted = Bytes(sqlite3_column_blob(stmt.value, 0), length);
  const auto context = scope(profile, entry.site, entry.account);
  auto optional = Bytes(context.data(), context.size() * sizeof(wchar_t));
  ProtectedBlob clear;
  if (!CryptUnprotectData(&encrypted, nullptr, &optional, nullptr, nullptr,
                          CRYPTPROTECT_UI_FORBIDDEN, &clear) ||
      !clear.cbData || clear.cbData % sizeof(wchar_t) ||
      clear.cbData > kPasswordLimit * sizeof(wchar_t))
    return std::nullopt;
  const auto first = reinterpret_cast<const wchar_t*>(clear.pbData);
  Secret secret;
  secret.characters.assign(first, first + clear.cbData / sizeof(wchar_t));
  return secret;
}
}  // namespace local_logins
