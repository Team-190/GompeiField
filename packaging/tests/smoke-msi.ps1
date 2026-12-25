# Install smoke test for the MSIs, on a clean Windows machine (a CI runner or
# a VM). Needs an administrator PowerShell. It installs the packages, so
# don't run it on a machine you care about.
#
# Usage: packaging/tests/smoke-msi.ps1 -HubMsi <gompeifield-hub.msi> [-DashboardMsi <gompeifield-dashboard.msi>]
#
# Checks: the service is installed, automatic and running, and hello-field
# runs; the CLI works; set-password and a lifecycle change; the packaged
# Python hello-field bundle installs over the C++ one and is removed (the
# bundled Python works); killing the hub
# leaves no tool behind and the service restarts; the firewall rule exists;
# the dashboard installs and starts; uninstalling removes the service and the
# files.
param(
  [Parameter(Mandatory = $true)][string]$HubMsi,
  [string]$DashboardMsi = ""
)
$ErrorActionPreference = "Stop"

$installDir = Join-Path $env:ProgramFiles "GompeiField"
$cli = Join-Path $installDir "bin\gompeifield.exe"
$daemon = Join-Path $installDir "bin\gompeifieldd.exe"
$dataDir = Join-Path $env:ProgramData "GompeiField"

function Step($text) { Write-Host ""; Write-Host "=== $text" }
function Fail($text) {
  Write-Host "FAIL: $text"
  $log = Join-Path $dataDir "hub.log"
  if (Test-Path $log) { Get-Content $log -Tail 60 }
  exit 1
}
function Eventually([int]$Seconds, [scriptblock]$Check) {
  $end = (Get-Date).AddSeconds($Seconds)
  while ((Get-Date) -lt $end) {
    try { if (& $Check) { return $true } } catch { }
    Start-Sleep -Seconds 1
  }
  return $false
}
function Msi([string]$verb, [string]$target, [string]$log) {
  $p = Start-Process msiexec.exe -ArgumentList @($verb, "`"$target`"", "/qn", "/norestart", "/l*v", "`"$log`"") -Wait -PassThru
  if ($p.ExitCode -ne 0) {
    Get-Content $log -Tail 80
    Fail "msiexec $verb $target exited with $($p.ExitCode)"
  }
}
function ToolState {
  $tools = & $cli --json tool list | ConvertFrom-Json
  return ($tools | Where-Object { $_.id -eq "hello-field" }).state
}
function HelloProcesses { @(Get-Process -Name "hello-field" -ErrorAction SilentlyContinue) }

Step "install $HubMsi"
Msi "/i" (Resolve-Path $HubMsi) "$env:TEMP\gf-hub-install.log"

Step "the service is installed, automatic and running"
$service = Get-Service -Name gompeifieldd -ErrorAction SilentlyContinue
if (-not $service) { Fail "no gompeifieldd service" }
if ($service.StartType -ne "Automatic") { Fail "the service starts $($service.StartType), not Automatic" }
if (-not (Eventually 30 { (Get-Service gompeifieldd).Status -eq "Running" })) { Fail "the service isn't running" }
if (-not (Get-NetFirewallRule -DisplayName "GompeiField hub" -ErrorAction SilentlyContinue)) {
  Fail "no firewall rule for the hub"
}

Step "the CLI reaches the hub"
if (-not (Eventually 30 { & $cli status | Out-Null; $LASTEXITCODE -eq 0 })) { Fail "gompeifield status" }
& $cli status
if (-not (Eventually 30 { (ToolState) -eq "running" })) { Fail "hello-field isn't running ($(ToolState))" }
& $cli tool list
$fp = & $daemon tls-fingerprint
& $cli --hub localhost --fingerprint $fp tool list | Out-Null
if ($LASTEXITCODE -ne 0) { Fail "--fingerprint" }
# The MSI put bin\ on the system PATH for new shells.
$machinePath = [Environment]::GetEnvironmentVariable("PATH", "Machine")
if ($machinePath -notlike "*$installDir\bin*") { Fail "bin\ isn't on the system PATH" }

Step "set a password, then a change that needs it"
"smoke-test-password" | & $daemon set-password
if ($LASTEXITCODE -ne 0) { Fail "set-password" }
$env:GOMPEIFIELD_PASSWORD = "wrong-password"
& $cli tool stop hello-field
if ($LASTEXITCODE -eq 0) { Fail "a wrong password worked" }
$env:GOMPEIFIELD_PASSWORD = "smoke-test-password"
& $cli tool restart hello-field; if ($LASTEXITCODE -ne 0) { Fail "restart" }
& $cli tool stop hello-field; if ($LASTEXITCODE -ne 0) { Fail "stop" }
if ((HelloProcesses).Count -ne 0) { Fail "hello-field still running after stop" }
& $cli tool start hello-field; if ($LASTEXITCODE -ne 0) { Fail "start" }

Step "the Python runtime: the packaged hello-field bundle takes over, then goes"
$python = Join-Path $installDir "python\python.exe"
$site = Join-Path $installDir "python\Lib\site-packages"
if (Test-Path (Join-Path $installDir "python\*._pth")) { Fail "python's ._pth file would make it ignore PYTHONPATH" }
# No bytecode, as when the hub runs it: __pycache__ folders the MSI didn't
# install would stay behind after the uninstall.
$env:PYTHONPATH = $site
$env:PYTHONDONTWRITEBYTECODE = "1"
& $python -c "import ntcore, websockets, gompeifield"
Remove-Item Env:PYTHONPATH, Env:PYTHONDONTWRITEBYTECODE
if ($LASTEXITCODE -ne 0) { Fail "the packaged Python runtime doesn't import" }
$bundle = Get-ChildItem (Join-Path $installDir "bundles\hello-field-*-python.gftool") | Select-Object -First 1
if (-not $bundle) { Fail "no hello-field bundle" }
$out = & $cli tool install $bundle.FullName 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -or $out -notmatch "hello-field: .* running \(bundle\)") { Fail "tool install: $out" }
if ((HelloProcesses).Count -ne 0) { Fail "the C++ hello-field still runs beside the bundle" }
$out = & $cli tool remove hello-field 2>&1 | Out-String
if ($LASTEXITCODE -ne 0 -or $out -notmatch "hello-field: .* running \(folder\)") { Fail "tool remove: $out" }
Remove-Item Env:GOMPEIFIELD_PASSWORD

Step "killing the hub takes its tools with it, and the service restarts"
$hub = Get-Process -Name gompeifieldd
$tool = HelloProcesses
if ($tool.Count -ne 1) { Fail "expected one hello-field, found $($tool.Count)" }
Stop-Process -Id $hub.Id -Force
if (-not (Eventually 15 { -not (Get-Process -Id $tool[0].Id -ErrorAction SilentlyContinue) })) {
  Fail "hello-field outlived the hub"
}
if (-not (Eventually 30 { $p = Get-Process -Name gompeifieldd -ErrorAction SilentlyContinue; $p -and $p.Id -ne $hub.Id })) {
  Fail "the service didn't restart the hub"
}
if (-not (Eventually 30 { (ToolState) -eq "running" })) { Fail "hello-field didn't come back" }

Step "a clean stop stops the tools"
Stop-Service gompeifieldd
if ((HelloProcesses).Count -ne 0) { Fail "hello-field still running after Stop-Service" }
Start-Service gompeifieldd
if (-not (Eventually 30 { (ToolState) -eq "running" })) { Fail "hello-field after Start-Service" }

if ($DashboardMsi) {
  Step "install $DashboardMsi"
  Msi "/i" (Resolve-Path $DashboardMsi) "$env:TEMP\gf-dashboard-install.log"
  $app = Join-Path $installDir "dashboard\gompeifield_dashboard.exe"
  if (-not (Test-Path $app)) { Fail "no $app" }
  $shortcut = Join-Path $env:ProgramData "Microsoft\Windows\Start Menu\Programs\GompeiField\GompeiField Dashboard.lnk"
  if (-not (Test-Path $shortcut)) { Fail "no Start menu shortcut" }
  $proc = Start-Process $app -PassThru
  Start-Sleep -Seconds 8
  if ($proc.HasExited) { Fail "the dashboard exited with $($proc.ExitCode)" }
  Stop-Process -Id $proc.Id -Force
}

Step "uninstall removes everything"
if ($DashboardMsi) { Msi "/x" (Resolve-Path $DashboardMsi) "$env:TEMP\gf-dashboard-uninstall.log" }
Msi "/x" (Resolve-Path $HubMsi) "$env:TEMP\gf-hub-uninstall.log"
if (Get-Service -Name gompeifieldd -ErrorAction SilentlyContinue) { Fail "the service is still installed" }
if (Get-Process -Name gompeifieldd, hello-field -ErrorAction SilentlyContinue) { Fail "processes left running" }
foreach ($file in @($cli, $daemon, (Join-Path $installDir "tools\hello-field"), (Join-Path $installDir "python"),
    (Join-Path $installDir "dashboard"))) {
  if (Test-Path $file) {
    Get-ChildItem $file -Recurse -Force -ErrorAction SilentlyContinue | Select-Object -First 20 |
      ForEach-Object { Write-Host "  left: $($_.FullName)" }
    Fail "$file is still there"
  }
}
if (Get-NetFirewallRule -DisplayName "GompeiField hub" -ErrorAction SilentlyContinue) { Fail "the firewall rule is still there" }
# Data (configs, logs, the certificate) stays in ProgramData, like any service's.

Write-Host ""
Write-Host "smoke-msi: all checks passed"
