param(
    [ValidatePattern('^\d+\.\d+\.\d+(-[A-Za-z0-9][A-Za-z0-9.-]*)?$')]
    [string]$Version = '0.1.0-alpha.1'
)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent
$runtime = Join-Path $root '.build/p1-runtime-release/Release'
$cache = Join-Path $root '.local/release-toolcache'
$output = Join-Path $root ".local/windows-release/$Version"
$payload = Join-Path $output 'payload'
$artifacts = Join-Path $output 'artifacts'
$cefLock = Get-Content -LiteralPath (Join-Path $root 'cef.lock') -Raw | ConvertFrom-Json
$cef = Join-Path $root $cefLock.extracted_path

foreach ($name in 'Cytochrome.exe', 'p1_runtime.exe', 'p1_runtime.dll') {
    if (!(Test-Path -LiteralPath (Join-Path $runtime $name) -PathType Leaf)) {
        throw 'Run tools/build_p1_runtime.ps1 first.'
    }
}
if ((Get-Content -LiteralPath (Join-Path $cef '.verified-extraction') -Raw).Trim() -ne $cefLock.sha256) {
    throw 'CEF extraction does not match cef.lock.'
}
if (Test-Path -LiteralPath $output) { throw "Release folder already exists: $output" }
New-Item -ItemType Directory -Path $cache -Force | Out-Null

function Get-VerifiedAsset($Url, $Name, $Sha256) {
    $asset = Join-Path $cache $Name
    if (!(Test-Path -LiteralPath $asset -PathType Leaf)) {
        $partial = "$asset.partial"
        & curl.exe --fail --location --silent --show-error --retry 2 --output $partial $Url
        if ($LASTEXITCODE -ne 0) { throw "Could not download $Name" }
        if ((Get-FileHash -LiteralPath $partial).Hash -ne $Sha256) { throw "Hash mismatch: $Name" }
        Move-Item -LiteralPath $partial -Destination $asset
    }
    if ((Get-FileHash -LiteralPath $asset).Hash -ne $Sha256) { throw "Hash mismatch: $Name" }
    return $asset
}

$vpkVersion = '1.2.161'
$null = Get-VerifiedAsset "https://github.com/velopack/velopack/releases/download/$vpkVersion/vpk.$vpkVersion.nupkg" "vpk.$vpkVersion.nupkg" '2B56CE117F803FC70C103CB423BD040E395E40370F6FF6E10818E9FF9C26A323'
$vpkLicense = Get-VerifiedAsset "https://raw.githubusercontent.com/velopack/velopack/$vpkVersion/LICENSE" "velopack-LICENSE-$vpkVersion.txt" '91845DB83551C877EBBB1118E0FB92E4E527290D23B995C55DCD438B3293943F'
$ffmpegRevision = 'a06d51a20a28f980b2ddc6b7d73d69b2d29bf323'
$ffmpegName = "ffmpeg-$ffmpegRevision.tar.gz"
$ffmpegSource = Get-VerifiedAsset "https://chromium.googlesource.com/chromium/third_party/ffmpeg/+archive/$ffmpegRevision.tar.gz" $ffmpegName '74050B0212149F8B2151E1FC172634421BCC32BE879643D997F1CD38BC1CE30D'

New-Item -ItemType Directory -Force -Path $payload, $artifacts | Out-Null
foreach ($name in 'Cytochrome.exe', 'p1_runtime.exe', 'p1_runtime.dll') {
    Copy-Item -LiteralPath (Join-Path $runtime $name) -Destination $payload
}
foreach ($part in 'Release', 'Resources') {
    $partRoot = Join-Path $cef $part
    foreach ($file in Get-ChildItem -LiteralPath $partRoot -Recurse -File) {
        if ($file.Extension -in '.exe', '.pdb', '.lib', '.exp') { continue }
        $target = Join-Path $payload $file.FullName.Substring($partRoot.Length + 1)
        New-Item -ItemType Directory -Force -Path (Split-Path $target -Parent) | Out-Null
        Copy-Item -LiteralPath $file.FullName -Destination $target
    }
}
Copy-Item -LiteralPath (Join-Path $root 'config/dogfood.json') -Destination (Join-Path $payload 'browser.json')
Copy-Item -LiteralPath (Join-Path $root 'LICENSE') -Destination (Join-Path $payload 'LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $root 'docs/governance/licenses/CHROMIUM-UI-LICENSE.txt') -Destination $payload
Copy-Item -LiteralPath (Join-Path $root 'THIRD_PARTY_NOTICES.md') -Destination $payload
Copy-Item -LiteralPath (Join-Path $cef 'LICENSE.txt') -Destination (Join-Path $payload 'CEF-LICENSE.txt')
Copy-Item -LiteralPath (Join-Path $cef 'CREDITS.html') -Destination (Join-Path $payload 'CEF-CREDITS.html')
Copy-Item -LiteralPath $vpkLicense -Destination (Join-Path $payload 'VELOPACK-LICENSE.txt')

$env:NUGET_PACKAGES = Join-Path $cache 'nuget'
$env:DOTNET_CLI_HOME = Join-Path $cache 'dotnet'
$env:DOTNET_GENERATE_ASPNET_CERTIFICATE = 'false'
$env:DOTNET_CLI_TELEMETRY_OPTOUT = '1'
$env:DOTNET_NOLOGO = '1'
foreach ($variable in 'VPK_SIGN_PARAMS', 'VPK_SIGN_TEMPLATE', 'VPK_AZURE_TRUSTED_SIGN_FILE') {
    Remove-Item -LiteralPath "Env:$variable" -ErrorAction SilentlyContinue
}
# The preview uses Velopack for setup. It does not connect an online update feed.
$packArguments = @(
    '--packId', 'Cytochrome.Browser', '--packTitle', 'Cytochrome', '--packAuthors', 'Gyuwon Kim',
    '--packVersion', $Version, '--packDir', $payload, '--mainExe', 'Cytochrome.exe', '--runtime', 'win-x64',
    '--channel', 'preview', '--shortcuts', 'StartMenuRoot', '--noPortable', '--skipVeloAppCheck',
    '--outputDir', $artifacts
)
& dnx "vpk@$vpkVersion" --source $cache --allow-roll-forward --yes -- --skip-updates pack @packArguments
if ($LASTEXITCODE -ne 0) { throw 'Velopack could not create the installer.' }

$setup = @(Get-ChildItem -LiteralPath $artifacts -Filter '*Setup.exe' -File)
if ($setup.Count -ne 1) { throw 'Expected one Windows setup executable.' }
$name = "Cytochrome-$Version-windows-x64-Setup.exe"
$installer = Join-Path $artifacts $name
Move-Item -LiteralPath $setup[0].FullName -Destination $installer
if ((Get-AuthenticodeSignature -LiteralPath $installer).Status -ne 'NotSigned') {
    throw 'The preview installer must be unsigned.'
}
Copy-Item -LiteralPath $ffmpegSource -Destination $artifacts
$checksums = foreach ($filename in $name, $ffmpegName) {
    (Get-FileHash -LiteralPath (Join-Path $artifacts $filename)).Hash.ToLowerInvariant() + "  $filename"
}
$checksums | Set-Content -LiteralPath (Join-Path $artifacts 'SHA256SUMS.txt') -Encoding ascii
Write-Output "Installer: $installer"
