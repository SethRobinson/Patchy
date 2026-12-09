<#
.SYNOPSIS
Release-note helpers shared by the release scripts (dot-source this file).

Get-WhatsNew reads one version's "What's New" entry: README.md holds the newest release as
"### <version> - <date>", RELEASE-HISTORY.md the older ones as "## <version> - <date>"
(docs/release-process.md). publish-github-release.ps1 uses it for the GitHub release notes and
write-update-info.ps1 for packaging/update_info.json, the notes the app's update prompt shows
(docs/auto-update.md, "Release notes in the prompt").
#>

# The entry for $Version in the Markdown file at $Path, or $null when the file or the heading is
# missing. heading is the heading text without its hashes ("1.49 - December 8, 2026"), date the text
# after " - " (empty when the heading has none), body the Markdown under it up to the next heading or
# README's "[Older releases]" link, trimmed, with LF line endings.
function Get-WhatsNew([string]$Path, [string]$Version) {
  if (-not $Path -or -not (Test-Path -LiteralPath $Path)) { return $null }
  $lines = Get-Content -LiteralPath $Path -Encoding UTF8
  $start = -1
  for ($i = 0; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match ('^#{2,3} ' + [regex]::Escape($Version) + '(\s|$)')) { $start = $i; break }
  }
  if ($start -lt 0) { return $null }
  $body = New-Object System.Collections.Generic.List[string]
  for ($i = $start + 1; $i -lt $lines.Count; $i++) {
    if ($lines[$i] -match '^#{1,3} ' -or $lines[$i] -match '^\[Older releases\]') { break }
    $body.Add($lines[$i])
  }
  $heading = $lines[$start] -replace '^#{2,3} ', ''
  $date = ''
  if ($heading -match '^\S+\s+-\s+(.+)$') { $date = $Matches[1].Trim() }
  return @{ heading = $heading; date = $date; body = (($body -join "`n").Trim()) }
}

# "December 9, 2026" as "2026-12-09"; $null when it is not a date in that form.
function ConvertTo-IsoReleaseDate([string]$Text) {
  $parsed = [datetime]::MinValue
  $ok = [datetime]::TryParseExact($Text.Trim(), 'MMMM d, yyyy', [Globalization.CultureInfo]::InvariantCulture,
                                  [Globalization.DateTimeStyles]::None, [ref]$parsed)
  if (-not $ok) { return $null }
  return $parsed.ToString('yyyy-MM-dd', [Globalization.CultureInfo]::InvariantCulture)
}
