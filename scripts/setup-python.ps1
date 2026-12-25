<#
.SYNOPSIS
    Makes .venv\ with the Python SDK (editable) and its test dependencies, at
    the pins in sdk\python\pyproject.toml (which follow versions.json).
    CMake uses .venv\ for the Python SDK tests.
.PARAMETER Python
    The Python to build the venv from (default: py -3, then python).
#>
param([string]$Python = '')

$ErrorActionPreference = 'Stop'
Set-Location (Join-Path $PSScriptRoot '..')
$versions = Get-Content versions.json -Raw | ConvertFrom-Json
$want = $versions.toolchain.python

if (-not $Python) {
    if (Get-Command py -ErrorAction SilentlyContinue) { $Python = 'py' } else { $Python = 'python' }
}
$have = (& $Python -c "import sys; print('.'.join(map(str, sys.version_info[:3])))").Trim()
if ([version]$have -lt [version]$want) {
    throw "Python $have is older than $want (versions.json)."
}
Write-Host "ok: python $have (>= $want)"

& $Python -m venv .venv
$venvPython = Join-Path '.venv' 'Scripts\python.exe'
& $venvPython -m pip install -q --upgrade pip
& $venvPython -m pip install -q -e 'sdk/python[test]' -r tests/conformance/requirements.txt
if ($LASTEXITCODE -ne 0) { throw 'pip install failed' }
& $venvPython -c "import ntcore, websockets, pytest; print('ok: pyntcore', ntcore.__version__)"
Write-Host 'Python SDK environment ready in .venv\ (reconfigure CMake to pick it up)'
