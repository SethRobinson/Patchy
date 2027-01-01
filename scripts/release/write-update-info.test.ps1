<#
.SYNOPSIS
Self-test for write-update-info.ps1. Builds scratch checkouts under %TEMP%\patchy-update-info-<random>
(a README.md, a RELEASE-HISTORY.md and packaging\update_info.json), runs the script against them and
checks the file it writes, the cases it must refuse, and that a refused run leaves the file as it was.
Takes a few seconds. Exit 0 when all cases pass. Run it under Windows PowerShell 5.1 and pwsh 7 after
any change to write-update-info.ps1 or release-notes.ps1.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\write-update-info.test.ps1
#>
$ErrorActionPreference = 'Stop'
$script = Join-Path $PSScriptRoot 'write-update-info.ps1'
$scratchRoot = Join-Path ([IO.Path]::GetTempPath()) ('patchy-update-info-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$failures = New-Object System.Collections.Generic.List[string]
$utf8 = New-Object System.Text.UTF8Encoding($false)

function Check([bool]$ok, [string]$what) {
  if ($ok) { "  ok    $what" } else { "  FAIL  $what"; $script:failures.Add($what) }
}
function New-Repo([string]$name, [string]$readme, [string]$history) {
  $root = Join-Path $scratchRoot $name
  New-Item -ItemType Directory -Force (Join-Path $root 'packaging') | Out-Null
  [IO.File]::WriteAllText((Join-Path $root 'README.md'), $readme, $utf8)
  if ($history) { [IO.File]::WriteAllText((Join-Path $root 'RELEASE-HISTORY.md'), $history, $utf8) }
  return $root
}
function Run([string]$root, [string[]]$arguments) {
  $ps = (Get-Process -Id $PID).Path
  # Windows PowerShell turns a child's stderr line into a terminating error under 'Stop'.
  $ErrorActionPreference = 'Continue'
  $out = & $ps -NoProfile -ExecutionPolicy Bypass -File $script -RepoRoot $root @arguments 2>&1 | ForEach-Object { "$_" }
  return @{ code = $LASTEXITCODE; out = ($out -join "`n") }
}
function Info([string]$root) { return Join-Path $root 'packaging\update_info.json' }
function Read-Info([string]$root) {
  return [IO.File]::ReadAllText((Info $root), $utf8) | ConvertFrom-Json
}
function Readme([string]$version, [string]$date, [string]$body) {
  return "# Patchy`n`nIntro.`n`n## What's New`n`n### $version - $date`n`n$body`n`n[Older releases](RELEASE-HISTORY.md)`n`n## Building it yourself`n`nText.`n"
}

try {
  New-Item -ItemType Directory -Force $scratchRoot | Out-Null

  'A new entry from README.md:'
  $body = "- **Quotes and slashes.** A `"quoted`" path C:\temp\x and a tab`there.`n- **Accents.** Caf$([char]0xE9) $([char]0x65E5)$([char]0x672C)."
  $repo = New-Repo 'fresh' (Readme '2.3' 'March 4, 2027' $body) "# Release History`n`n## 2.2 - February 1, 2027`n`n- Two two.`n"
  $r = Run $repo @('-Version', '2.3')
  Check ($r.code -eq 0) "exit 0 ($($r.out))"
  $doc = Read-Info $repo
  Check ($doc.format -eq 1) 'format is 1'
  Check (@($doc.releases).Count -eq 1 -and $doc.releases[0].version -eq '2.3') 'one release, 2.3'
  Check ($doc.releases[0].date -eq '2027-03-04') 'the date is ISO (2027-03-04)'
  Check ($doc.releases[0].notes.en -eq $body) 'the notes round-trip exactly (quotes, backslashes, tab, non-ASCII)'
  Check (-not $doc.releases[0].notes.en.Contains('Older releases')) 'the [Older releases] link is not part of the notes'
  $bytes = [IO.File]::ReadAllBytes((Info $repo))
  Check (-not ($bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB)) 'no byte order mark'
  Check ([Array]::IndexOf($bytes, [byte]13) -lt 0) 'LF line endings only'
  Check ($bytes[$bytes.Length - 1] -eq 10) 'ends with a newline'

  'An older version from RELEASE-HISTORY.md goes below:'
  $r = Run $repo @('-Version', '2.2')
  Check ($r.code -eq 0) "exit 0 ($($r.out))"
  $doc = Read-Info $repo
  Check ((@($doc.releases | ForEach-Object { $_.version }) -join ',') -eq '2.3,2.2') 'newest first: 2.3, 2.2'
  Check ($doc.releases[1].notes.en -eq '- Two two.') 'the history entry body'

  'The same version again replaces its entry:'
  $readme = Readme '2.3' 'March 5, 2027' '- Fixed wording.'
  [IO.File]::WriteAllText((Join-Path $repo 'README.md'), $readme, $utf8)
  $r = Run $repo @('-Version', '2.3')
  $doc = Read-Info $repo
  Check ($r.code -eq 0 -and @($doc.releases).Count -eq 2) 'still two releases'
  Check ($doc.releases[0].notes.en -eq '- Fixed wording.' -and $doc.releases[0].date -eq '2027-03-05') 'the 2.3 entry is the new one'

  '-Check:'
  $r = Run $repo @('-Check', '-ManifestVersion', '2.3')
  Check ($r.code -eq 0) "-Check passes for the newest version ($($r.out))"
  $r = Run $repo @('-Check', '-ManifestVersion', '2.4')
  Check ($r.code -eq 1) '-Check fails when latest_version.json is ahead of the file'

  'Ten at most, sorted by version (1.9 before 1.10):'
  $history = "# Release History`n"
  foreach ($minor in 12..1) { $history += "`n## 1.$minor - January $minor, 2027`n`n- Notes $minor.`n" }
  $many = New-Repo 'many' (Readme '1.13' 'February 1, 2027' '- Thirteen.') $history
  foreach ($minor in 1..13) {
    $r = Run $many @('-Version', "1.$minor")
    if ($r.code -ne 0) { Check $false "1.$minor exit 0 ($($r.out))" }
  }
  $doc = Read-Info $many
  $versions = @($doc.releases | ForEach-Object { $_.version }) -join ','
  Check ($versions -eq '1.13,1.12,1.11,1.10,1.9,1.8,1.7,1.6,1.5,1.4') "the 10 newest, newest first ($versions)"

  'Refused, file left as it was:'
  $before = [IO.File]::ReadAllBytes((Info $repo))
  $same = { [Linq.Enumerable]::SequenceEqual([byte[]]$before, [byte[]][IO.File]::ReadAllBytes((Info $repo))) }
  $r = Run $repo @('-Version', '9.9')
  Check ($r.code -eq 1 -and $r.out -match 'no .### 9\.9') "a version with no entry fails ($($r.out))"
  Check (& $same) '  and the file is unchanged'
  [IO.File]::WriteAllText((Join-Path $repo 'README.md'), (Readme '2.4' 'sometime soon' '- Notes.'), $utf8)
  $r = Run $repo @('-Version', '2.4')
  Check ($r.code -eq 1 -and $r.out -match 'not like') "a date that does not parse fails ($($r.out))"
  Check (& $same) '  and the file is unchanged'
  [IO.File]::WriteAllText((Join-Path $repo 'README.md'), "## What's New`n`n### 2.4 - April 1, 2027`n`n### 2.3 - March 5, 2027`n`n- x`n", $utf8)
  $r = Run $repo @('-Version', '2.4')
  Check ($r.code -eq 1 -and $r.out -match 'no notes') "an entry with no notes fails ($($r.out))"
  Check (& $same) '  and the file is unchanged'
  $r = Run $repo @('-Version', 'next')
  Check ($r.code -eq 1) 'a -Version that is not a version fails'

  'A broken existing file stops the run:'
  $broken = New-Repo 'broken' (Readme '3.0' 'May 1, 2027' '- Three.') ''
  foreach ($case in @(
      @{ name = 'not JSON'; text = '{"format": 1, "releases": [' },
      @{ name = 'a top-level array'; text = '[]' },
      @{ name = 'no releases'; text = '{"format": 1}' },
      @{ name = 'a bad date'; text = '{"format": 1, "releases": [{"version": "2.0", "date": "May 1", "notes": {"en": "x"}}]}' },
      @{ name = 'no English notes'; text = '{"format": 1, "releases": [{"version": "2.0", "date": "2027-05-01", "notes": {}}]}' },
      @{ name = 'a duplicate version'; text = '{"format": 1, "releases": [{"version": "2.0", "date": "2027-05-01", "notes": {"en": "x"}}, {"version": "2.0", "date": "2027-05-01", "notes": {"en": "y"}}]}' })) {
    [IO.File]::WriteAllText((Info $broken), $case.text, $utf8)
    $r = Run $broken @('-Version', '3.0')
    Check ($r.code -eq 1 -and [IO.File]::ReadAllText((Info $broken), $utf8) -eq $case.text) "$($case.name): exit 1, file untouched"
  }

  'The committed file:'
  $repoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
  $manifest = Get-Content -Raw -LiteralPath (Join-Path $repoRoot 'latest_version.json') | ConvertFrom-Json
  # The newest version any platform is offered (a release may leave one platform's entry behind).
  $newest = @($manifest.platforms.PSObject.Properties | ForEach-Object { [version]$_.Value.version } | Sort-Object)[-1].ToString()
  $r = Run $repoRoot @('-Check', '-ManifestVersion', $newest)
  Check ($r.code -eq 0) "packaging\update_info.json is valid and its newest entry is latest_version.json's $newest ($($r.out))"
} finally {
  if ($scratchRoot -like '*patchy-update-info-*' -and (Test-Path -LiteralPath $scratchRoot)) {
    Remove-Item -LiteralPath $scratchRoot -Recurse -Force
  }
}

if ($failures.Count -gt 0) {
  "FAILED: $($failures.Count) case(s)"
  exit 1
}
'All write-update-info cases passed.'
exit 0
