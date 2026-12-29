<#
Resolves the ssh target of a remote build machine. Dot-source it, then:

  . "$PSScriptRoot\remote-hosts.ps1"
  $remote = Get-PatchyRemoteHost mac        # .ssh, plus .workTree for windows
  $hosts = Get-PatchyWindowsHosts           # every windows entry, in preference order
  $arm = Get-PatchyWindowsHosts windows-arm64   # the Windows ARM64 hosts, same shape
  $web = Get-PatchyWindowsHosts wasm        # the Windows hosts that build the web site
  $upload = Get-PatchyRemoteHost upload     # .ssh of the download server (release uploads)
  $arm = Get-PatchyRemoteHost linux-arm64   # .ssh of the host running the aarch64 Linux VM, .lima, .limactl

Machine names, users, and paths are developer-specific, so they live in
scripts\remote\hosts.local.json (gitignored; copy hosts.example.json) and never in the
public repository. A git worktree has no untracked files, so when the checkout running
the script has no hosts.local.json, the main checkout's copy is used.

The windows entry may be one object or an ordered list of them (first choice first);
remote-build.ps1 -Target windows uses the first one that is reachable and idle, and
Get-PatchyRemoteHost windows returns the first. windows-arm64 lists the Windows ARM64 hosts
the same way; it is a separate entry so an x64 build never lands on one. wasm lists the
Windows hosts that build the web release (remote-build.ps1 -Target wasm, release-wasm.ps1),
each also with a 'share': the UNC path of its work tree, which the site is copied back from.
linux-arm64 is the host (usually the mac) whose Lima VM builds the aarch64 Flatpak for
release-linux.ps1: 'lima' names the VM and 'limactl' is that host's limactl path.
linux-appimage-tests is optional: a second Linux host that runs the AppImage toolchain suites
for the release verification beside the linux host (scripts\release\appimage-suites.ps1):

  $second = Get-PatchyOptionalRemoteHost linux-appimage-tests   # $null when there is none
#>
# Where the machine list may be: beside this script, else in the main checkout.
function Get-PatchyHostsFiles {
  Join-Path $PSScriptRoot 'hosts.local.json'
  $commonDir = git -C $PSScriptRoot rev-parse --path-format=absolute --git-common-dir 2>$null
  if ($commonDir) { Join-Path (Split-Path $commonDir.Trim()) 'scripts\remote\hosts.local.json' }
}

function Get-PatchyHostsEntry {
  param(
    [Parameter(Mandatory = $true)][ValidateSet('mac', 'linux', 'linux-arm64', 'linux-appimage-tests', 'windows', 'windows-arm64', 'wasm', 'upload')][string]$Target,
    # A missing entry (or no hosts.local.json at all) returns $null instead of throwing.
    [switch]$Optional
  )

  $candidates = @(Get-PatchyHostsFiles)
  foreach ($path in $candidates) {
    if (-not (Test-Path $path)) { continue }
    # @() keeps a single object and a list alike; ConvertFrom-Json unrolls one-element arrays.
    $entries = @((Get-Content $path -Raw | ConvertFrom-Json).$Target)
    if ($entries.Count -eq 0 -or -not $entries[0]) {
      if ($Optional) { return $null }
      throw "$path has no '$Target' entry with an 'ssh' value (see scripts\remote\hosts.example.json)"
    }
    foreach ($entry in $entries) {
      if (-not $entry.ssh) {
        throw "$path has a '$Target' entry without an 'ssh' value (see scripts\remote\hosts.example.json)"
      }
      if (($Target -like 'windows*' -or $Target -eq 'wasm') -and -not $entry.workTree) {
        throw "$path '$Target' entry '$($entry.ssh)' needs a 'workTree' (see scripts\remote\hosts.example.json)"
      }
      if ($Target -eq 'linux-arm64' -and (-not $entry.lima -or -not $entry.limactl)) {
        throw "$path 'linux-arm64' entry '$($entry.ssh)' needs 'lima' (the VM name) and 'limactl' (its path on that host) (see scripts\remote\hosts.example.json)"
      }
      if ($Target -eq 'wasm' -and -not $entry.share) {
        throw "$path 'wasm' entry '$($entry.ssh)' needs a 'share' (see scripts\remote\hosts.example.json)"
      }
    }
    return , $entries
  }
  if ($Optional) { return $null }
  throw ("No hosts.local.json (looked in $($candidates -join ', ')). Copy " +
    'scripts\remote\hosts.example.json to hosts.local.json and fill in the machines this checkout can ssh into.')
}

# Why a new run may not use this machine, or $null when it may. hosts.local.json's optional
# "blockedHostsCommand" is a program and its arguments that prints one line per machine closed to
# new work: its ssh target, a tab, the reason. Enter-PatchyRemoteLock (remote-lock.ps1) asks here
# before every run. A command that cannot say (it is missing, it fails) closes every machine: a
# run nobody wanted is worse than one that waits for the check to be repaired.
function Get-PatchyHostBlock {
  param(
    [Parameter(Mandatory = $true)][string]$RemoteHost,
    [string[]]$Command = (Get-PatchyBlockedHostsCommand)   # given by the self-test
  )
  if (-not $Command) { return $null }
  $program = $Command[0]
  $arguments = @($Command | Select-Object -Skip 1)
  $ErrorActionPreference = 'Continue'   # Windows PowerShell 5.1 makes redirected stderr an error
  $global:LASTEXITCODE = -1
  try { $lines = @(& $program @arguments) } catch { $lines = @() }
  if ($LASTEXITCODE -ne 0) {
    return "the check for machines closed to new work failed (exit $LASTEXITCODE): $($Command -join ' ')"
  }
  foreach ($line in $lines) {
    $name, $reason = "$line" -split "`t", 2
    if ($name -eq $RemoteHost) { return "$RemoteHost takes no new work: $reason" }
  }
  return $null
}

function Get-PatchyBlockedHostsCommand {
  foreach ($path in Get-PatchyHostsFiles) {
    if (Test-Path $path) { return @((Get-Content $path -Raw | ConvertFrom-Json).blockedHostsCommand | Where-Object { $_ }) }
  }
}

function Get-PatchyRemoteHost {
  param([Parameter(Mandatory = $true)][ValidateSet('mac', 'linux', 'linux-arm64', 'windows', 'windows-arm64', 'wasm', 'upload')][string]$Target)
  return (Get-PatchyHostsEntry $Target)[0]
}

function Get-PatchyOptionalRemoteHost {
  param([Parameter(Mandatory = $true)][ValidateSet('linux-appimage-tests')][string]$Target)
  $entries = Get-PatchyHostsEntry $Target -Optional
  if ($entries) { return $entries[0] }
  return $null
}

function Get-PatchyWindowsHosts {
  param([ValidateSet('windows', 'windows-arm64', 'wasm')][string]$Target = 'windows')
  return , (Get-PatchyHostsEntry $Target)
}
