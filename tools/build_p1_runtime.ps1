param([switch]$Incremental, [switch]$Clean)
$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path $PSScriptRoot -Parent
Set-Location -LiteralPath $repoRoot
if ($Clean) {
    foreach ($tree in @('.build/p1-foundation-release', '.build/p1-runtime-release')) {
        if (Test-Path -LiteralPath (Join-Path $tree 'build.ninja')) {
            & cmake --build $tree --target clean
            if ($LASTEXITCODE -ne 0) { throw 'Clean rebuild preparation failed' }
        }
    }
}
# Reuse installed compiler initialization and re-run the CEF-free Foundation tests.
. (Join-Path $PSScriptRoot 'build_foundation.ps1') -Configuration Release
$build = '.build/p1-runtime-release'
$logs = '.local/p1-runtime/build'
New-Item -ItemType Directory -Force -Path $logs | Out-Null
if (-not $Incremental) {
    & cmake -S . -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_SYSTEM_VERSION=$sdkVersion" -DUSE_SANDBOX=ON -DUSE_INSTALLER=OFF 2>&1 |
        Tee-Object -FilePath "$logs/configure.log"
    if ($LASTEXITCODE -ne 0) { throw 'Runtime configure failed' }
}
& cmake --build $build --target feather foundation_tests runtime_service_tests browsing_data_tests download_tests page_tools_tests --parallel 4 2>&1 |
    Tee-Object -FilePath "$logs/build.log"
if ($LASTEXITCODE -ne 0) { throw 'Runtime build failed' }
& ctest --test-dir $build --output-on-failure 2>&1 | Tee-Object -FilePath "$logs/tests.log"
if ($LASTEXITCODE -ne 0) { throw 'Runtime Foundation tests failed' }
$lock = Get-Content -Raw cef.lock | ConvertFrom-Json
$dependency = Join-Path $repoRoot $lock.extracted_path
$runtime = Join-Path $repoRoot "$build/Release"
$legacyLauncher = Join-Path $runtime 'Feather.exe'
if (Test-Path -LiteralPath $legacyLauncher -PathType Leaf) {
    # Older shortcuts may still target this development launcher.
    Copy-Item -LiteralPath (Join-Path $runtime 'Cytochrome.exe') -Destination $legacyLauncher -Force
}
foreach ($part in @('Release', 'Resources')) {
    $sourceRoot = Join-Path $dependency $part
    foreach ($file in Get-ChildItem -LiteralPath $sourceRoot -Recurse -File) {
        if ($file.Extension -in @('.lib', '.pdb', '.exp') -or $file.Name -eq 'bootstrap.exe') { continue }
        $relative = $file.FullName.Substring($sourceRoot.Length + 1)
        $destination = Join-Path $runtime $relative
        if (-not (Test-Path -LiteralPath $destination)) {
            New-Item -ItemType Directory -Force -Path (Split-Path $destination) | Out-Null
            New-Item -ItemType HardLink -Path $destination -Target $file.FullName | Out-Null
        }
        if ((Get-FileHash -LiteralPath $destination).Hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
            throw "Runtime link mismatch: $relative"
        }
    }
}
Write-Output 'Built independent runtime target; CEF payload shared by verified hard links.'
