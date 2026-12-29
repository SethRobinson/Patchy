<#
.SYNOPSIS
Self-test for the check that keeps remote runs off a machine closed to new work
(Get-PatchyHostBlock in remote-hosts.ps1, asked by Enter-PatchyRemoteLock). No host is
contacted: stand-in commands print the list and the lock's ssh call is replaced by a counter.
Exit 0 when all cases pass. Run it under Windows PowerShell 5.1 and pwsh 7 after any change.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\remote\host-block.test.ps1
#>
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'remote-lock.ps1')
$failures = New-Object System.Collections.Generic.List[string]
function Check([bool]$ok, [string]$what) {
  if ($ok) { "  ok    $what" } else { "  FAIL  $what"; $script:failures.Add($what) }
}
function Say([string]$code) { return @('powershell', '-NoProfile', '-Command', $code) }

$lists = Say "'host-a' + [char]9 + 'marked by its owner'; 'user@host-b.local' + [char]9 + 'marked too'; exit 0"
$empty = Say 'exit 0'
$fails = Say "'host-z' + [char]9 + 'half a list'; exit 3"

'the list'
Check ((Get-PatchyHostBlock 'host-a' -Command $lists) -like 'host-a takes no new work: marked by its owner*') 'a listed machine is closed'
Check ((Get-PatchyHostBlock 'user@host-b.local' -Command $lists) -like '*marked too*') 'a user@host target is matched whole'
Check ($null -eq (Get-PatchyHostBlock 'host' -Command $lists)) 'part of a name does not match'
Check ($null -eq (Get-PatchyHostBlock 'host-a' -Command $empty)) 'an empty list closes nothing'
Check ($null -eq (Get-PatchyHostBlock 'host-a' -Command @())) 'no command configured closes nothing'
Check ((Get-PatchyHostBlock 'host-a' -Command $fails) -like '*failed (exit 3)*') 'a failed check closes every machine'
Check ((Get-PatchyHostBlock 'host-a' -Command @('patchy-no-such-program')) -like '*failed*') 'a missing program closes every machine'

'the lock'
$script:calls = 0
function Invoke-PatchyLockCommand { $script:calls++; return 'patchy-lock-acquired' }
function Get-PatchyBlockedHostsCommand { return $lists }
Check ((Enter-PatchyRemoteLock 'host-a' $true 'C:/x/remote-build.lock' 'me') -like '*takes no new work*') 'a closed machine gets no lock'
Check ((Enter-PatchyRemoteLock 'host-a' $true 'C:/x/remote-build.lock' 'me' -BreakLock) -like '*takes no new work*') '-BreakLock does not open it'
Check ($script:calls -eq 0) 'a closed machine is never contacted'
Check ($null -eq (Enter-PatchyRemoteLock 'host-c' $true 'C:/x/remote-build.lock' 'me')) 'an open machine is locked as before'
Check ($script:calls -eq 1) 'with one call'

if ($failures.Count) { "$($failures.Count) case(s) failed"; exit 1 }
'all cases passed'
exit 0
