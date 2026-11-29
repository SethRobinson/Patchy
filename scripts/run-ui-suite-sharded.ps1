<#
Runs the UI suite (patchy_ui_visual_tests.exe) as several processes at once, each in its own
working folder, and merges their results. docs/testing-shards.md has the details.

  pwsh -NoProfile -File scripts\run-ui-suite-sharded.ps1 [-BuildDir build\opt-dev] [-Shards 12]
       [-Filter <comma-separated substrings>] [-TimeScale 2] [-PlanOnly]

Every per-run root of the suite (test-artifacts, the QSettings store, recovery, user scripts,
assets, thumbnails, presets, the font store, the timings and skipped files) derives from the
working directory, so a shard started in <BuildDir>\s\NN is isolated from the
others. The shards are contiguous ranges of the registration order, balanced by the last known
per-test times; tests\ui\shard-rules.txt takes tests that must not run beside each other into
lanes of their own, and tests that read other tests' artifacts into a serial tail.

Each folder keeps names.txt (its exact selection) and shard.log; rerun one exactly with
  cd /d <folder> && <repo>\scripts\run-throttled.bat <BuildDir>\patchy_ui_visual_tests.exe --filter-file names.txt

Exit codes: 0 every process passed (skips allowed), 1 a test failed or a process died, timed
out or ended without a [SUMMARY] line, 2 the run could not start.

Not for releases: a release runs the whole suite in one ordered process (docs/testing.md).
#>
param(
  [string]$BuildDir = 'build\opt-dev',
  # 0 picks 3 shards per 8 hardware threads, from 2 to 12 (12 on the 32-thread dev box).
  [int]$Shards = 0,
  [string]$Filter = '',
  # PATCHY_TEST_TIME_SCALE for the shards: the legacy time budgets see a loaded machine.
  [double]$TimeScale = 2,
  [string]$RulesFile = '',
  # A timings TSV (test, seconds, ...) to weigh the tests with instead of the automatic choice.
  [string]$WeightsFile = '',
  # Print and write the plan (every folder's names.txt) without running anything.
  [switch]$PlanOnly
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version 3

$suite = 'patchy_ui_visual_tests'

function Fail-Setup([string]$Message) {
  Write-Host "[FAIL] sharded run: $Message"
  exit 2
}

# --- Locations -------------------------------------------------------------------------------

$repo = (Resolve-Path (Join-Path $PSScriptRoot '..')).Path
if (-not (Test-Path -LiteralPath (Join-Path $repo 'CMakeLists.txt'))) {
  Fail-Setup "the repository root $repo has no CMakeLists.txt"
}
$build = if ([IO.Path]::IsPathRooted($BuildDir)) { $BuildDir } else { Join-Path $repo $BuildDir }
if (-not (Test-Path -LiteralPath $build -PathType Container)) { Fail-Setup "no build folder $build" }
$build = (Resolve-Path -LiteralPath $build).Path
$exe = Join-Path $build "$suite.exe"
if (-not (Test-Path -LiteralPath $exe)) { Fail-Setup "no $exe" }
$throttled = Join-Path $repo 'scripts\run-throttled.bat'
if (-not $RulesFile) { $RulesFile = Join-Path $repo 'tests\ui\shard-rules.txt' }
if (-not (Test-Path -LiteralPath $RulesFile)) { Fail-Setup "no rules file $RulesFile" }
# The shards' parent folder. Its last path part is spelled here and again at the delete.
$shardRoot = Join-Path $build 's'
# This launcher's own last merged timings: outside shards, so a clean keeps them.
$ownTimings = Join-Path $build 'shards-timings.tsv'

if ($Shards -le 0) {
  $Shards = [Math]::Max(2, [Math]::Min(12, [int][Math]::Floor([Environment]::ProcessorCount * 3 / 8)))
}

# --- Path depth ------------------------------------------------------------------------------

# Every process writes paths up to the suite's longest relative path below its own folder, and
# the suite is not long-path aware: past MAX_PATH a write fails with nothing but "Could not open
# ... for writing" (docs/testing.md#working-folder-depth). The suite reports its own numbers; the
# deepest folder is the longest folder name under shards. Checked before anything is touched.
$headroom = @{}
foreach ($line in @(& $exe --path-headroom 2>&1)) {
  if ("$line" -match '^([a-z-]+) (\d+)$') { $headroom[$Matches[1]] = [int]$Matches[2] }
}
foreach ($key in 'longest-relative-path', 'path-limit', 'long-path-aware') {
  if (-not $headroom.ContainsKey($key)) { Fail-Setup "$exe --path-headroom did not report $key" }
}
if ($headroom['long-path-aware'] -eq 0) {
  $leaves = @('list', 'tail', ('{0:D2}' -f $Shards))
  foreach ($line in Get-Content -LiteralPath $RulesFile) {
    if ($line -match '^\s*together\s+(\S+)') { $leaves += $Matches[1] }
  }
  $deepest = Join-Path $shardRoot ($leaves | Sort-Object Length -Descending | Select-Object -First 1)
  $allowed = $headroom['path-limit'] - $headroom['longest-relative-path'] - 1
  if ($deepest.Length -gt $allowed) {
    Write-Host "[FAIL] sharded run: shard folders too deep: the shards would write paths past the Windows path limit"
    Write-Host "  deepest folder:  $deepest"
    Write-Host "  its length:      $($deepest.Length) characters"
    Write-Host ("  limit:           $allowed characters (the suite writes paths up to " +
      "$($headroom['longest-relative-path']) characters below its working folder, and a whole path must stay " +
      "under $($headroom['path-limit'] + 1))")
    Write-Host "  too deep by:     $($deepest.Length - $allowed) characters"
    Write-Host "  what to do:      run from a shallower checkout or build folder: a shorter -BuildDir, or a"
    Write-Host "                   checkout or worktree nearer the drive root"
    Write-Host "  Nothing ran (exit 2)."
    exit 2
  }
}

# One UI suite at a time: runs in other folders still share the per-user qttest folders, and a
# second run from this folder would rewrite the shards' parent mid-run (docs/testing.md).
# -PlanOnly checks too: it replaces the shard folders a running sharded run is using.
$running = @(Get-Process -Name $suite -ErrorAction SilentlyContinue)
if ($running.Count -gt 0) {
  $ids = ($running | ForEach-Object { $_.Id }) -join ', '
  Fail-Setup "another $suite.exe is running (pid $ids); run one UI suite at a time"
}

# --- Environment shared by every process ---------------------------------------------------

# Per-process roots the suite derives from its working directory when these are unset; an
# inherited value would point every shard at one folder.
$isolationOverrides = @('PATCHY_SETTINGS_DIR', 'PATCHY_RECOVERY_DIR', 'PATCHY_USER_SCRIPTS_DIR', 'PATCHY_ASSETS_DIR',
  'PATCHY_RECENT_THUMBNAILS_DIR', 'PATCHY_ADJUSTMENT_PRESETS_DIR', 'PATCHY_USER_FONTS_DIR', 'PATCHY_THEMES_DIR')
foreach ($name in $isolationOverrides) {
  if ([Environment]::GetEnvironmentVariable($name)) {
    Write-Host "  note: $name is set in this shell; the shards leave it out so each derives its own folder"
  }
}
if ($env:PATCHY_UI_TEST_FILTER) {
  Write-Host '  note: PATCHY_UI_TEST_FILTER is set in this shell; the shards leave it out (use -Filter)'
}

function New-SuiteStartInfo([string]$Folder, [string]$Arguments, [string]$Lane, [string]$RunId) {
  $info = [Diagnostics.ProcessStartInfo]::new()
  $info.FileName = $env:ComSpec
  $info.Arguments = $Arguments
  $info.WorkingDirectory = $Folder
  $info.UseShellExecute = $false
  $info.CreateNoWindow = $true
  foreach ($name in $isolationOverrides + @('PATCHY_UI_TEST_FILTER', 'PATCHY_UI_TEST_PLATFORM')) {
    [void]$info.Environment.Remove($name)
  }
  $info.Environment['QT_QPA_PLATFORM'] = 'offscreen'
  $info.Environment['PATCHY_TEST_TIME_SCALE'] = $TimeScale.ToString([Globalization.CultureInfo]::InvariantCulture)
  # The suite never listens on the default names (its tests pick unique ones), but a patchy.exe
  # a test starts would derive them from the user: give each shard its own.
  $info.Environment['PATCHY_SINGLE_INSTANCE_NAME'] = "Patchy-Shard-$RunId-$Lane"
  $info.Environment['PATCHY_MCP_ENDPOINT'] = "PatchyMcp-Shard-$RunId-$Lane"
  return $info
}

# --- Folders ---------------------------------------------------------------------------------

function Remove-TreeWithoutFollowingLinks([string]$Path) {
  # A link (junction or symlink) a test left goes, never what it points at.
  foreach ($entry in [IO.Directory]::EnumerateFileSystemEntries($Path)) {
    $attributes = [IO.File]::GetAttributes($entry)
    if ($attributes -band [IO.FileAttributes]::ReparsePoint) {
      if ($attributes -band [IO.FileAttributes]::Directory) { [IO.Directory]::Delete($entry, $false) }
      else { [IO.File]::Delete($entry) }
    } elseif ($attributes -band [IO.FileAttributes]::Directory) {
      Remove-TreeWithoutFollowingLinks $entry
    } else {
      if ($attributes -band [IO.FileAttributes]::ReadOnly) { [IO.File]::SetAttributes($entry, [IO.FileAttributes]::Normal) }
      [IO.File]::Delete($entry)
    }
  }
  [IO.Directory]::Delete($Path, $false)
}

# The previous run's shard folders. Checked before the recursive delete: the repository root
# holds CMakeLists.txt, the build folder is set, exists and holds the suite, and the target is
# that build folder's literal shards child. The folder names are short on purpose: every
# artifact path grows by them, and the suite's longest paths leave a working folder at most 101
# characters (the path-depth check above; docs/testing-shards.md).
if (-not $build -or -not (Test-Path -LiteralPath (Join-Path $repo 'CMakeLists.txt')) -or
    -not (Test-Path -LiteralPath (Join-Path $build "$suite.exe"))) {
  Fail-Setup 'refusing to clean: the build folder check failed'
}
$cleanTarget = Join-Path $build 's'
if ((Split-Path -Leaf $cleanTarget) -ne 's' -or (Split-Path -Parent $cleanTarget) -ne $build) {
  Fail-Setup "refusing to clean $cleanTarget"
}
if (Test-Path -LiteralPath (Join-Path $build 's')) {
  Remove-TreeWithoutFollowingLinks (Join-Path $build 's')
}
[void][IO.Directory]::CreateDirectory($shardRoot)

# --- Ordered names ---------------------------------------------------------------------------

# --list still runs the suite's startup (settings bootstrap, per-process folders) in its working
# folder, so it runs in a scratch folder of its own, never in the build folder.
$listFolder = Join-Path $shardRoot 'list'
[void][IO.Directory]::CreateDirectory($listFolder)
$listArgs = '--list'
if ($Filter) { $listArgs += ' "' + $Filter + '"' }
$listInfo = New-SuiteStartInfo $listFolder "/s /c `"`"$exe`" $listArgs`"" 'list' 'list'
$listInfo.RedirectStandardOutput = $true
$listInfo.RedirectStandardError = $true
$listProcess = [Diagnostics.Process]::Start($listInfo)
$listErr = $listProcess.StandardError.ReadToEndAsync()
$listOut = $listProcess.StandardOutput.ReadToEnd()
$listProcess.WaitForExit()
if ($listProcess.ExitCode -ne 0) {
  Write-Host $listErr.Result
  Fail-Setup "--list exited $($listProcess.ExitCode)"
}
$names = @($listOut -split "`r?`n" | Where-Object { $_ -ne '' })
if ($names.Count -eq 0) { Fail-Setup 'the selection is empty' }
if (@($names | Sort-Object -Unique).Count -ne $names.Count) { Fail-Setup 'two tests share a name' }

# --- Weights ---------------------------------------------------------------------------------

function Read-Timings([string]$Path) {
  $table = @{}
  foreach ($line in [IO.File]::ReadAllLines($Path)) {
    $fields = $line -split "`t"
    if ($fields.Count -lt 2 -or $fields[0] -eq 'test') { continue }
    $seconds = 0.0
    if ([double]::TryParse($fields[1], [Globalization.NumberStyles]::Float, [Globalization.CultureInfo]::InvariantCulture,
        [ref]$seconds)) {
      $table[$fields[0]] = $seconds
    }
  }
  return $table
}

# The first candidate that knows at least half the selection: an explicit file, this launcher's
# last merged timings, the serial run's timings in the build folder.
$weights = @{}
$weightsSource = 'equal weights (no timings found)'
$candidates = if ($WeightsFile) { @($WeightsFile) } else {
  @($ownTimings, (Join-Path $build "test-artifacts\timings-$suite.tsv"))
}
foreach ($candidate in $candidates) {
  if (-not (Test-Path -LiteralPath $candidate)) { continue }
  $table = Read-Timings $candidate
  $known = @($names | Where-Object { $table.ContainsKey($_) }).Count
  if ($WeightsFile -or $known * 2 -ge $names.Count) {
    $weights = $table
    $weightsSource = "$candidate (knows $known of $($names.Count))"
    break
  }
}
$knownSeconds = @($names | Where-Object { $weights.ContainsKey($_) } | ForEach-Object { $weights[$_] } | Sort-Object)
$median = if ($knownSeconds.Count -gt 0) { $knownSeconds[[int][Math]::Floor($knownSeconds.Count / 2)] } else { 1.0 }
$median = [Math]::Max($median, 0.001)
$weightOf = @{}
foreach ($name in $names) {
  $weightOf[$name] = if ($weights.ContainsKey($name)) { [Math]::Max([double]$weights[$name], 0.001) } else { $median }
}

# --- Rules -----------------------------------------------------------------------------------

$rules = [Collections.Generic.List[object]]::new()
$lineNumber = 0
foreach ($line in [IO.File]::ReadAllLines($RulesFile)) {
  ++$lineNumber
  $text = $line.Trim()
  if ($text -eq '' -or $text.StartsWith('#')) { continue }
  $fields = @($text -split '\s+')
  switch ($fields[0]) {
    'together' {
      if ($fields.Count -ne 3) { Fail-Setup "$RulesFile line ${lineNumber}: together <lane> <pattern>" }
      if ($fields[1] -notmatch '^[A-Za-z][A-Za-z0-9-]*$' -or $fields[1] -in @('tail', 'list')) {
        Fail-Setup "$RulesFile line ${lineNumber}: a lane name starts with a letter, holds letters, digits and dashes, and is not tail or list"
      }
      $rules.Add([pscustomobject]@{ Kind = 'together'; Lane = $fields[1]; Pattern = $fields[2]; Line = $lineNumber })
    }
    'tail' {
      if ($fields.Count -ne 2) { Fail-Setup "$RulesFile line ${lineNumber}: tail <pattern>" }
      $rules.Add([pscustomobject]@{ Kind = 'tail'; Lane = 'tail'; Pattern = $fields[1]; Line = $lineNumber })
    }
    default { Fail-Setup "$RulesFile line ${lineNumber}: unknown rule kind '$($fields[0])'" }
  }
}

$laneOf = @{}
$unmatched = [Collections.Generic.List[string]]::new()
foreach ($rule in $rules) {
  $matched = @($names | Where-Object { $_ -like $rule.Pattern })
  if ($matched.Count -eq 0) { $unmatched.Add("line $($rule.Line): $($rule.Pattern)") }
  foreach ($name in $matched) {
    if ($laneOf.ContainsKey($name) -and $laneOf[$name] -ne $rule.Lane) {
      Fail-Setup "$name matches rules for both $($laneOf[$name]) and $($rule.Lane)"
    }
    $laneOf[$name] = $rule.Lane
  }
}
# Without a filter every rule must still name a test: a renamed test would silently drop its rule.
if ($unmatched.Count -gt 0 -and -not $Filter) {
  Fail-Setup ("rules that match no test (renamed?): " + ($unmatched -join '; '))
}

# --- Partition -------------------------------------------------------------------------------

# Contiguous ranges of what the rules leave, cut where the running weight crosses each k/N of
# the total (the nearer of the two tests at the crossing): a pure function of the ordered names,
# the weights, the rules and N.
$body = @($names | Where-Object { -not $laneOf.ContainsKey($_) })
$shardCount = [Math]::Min($Shards, [Math]::Max(1, $body.Count))
$total = 0.0
foreach ($name in $body) { $total += $weightOf[$name] }
$plan = [ordered]@{}
$cuts = [Collections.Generic.List[int]]::new()
$cuts.Add(0)
$running = 0.0
$next = 1
for ($index = 0; $index -lt $body.Count -and $next -lt $shardCount; ++$index) {
  $before = $running
  $running += $weightOf[$body[$index]]
  $target = $total * $next / $shardCount
  while ($next -lt $shardCount -and $running -ge $target) {
    $cut = if (($target - $before) -lt ($running - $target)) { $index } else { $index + 1 }
    $cut = [Math]::Max($cut, $cuts[$cuts.Count - 1] + 1)
    $cut = [Math]::Min($cut, $body.Count - ($shardCount - $next))
    $cuts.Add($cut)
    ++$next
    $target = $total * $next / $shardCount
  }
}
while ($cuts.Count -lt $shardCount) { $cuts.Add([Math]::Min($body.Count - ($shardCount - $cuts.Count), $cuts[$cuts.Count - 1] + 1)) }
$cuts.Add($body.Count)
for ($shard = 0; $shard -lt $shardCount; ++$shard) {
  $plan[('{0:D2}' -f ($shard + 1))] = @($body[$cuts[$shard]..($cuts[$shard + 1] - 1)])
}
foreach ($lane in @($rules | Where-Object { $_.Kind -eq 'together' } | ForEach-Object { $_.Lane } | Select-Object -Unique)) {
  $members = @($names | Where-Object { $laneOf[$_] -eq $lane })
  if ($members.Count -gt 0) { $plan[$lane] = $members }
}
$tailNames = @($names | Where-Object { $laneOf[$_] -eq 'tail' })

$planned = 0
foreach ($folder in $plan.Keys) { $planned += $plan[$folder].Count }
if ($planned + $tailNames.Count -ne $names.Count) {
  Fail-Setup "the plan holds $($planned + $tailNames.Count) tests, the selection $($names.Count)"
}


$runId = [DateTime]::Now.ToString('yyyyMMddHHmmss')
$utf8 = [Text.UTF8Encoding]::new($false)
$planRows = [Collections.Generic.List[string]]::new()
$planRows.Add("test`tfolder`tweight")
foreach ($folder in $plan.Keys) {
  $path = Join-Path $shardRoot $folder
  [void][IO.Directory]::CreateDirectory($path)
  $weight = 0.0
  foreach ($name in $plan[$folder]) { $weight += $weightOf[$name]; $planRows.Add("$name`t$folder`t$($weightOf[$name])") }
  $header = "# $folder of run $runId, $($plan[$folder].Count) tests, weight $([Math]::Round($weight)) s"
  [IO.File]::WriteAllLines((Join-Path $path 'names.txt'), [string[]](@($header) + $plan[$folder]), $utf8)
}
if ($tailNames.Count -gt 0) {
  $path = Join-Path $shardRoot 'tail'
  [void][IO.Directory]::CreateDirectory($path)
  foreach ($name in $tailNames) { $planRows.Add("$name`ttail`t$($weightOf[$name])") }
  [IO.File]::WriteAllLines((Join-Path $path 'names.txt'), [string[]](@("# tail of run $runId") + $tailNames), $utf8)
}
[IO.File]::WriteAllLines((Join-Path $shardRoot 'plan.tsv'), $planRows, $utf8)

Write-Host ("Sharded {0}: {1} tests, {2} shards + {3} lane(s) + {4} tail test(s); weights from {5}; time scale {6}" -f
  $suite, $names.Count, $shardCount, ($plan.Count - $shardCount), $tailNames.Count, $weightsSource, $TimeScale)
foreach ($folder in $plan.Keys) {
  $weight = 0.0
  foreach ($name in $plan[$folder]) { $weight += $weightOf[$name] }
  Write-Host ("  {0}: {1,4} tests, weight {2,5:N0} s, {3} .. {4}" -f $folder, $plan[$folder].Count, $weight,
    $plan[$folder][0], $plan[$folder][-1])
}
if ($PlanOnly) {
  Write-Host "Plan written to $shardRoot (names.txt per folder, plan.tsv)."
  exit 0
}

# Filter Foundry plug-ins are staged beside the binary by the first test that needs them
# (require_filter_foundry_fixtures). Several shards doing that at once race on the same files,
# so stage them once here, the same way (copy when absent or a different size).
$fixtures = if ($env:PATCHY_LOCAL_FIXTURES_DIR) { $env:PATCHY_LOCAL_FIXTURES_DIR } else { Join-Path $repo 'local-test-fixtures' }
$pluginSource = Join-Path $fixtures 'photoshop-plugins\filter-foundry'
if (Test-Path -LiteralPath (Join-Path $pluginSource 'Greyscale64.8bf')) {
  $staged = Join-Path $build 'test-fixtures\photoshop-plugins'
  [void][IO.Directory]::CreateDirectory($staged)
  foreach ($plugin in @('Greyscale.8bf', 'Greyscale64.8bf', 'White to Transparent.8bf', 'White to Transparent64.8bf')) {
    $from = Join-Path $pluginSource $plugin
    $to = Join-Path $staged $plugin
    if ((Test-Path -LiteralPath $from) -and (-not (Test-Path -LiteralPath $to) -or (Get-Item -LiteralPath $to).Length -ne (Get-Item -LiteralPath $from).Length)) {
      Copy-Item -LiteralPath $from -Destination $to -Force
    }
  }
}

# The model tests read the staged downloads (scripts\setup-ai-deps.ps1) from
# <working folder>\ai-models-download, the build folder in a serial run. Every folder that runs
# tests gets the same files as hard links: no copy of the 450 MB, and deleting a shard folder
# deletes only its links, never the build folder's files (a junction would be followed).
$models = Join-Path $build 'ai-models-download'
if (Test-Path -LiteralPath $models -PathType Container) {
  $modelRoot = (Resolve-Path -LiteralPath $models).Path
  foreach ($folder in @($plan.Keys) + @(if ($tailNames.Count -gt 0) { 'tail' })) {
    $target = Join-Path (Join-Path $shardRoot $folder) 'ai-models-download'
    foreach ($file in [IO.Directory]::EnumerateFiles($modelRoot, '*', [IO.SearchOption]::AllDirectories)) {
      $link = Join-Path $target $file.Substring($modelRoot.Length + 1)
      [void][IO.Directory]::CreateDirectory((Split-Path -Parent $link))
      [void](New-Item -ItemType HardLink -Path $link -Target $file)
    }
  }
}

# --- Run -------------------------------------------------------------------------------------

function Start-Suite([string]$Folder, [string]$Lane) {
  $arguments = "/s /c `"`"$throttled`" `"$exe`" --filter-file names.txt > shard.log 2>&1`""
  $info = New-SuiteStartInfo $Folder $arguments $Lane $runId
  return [Diagnostics.Process]::Start($info)
}

function Read-SharedText([string]$Path) {
  if (-not (Test-Path -LiteralPath $Path)) { return '' }
  $stream = [IO.File]::Open($Path, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::ReadWrite -bor [IO.FileShare]::Delete)
  try { return [IO.StreamReader]::new($stream, $utf8).ReadToEnd() } finally { $stream.Dispose() }
}

$started = [Diagnostics.Stopwatch]::StartNew()
$processes = [ordered]@{}
foreach ($folder in $plan.Keys) {
  $processes[$folder] = Start-Suite (Join-Path $shardRoot $folder) $folder
}
$lastReport = 0
while (@($processes.Values | Where-Object { -not $_.HasExited }).Count -gt 0) {
  Start-Sleep -Seconds 5
  if ($started.Elapsed.TotalSeconds - $lastReport -ge 60) {
    $lastReport = $started.Elapsed.TotalSeconds
    $parts = foreach ($folder in $plan.Keys) {
      $log = Read-SharedText (Join-Path (Join-Path $shardRoot $folder) 'shard.log')
      $done = ([regex]::Matches($log, '(?m)^\[(PASS|SKIP)\] ')).Count
      $failed = ([regex]::Matches($log, '(?m)^\[FAIL\] ')).Count
      $state = if ($processes[$folder].HasExited) { 'done' } else { "$done/$($plan[$folder].Count)" }
      if ($failed -gt 0) { $state += " ($failed FAIL)" }
      "$folder $state"
    }
    Write-Host ("  {0,5:N0} s: {1}" -f $started.Elapsed.TotalSeconds, ($parts -join ', '))
  }
}
$parallelSeconds = $started.Elapsed.TotalSeconds

$exitCodes = [ordered]@{}
foreach ($folder in $plan.Keys) { $exitCodes[$folder] = $processes[$folder].ExitCode }

if ($tailNames.Count -gt 0) {
  # The tail reads artifacts other runs wrote. The contact sheet also shows the core suite's
  # pictures (filter_*.bmp, tool_*.bmp), which only the build folder's own test-artifacts holds,
  # as a serial run there sees them. So the tail's test-artifacts gets the build folder's
  # top-level files first, then every shard's on top (records and folders left out).
  $tailFolder = Join-Path $shardRoot 'tail'
  $tailArtifacts = Join-Path $tailFolder 'test-artifacts'
  [void][IO.Directory]::CreateDirectory($tailArtifacts)
  $artifactSources = @((Join-Path $build 'test-artifacts')) + @($plan.Keys | ForEach-Object { Join-Path (Join-Path $shardRoot $_) 'test-artifacts' })
  foreach ($artifacts in $artifactSources) {
    if (-not (Test-Path -LiteralPath $artifacts)) { continue }
    foreach ($file in [IO.Directory]::EnumerateFiles($artifacts)) {
      $leaf = [IO.Path]::GetFileName($file)
      if ($leaf -like 'timings-*' -or $leaf -like 'skipped-*' -or $leaf -like 'crash-*') { continue }
      [IO.File]::Copy($file, (Join-Path $tailArtifacts $leaf), $true)
    }
  }
  $tail = Start-Suite $tailFolder 'tail'
  $tail.WaitForExit()
  $plan['tail'] = $tailNames
  $exitCodes['tail'] = $tail.ExitCode
}
$wallSeconds = $started.Elapsed.TotalSeconds

# --- Results ---------------------------------------------------------------------------------

$summaryPattern = '(?m)^\[SUMMARY\] executed (\d+), passed (\d+), failed (\d+), skipped (\d+)(?: \(([^)]*)\))? in ([\d.]+) s'
$totals = @{ executed = 0; passed = 0; failed = 0; skipped = 0 }
$skipClasses = [ordered]@{ fixture = 0; platform = 0; feature = 0; other = 0 }
$processSeconds = 0.0
$problems = [Collections.Generic.List[string]]::new()
$failLines = [Collections.Generic.List[string]]::new()
$timingRows = [Collections.Generic.List[object]]::new()
$skipRows = [Collections.Generic.List[string]]::new()
foreach ($folder in $plan.Keys) {
  $path = Join-Path $shardRoot $folder
  $log = Read-SharedText (Join-Path $path 'shard.log')
  $code = $exitCodes[$folder]
  $rerun = "cd /d `"$path`" && `"$throttled`" `"$exe`" --filter-file names.txt"
  foreach ($match in [regex]::Matches($log, '(?m)^\[(FAIL|CRASH)\][^\r\n]*')) { $failLines.Add("[$folder] $($match.Value)") }
  $summary = [regex]::Matches($log, $summaryPattern)
  if ($summary.Count -eq 0) {
    $why = if ($code -eq 124) { 'timed out' } elseif ($code -lt 0 -or $code -gt 2) { "died (exit $code)" } else { "ended without a [SUMMARY] line (exit $code)" }
    $problems.Add("$folder $why; rerun: $rerun")
  } else {
    $last = $summary[$summary.Count - 1]
    $totals.executed += [int]$last.Groups[1].Value
    $totals.passed += [int]$last.Groups[2].Value
    $totals.failed += [int]$last.Groups[3].Value
    $totals.skipped += [int]$last.Groups[4].Value
    $processSeconds += [double]::Parse($last.Groups[6].Value, [Globalization.CultureInfo]::InvariantCulture)
    if ($last.Groups[5].Success) {
      foreach ($part in $last.Groups[5].Value -split ', ') {
        $kind, $count = $part -split ' '
        $skipClasses[$kind] += [int]$count
      }
    }
    if ([int]$last.Groups[1].Value -ne $plan[$folder].Count) {
      $problems.Add("$folder executed $($last.Groups[1].Value) of its $($plan[$folder].Count) tests; rerun: $rerun")
    }
    if ($code -ne 0) { $problems.Add("$folder failed (exit $code); rerun: $rerun") }
  }
  $timings = Join-Path $path "test-artifacts\timings-$suite.tsv"
  if (Test-Path -LiteralPath $timings) {
    foreach ($line in [IO.File]::ReadAllLines($timings)) {
      $fields = $line -split "`t"
      if ($fields.Count -lt 3 -or $fields[0] -eq 'test') { continue }
      $timingRows.Add([pscustomobject]@{
          Test = $fields[0]
          Seconds = [double]::Parse($fields[1], [Globalization.CultureInfo]::InvariantCulture)
          Text = "$($fields[0])`t$($fields[1])`t$($fields[2])`t$folder"
        })
    }
  }
  $skips = Join-Path $path "test-artifacts\skipped-$suite.txt"
  if (Test-Path -LiteralPath $skips) {
    foreach ($line in [IO.File]::ReadAllLines($skips)) { if ($line) { $skipRows.Add($line) } }
  }
}
if ($totals.executed -ne $names.Count) {
  $problems.Add("executed $($totals.executed) tests, --list selects $($names.Count)")
}

$merged = [Collections.Generic.List[string]]::new()
$merged.Add("test`tseconds`tresult`tshard")
foreach ($row in ($timingRows | Sort-Object -Property @{ Expression = 'Seconds'; Descending = $true }, @{ Expression = 'Test' })) {
  $merged.Add($row.Text)
}
$mergedTimings = Join-Path $shardRoot "timings-$suite.tsv"
[IO.File]::WriteAllLines($mergedTimings, $merged, $utf8)
# The next run's weights. A filtered run's few rows would leave most tests on the median.
if (-not $Filter -and $timingRows.Count -ge $names.Count) { [IO.File]::Copy($mergedTimings, $ownTimings, $true) }
$mergedSkips = Join-Path $shardRoot "skipped-$suite.txt"
[IO.File]::WriteAllLines($mergedSkips, [string[]]@($skipRows | Sort-Object { ($_ -split "`t")[0] }), $utf8)

foreach ($line in $failLines) { Write-Host $line }
foreach ($problem in $problems) { Write-Host "[FAIL] $problem" }
$classes = @($skipClasses.Keys | Where-Object { $skipClasses[$_] -gt 0 } | ForEach-Object { "$_ $($skipClasses[$_])" })
$classText = if ($classes.Count -gt 0) { ' (' + ($classes -join ', ') + ')' } else { '' }
$invariant = [Globalization.CultureInfo]::InvariantCulture
Write-Host ("[SUMMARY] executed {0}, passed {1}, failed {2}, skipped {3}{4} in {5} s" -f $totals.executed, $totals.passed,
  $totals.failed, $totals.skipped, $classText, $wallSeconds.ToString('0.0', $invariant))
Write-Host ("  sharded: {0} processes, {1} s parallel, {2} s summed over processes; logs, timings and skips in {3}" -f
  $plan.Count, $parallelSeconds.ToString('0.0', $invariant), $processSeconds.ToString('0.0', $invariant), $shardRoot)
if ($totals.failed -gt 0 -or $problems.Count -gt 0) { exit 1 }
exit 0
