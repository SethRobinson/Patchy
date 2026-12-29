<#
.SYNOPSIS
Self-test for run-throttled.bat and the scripts behind it: exit codes, arguments, stdin, batch files, the build
lock, the priority, and that the command and its children are opted out of execution-speed power throttling.
Compiles a small helper under %TEMP%\patchy-rt-<random>. Exit 0 when all cases pass. Takes about 20 seconds.

.EXAMPLE
powershell -NoProfile -ExecutionPolicy Bypass -File scripts\dev\run-throttled.test.ps1
#>
param([string]$Wrapper = (Join-Path $PSScriptRoot '..\run-throttled.bat'))
$ErrorActionPreference = 'Stop'
$wrapperPath = (Resolve-Path -LiteralPath $Wrapper).Path
$root = Join-Path ([IO.Path]::GetTempPath()) ('patchy-rt-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
$dir = Join-Path $root 'with space'
New-Item -ItemType Directory -Force $dir | Out-Null
$failures = New-Object System.Collections.Generic.List[string]
function Check([bool]$ok, [string]$what) {
  if ($ok) { Write-Host "  ok    $what" } else { Write-Host "  FAIL  $what"; $script:failures.Add($what) }
}

$source = @"
using System;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Threading;
static class Helper {
  [StructLayout(LayoutKind.Sequential)] struct Throttling { public uint Version, ControlMask, StateMask; }
  [DllImport("kernel32")] static extern bool GetProcessInformation(IntPtr process, int kind, ref Throttling info, int size);
  static string State() {
    Throttling t = new Throttling();
    for (int i = 0; i < 60; i++) {
      t.Version = 1; GetProcessInformation(Process.GetCurrentProcess().Handle, 4, ref t, 12);
      if (t.ControlMask != 0) break;
      Thread.Sleep(50);
    }
    return Process.GetCurrentProcess().PriorityClass + " " + t.ControlMask + "/" + t.StateMask;
  }
  static int Main(string[] a) {
    if (a.Length == 0) return 0;
    if (a[0] == "exit") return int.Parse(a[1]);
    if (a[0] == "args") { for (int i = 1; i < a.Length; i++) Console.WriteLine("<" + a[i] + ">"); return 0; }
    if (a[0] == "stdin") { Console.Write("[" + Console.In.ReadToEnd().Trim() + "]"); return 0; }
    if (a[0] == "env") { Console.Write("[" + Environment.GetEnvironmentVariable("PATCHY_RUN_ARGS") + Environment.GetEnvironmentVariable("PATCHY_THROTTLED_ARGS") + Environment.GetEnvironmentVariable("PATCHY_BUILD_LOCK_HELD") + "]"); return 0; }
    if (a[0] == "state") {
      int depth = int.Parse(a[1]); Console.WriteLine(State());
      if (depth == 0) return 0;
      ProcessStartInfo p = new ProcessStartInfo(Process.GetCurrentProcess().MainModule.FileName, "state " + (depth - 1));
      p.UseShellExecute = false; using (Process c = Process.Start(p)) { c.WaitForExit(); return c.ExitCode; }
    }
    return 99;
  }
}
"@
$helper = Join-Path $dir 'helper.exe'
$options = New-Object System.CodeDom.Compiler.CompilerParameters
$options.GenerateExecutable = $true; $options.OutputAssembly = $helper
$options.ReferencedAssemblies.Add('System.dll') | Out-Null
$built = (New-Object Microsoft.CSharp.CSharpCodeProvider).CompileAssemblyFromSource($options, $source)
if ($built.Errors.HasErrors) { throw "helper: $($built.Errors[0])" }

# The command goes through a batch file, so cmd reads it exactly as it is written here.
function Run([string]$Command, [string]$Stdin = '') {
  $caller = Join-Path $root 'caller.cmd'
  [IO.File]::WriteAllText($caller, "@echo off`r`ncd /d `"$dir`"`r`ncall `"$wrapperPath`" $Command`r`nexit /b %ERRORLEVEL%`r`n")
  $psi = New-Object System.Diagnostics.ProcessStartInfo 'cmd.exe', "/d /c `"$caller`""
  $psi.UseShellExecute = $false; $psi.CreateNoWindow = $true
  $psi.RedirectStandardOutput = $true; $psi.RedirectStandardError = $true; $psi.RedirectStandardInput = $true
  $psi.EnvironmentVariables['PATH'] = "$dir;" + $psi.EnvironmentVariables['PATH']
  $p = [System.Diagnostics.Process]::Start($psi)
  $err = $p.StandardError.ReadToEndAsync()
  $p.StandardInput.Write($Stdin); $p.StandardInput.Close()
  $out = $p.StandardOutput.ReadToEnd()
  if (-not $p.WaitForExit(30000)) { $p.Kill(); throw "timed out: $Command" }
  return @{ code = $p.ExitCode; out = $out.Trim(); err = $err.Result.Trim() }
}

try {
  Write-Host "wrapper: $wrapperPath"
  foreach ($code in 0, 1, 3, 259, -1, -1073741819) {
    $r = Run "`"$helper`" exit $code"
    Check ($r.code -eq $code) "exit code $code (got $($r.code))"
  }
  Check ((Run '.\helper.exe exit 7').code -eq 7) 'a relative program path'
  Check ((Run 'helper exit 8').code -eq 8) 'a bare name found on PATH'
  Check ((Run '').code -eq 2) 'no command: usage, exit 2'
  $r = Run 'patchy-no-such-program a'
  Check ($r.code -ne 0 -and $r.err -match 'could not start') "a program that does not exist is an error, not a dialog (got $($r.code))"

  $r = Run '.\helper.exe args plain "two words" "a&b|c" "" "tail\\" x=1 "say \"hi\"" --flag="q r"'
  $want = "<plain>`r`n<two words>`r`n<a&b|c>`r`n<>`r`n<tail\>`r`n<x=1>`r`n<say `"hi`">`r`n<--flag=q r>"
  Check ($r.out -eq $want) "arguments arrive unchanged$(if ($r.out -ne $want) { ": $($r.out)" })"
  Check ((Run '.\helper.exe stdin' "one`r`ntwo").out -eq "[one`r`ntwo]") 'stdin reaches the command'
  Check ((Run '.\helper.exe env').out -eq '[]') "the wrapper's own variables stay out of the command's environment"

  [IO.File]::WriteAllText((Join-Path $dir 'fails.bat'), "@echo off`r`necho [%~1][%~2]`r`nexit /b 5`r`n")
  $r = Run 'fails.bat one "two words"'
  Check ($r.code -eq 5 -and $r.out -eq '[one][two words]') "a batch file: arguments and exit code (got $($r.code) $($r.out))"
  $r = Run "`"$dir\fails.bat`" one `"two words`""
  Check ($r.code -eq 5 -and $r.out -eq '[one][two words]') "a batch file in a folder with a space (got $($r.code) $($r.out))"

  $states = @((Run '.\helper.exe state 2').out -split "`r`n")
  Check ($states.Count -eq 3 -and -not ($states -notmatch '^BelowNormal ').Count) "below-normal priority down to a grandchild ($($states -join ', '))"
  Check ($states.Count -eq 3 -and -not ($states -notmatch ' 1/0$').Count) "power throttling opted out down to a grandchild ($($states -join ', '))"

  # The build lock. A real build on this machine holds it: then only the refusal can be checked.
  $r = Run '.\helper.exe exit 6 --build'
  if ($r.code -eq 3) { Write-Host '  skip  a build is running here: exit 3 is all the lock can show' }
  else {
    Check ($r.code -eq 6) "a --build command returns its own code (got $($r.code))"
    $states = (Run '.\helper.exe state 1 --build').out
    Check ($states -match '^BelowNormal 1/0\s+BelowNormal 1/0$') "a --build command is opted out too ($($states -replace '\s+', ' '))"
    $mutex = New-Object System.Threading.Mutex($false, 'Global\PatchyLocalBuild')
    if ($mutex.WaitOne(0)) {
      try { $r = Run '.\helper.exe exit 0 --build' } finally { $mutex.ReleaseMutex() }
      Check ($r.code -eq 3 -and $r.err -match 'build lock') "a second build is refused with exit 3 (got $($r.code))"
    }
    $mutex.Dispose()
  }
}
finally {
  if ((Split-Path $root -Leaf) -match '^patchy-rt-[0-9a-f]{8}$') { Remove-Item -LiteralPath (Join-Path ([IO.Path]::GetTempPath()) (Split-Path $root -Leaf)) -Recurse -Force -ErrorAction SilentlyContinue }
}
if ($failures.Count) { Write-Host "$($failures.Count) failed"; exit 1 }
Write-Host 'all cases passed'
