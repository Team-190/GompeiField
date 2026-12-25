<#
.SYNOPSIS
    Checks (and where possible installs) the GompeiField build toolchain on
    Windows, at the versions pinned in versions.json.

.DESCRIPTION
    Needs Visual Studio 2022 (or the Build Tools) with the "Desktop development
    with C++" workload; that one is not installed here. CMake and Ninja are
    installed with winget if they're missing. Run the build itself from a
    Developer PowerShell (CI uses ilammy/msvc-dev-cmd).

    With -Package, also installs the WiX Toolset (.NET tool, versions.json
    tools.wix) and the WiX extensions the MSIs use, for `cpack -G WIX`.

.EXAMPLE
    .\scripts\setup-windows.ps1
.EXAMPLE
    .\scripts\setup-windows.ps1 -Package
#>
[CmdletBinding()]
param([switch]$Package)

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$versions = Get-Content versions.json -Raw | ConvertFrom-Json

function Test-Command($name) { [bool](Get-Command $name -ErrorAction SilentlyContinue) }

function Install-IfMissing($command, $wingetId) {
    if (-not (Test-Command $command)) {
        if (-not (Test-Command winget)) {
            throw "$command is missing and winget isn't available to install it ($wingetId)."
        }
        Write-Host "Installing $wingetId with winget..."
        winget install --id $wingetId --exact --silent --accept-package-agreements --accept-source-agreements
        $env:Path = [Environment]::GetEnvironmentVariable('Path', 'Machine') + ';' +
                    [Environment]::GetEnvironmentVariable('Path', 'User')
    }
}

function Assert-MinVersion($name, [string]$have, [string]$want) {
    if ([version]$have -lt [version]$want) {
        throw "$name $have is older than $want (versions.json)"
    }
    Write-Host "ok: $name $have (>= $want)"
}

Install-IfMissing cmake 'Kitware.CMake'
Install-IfMissing ninja 'Ninja-build.Ninja'

$cmakeVersion = ((cmake --version)[0] -split ' ')[2] -replace '-.*$', ''
Assert-MinVersion 'cmake' $cmakeVersion $versions.toolchain.cmake_min
$ninjaVersion = (ninja --version).Trim()
Assert-MinVersion 'ninja' $ninjaVersion $versions.toolchain.ninja_min

if (Test-Command cl) {
    # cl prints its banner to stderr: "... Compiler Version 19.44.35211 for x64"
    $banner = (cmd /c 'cl 2>&1') -join ' '
    if ($banner -match 'Version (\d+\.\d+)') {
        Assert-MinVersion 'msvc' $Matches[1] $versions.toolchain.msvc_min
    } else {
        Write-Warning "Couldn't read the MSVC version from: $banner"
    }
} else {
    Write-Warning ("cl.exe isn't on PATH. Install Visual Studio 2022 or the Build Tools with " +
                   "'Desktop development with C++', then run from a Developer PowerShell.")
}

# OpenSSL (HTTPS for the control API). The Shining Light "Dev" build ships the
# headers, import libraries and DLLs; CMake's FindOpenSSL looks in
# "$env:ProgramFiles\OpenSSL" by default, and OPENSSL_ROOT_DIR overrides it.
$opensslRoot = if ($env:OPENSSL_ROOT_DIR) { $env:OPENSSL_ROOT_DIR } else { Join-Path $env:ProgramFiles 'OpenSSL' }
$opensslHeader = Join-Path $opensslRoot 'include\openssl\opensslv.h'
if (-not (Test-Path $opensslHeader)) {
    if (-not (Test-Command winget)) {
        throw "OpenSSL isn't installed in $opensslRoot and winget isn't available to install it (ShiningLight.OpenSSL.Dev)."
    }
    Write-Host "Installing ShiningLight.OpenSSL.Dev with winget..."
    winget install --id ShiningLight.OpenSSL.Dev --exact --silent --accept-package-agreements --accept-source-agreements
}
if (-not (Test-Path $opensslHeader)) {
    throw "OpenSSL headers not found at $opensslHeader. Set OPENSSL_ROOT_DIR to your OpenSSL install."
}
if ((Get-Content $opensslHeader -Raw) -match 'OPENSSL_VERSION_STR\s+"([0-9.]+)"') {
    Assert-MinVersion 'openssl' $Matches[1] $versions.toolchain.openssl_min
} else {
    Write-Warning "Couldn't read the OpenSSL version from $opensslHeader"
}
if ($env:GITHUB_ENV) {
    "OPENSSL_ROOT_DIR=$opensslRoot" | Out-File -FilePath $env:GITHUB_ENV -Append -Encoding utf8
}

if ($Package) {
    $wix = $versions.tools.wix
    if (-not (Test-Command dotnet)) {
        throw "The WiX Toolset is a .NET tool; install the .NET SDK first (winget: Microsoft.DotNet.SDK.8)."
    }
    $have = if (Test-Command wix) { (wix --version) -replace '\+.*$', '' } else { '' }
    if ($have -ne $wix) {
        Write-Host "Installing WiX $wix (dotnet tool)..."
        if ($have) { dotnet tool uninstall --global wix | Out-Null }
        dotnet tool install --global wix --version $wix
        $env:PATH = "$env:USERPROFILE\.dotnet\tools;$env:PATH"
        if ($env:GITHUB_PATH) {
            "$env:USERPROFILE\.dotnet\tools" | Out-File -FilePath $env:GITHUB_PATH -Append -Encoding utf8
        }
    }
    foreach ($ext in 'WixToolset.UI.wixext', 'WixToolset.Util.wixext', 'WixToolset.Firewall.wixext') {
        wix extension add --global "$ext/$wix"
        if ($LASTEXITCODE -ne 0) { throw "wix extension add $ext/$wix failed" }
    }
    Write-Host "ok: wix $(wix --version)"
}
