<#
Runs one command for scripts\run-throttled.bat so that it may use every core of the machine.
The batch file starts this script at below-normal priority with the command line in
PATCHY_RUN_ARGS; the exit code is the command's own.

Why it exists: Windows 11 gives a process without a visible console window (an ssh session, a
scheduled or agent job) a low default quality of service, and on a processor with fast and
efficiency cores it keeps the sustained work of such a process on the efficiency cores. The
priority class plays no part: a normal-priority process is treated the same way. Opting out
of execution-speed power throttling (SetProcessInformation, ProcessPowerThrottling) lifts
that and leaves the priority alone, so foreground programs still win.

The opt-out covers one process and children do not inherit it. So this script puts itself in
a job object, which every descendant joins (cmake > ninja > cl/link, test shards), and opts
out each process the job announces. The job limits nothing: no kill on close (mspdbsrv.exe
outlives a build), breakaway allowed.

If any of that fails (an older Windows), the command runs anyway. The Windows calls are
declared through reflection, not Add-Type, whose compiler run costs every command seconds.
No cmdlets either: a Windows PowerShell started below PowerShell 7 inherits its PSModulePath
and may not find its own modules.
#>
$line = [Environment]::GetEnvironmentVariable('PATCHY_RUN_ARGS')
[Environment]::SetEnvironmentVariable('PATCHY_RUN_ARGS', $null)
if ($null -eq $line -or $line.Trim() -eq '') {
  [Console]::Error.WriteLine('run-on-all-cores.ps1: run it through scripts\run-throttled.bat (PATCHY_RUN_ARGS is empty)')
  exit 2
}

function Get-Kernel32 {
  $name = [Reflection.AssemblyName]::new('PatchyAllCores')
  $type = [AppDomain]::CurrentDomain.DefineDynamicAssembly($name, 'Run').DefineDynamicModule('m').DefineType('Kernel32', 'Public,Class')
  $p = [IntPtr]; $u = [uint32]; $i = [int]; $b = [bool]
  $calls = @(
    @('GetCurrentProcess', $p, @()),
    @('OpenProcess', $p, @($u, $b, $u)),
    @('CloseHandle', $b, @($p)),
    @('SetProcessInformation', $b, @($p, $i, $p, $i)),
    @('CreateJobObjectW', $p, @($p, $p)),
    @('SetInformationJobObject', $b, @($p, $i, $p, $i)),
    @('AssignProcessToJobObject', $b, @($p, $p)),
    @('IsProcessInJob', $b, @($p, $p, $p)),
    @('CreateIoCompletionPort', $p, @($p, $p, $p, $u)),
    @('GetQueuedCompletionStatus', $b, @($p, $p, $p, $p, $u)))
  foreach ($c in $calls) {
    $method = $type.DefinePInvokeMethod($c[0], 'kernel32.dll', 'Public,Static,PinvokeImpl', 'Standard', $c[1], [Type[]]$c[2], 'Winapi', 'Unicode')
    $method.SetImplementationFlags('PreserveSig')
  }
  return $type.CreateType()
}

$zero = [IntPtr]::Zero
$job = $zero
$port = $zero
$watching = $false
try {
  $k = Get-Kernel32
  # One zeroed block of native memory: the throttling state at 0, results at 16 to 40, the
  # port association at 64, the job limits at 128 (144 bytes, 112 in a 32-bit process).
  $block = [Runtime.InteropServices.Marshal]::AllocHGlobal(512)
  [Runtime.InteropServices.Marshal]::Copy([byte[]]::new(512), 0, $block, 512)
  $messageAt = [IntPtr]::Add($block, 16); $keyAt = [IntPtr]::Add($block, 24); $valueAt = [IntPtr]::Add($block, 32); $insideAt = [IntPtr]::Add($block, 40)
  # PROCESS_POWER_THROTTLING_STATE: Version 1; ControlMask 1 names execution speed as ours to
  # decide; StateMask 0 decides: never throttle.
  [Runtime.InteropServices.Marshal]::WriteInt32($block, 0, 1)
  [Runtime.InteropServices.Marshal]::WriteInt32($block, 4, 1)
  if ($k::SetProcessInformation($k::GetCurrentProcess(), 4, $block, 12)) {
    $job = $k::CreateJobObjectW($zero, $zero)
    $port = $k::CreateIoCompletionPort([IntPtr]::new(-1), $zero, $zero, 1)
    if ($job -ne $zero -and $port -ne $zero) {
      $association = [IntPtr]::Add($block, 64)
      [Runtime.InteropServices.Marshal]::WriteIntPtr($association, 0, $job)
      [Runtime.InteropServices.Marshal]::WriteIntPtr($association, [IntPtr]::Size, $port)
      $limits = [IntPtr]::Add($block, 128)
      [Runtime.InteropServices.Marshal]::WriteInt32($limits, 16, 0x800)  # breakaway allowed
      $limitsSize = if ([IntPtr]::Size -eq 8) { 144 } else { 112 }
      $watching = $k::SetInformationJobObject($job, 9, $limits, $limitsSize) -and
        $k::SetInformationJobObject($job, 7, $association, 2 * [IntPtr]::Size) -and
        $k::AssignProcessToJobObject($job, $k::GetCurrentProcess())
    }
  }
}
catch { $watching = $false }

# The program is the first word, quoted or not; the rest goes on unchanged as one string.
$line = $line.TrimStart()
if ($line[0] -eq '"') {
  $end = $line.IndexOf('"', 1)
  if ($end -lt 0) { $end = $line.Length }
  $program = $line.Substring(1, $end - 1)
  $end = [Math]::Min($end + 1, $line.Length)
}
else {
  $end = $line.IndexOfAny([char[]]" `t")
  if ($end -lt 0) { $end = $line.Length }
  $program = $line.Substring(0, $end)
}
$psi = [System.Diagnostics.ProcessStartInfo]::new($program, $line.Substring($end).Trim())
$psi.UseShellExecute = $false  # no redirection: it writes straight to this console or pipe
try { $child = [System.Diagnostics.Process]::Start($psi) }
catch {
  [Console]::Error.WriteLine("run-throttled: could not start '$program': $($_.Exception.InnerException.Message)")
  exit 9059  # what cmd's own start returns for a program it cannot find
}

# The job posts a message for every process that starts (6) or ends in it, so the wait ends
# with the command; the one-second timeout covers a lost message.
try {
  while ($watching -and -not $child.HasExited) {
    if (-not $k::GetQueuedCompletionStatus($port, $messageAt, $keyAt, $valueAt, 1000)) { continue }
    if ([Runtime.InteropServices.Marshal]::ReadInt32($messageAt) -ne 6) { continue }
    $process = $k::OpenProcess(0x1200, $false, [uint32][Runtime.InteropServices.Marshal]::ReadIntPtr($valueAt).ToInt64())
    if ($process -eq $zero) { continue }  # already gone
    # A process id can belong to a stranger by now: only members of the job are touched.
    if ($k::IsProcessInJob($process, $job, $insideAt) -and [Runtime.InteropServices.Marshal]::ReadInt32($insideAt)) {
      $null = $k::SetProcessInformation($process, 4, $block, 12)
    }
    $null = $k::CloseHandle($process)
  }
}
catch { }
$child.WaitForExit()
exit $child.ExitCode  # not Environment.Exit, which stalls for two seconds here