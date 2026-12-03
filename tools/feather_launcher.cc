#include <windows.h>
#include <aclapi.h>
#include <sddl.h>

#include <algorithm>
#include <array>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>

namespace {
int Failure(const wchar_t* message) {
  MessageBoxW(nullptr, message, L"Cytochrome", MB_OK | MB_ICONERROR);
  return 1;
}

bool AllowSandboxRead(const std::filesystem::path& directory) {
  PSID restricted_packages = nullptr;
  if (!ConvertStringSidToSidW(L"S-1-15-2-2", &restricted_packages))
    return false;
  const std::unique_ptr<void, decltype(&LocalFree)> sid(restricted_packages, LocalFree);
  auto name = directory.wstring();
  PACL current = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                            nullptr, &current, nullptr, &descriptor) != ERROR_SUCCESS)
    return false;
  const std::unique_ptr<void, decltype(&LocalFree)> security(descriptor, LocalFree);
  if (!current)
    return false;

  constexpr DWORD access = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
  constexpr BYTE inheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;
  for (DWORD index = 0; index < current->AceCount; ++index) {
    void* entry = nullptr;
    if (!GetAce(current, index, &entry))
      return false;
    const auto* header = static_cast<const ACE_HEADER*>(entry);
    if (header->AceType != ACCESS_ALLOWED_ACE_TYPE ||
        (header->AceFlags & (inheritance | INHERIT_ONLY_ACE)) != inheritance)
      continue;
    auto* allowed = static_cast<ACCESS_ALLOWED_ACE*>(entry);
    if ((allowed->Mask & access) == access && EqualSid(&allowed->SidStart, restricted_packages))
      return true;
  }

  EXPLICIT_ACCESSW grant{};
  grant.grfAccessPermissions = access;
  grant.grfAccessMode = GRANT_ACCESS;
  grant.grfInheritance = inheritance;
  BuildTrusteeWithSidW(&grant.Trustee, restricted_packages);
  PACL updated = nullptr;
  if (SetEntriesInAclW(1, &grant, current, &updated) != ERROR_SUCCESS)
    return false;
  const std::unique_ptr<void, decltype(&LocalFree)> permission(updated, LocalFree);
  return SetNamedSecurityInfoW(name.data(), SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                               nullptr, updated, nullptr) == ERROR_SUCCESS;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR arguments, int) {
  std::wstring_view profile = L"main";
  const std::wstring_view options(arguments);
  for (const std::wstring_view hook :
       {L"--veloapp-install ", L"--veloapp-updated ", L"--veloapp-obsolete ",
        L"--veloapp-uninstall "}) {
    if (options.starts_with(hook))
      return 0;
  }
  constexpr std::wstring_view profile_switch = L"--profile=";
  if (!options.empty()) {
    if (!options.starts_with(profile_switch))
      return Failure(L"지원하는 옵션은 --profile=<이름>입니다.");
    profile = options.substr(profile_switch.size());
    if (profile.empty() || profile.size() > 64 ||
        !std::all_of(profile.begin(), profile.end(), [](wchar_t c) {
          return (c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-';
        }))
      return Failure(L"프로필 이름에는 소문자, 숫자, 하이픈을 사용할 수 있습니다.");
  }

  std::array<wchar_t, 32768> path{};
  const auto length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
  if (!length || length >= path.size())
    return Failure(L"Cytochrome 실행 위치를 찾을 수 없습니다.");

  try {
    const auto release = std::filesystem::path(path.data()).parent_path();
    const auto root = release.parent_path().parent_path().parent_path();
    const auto engine = release / L"p1_runtime.exe";
    const auto bundled_config = release / L"browser.json";
    const bool installed = std::filesystem::is_regular_file(bundled_config);
    const auto config = installed ? bundled_config : root / L"config" / L"dogfood.json";
    if (!std::filesystem::is_regular_file(engine) || !std::filesystem::is_regular_file(config))
      return Failure(L"Cytochrome 실행에 필요한 파일을 찾을 수 없습니다.");

    auto data_root = root / L".local" / L"dogfood";
    if (installed) {
      std::array<wchar_t, 32768> local_data{};
      const auto size = GetEnvironmentVariableW(L"LOCALAPPDATA", local_data.data(),
                                                static_cast<DWORD>(local_data.size()));
      if (!size || size >= local_data.size())
        return Failure(L"사용자 데이터 폴더를 찾을 수 없습니다.");
      data_root = std::filesystem::path(local_data.data()) / L"Cytochrome" / L"User Data";
      if (!data_root.is_absolute() || !AllowSandboxRead(release))
        return Failure(L"Cytochrome 설치 폴더의 권한을 확인할 수 없습니다.");
    }
    const auto data = data_root / std::wstring(profile);
    std::filesystem::create_directories(data);
    const HANDLE lock = CreateFileW((data / L"launcher.lock").c_str(), GENERIC_READ | GENERIC_WRITE,
                                    0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (lock == INVALID_HANDLE_VALUE)
      return Failure(GetLastError() == ERROR_SHARING_VIOLATION
                         ? L"이 프로필의 Cytochrome가 이미 실행 중입니다."
                         : L"Cytochrome 프로필을 열 수 없습니다.");
    const std::unique_ptr<void, decltype(&CloseHandle)> lease(lock, CloseHandle);
    auto command = L"\"" + engine.wstring() + L"\" --dogfood --primary-shell --browsing-data --downloads"
                   L" --launcher-defaults --url=browser://newtab/ \"--profile-root=" +
                   (data / L"profile").wstring() + L"\" \"--database=" +
                   (data / L"state.db").wstring() + L"\" \"--navigation-config=" +
                   config.wstring() + L"\"";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(engine.c_str(), command.data(), nullptr, nullptr, FALSE, 0, nullptr,
                        release.c_str(), &startup, &child))
      return Failure(L"Cytochrome를 시작할 수 없습니다.");
    CloseHandle(child.hThread);
    const std::unique_ptr<void, decltype(&CloseHandle)> process(child.hProcess, CloseHandle);
    DWORD code = 0;
    if (WaitForSingleObject(child.hProcess, INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(child.hProcess, &code))
      return Failure(L"Cytochrome의 종료 상태를 확인할 수 없습니다.");
    if (code != 0) {
      const auto message = L"Cytochrome가 종료되었습니다. 오류 코드 " +
                           std::to_wstring(static_cast<int>(code)) + L".";
      return Failure(message.c_str());
    }
    return 0;
  } catch (const std::filesystem::filesystem_error&) {
    return Failure(L"Cytochrome의 실행 파일이나 프로필에 접근할 수 없습니다.");
  }
}
