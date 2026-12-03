param([ValidateSet('Release', 'Debug')][string]$Configuration = 'Release')
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
Set-Location -LiteralPath $repoRoot
$vswhere = 'C:/Program Files (x86)/Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vsPath) { throw 'Installed x64 MSVC required; no host install attempted' }
$vcVersion = (Get-Content (Join-Path $vsPath 'VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt')).Trim()
$vcRoot = Join-Path $vsPath "VC/Tools/MSVC/$vcVersion"
$sdkRoot = 'C:/Program Files (x86)/Windows Kits/10'
$sdkVersion = Get-ChildItem -LiteralPath (Join-Path $sdkRoot 'Lib') -Directory |
    Where-Object { Test-Path (Join-Path $_.FullName 'um/x64/kernel32.lib') } |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1 -ExpandProperty Name
if (-not $sdkVersion) { throw 'Installed Windows SDK required' }
$env:PATH = (Join-Path $vcRoot 'bin/Hostx64/x64') + ';' + (Join-Path $sdkRoot "bin/$sdkVersion/x64") + ';' + $env:PATH
$env:INCLUDE = @((Join-Path $vcRoot 'include')) + @('ucrt', 'shared', 'um', 'winrt', 'cppwinrt' |
    ForEach-Object { Join-Path $sdkRoot "Include/$sdkVersion/$_" }) -join ';'
$env:LIB = @((Join-Path $vcRoot 'lib/x64'), (Join-Path $sdkRoot "Lib/$sdkVersion/ucrt/x64"),
    (Join-Path $sdkRoot "Lib/$sdkVersion/um/x64")) -join ';'
$env:VSLANG = '1033'
if ((Test-Path (Join-Path $vcRoot 'bin/Hostx64/x64/1042/clui.dll')) -and
    -not (Test-Path (Join-Path $vcRoot 'bin/Hostx64/x64/1033/clui.dll'))) {
    $env:VSLANG = '1042'
    $env:CYTOCHROME_MSVC_INCLUDE_PREFIX = '참고: 포함 파일: '
}
$build = '.build/p1-foundation-' + $Configuration.ToLowerInvariant()
$logs = '.local/p1-foundation/' + $Configuration.ToLowerInvariant()
New-Item -ItemType Directory -Force -Path $logs | Out-Null
@("MSVC tools: $vcVersion", "Windows SDK: $sdkVersion", "Configuration: $Configuration",
  (cmake --version | Select-Object -First 1), "Ninja: $(ninja --version)") |
    Set-Content -Encoding utf8 "$logs/toolchain.txt"
& cmake -S browser -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Configuration" "-DCMAKE_SYSTEM_VERSION=$sdkVersion" 2>&1 |
    Tee-Object -FilePath "$logs/configure.log"
if ($LASTEXITCODE -ne 0) { throw 'Foundation configure failed' }
& cmake --build $build 2>&1 | Tee-Object -FilePath "$logs/build.log"
if ($LASTEXITCODE -ne 0) { throw 'Foundation build failed' }
& ctest --test-dir $build --output-on-failure 2>&1 | Tee-Object -FilePath "$logs/tests.log"
if ($LASTEXITCODE -ne 0) { throw 'Foundation tests failed' }
& dumpbin /dependents "$build/foundation_tests.exe" > "$logs/dependencies.log"
if ($LASTEXITCODE -ne 0) { throw 'Dependency inspection failed' }
