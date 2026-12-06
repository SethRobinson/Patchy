<#
.SYNOPSIS
Self-test for appimage-suites.ps1: the verdict on a finished AppImage suites log, the remote
command line, and the wait, rerun and skip judging of Complete-PatchyAppImageSuites. No host
is contacted: stand-in commands write canned logs under %TEMP%\patchy-appimage-suites-<random>,
and the host lock release is replaced by a counter. Takes a few seconds. Exit 0 when all
cases pass. Run it under Windows PowerShell 5.1 and pwsh 7 after any change.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\appimage-suites.test.ps1
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-process-run.ps1')
. (Join-Path $PSScriptRoot 'skip-check.ps1')
. (Join-Path $PSScriptRoot 'appimage-suites.ps1')

$root = Join-Path ([IO.Path]::GetTempPath()) ('patchy-appimage-suites-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$failures = New-Object System.Collections.Generic.List[string]
$savedFixtures = $env:PATCHY_LOCAL_FIXTURES_DIR

function Check([bool]$ok, [string]$what) {
  if ($ok) { "  ok    $what" } else { "  FAIL  $what"; $script:failures.Add($what) }
}
function Write-Log([string]$name, [string[]]$lines) {
  $path = Join-Path $root $name
  [IO.File]::WriteAllLines($path, $lines)
  return $path
}

$coreHeader = '== patchy_core_tests (gcc-12, Qt 6.8.3) =='
$uiHeader = '== patchy_ui_visual_tests (offscreen, gcc-12, Qt 6.8.3) =='
$coreSummary = '[SUMMARY] executed 2, passed 1, failed 0, skipped 1 (fixture 1) in 0.1 s'
$uiSummary = '[SUMMARY] executed 1, passed 1, failed 0, skipped 0 in 0.1 s'
$passLines = @('== container build (tests) ==', $coreHeader, '[PASS] core_a', '[SKIP] core_skip: optional fixture missing',
  $coreSummary, $uiHeader, '[PASS] ui_a', $uiSummary)

try {
  New-Item -ItemType Directory -Force $root | Out-Null
  $passLog = Write-Log 'pass.txt' $passLines
  $noUiSummary = Write-Log 'no-ui-summary.txt' ($passLines | Where-Object { $_ -ne $uiSummary })
  $failLog = Write-Log 'fail.txt' ($passLines[0..2] + '[FAIL] core_b: expected 1, got 2' + $passLines[3..7])
  $buildOnly = Write-Log 'build-only.txt' @('== container build (tests) ==', 'ninja: build stopped: subcommand failed.')
  $coreCrashed = Write-Log 'core-crashed.txt' @('== container build (tests) ==', $coreHeader, '[PASS] core_a')

  'the verdict on a finished run'
  Check ((Get-PatchyAppImageSuitesVerdict $passLog 0) -eq 'passed') 'exit 0 with both summaries passes'
  Check ((Get-PatchyAppImageSuitesVerdict $noUiSummary 0) -eq 'failed') 'exit 0 without the UI summary fails'
  Check ((Get-PatchyAppImageSuitesVerdict $failLog 1) -eq 'failed') 'a [FAIL] line fails'
  Check ((Get-PatchyAppImageSuitesVerdict $failLog 255) -eq 'failed') 'a [FAIL] line fails even when the connection dropped later'
  Check ((Get-PatchyAppImageSuitesVerdict $buildOnly 1) -eq 'no-verdict') 'a build that never reached the suites gives no verdict'
  Check ((Get-PatchyAppImageSuitesVerdict $coreCrashed 255) -eq 'no-verdict') 'a lost connection gives no verdict'
  Check ((Get-PatchyAppImageSuitesVerdict $coreCrashed 139) -eq 'failed') 'a suite that died without a summary fails'
  Check ((Get-PatchyAppImageSuitesVerdict (Join-Path $root 'absent.txt') 255) -eq 'no-verdict') 'a host that never answered gives no verdict'

  'the remote command line'
  $withCheckout = Get-PatchyAppImageSuitesCommand 'user@second.local' $true 'C:\logs\a.log'
  $plain = Get-PatchyAppImageSuitesCommand 'user@build.local' $false 'C:\logs\a.log'
  Check ($withCheckout.StartsWith('ssh -n ')) 'ssh reads no stdin'
  Check ($withCheckout.Contains(' user@second.local "git -C ~/patchy/src fetch -q origin +refs/snapshots/dev && ')) 'the second host checks the snapshot out first'
  Check ($plain.Contains(' user@build.local "nice -n 10 bash ~/patchy/src/packaging/linux/make-appimage.sh --tests" > "C:\logs\a.log" 2>&1')) 'the build host runs its own tree and logs to the file'
  Check ($withCheckout.Contains('ServerAliveInterval=')) 'keepalives end a run on a host that went away'

  # From here on nothing goes over ssh: a "run" copies a canned log and ends with a chosen code.
  $script:released = 0
  $script:rerunHosts = @()
  $script:rerunSource = $passLog
  function Exit-PatchyRemoteLock([string]$RemoteHost, [bool]$Windows, [string]$LockPath, [string]$Owner) { $script:released++ }
  function Get-CopyCommand([string]$source, [string]$log, [int]$code) { 'copy /y "' + $source + '" "' + $log + '" >nul & exit ' + $code }
  function Get-PatchyAppImageSuitesCommand([string]$Ssh, [bool]$Checkout, [string]$Log) {
    $script:rerunHosts += $Ssh
    return (Get-CopyCommand $script:rerunSource $Log 0)
  }
  function Run-Case([string]$source, [int]$code, [bool]$mayRerun) {
    $script:released = 0
    $script:rerunHosts = @()
    $log = Join-Path $root 'verify-linux-appimage-suites.log'
    Remove-Item -LiteralPath $log, (Join-Path $root 'verify-linux-appimage-suites-second-host.log') -Force -ErrorAction SilentlyContinue
    $run = [pscustomobject]@{ Ssh = 'user@second.local'; Process = (Start-CmdLine (Get-CopyCommand $source $log $code)); Log = $log; LockPath = 'x'; Owner = 'y' }
    $result = 1
    $out = @(Complete-PatchyAppImageSuites -Run $run -BuildHost 'user@build.local' -Root $root -MayRerun $mayRerun -Code ([ref]$result) | ForEach-Object { "$_" })
    return @{ code = $result; out = ($out -join "`n"); log = $log }
  }

  $env:PATCHY_LOCAL_FIXTURES_DIR = Join-Path $root 'fixtures'
  $lists = Join-Path $env:PATCHY_LOCAL_FIXTURES_DIR 'expected-skips'
  New-Item -ItemType Directory -Force $lists | Out-Null

  'a passing run on the second host'
  $r = Run-Case $passLog 0 $true
  Check ($r.code -eq 0) "code 0 (got $($r.code))"
  Check ($r.out -match 'appimage suites \(on user@second\.local\): exit=0 pass=2 fail=0 skip=1') 'reports the host and the counts'
  Check ($script:released -eq 1) 'releases the second host once'
  Check ($script:rerunHosts.Count -eq 0) 'nothing is rerun'
  Check ($r.out -match 'no expected-skip list at .*second-appimage-patchy_core_tests\.txt') 'skips are looked up under <host>-appimage'

  'its skips against an expected list'
  [IO.File]::WriteAllLines((Join-Path $lists 'second-appimage-patchy_core_tests.txt'), [string[]]@("core_skip`toptional fixture missing"))
  $r = Run-Case $passLog 0 $true
  Check ($r.code -eq 0) "a listed skip passes (got $($r.code))"
  [IO.File]::WriteAllLines((Join-Path $lists 'second-appimage-patchy_core_tests.txt'), [string[]]@('# nothing may skip'))
  $r = Run-Case $passLog 0 $true
  Check ($r.code -eq 1) "an unlisted skip fails (got $($r.code))"
  Check ($r.out -match '\[FAIL\] unexpected skip in patchy_core_tests: core_skip') 'names the unexpected skip'
  Remove-Item -LiteralPath (Join-Path $lists 'second-appimage-patchy_core_tests.txt') -Force

  'a failed test is never rerun elsewhere'
  $r = Run-Case $failLog 1 $true
  Check ($r.code -eq 1) "code 1 (got $($r.code))"
  Check ($script:rerunHosts.Count -eq 0) 'nothing is rerun'
  Check ($r.out -match 'exit=1 pass=2 fail=1') 'reports the failure'

  'a second host that gave no verdict hands the suites to the build host'
  $r = Run-Case $buildOnly 255 $true
  Check ($r.code -eq 0) "code 0 from the rerun (got $($r.code))"
  Check (($script:rerunHosts -join ',') -eq 'user@build.local') 'the build host reran them'
  Check ($r.out -match 'appimage suites \(on user@build\.local\): exit=0') 'reports the build host'
  Check ($script:released -eq 1) 'releases the second host once'
  $kept = Join-Path $root 'verify-linux-appimage-suites-second-host.log'
  Check ((Test-Path -LiteralPath $kept) -and ((Get-Content -LiteralPath $kept -Raw) -match 'build stopped')) 'keeps the second host''s own output'

  'no rerun after an earlier step failed'
  $r = Run-Case $buildOnly 255 $false
  Check ($r.code -eq 1) "code 1 (got $($r.code))"
  Check ($script:rerunHosts.Count -eq 0) 'nothing is rerun'
  Check ($r.out -match 'appimage suites: not run') 'says the suites were not run'

  'a failing rerun fails'
  $script:rerunSource = $failLog
  $r = Run-Case $buildOnly 255 $true
  Check ($r.code -eq 1) "code 1 (got $($r.code))"
}
finally {
  $env:PATCHY_LOCAL_FIXTURES_DIR = $savedFixtures
  if ($root -like '*\patchy-appimage-suites-*' -and (Test-Path -LiteralPath $root)) {
    Remove-Item -LiteralPath $root -Recurse -Force
  }
}
if ($failures.Count) { "$($failures.Count) check(s) failed"; exit 1 }
'all checks passed'
exit 0
