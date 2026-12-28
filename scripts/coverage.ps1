<#
.SYNOPSIS
    Runs the C++ tests on Windows and reports which of the code only Windows
    builds they ran: process_windows.cpp and the "#ifdef _WIN32" blocks.
    Everything else is checked by scripts/coverage.sh, on Linux.

.DESCRIPTION
    Needs Python on PATH, and Visual Studio's "C++ Clang Compiler for Windows"
    component; run it from a Developer PowerShell. The rule is in
    docs/TESTING-AND-CI.md.
    Report: build\windows-coverage\coverage\cpp\index.html
#>
$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')

function Invoke-Checked([string]$program, [string[]]$arguments) {
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { throw "$program $arguments failed ($LASTEXITCODE)" }
}

# Visual Studio's own Clang, ahead of any other: its C++ headers refuse a Clang
# older than the one it comes with.
if (-not $env:VCINSTALLDIR) { throw 'run this from a Developer PowerShell (VCINSTALLDIR is not set)' }
$llvm = Join-Path $env:VCINSTALLDIR 'Tools\Llvm\x64\bin'
foreach ($tool in 'clang-cl', 'llvm-cov', 'llvm-profdata') {
    if (-not (Test-Path (Join-Path $llvm "$tool.exe"))) {
        throw "no $tool in ${llvm}: add 'C++ Clang Compiler for Windows' in the Visual Studio Installer"
    }
}
$env:Path = "$llvm;$env:Path"

$build = 'build/windows-coverage'
Invoke-Checked cmake @('--preset', 'windows-coverage')
Invoke-Checked cmake @('--build', '--preset', 'windows-coverage')
# Counts from an earlier run would hide lines that stopped being tested.
Remove-Item "$build/profiles/*.profraw" -ErrorAction SilentlyContinue
Invoke-Checked ctest @('--preset', 'windows-coverage')

Invoke-Checked python @('scripts/llvm_report.py', $build, "$build/coverage")
Invoke-Checked python @('scripts/check_coverage.py', '--windows', '--cpp', "$build/coverage/cpp.json")
