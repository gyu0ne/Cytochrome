# Cytochrome

[한국어](README.ko.md)

Cytochrome is a Windows browser built with Chromium Embedded Framework (CEF). Save related tabs as a named workspace and reopen them together. Tabs can run across the top or down the side, and two pages can share a window in split view.

An optional MCP bridge gives an agent its own browser window and profile. You can watch it work and take over the window.

Cytochrome is in development for Windows 11 x64.

## Windows preview

Download the Windows x64 setup from [GitHub Releases](https://github.com/gyu0ne/Cytochrome/releases). The preview is unsigned and uses manual updates. It stores installed profiles under `%LOCALAPPDATA%\Cytochrome\User Data`.

## Build from source

You’ll need the x64 MSVC toolchain, a Windows SDK, CMake, Ninja, and Python 3.12 or newer. From PowerShell in the checkout, run:

```powershell
python tools/cef_dependency.py
.\tools\build_p1_runtime.ps1
.\.build\p1-runtime-release\Release\Cytochrome.exe
```

The build downloads the pinned CEF and SQLite dependencies as needed and runs the project tests. Keep the checkout in place when running this development build.

To build the unsigned installer after compiling Cytochrome, run `./tools/package_windows.ps1` with the .NET 10 SDK installed. The setup and notices are produced from the pinned dependencies.

## License

Cytochrome's original code is available under the [MIT License](LICENSE). Chromium-derived code and assets retain their [BSD notices](docs/governance/licenses/CHROMIUM-UI-LICENSE.txt).
