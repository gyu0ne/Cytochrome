# Cytochrome

[English](README.md)

Cytochrome은 Chromium Embedded Framework(CEF)로 만든 Windows 브라우저입니다. 함께 쓰는 탭은 이름을 붙여 워크스페이스로 저장하고, 나중에 한꺼번에 다시 열 수 있습니다. 탭 목록은 위나 옆에 둘 수 있고, 분할 보기로 한 창에서 페이지 두 개를 나란히 볼 수 있습니다.

MCP를 연결하면 에이전트가 별도 창과 프로필에서 브라우저를 사용합니다. 에이전트가 하는 일을 화면에서 지켜보다가 필요하면 직접 조작할 수 있습니다.

현재 Windows 11 x64용으로 개발 중입니다.

## Windows 프리뷰

[GitHub Releases](https://github.com/gyu0ne/Cytochrome/releases)에서 Windows x64 설치 파일을 받을 수 있습니다. 이번 프리뷰는 미서명 빌드이며, 새 버전은 설치 파일을 다시 받아 적용합니다. 설치한 브라우저의 프로필은 `%LOCALAPPDATA%\Cytochrome\User Data`에 저장됩니다.

## 소스에서 빌드하기

x64 MSVC 도구 체인, Windows SDK, CMake, Ninja, Python 3.12 이상이 필요합니다. 소스를 내려받은 폴더에서 PowerShell을 열고 다음 명령을 실행합니다.

```powershell
python tools/cef_dependency.py
.\tools\build_p1_runtime.ps1
.\.build\p1-runtime-release\Release\Cytochrome.exe
```

빌드 과정에서 지정된 버전의 CEF와 SQLite를 필요에 따라 내려받고 테스트를 실행합니다. 개발용 실행 파일은 빌드 폴더에서 실행합니다.

미서명 설치본을 만들려면 .NET 10 SDK가 설치된 환경에서 브라우저를 먼저 빌드하고 `./tools/package_windows.ps1`을 실행합니다.

## 라이선스

Cytochrome의 자체 코드는 [MIT 라이선스](LICENSE)를 따릅니다. Chromium에서 가져온 코드와 리소스에는 [기존 BSD 고지](docs/governance/licenses/CHROMIUM-UI-LICENSE.txt)가 적용됩니다.
