<#
Dot-sourced by verify-remote.ps1 (after release-process-run.ps1, skip-check.ps1,
scripts\remote\remote-hosts.ps1 and remote-lock.ps1). The AppImage toolchain suites
(packaging/linux/make-appimage.sh --tests, docs/appimage.md "Testing") need no package, only
the source and their container, and they are the longest step of the Linux verification. With
a 'linux-appimage-tests' entry in hosts.local.json they run on that second Linux host beside
the build host's own steps instead of last in verify-linux.sh:

  $run = Start-PatchyAppImageSuites -BuildHost $ssh -Root $root -Log $log   # $null: not started
  ...the build host's steps, verify-linux.sh with --appimage-suites-elsewhere...
  $code = 1
  Complete-PatchyAppImageSuites -Run $run -BuildHost $ssh -Root $root -MayRerun $true -Code ([ref]$code)

The second host is used only when it answers, shows no build or test process and its build
lock is free; otherwise Start-PatchyAppImageSuites says why and returns $null, and the suites
stay in verify-linux.sh. A run that ends without a verdict (the host went away, its image or
build never got as far as the suites) is rerun on the build host when -MayRerun allows; a
failed or crashed test never is, since a pass elsewhere would hide it.

Skips are judged like the native suites' (skip-check.ps1), under the host key
'<host>-appimage': local-test-fixtures\expected-skips\<host>-appimage-<suite>.txt.
#>

# The cmd line that runs the suites on a host and writes its output to $Log. -Checkout first
# moves the host's work tree to the snapshot just pushed (remote-build.ps1 does the same).
# Keepalives: a host that is switched off sends nothing, and ssh would wait on it for good.
function Get-PatchyAppImageSuitesCommand([string]$Ssh, [bool]$Checkout, [string]$Log) {
  $remote = 'nice -n 10 bash ~/patchy/src/packaging/linux/make-appimage.sh --tests'
  if ($Checkout) {
    $remote = 'git -C ~/patchy/src fetch -q origin +refs/snapshots/dev && ' +
      'git -C ~/patchy/src checkout -q -f --detach FETCH_HEAD && ' + $remote
  }
  return 'ssh -n -o BatchMode=yes -o ConnectTimeout=30 -o ServerAliveInterval=30 -o ServerAliveCountMax=6 ' +
    $Ssh + ' "' + $remote + '" > "' + $Log + '" 2>&1'
}

# 'passed', 'failed' or 'no-verdict' for a finished run. No verdict: ssh itself failed (255:
# the connection was refused or lost), or the suites never started (the image build or the
# compile stopped first), so nothing was tested and another host may run them.
function Get-PatchyAppImageSuitesVerdict([string]$Log, [int]$ExitCode) {
  $lines = @()
  if (Test-Path -LiteralPath $Log) { $lines = @([IO.File]::ReadAllLines($Log)) }
  if (@($lines | Where-Object { $_.Contains('[FAIL]') -or $_.Contains('[CRASH]') }).Count -gt 0) { return 'failed' }
  $suites = if ($lines.Count) { Read-PatchySuiteLog $Log '' } else { @{} }
  $reported = @('patchy_core_tests', 'patchy_ui_visual_tests' | Where-Object { $suites.Contains($_) -and $suites[$_].Summaries.Count -gt 0 })
  if ($ExitCode -eq 0) {
    if ($reported.Count -eq 2) { return 'passed' }
    return 'failed'
  }
  $started = @($lines | Where-Object { $_ -match '^== patchy_core_tests\b' }).Count -gt 0
  if ($ExitCode -eq 255 -or -not $started) { return 'no-verdict' }
  return 'failed'
}

function Start-PatchyAppImageSuites {
  param(
    [Parameter(Mandatory = $true)][string]$BuildHost,
    [Parameter(Mandatory = $true)][string]$Root,
    [Parameter(Mandatory = $true)][string]$Log
  )
  $second = Get-PatchyOptionalRemoteHost linux-appimage-tests
  if (-not $second -or $second.ssh -eq $BuildHost) { return $null }
  $ssh = $second.ssh
  $state = Get-PatchyRemoteBuildState $ssh $false
  if ($state -ne 'idle') {
    Write-Host "== AppImage suites stay on ${BuildHost}: the second linux host $ssh is $state =="
    return $null
  }
  $lockPath = Get-PatchyLockPath $false $second
  $owner = Get-PatchyLockOwner $Root
  $why = Enter-PatchyRemoteLock $ssh $false $lockPath $owner
  if ($why) {
    Write-Host "== AppImage suites stay on ${BuildHost}: $why =="
    return $null
  }
  $process = $null
  try {
    . (Join-Path $Root 'scripts\remote\remote-snapshot.ps1')
    $snap = Push-PatchySnapshot -RemoteHost $ssh | Select-Object -Last 1
    $process = Start-CmdLine (Get-PatchyAppImageSuitesCommand $ssh $true $Log)
    Write-Host "== AppImage toolchain suites started on $ssh (snapshot $($snap.Substring(0, 12))), log $Log =="
  } catch {
    Write-Host "== AppImage suites stay on ${BuildHost}: $_ =="
  }
  if (-not $process) {
    Exit-PatchyRemoteLock $ssh $false $lockPath $owner
    return $null
  }
  return [pscustomobject]@{ Ssh = $ssh; Process = $process; Log = $Log; LockPath = $lockPath; Owner = $owner }
}

# Waits for a run Start-PatchyAppImageSuites returned, releases its host, judges the log and
# writes the report to the output. -Code receives the step's exit code (0 only when both suites
# passed with no unexpected skip).
function Complete-PatchyAppImageSuites {
  param(
    [Parameter(Mandatory = $true)]$Run,
    [Parameter(Mandatory = $true)][string]$BuildHost,
    [Parameter(Mandatory = $true)][string]$Root,
    [Parameter(Mandatory = $true)][bool]$MayRerun,
    [Parameter(Mandatory = $true)][ref]$Code
  )
  $Code.Value = 1
  $ranOn = $Run.Ssh
  $exit = 1
  if (-not $Run.Process.HasExited) {
    Write-Output "== waiting for the AppImage toolchain suites on $ranOn $((Get-Date).ToString('HH:mm:ss')) =="
  }
  try {
    $Run.Process.WaitForExit()
    $exit = $Run.Process.ExitCode
    $Run.Process.Dispose()
  } finally {
    Exit-PatchyRemoteLock $Run.Ssh $false $Run.LockPath $Run.Owner
  }
  $verdict = Get-PatchyAppImageSuitesVerdict $Run.Log $exit
  if ($verdict -eq 'no-verdict') {
    # Keep what the second host wrote: it says why there was no verdict.
    $kept = [IO.Path]::ChangeExtension($Run.Log, $null).TrimEnd('.') + '-second-host.log'
    if (Test-Path -LiteralPath $Run.Log) { Move-Item -LiteralPath $Run.Log -Destination $kept -Force }
    Write-Output "== no verdict from $ranOn (exit $exit; its log: $kept) =="
    if (Test-Path -LiteralPath $kept) { Get-Content -LiteralPath $kept -Tail 6 | ForEach-Object { Write-Output "  $_" } }
    if (-not $MayRerun) {
      Write-Output 'appimage suites: not run (an earlier step failed, so the build host does not rerun them)'
      return
    }
    # The run may still be alive on that host if only the connection was lost; it holds no
    # lock now, and the next run's probe sees its processes.
    $ranOn = $BuildHost
    Write-Output "== AppImage toolchain suites on $ranOn instead, started $((Get-Date).ToString('HH:mm:ss')) =="
    $exit = Invoke-CmdLine (Get-PatchyAppImageSuitesCommand $ranOn $false $Run.Log)
    $verdict = Get-PatchyAppImageSuitesVerdict $Run.Log $exit
  }
  $lines = @()
  if (Test-Path -LiteralPath $Run.Log) { $lines = @([IO.File]::ReadAllLines($Run.Log)) }
  $count = { param($text) @($lines | Where-Object { $_.Contains($text) }).Count }
  $result = if ($verdict -eq 'passed') { 0 } elseif ($exit -ne 0) { $exit } else { 1 }
  Write-Output ("appimage suites (on {0}): exit={1} pass={2} fail={3} skip={4}" -f $ranOn, $result,
    (& $count '[PASS]'), ((& $count '[FAIL]') + (& $count '[CRASH]')), (& $count '[SKIP]'))
  if ($verdict -ne 'passed' -and $exit -eq 0) {
    Write-Output 'appimage suites: the run ended with exit 0 but a suite printed no [SUMMARY] line'
  }
  $unexpected = 0
  Test-PatchySkips -Log $Run.Log -HostName ((Get-PatchySkipHostName $ranOn) + '-appimage') -Root $Root -Unexpected ([ref]$unexpected)
  if ($unexpected -gt 0) {
    Write-Output ("appimage suites: {0} unexpected skip(s), named above" -f $unexpected)
    if ($result -eq 0) { $result = 1 }
  }
  $Code.Value = $result
}
