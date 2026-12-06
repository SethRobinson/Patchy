<#
Release verification on the mac or linux build host (docs/release-process.md, "Build and
upload order"):
  1. both full native suites through scripts\remote\remote-build.ps1 (it pushes this working
     tree as a snapshot and builds it there; skip with -SkipSuites),
  2. scripts\release\verify-<target>.sh on the host over ssh: the MCP suites against the
     built and packaged connectors, and on linux the Flatpak and AppImage checks.

  powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\verify-remote.ps1 -Target mac|linux [-SkipSuites]
  powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\verify-remote.ps1 -Target windows|windows-arm64|mac|linux -SuitesOnly

-SuitesOnly runs step 1 alone and needs no package or builder: the rehearsal before a
version bump (rehearse.ps1, docs/release-process.md "Before the version bump"). Its log is
build\release-logs\rehearse-<target>-suites.log, and only it takes -Target windows: the
opt-dev suites on the first idle offload host, whose skips are judged against that host's
lists (verify-windows.ps1 runs this PC's own release suites on release day).

Run it after that target's builder (release-all-automated.bat verify-mac / verify-linux do
this unattended); it refuses while build\release-logs\<target>.exit reports a failed build.
Logs: build\release-logs\verify-<target>-suites.log and verify-<target>-checks.log, each with
an .exit marker. A step passes only with exit 0, no [FAIL] line and, for step 2, the script's
closing "ALL ... RELEASE CHECKS PASSED" line. Step 1 also judges each suite's skips against
local-test-fixtures\expected-skips\<host>-<suite>.txt (skip-check.ps1, docs/testing-skips.md):
an unlisted skip fails it; with no list the skips are printed and a candidate list is written
beside the log. Never name a log verify-<target>.log here: that
is where release-worker.bat redirects this script's own output, so the checks redirect would
fail on the lock and the closing tail would echo the file back into itself without end.

-Target linux with a 'linux-appimage-tests' host in hosts.local.json: when that second Linux
host is reachable, idle and unlocked, the AppImage toolchain suites (the last and longest part
of verify-linux.sh) run there from the start, beside steps 1 and 2 (appimage-suites.ps1), and
verify-linux.sh leaves them out. Log: verify-linux-appimage-suites.log with its .exit marker;
its skips are judged against expected-skips\<host>-appimage-<suite>.txt. A second host that is
off, busy or locked changes nothing: the suites then run in step 2 as before. One that gives
no verdict (switched off mid-run, its image or build stopped before the suites) has them
rerun on the build host; its own output is kept as verify-linux-appimage-suites-second-host.log.

-Target windows-arm64 checks the ARM64 package the windows builder cross-compiled here:
  1. both full suites from a native windows-arm64-opt-dev build on the ARM64 host (the cross
     build cannot run here, and an LTCG link may not fit the host's memory; skip with
     -SkipSuites, which requires the host's verification scripts and notice files to
     match this checkout),
  2. PatchyWindowsArm64Installer.exe and PatchyWindowsArm64NoInstaller.zip copied to the
     host and checked there by verify-windows-package.ps1 -Arch arm64 -RequireRun
     -NoDesktop (the wizard step ran on this PC with the windows builder).
Logs: verify-windows-arm64-suites.log and verify-windows-arm64-checks.log.
#>
param(
  [Parameter(Mandatory = $true)][ValidateSet('mac', 'linux', 'windows-arm64', 'windows')][string]$Target,
  [switch]$SkipSuites,
  [switch]$SuitesOnly
)
if ($SuitesOnly -and $SkipSuites) { throw '-SuitesOnly and -SkipSuites leave nothing to run' }
if ($Target -eq 'windows' -and -not $SuitesOnly) { throw '-Target windows is only for -SuitesOnly; verify-windows.ps1 checks this PC''s packages' }
# 'Continue', not 'Stop': native stderr would become terminating errors under 5.1.
$ErrorActionPreference = 'Continue'
. (Join-Path $PSScriptRoot 'release-process-run.ps1')
. (Join-Path $PSScriptRoot 'skip-check.ps1')
$root =(Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
Set-Location $root
if (-not (Test-Path 'CMakeLists.txt')) { throw "not the repository root: $root" }
. (Join-Path $root 'scripts\remote\remote-hosts.ps1')
. (Join-Path $root 'scripts\remote\remote-lock.ps1')
. (Join-Path $PSScriptRoot 'appimage-suites.ps1')
# The windows offload host is picked by remote-build.ps1 (first idle) and read from its log.
$remoteHost = if ($Target -eq 'windows') { $null } else { (Get-PatchyRemoteHost $Target).ssh }
$logs = Join-Path $root 'build\release-logs'
New-Item -ItemType Directory -Force -Path $logs | Out-Null

$version = (Select-String -Path 'CMakeLists.txt' -Pattern '^\s*VERSION\s+([0-9.]+)' | Select-Object -First 1).Matches[0].Groups[1].Value
if (-not $version) { throw 'could not read the project version from CMakeLists.txt' }

$builderMarker = Join-Path $logs $(if ($Target -eq 'windows-arm64') { 'windows.exit' } else { "$Target.exit" })
if (-not $SuitesOnly -and (Test-Path $builderMarker)) {
  $builder = (Get-Content $builderMarker -Raw).Trim()
  if ($builder -ne 'exit=0') { Write-Output "$Target builder reported $builder; not verifying."; exit 1 }
}

function Write-Marker([string]$log, [int]$code) {
  [IO.File]::WriteAllText([IO.Path]::ChangeExtension($log, '.exit'), "exit=$code`r`n")
}
function Count([string]$log, [string]$text) {
  return @(Select-String -LiteralPath $log -SimpleMatch $text -ErrorAction SilentlyContinue).Count
}

# linux: the AppImage toolchain suites on the second Linux host, started now so they run beside
# the steps below. $null when there is no such host or it cannot take them (the reason is
# printed): verify-linux.sh then runs them last, as it does without a second host.
$appImageRun = $null
$appImageLog = Join-Path $logs 'verify-linux-appimage-suites.log'
if ($Target -eq 'linux' -and -not $SuitesOnly) {
  foreach ($stale in @($appImageLog, [IO.Path]::ChangeExtension($appImageLog, '.exit'), (Join-Path $logs 'verify-linux-appimage-suites-second-host.log'))) {
    if (Test-Path -LiteralPath $stale) { Remove-Item -LiteralPath $stale -Force }
  }
  $appImageRun = Start-PatchyAppImageSuites -BuildHost $remoteHost -Root $root -Log $appImageLog
}
# Ends the second host's run on every way out: waits for it, releases that host and reports.
# Returns the exit code for the whole verification.
function Complete-AppImageRun([int]$code) {
  if (-not $script:appImageRun) { return $code }
  $appImageCode = 1
  Complete-PatchyAppImageSuites -Run $script:appImageRun -BuildHost $remoteHost -Root $root -MayRerun ($code -eq 0) -Code ([ref]$appImageCode) |
    ForEach-Object { Write-Host $_ }
  Write-Marker $appImageLog $appImageCode
  if ($code -eq 0) { return $appImageCode }
  return $code
}

if (-not $SkipSuites) {
  $suitesLog = Join-Path $logs $(if ($SuitesOnly) { "rehearse-$Target-suites.log" } else { "verify-$Target-suites.log" })
  Write-Output "== $Target full native suites (remote-build.ps1) started $((Get-Date).ToString('yyyy-MM-dd HH:mm:ss')) =="
  $presetArgument = switch ($Target) { 'windows-arm64' { ' -Preset windows-arm64-opt-dev' } 'windows' { ' -Preset opt-dev' } default { '' } }
  $code = Invoke-CmdLine ('powershell -NoProfile -ExecutionPolicy Bypass -File scripts\remote\remote-build.ps1 -Target ' +
                         $Target + $presetArgument + ' > "' + $suitesLog + '" 2>&1')
  $fails = (Count $suitesLog '[FAIL]') + (Count $suitesLog '[CRASH]')
  if ($code -eq 0 -and $fails -gt 0) { $code = 1 }
  Write-Output ("suites: exit={0} pass={1} fail={2} skip={3}" -f $code, (Count $suitesLog '[PASS]'), $fails, (Count $suitesLog '[SKIP]'))
  if ($Target -eq 'windows') {
    $built = Select-String -LiteralPath $suitesLog -Pattern '^== building snapshot \S+ on (\S+) ==$' | Select-Object -First 1
    if ($built) { $remoteHost = $built.Matches[0].Groups[1].Value }
    if (-not $remoteHost) { Write-Output 'suites: could not tell which windows host ran them'; if ($code -eq 0) { $code = 1 } }
  }
  # A skipped test checked nothing: judge the skips against this host's expected lists.
  $unexpected = 0
  Test-PatchySkips -Log $suitesLog -HostName $remoteHost -Root $root -Unexpected ([ref]$unexpected)
  if ($unexpected -gt 0) {
    Write-Output ("suites: {0} unexpected skip(s), named above" -f $unexpected)
    if ($code -eq 0) { $code = 1 }
  }
  Write-Marker $suitesLog $code
  if ($code -ne 0 -or $SuitesOnly) { exit (Complete-AppImageRun $code) }
}

if ($Target -eq 'windows-arm64') {
  $remote = Get-PatchyRemoteHost windows-arm64
  $workTree = $remote.workTree.Replace('\', '/').TrimEnd('/')
  $packageDir = $workTree + '/build/package/arm64-release-check'
  $log = Join-Path $logs 'verify-windows-arm64-checks.log'
  # A native ARM64 Qt kit can have a different SBOM from the cross-built kit that supplied
  # the DLL. Send the original from the package builder for the byte comparison.
  $armQtKit = Join-Path $root '.deps/Qt/6.8.3/msvc2022_arm64'
  $qml = [Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $armQtKit 'bin/Qt6Qml.dll'))
  $qtNotice = Join-Path $armQtKit ('sbom/qtdeclarative-{0}.{1}.{2}.spdx' -f $qml.FileMajorPart, $qml.FileMinorPart, $qml.FileBuildPart)
  $inputsToCopy = @('build\package\PatchyWindowsArm64Installer.exe', 'build\package\PatchyWindowsArm64NoInstaller.zip', $qtNotice)
  foreach ($inputFile in $inputsToCopy) {
    if (-not (Test-Path -LiteralPath $inputFile -PathType Leaf)) { Write-Output "missing $inputFile (run the windows builder first)"; exit 1 }
  }
  $lockPath = Get-PatchyLockPath $true $remote
  $lockOwner = Get-PatchyLockOwner $root
  $why = Enter-PatchyRemoteLock $remoteHost $true $lockPath $lockOwner
  if ($why) { Write-Output "== $why =="; exit 75 }
  try {
    # The checks read scripts and original notices from the host's work tree. The suites
    # step above just pushed them there.
    $inputs = @('scripts/release/verify-windows-package.ps1', 'scripts/release/verify-license-notices.ps1',
      'packaging/package-selftest.js', 'packaging/ocr-models-check.js', 'LICENSE', 'NOTICE-THIRD-PARTY.md')
    $stale = @()
    foreach ($relative in $inputs) {
      $want = (Get-FileHash -Algorithm SHA256 -LiteralPath (Join-Path $root $relative)).Hash
      $have = (ssh -n -o ConnectTimeout=30 $remoteHost ("(Get-FileHash -Algorithm SHA256 -LiteralPath '" + $workTree + '/' + $relative + "').Hash") 2>$null | Select-Object -Last 1)
      if ("$have".Trim() -ne $want) { $stale += $relative }
    }
    if ($stale.Count -gt 0) {
      Write-Output ("the host's work tree has other copies of " + ($stale -join ', ') + '; run without -SkipSuites')
      exit 1
    }
    Write-Output "== windows-arm64 package checks (verify-windows-package.ps1 -Arch arm64 on $remoteHost) =="
    $code = Invoke-CmdLine ('ssh -n -o ConnectTimeout=30 ' + $remoteHost + ' "New-Item -ItemType Directory -Force -Path ''' +
                           $packageDir + ''' | Out-Null" > "' + $log + '" 2>&1')
    foreach ($inputFile in $inputsToCopy) {
      if ($code -eq 0) {
        $code = Invoke-CmdLine ('scp -q "' + $inputFile + '" "' + $remoteHost + ':' + $packageDir + '/" >> "' + $log + '" 2>&1')
      }
    }
    if ($code -eq 0) {
      $command = 'powershell -NoProfile -ExecutionPolicy Bypass -File ''' + $workTree + '/scripts/release/verify-windows-package.ps1'' -Arch arm64' +
        ' -Installer ''' + $packageDir + '/PatchyWindowsArm64Installer.exe'' -Zip ''' + $packageDir + '/PatchyWindowsArm64NoInstaller.zip''' +
        ' -QtSbomDir ''' + $packageDir + ''' -Version ' + $version + ' -NoDesktop -RequireRun; exit $LASTEXITCODE'
      $code = Invoke-CmdLine ('ssh -n -o ConnectTimeout=30 ' + $remoteHost + ' "' + $command + '" >> "' + $log + '" 2>&1')
    }
  } finally {
    Exit-PatchyRemoteLock $remoteHost $true $lockPath $lockOwner
  }
  $fails = Count $log 'FAIL  '
  $finished = (Count $log 'package verification passed') -gt 0
  if ($code -eq 0 -and ($fails -gt 0 -or -not $finished)) { $code = 1 }
  Write-Marker $log $code
  Write-Output ("checks: exit={0} pass={1} fail={2}" -f $code, (Count $log 'PASS  '), $fails)
  Get-Content -LiteralPath $log -Tail 4
  exit $code
}

# The host script goes over ssh's stdin with LF line ends: a CR would reach bash as part of
# each command.
$script = (Get-Content (Join-Path $PSScriptRoot "verify-$Target.sh") -Raw) -replace "`r", ''
$scriptCopy = Join-Path $logs "verify-$Target.sh.tmp"
[IO.File]::WriteAllText($scriptCopy, $script, (New-Object System.Text.UTF8Encoding($false)))
$log = Join-Path $logs "verify-$Target-checks.log"
Write-Output "== $Target release checks (verify-$Target.sh $version on $remoteHost) =="
$scriptArguments = $version + $(if ($appImageRun) { ' --appimage-suites-elsewhere' } else { '' })
$code = Invoke-CmdLine ('ssh -o ConnectTimeout=30 ' + $remoteHost + ' "bash -s -- ' + $scriptArguments + '" < "' +
                       $scriptCopy + '" > "' + $log + '" 2>&1')
$fails = Count $log '[FAIL]'
$finished = (Count $log 'RELEASE CHECKS PASSED') -gt 0
if ($code -eq 0 -and ($fails -gt 0 -or -not $finished)) { $code = 1 }
Write-Marker $log $code
Write-Output ("checks: exit={0} pass={1} fail={2}" -f $code, (Count $log '[PASS]'), $fails)
Get-Content -LiteralPath $log -Tail 4
exit (Complete-AppImageRun $code)
