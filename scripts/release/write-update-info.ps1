<#
.SYNOPSIS
Writes packaging/update_info.json, the release notes the app's Update Available prompt shows
(docs/auto-update.md, "Release notes in the prompt").

.DESCRIPTION
Takes $Version's "What's New" entry from README.md (or RELEASE-HISTORY.md once it has moved
there), turns its date ("December 9, 2026") into 2026-12-09, puts it on top of the file (replacing
an entry for the same version), keeps the newest 10 and writes the file as UTF-8 without a BOM
with LF endings. Then it reads the file back and validates it. Any problem (no entry, no body, a
date that does not parse, an invalid result) exits 1 and leaves the file as it was, so the
announcement stops there.

Run it in the announcement step, beside the latest_version.json bump, and commit both together
(docs/release-process.md). The file's path and keys are permanent: copies from 1.51 on read them.

-Check only validates the existing file (and with -ManifestVersion, that its newest entry is that
version). -RepoRoot points at another checkout (the self-test uses a scratch folder).

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\write-update-info.ps1 -Version 1.51
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\write-update-info.ps1 -Check -ManifestVersion 1.51
#>
param(
  [string]$Version,
  [switch]$Check,
  [string]$ManifestVersion,
  [string]$RepoRoot = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'release-notes.ps1')

$MaxReleases = 10
$infoPath = Join-Path $RepoRoot 'packaging\update_info.json'

function Fail([string]$message) {
  [Console]::Error.WriteLine("write-update-info: $message")
  exit 1
}

function Test-VersionText([string]$text) { return $text -match '^\d+(\.\d+)*$' }

function Compare-Version([string]$a, [string]$b) {
  $pa = @($a.Split('.') | ForEach-Object { [long]$_ })
  $pb = @($b.Split('.') | ForEach-Object { [long]$_ })
  for ($i = 0; $i -lt [Math]::Max($pa.Count, $pb.Count); $i++) {
    $x = if ($i -lt $pa.Count) { $pa[$i] } else { 0 }
    $y = if ($i -lt $pb.Count) { $pb[$i] } else { 0 }
    if ($x -ne $y) { return [Math]::Sign($x - $y) }
  }
  return 0
}

# JSON string literal: escapes the quote, the backslash and control characters; everything else
# (non-ASCII text included) is written as is, so the file stays readable and its bytes stable.
function ConvertTo-JsonString([string]$text) {
  $sb = New-Object System.Text.StringBuilder
  [void]$sb.Append('"')
  foreach ($ch in $text.ToCharArray()) {
    switch ($ch) {
      '"' { [void]$sb.Append('\"') }
      '\' { [void]$sb.Append('\\') }
      "`n" { [void]$sb.Append('\n') }
      "`r" { [void]$sb.Append('\r') }
      "`t" { [void]$sb.Append('\t') }
      default {
        if ([int]$ch -lt 0x20) { [void]$sb.Append(('\u{0:x4}' -f [int]$ch)) } else { [void]$sb.Append($ch) }
      }
    }
  }
  [void]$sb.Append('"')
  return $sb.ToString()
}

function Format-UpdateInfo($releases) {
  $items = foreach ($r in $releases) {
    "    {`"version`": $(ConvertTo-JsonString $r.version), `"date`": $(ConvertTo-JsonString $r.date), " +
    "`"notes`": {`"en`": $(ConvertTo-JsonString $r.en)}}"
  }
  return "{`n  `"format`": 1,`n  `"releases`": [`n" + ($items -join ",`n") + "`n  ]`n}`n"
}

# The releases in the file at $path as a list of @{version; date; en}, or a string naming the first
# problem. Stricter than the app, which skips a bad entry: this file is ours, so any flaw is an error.
function Read-UpdateInfo([string]$path) {
  if (-not (Test-Path -LiteralPath $path)) { return 'missing file' }
  $bytes = [IO.File]::ReadAllBytes($path)
  if ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) { return 'starts with a byte order mark' }
  if ([Array]::IndexOf($bytes, [byte]13) -ge 0) { return 'has CR line endings' }
  try { $text = (New-Object System.Text.UTF8Encoding($false, $true)).GetString($bytes) } catch { return 'is not valid UTF-8' }
  try { $doc = $text | ConvertFrom-Json } catch { return "is not valid JSON: $($_.Exception.Message)" }
  if ($doc -isnot [Management.Automation.PSCustomObject]) { return 'top level is not an object' }
  if ($doc.format -ne 1) { return "format is not 1" }
  if ($null -eq $doc.releases -or $doc.releases -isnot [array]) { return 'has no releases array' }
  $list = $doc.releases
  $result = New-Object System.Collections.Generic.List[object]
  $seen = @{}
  foreach ($r in $list) {
    if ($r -isnot [Management.Automation.PSCustomObject]) { return 'an entry is not an object' }
    if ($r.version -isnot [string] -or -not (Test-VersionText $r.version)) { return "an entry has a bad version: $($r.version)" }
    if ($seen.ContainsKey($r.version)) { return "version $($r.version) is listed twice" }
    $seen[$r.version] = $true
    $parsed = [datetime]::MinValue
    if ($r.date -isnot [string] -or -not [datetime]::TryParseExact($r.date, 'yyyy-MM-dd', [Globalization.CultureInfo]::InvariantCulture, [Globalization.DateTimeStyles]::None, [ref]$parsed)) {
      return "version $($r.version) has a bad date: $($r.date)"
    }
    if ($null -eq $r.notes -or $r.notes.en -isnot [string] -or -not $r.notes.en.Trim()) { return "version $($r.version) has no English notes" }
    $result.Add(@{ version = $r.version; date = $r.date; en = $r.notes.en })
  }
  if ($result.Count -eq 0) { return 'has no releases' }
  if ($result.Count -gt $MaxReleases) { return "has $($result.Count) releases, more than $MaxReleases" }
  for ($i = 1; $i -lt $result.Count; $i++) {
    if ((Compare-Version $result[$i - 1].version $result[$i].version) -le 0) { return 'releases are not newest first' }
  }
  return , $result
}

if ($Check) {
  $read = Read-UpdateInfo $infoPath
  if ($read -is [string]) { Fail "$infoPath $read" }
  if ($ManifestVersion -and $read[0].version -ne $ManifestVersion) {
    Fail "the newest entry in $infoPath is $($read[0].version), not $ManifestVersion"
  }
  Write-Host "update_info.json OK: $($read.Count) releases, newest $($read[0].version) ($($read[0].date))"
  exit 0
}

if (-not $Version -or -not (Test-VersionText $Version)) { Fail "give -Version <major>.<minor> (got '$Version')" }

$entry = Get-WhatsNew (Join-Path $RepoRoot 'README.md') $Version
if (-not $entry) { $entry = Get-WhatsNew (Join-Path $RepoRoot 'RELEASE-HISTORY.md') $Version }
if (-not $entry) { Fail "no '### $Version - <date>' entry in README.md or '## $Version - <date>' in RELEASE-HISTORY.md" }
if (-not $entry.body) { Fail "the $Version entry has no notes under its heading" }
$iso = if ($entry.date) { ConvertTo-IsoReleaseDate $entry.date } else { $null }
if (-not $iso) { Fail "the $Version heading's date '$($entry.date)' is not like 'December 9, 2026'" }

$releases = New-Object System.Collections.Generic.List[object]
if (Test-Path -LiteralPath $infoPath) {
  $existing = Read-UpdateInfo $infoPath
  if ($existing -is [string]) { Fail "the current $infoPath $existing; fix it by hand first" }
  foreach ($r in $existing) { if ($r.version -ne $Version) { $releases.Add($r) } }
}
$releases.Add(@{ version = $Version; date = $iso; en = $entry.body })
# Newest first: each version part zero-padded, so a plain string sort orders them (1.9 before 1.10).
$sorted = @($releases | Sort-Object -Property @{ Expression = { ($_.version.Split('.') | ForEach-Object { '{0:D12}' -f [long]$_ }) -join '.' } } -Descending)
$kept = @($sorted | Select-Object -First $MaxReleases)

$text = Format-UpdateInfo $kept
$scratch = "$infoPath.new"
New-Item -ItemType Directory -Force (Split-Path $infoPath) | Out-Null
[IO.File]::WriteAllText($scratch, $text, (New-Object System.Text.UTF8Encoding($false)))
$readBack = Read-UpdateInfo $scratch
if ($readBack -is [string]) {
  Remove-Item -LiteralPath $scratch
  Fail "the written file $readBack"
}
if ($readBack[0].version -ne $kept[0].version -or $readBack.Count -ne $kept.Count) {
  Remove-Item -LiteralPath $scratch
  Fail 'the written file does not read back as written'
}
Move-Item -LiteralPath $scratch -Destination $infoPath -Force
Write-Host "Wrote $infoPath`: $($kept.Count) releases, $($kept[0].version) ($($kept[0].date)) to $($kept[-1].version)."
exit 0
