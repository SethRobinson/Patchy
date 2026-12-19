# Verifies the BUILT Windows packages without installing anything: unpacks the installer
# and the portable zip, runs the installer wizard in its self-closing smoke mode, checks
# that the unpacked tree is self-contained, and runs packaging\package-selftest.js on the
# unpacked patchy.exe. build-release.bat runs it after signing; it also runs standalone,
# for example from a matching release checkout against the downloaded files:
#
#   powershell -NoProfile -ExecutionPolicy Bypass -File scripts\release\verify-windows-package.ps1 [-Arch arm64]
#
# Windows PowerShell 5.1 compatible (the installer's own host). Needs an interactive
# desktop session for the wizard step (-NoDesktop skips it, for an ssh session) and dumpbin
# for the DLL step (found on PATH, or through scripts\vs-env.bat). An ARM64 package checked
# on an x64 PC skips the two steps that run its executables; verify-remote.ps1 -Target
# windows-arm64 runs this script with -RequireRun on the ARM64 host. See
# docs/release-process.md, "Release safety checks".
[CmdletBinding()]
param(
    [string]$Installer,
    [string]$Zip,
    # Expected version; defaults to the installer payload's PatchyVersion.txt.
    [string]$Version,
    # Scratch folder, cleared up front. Only a folder this script created is ever cleared.
    [string]$WorkDir,
    # The package's processor architecture; picks the default file names and the PE
    # machine every shipped executable and DLL must have.
    [ValidateSet("x64", "arm64")]
    [string]$Arch = "x64",
    # The packaging build supplies the target Qt kit's SBOM folder. Standalone checks
    # can still validate the notice's identity against Qt6Qml.dll without the kit.
    [string]$QtSbomDir,
    # Skip the wizard step, which needs a desktop (an ssh session has none).
    [switch]$NoDesktop,
    # Fail, instead of skipping, when this PC cannot run the package's executables.
    [switch]$RequireRun
)

$ErrorActionPreference = "Stop"
$repo = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\.."))
$assetSuffix = $(if ($Arch -eq "arm64") { "Arm64" } else { "" })
if (-not $Installer) { $Installer = Join-Path $repo "build\package\PatchyWindows${assetSuffix}Installer.exe" }
if (-not $Zip) { $Zip = Join-Path $repo "build\package\PatchyWindows${assetSuffix}NoInstaller.zip" }
if (-not $WorkDir) { $WorkDir = Join-Path $repo $(if ($Arch -eq "arm64") { "build\package\verify-arm64" } else { "build\package\verify" }) }
$Installer = [IO.Path]::GetFullPath($Installer)
$Zip = [IO.Path]::GetFullPath($Zip)
$WorkDir = [IO.Path]::GetFullPath($WorkDir)
$marker = Join-Path $WorkDir ".patchy-package-verify"

$script:failures = @()
$script:skipped = @()
function Write-Step {
    param([bool]$Ok, [string]$Name, [string]$Detail = "")
    $line = $(if ($Ok) { "PASS" } else { "FAIL" }) + "  " + $Name
    if ($Detail) { $line += ": " + $Detail }
    Write-Host $line
    if (-not $Ok) { $script:failures += $Name }
}
function Write-Skip {
    param([string]$Name, [string]$Why)
    Write-Host ("SKIP  " + $Name + ": " + $Why)
    $script:skipped += $Name
}

# PE machine types (IMAGE_FILE_MACHINE_*).
$machineNames = @{ 0x014C = "x86"; 0x8664 = "x64"; 0xAA64 = "arm64" }

# The processor Windows runs on, from IsWow64Process2 (an emulated x64 PowerShell on an
# ARM64 PC still gets arm64; PROCESSOR_ARCHITECTURE would say AMD64).
function Get-NativeArchitecture {
    if (-not ("PatchyVerify.NativeMachine" -as [type])) {
        Add-Type -Namespace PatchyVerify -Name NativeMachine -MemberDefinition @"
[DllImport("kernel32.dll", SetLastError = true)]
public static extern bool IsWow64Process2(IntPtr process, out ushort processMachine, out ushort nativeMachine);
"@
    }
    [UInt16]$processMachine = 0
    [UInt16]$nativeMachine = 0
    if (-not [PatchyVerify.NativeMachine]::IsWow64Process2([Diagnostics.Process]::GetCurrentProcess().Handle,
            [ref]$processMachine, [ref]$nativeMachine)) {
        return ""
    }
    return [string]$machineNames[[int]$nativeMachine]
}

# The machine field of a PE image's COFF header, as a name ("" when it is not a PE image).
function Get-PeArchitecture {
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    try {
        $reader = New-Object IO.BinaryReader $stream
        if ($stream.Length -lt 64 -or $reader.ReadUInt16() -ne 0x5A4D) { return "" }
        $stream.Position = 0x3C
        $peOffset = $reader.ReadInt32()
        if ($peOffset -lt 0 -or $peOffset + 6 -gt $stream.Length) { return "" }
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) { return "" }
        $machine = [int]$reader.ReadUInt16()
        $sectionCount = [int]$reader.ReadUInt16()
        $stream.Position = $peOffset + 20
        $optionalSize = [int]$reader.ReadUInt16()
        $optionalHeader = $peOffset + 24
        $stream.Position = $optionalHeader
        # An x64 image with hybrid (CHPE) metadata in its PE32+ load config is ARM64X: Microsoft's
        # ARM64 runtime ships vcruntime140_1.dll that way, for ARM64EC and emulated x64 callers.
        if ($machine -eq 0x8664 -and $reader.ReadUInt16() -eq 0x20B -and $optionalSize -ge 200) {
            $stream.Position = $optionalHeader + 192
            $loadConfigRva = $reader.ReadUInt32()
            $loadConfigSize = $reader.ReadUInt32()
            if ($loadConfigRva -ne 0 -and $loadConfigSize -ge 0xD0) {
                for ($i = 0; $i -lt $sectionCount; $i++) {
                    $stream.Position = $optionalHeader + $optionalSize + 40 * $i + 8
                    $virtualSize = $reader.ReadUInt32()
                    $virtualAddress = $reader.ReadUInt32()
                    $rawSize = $reader.ReadUInt32()
                    $rawPointer = $reader.ReadUInt32()
                    if ($loadConfigRva -ge $virtualAddress -and $loadConfigRva -lt $virtualAddress + [Math]::Max($virtualSize, $rawSize)) {
                        $stream.Position = $rawPointer + ($loadConfigRva - $virtualAddress)
                        $structSize = $reader.ReadUInt32()
                        if ($structSize -ge 0xD0) {
                            $stream.Position = $rawPointer + ($loadConfigRva - $virtualAddress) + 0xC8
                            if ($reader.ReadUInt64() -ne 0) { return "arm64x" }
                        }
                        break
                    }
                }
            }
        }
        if ($machineNames.ContainsKey($machine)) { return $machineNames[$machine] }
        return ("0x{0:X4}" -f $machine)
    } finally {
        $stream.Dispose()
    }
}

$nativeArch = Get-NativeArchitecture
# x64 runs natively or emulated everywhere this script runs; arm64 only on an ARM64 PC.
$canRun = ($Arch -ne "arm64") -or ($nativeArch -eq "arm64")

function Get-Sha256 {
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    try {
        $sha = [Security.Cryptography.SHA256]::Create()
        return -join ($sha.ComputeHash($stream) | ForEach-Object { $_.ToString("x2") })
    } finally {
        $stream.Dispose()
    }
}

# Start-Process -PassThru loses the exit code under Windows PowerShell 5.1 when output is
# redirected, so processes are run through System.Diagnostics.Process with a deadline.
function Invoke-Bounded {
    param([string]$FilePath, [string]$Arguments, [int]$TimeoutSeconds, [string]$WorkingDirectory = $WorkDir)
    $info = New-Object System.Diagnostics.ProcessStartInfo
    $info.FileName = $FilePath
    $info.Arguments = $Arguments
    $info.WorkingDirectory = $WorkingDirectory
    $info.UseShellExecute = $false
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.CreateNoWindow = $true
    $process = [System.Diagnostics.Process]::Start($info)
    $stdout = $process.StandardOutput.ReadToEndAsync()
    $stderr = $process.StandardError.ReadToEndAsync()
    if (-not $process.WaitForExit($TimeoutSeconds * 1000)) {
        try { $process.Kill() } catch { }
        return [pscustomobject]@{ ExitCode = $null; TimedOut = $true; Output = "" }
    }
    $process.WaitForExit()
    return [pscustomobject]@{
        ExitCode = $process.ExitCode
        TimedOut = $false
        Output = ($stdout.Result + $stderr.Result).Trim()
    }
}

function Quote { param([string]$Value) return '"' + $Value + '"' }

foreach ($file in @($Installer, $Zip)) {
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) {
        Write-Host "FAIL  package file not found: $file"
        exit 1
    }
}

if (Test-Path -LiteralPath $WorkDir) {
    $existing = @(Get-ChildItem -LiteralPath $WorkDir -Force)
    if ($existing.Count -gt 0 -and -not (Test-Path -LiteralPath $marker -PathType Leaf)) {
        Write-Host "FAIL  refusing to clear a folder this script did not create: $WorkDir"
        exit 1
    }
    Remove-Item -LiteralPath $WorkDir -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $WorkDir | Out-Null
Set-Content -LiteralPath $marker -Value "Scratch folder of verify-windows-package.ps1; safe to delete." -Encoding ASCII

$payloadDir = Join-Path $WorkDir "payload"
$appParent = Join-Path $WorkDir "app"
$appDir = Join-Path $appParent "Patchy"
$selfTestDir = Join-Path $WorkDir "selftest"
$system32 = [Environment]::GetFolderPath([Environment+SpecialFolder]::System)
$powershellExe = Join-Path $system32 "WindowsPowerShell\v1.0\powershell.exe"
New-Item -ItemType Directory -Force -Path $payloadDir, $appParent, $selfTestDir | Out-Null

Write-Host "Verifying $Installer"
Write-Host "      and $Zip"

# 1. Unpack the installer with IExpress's extract-only switches. Nothing is launched.
$extract = Invoke-Bounded -FilePath $Installer -Arguments ("/Q /C /T:" + (Quote $payloadDir)) -TimeoutSeconds 180
$payloadFiles = @("InstallPatchy.exe", "InstallPatchy.ps1", "PatchyWindowsNoInstaller.zip", "Patchy.ico", "PatchyVersion.txt",
    "PatchyArchitecture.txt", "UninstallPatchy.exe")
$missingPayload = @($payloadFiles | Where-Object { -not (Test-Path -LiteralPath (Join-Path $payloadDir $_) -PathType Leaf) })
$payloadOk = (-not $extract.TimedOut) -and ($extract.ExitCode -eq 0) -and ($missingPayload.Count -eq 0)
Write-Step $payloadOk "installer payload unpacks" $(if ($extract.TimedOut) { "timed out" } elseif ($missingPayload.Count) { "missing " + ($missingPayload -join ", ") } elseif ($extract.ExitCode -ne 0) { "exit code " + $extract.ExitCode } else { "" })
if (-not $payloadOk) { exit 1 }

# 2. The installer carries exactly the portable zip, and the expected version.
$payloadZip = Join-Path $payloadDir "PatchyWindowsNoInstaller.zip"
$sameZip = (Get-Sha256 $payloadZip) -eq (Get-Sha256 $Zip)
Write-Step $sameZip "installer payload matches the portable zip"
$payloadVersion = (Get-Content -LiteralPath (Join-Path $payloadDir "PatchyVersion.txt") -Raw).Trim()
if (-not $Version) { $Version = $payloadVersion }
Write-Step ($payloadVersion -eq $Version) "installer version is $Version" $(if ($payloadVersion -ne $Version) { "payload says " + $payloadVersion } else { "" })
$payloadArch = (Get-Content -LiteralPath (Join-Path $payloadDir "PatchyArchitecture.txt") -Raw).Trim()
Write-Step ($payloadArch -eq $Arch) "installer payload is $Arch" $(if ($payloadArch -ne $Arch) { "payload says " + $payloadArch } else { "" })

# 3. The wizard builds and shows: the unpacked script with the launcher's own arguments
#    (packaging\windows\InstallPatchyLauncher.cs) plus -SmokeTest, which never installs.
if ($NoDesktop) {
    Write-Skip "installer wizard smoke test" "-NoDesktop (no desktop session)"
} else {
    $wizardArgs = "-NoLogo -NoProfile -ExecutionPolicy Bypass -STA -File " + (Quote (Join-Path $payloadDir "InstallPatchy.ps1")) +
        " -PayloadZip " + (Quote $payloadZip) + " -Version " + (Quote $payloadVersion) + " -SmokeTest"
    $wizard = Invoke-Bounded -FilePath $powershellExe -Arguments $wizardArgs -TimeoutSeconds 60 -WorkingDirectory $payloadDir
    $wizardOk = (-not $wizard.TimedOut) -and ($wizard.ExitCode -eq 0) -and ($wizard.Output -match "smoke test passed")
    Write-Step $wizardOk "installer wizard smoke test" $(if ($wizard.TimedOut) { "timed out (a dialog is probably waiting)" } elseif (-not $wizardOk) { "exit code " + $wizard.ExitCode + "; " + $wizard.Output } else { "" })
}

# 3a. The processor rule: an ARM64 payload refuses an x64 or x86 PC before installing
#     anything (InstallPatchy.ps1 -ArchitectureCheck tests the rule; nothing installs).
$archArgs = "-NoLogo -NoProfile -ExecutionPolicy Bypass -File " + (Quote (Join-Path $payloadDir "InstallPatchy.ps1")) +
    " -PayloadZip " + (Quote $payloadZip) + " -ArchitectureCheck"
$archCheck = Invoke-Bounded -FilePath $powershellExe -Arguments $archArgs -TimeoutSeconds 60 -WorkingDirectory $payloadDir
$archOk = (-not $archCheck.TimedOut) -and ($archCheck.ExitCode -eq 0) -and ($archCheck.Output -match "architecture check passed \(payload $Arch,")
Write-Step $archOk "installer processor rule" $(if ($archCheck.TimedOut) { "timed out" } elseif (-not $archOk) { "exit code " + $archCheck.ExitCode + "; " + $archCheck.Output } else { "" })

# 3b. The "Open with" registration and the .patchyscript type, written under a scratch key
#     so the real HKCU:\Software\Classes tree is never touched, then removed again.
$openWithRoot = "HKCU:\Software\PatchyVerify-" + [guid]::NewGuid().ToString("N")
try {
    $openWithArgs = "-NoLogo -NoProfile -ExecutionPolicy Bypass -File " + (Quote (Join-Path $payloadDir "InstallPatchy.ps1")) +
        " -PayloadZip " + (Quote $payloadZip) + " -OpenWithCheckRoot " + (Quote $openWithRoot)
    $openWith = Invoke-Bounded -FilePath $powershellExe -Arguments $openWithArgs -TimeoutSeconds 60 -WorkingDirectory $payloadDir
    $openWithProblem = ""
    if ($openWith.TimedOut) {
        $openWithProblem = "timed out"
    } elseif ($openWith.ExitCode -ne 0) {
        $openWithProblem = "exit code " + $openWith.ExitCode + "; " + $openWith.Output
    } else {
        $applicationKey = Join-Path $openWithRoot "Applications\patchy.exe"
        $friendlyName = (Get-ItemProperty -Path $applicationKey).FriendlyAppName
        $command = (Get-ItemProperty -Path (Join-Path $applicationKey "shell\open\command")).'(default)'
        $types = @((Get-Item -Path (Join-Path $applicationKey "SupportedTypes")).GetValueNames())
        if ($friendlyName -ne "Patchy Image Editor") {
            $openWithProblem = "FriendlyAppName is '$friendlyName'"
        } elseif ($command -notmatch '^"[^"]+\\patchy\.exe" "%1"$') {
            $openWithProblem = "command is $command"
        } elseif (($types -notcontains ".psd") -or ($types -notcontains ".png") -or ($types -contains ".pdf")) {
            $openWithProblem = "unexpected SupportedTypes: " + ($types -join " ")
        } else {
            # The ProgID in each extension's OpenWithProgids list is what reaches the
            # "Open with" submenu; the extension's own default value must stay unset.
            $progIdCommand = (Get-ItemProperty -Path (Join-Path $openWithRoot "Patchy.Image\shell\open\command")).'(default)'
            $psdKey = Get-Item -Path (Join-Path $openWithRoot ".psd")
            $psdProgIds = @((Get-Item -Path (Join-Path $openWithRoot ".psd\OpenWithProgids")).GetValueNames())
            if ($progIdCommand -ne $command) {
                $openWithProblem = "ProgID command is $progIdCommand"
            } elseif ($psdProgIds -notcontains "Patchy.Image") {
                $openWithProblem = ".psd OpenWithProgids lacks Patchy.Image"
            } elseif ($psdKey.ValueCount -ne 0) {
                $openWithProblem = ".psd key has values: " + ($psdKey.GetValueNames() -join " ")
            } elseif (Test-Path -LiteralPath (Join-Path $openWithRoot ".pdf")) {
                $openWithProblem = ".pdf is registered"
            } else {
                # .patchyscript is Patchy's own type (docs/scripting-packages.md): Patchy.Script
                # is its default, with its own name, icon and the same open command.
                $scriptProgIdKey = Join-Path $openWithRoot "Patchy.Script"
                $scriptKey = Get-Item -Path (Join-Path $openWithRoot ".patchyscript")
                $scriptProgIds = @((Get-Item -Path (Join-Path $openWithRoot ".patchyscript\OpenWithProgids")).GetValueNames())
                $scriptTypeName = (Get-Item -Path $scriptProgIdKey).GetValue("")
                $scriptFriendly = (Get-ItemProperty -Path $scriptProgIdKey).FriendlyTypeName
                $scriptIcon = (Get-Item -Path (Join-Path $scriptProgIdKey "DefaultIcon")).GetValue("")
                $scriptCommand = (Get-Item -Path (Join-Path $scriptProgIdKey "shell\open\command")).GetValue("")
                if ($scriptKey.GetValue("") -ne "Patchy.Script") {
                    $openWithProblem = ".patchyscript default is '" + $scriptKey.GetValue("") + "'"
                } elseif ($scriptProgIds -notcontains "Patchy.Script") {
                    $openWithProblem = ".patchyscript OpenWithProgids lacks Patchy.Script"
                } elseif ($scriptCommand -ne $command) {
                    $openWithProblem = "Patchy.Script command is $scriptCommand"
                } elseif (($scriptTypeName -ne "Patchy Script Package") -or ($scriptFriendly -ne "Patchy Script Package")) {
                    $openWithProblem = "Patchy.Script type name is '$scriptTypeName' / '$scriptFriendly'"
                } elseif ($scriptIcon -notmatch '^"[^"]+\\patchy\.exe",0$') {
                    $openWithProblem = "Patchy.Script icon is $scriptIcon"
                } elseif (@((Get-Item -Path (Join-Path $openWithRoot "Applications\patchy.exe\SupportedTypes")).GetValueNames()) -contains ".patchyscript") {
                    $openWithProblem = ".patchyscript is in SupportedTypes"
                }
            }
        }
    }
    Write-Step ($openWithProblem -eq "") "installer Open with registration" $openWithProblem
} finally {
    if (Test-Path -LiteralPath $openWithRoot) {
        Remove-Item -LiteralPath $openWithRoot -Recurse -Force
    }
}

# 3c. The install folder rules (new, empty, or an earlier install; never a drive root,
#     the Windows folder, or a folder of other files), checked inside a scratch folder.
$locationArgs = "-NoLogo -NoProfile -ExecutionPolicy Bypass -File " + (Quote (Join-Path $payloadDir "InstallPatchy.ps1")) +
    " -PayloadZip " + (Quote $payloadZip) + " -LocationCheckRoot " + (Quote (Join-Path $WorkDir "location-check"))
$location = Invoke-Bounded -FilePath $powershellExe -Arguments $locationArgs -TimeoutSeconds 60 -WorkingDirectory $payloadDir
$locationOk = (-not $location.TimedOut) -and ($location.ExitCode -eq 0) -and ($location.Output -match "location check passed")
Write-Step $locationOk "installer install-folder rules" $(if ($location.TimedOut) { "timed out" } elseif (-not $locationOk) { "exit code " + $location.ExitCode + "; " + $location.Output } else { "" })

# 3d. The one-click update helpers (docs/auto-update.md): the wait for the closing Patchy and
#     the locked-file check, against stand-in files inside a scratch folder. Nothing installs.
$updateArgs = "-NoLogo -NoProfile -ExecutionPolicy Bypass -File " + (Quote (Join-Path $payloadDir "InstallPatchy.ps1")) +
    " -PayloadZip " + (Quote $payloadZip) + " -UpdateCheckRoot " + (Quote (Join-Path $WorkDir "update-check"))
$update = Invoke-Bounded -FilePath $powershellExe -Arguments $updateArgs -TimeoutSeconds 90 -WorkingDirectory $payloadDir
$updateOk = (-not $update.TimedOut) -and ($update.ExitCode -eq 0) -and ($update.Output -match "update-mode check passed")
Write-Step $updateOk "installer update mode" $(if ($update.TimedOut) { "timed out" } elseif (-not $updateOk) { "exit code " + $update.ExitCode + "; " + $update.Output } else { "" })

# 3e. Every zip entry name uses forward slashes under the one Patchy/ folder. Windows tools
#     accept backslashes, so nothing below would notice them, but Linux tools (Ark, PeaZip)
#     keep them in the file names and unpack a flat folder (issue 651).
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zipArchive = [System.IO.Compression.ZipFile]::OpenRead($Zip)
try { $entryNames = @($zipArchive.Entries | ForEach-Object { $_.FullName }) } finally { $zipArchive.Dispose() }
$badEntries = @($entryNames | Where-Object { $_.Contains("\") -or -not $_.StartsWith("Patchy/") })
Write-Step ($badEntries.Count -eq 0) "zip entry names use forward slashes under Patchy/ ($($entryNames.Count) entries)" $(if ($badEntries.Count) { "$($badEntries.Count) bad, first: " + (($badEntries | Select-Object -First 3) -join "; ") } else { "" })

# 4. Unpack the zip and compare it with its own manifest, before anything runs in it.
Expand-Archive -LiteralPath $Zip -DestinationPath $appParent -Force
$manifestPath = Join-Path $appDir "PatchyInstallManifest.txt"
if (-not (Test-Path -LiteralPath $manifestPath -PathType Leaf)) {
    Write-Step $false "zip unpacks to Patchy\ with an install manifest"
    exit 1
}
$prefix = $appDir.TrimEnd("\") + "\"
$listed = @(Get-Content -LiteralPath $manifestPath | Where-Object { $_ -ne "" })
$actual = @(Get-ChildItem -LiteralPath $appDir -Recurse -File | ForEach-Object { $_.FullName.Substring($prefix.Length) })
$difference = @(Compare-Object -ReferenceObject $listed -DifferenceObject $actual)
Write-Step ($difference.Count -eq 0) "zip contents match the install manifest ($($actual.Count) files)" $(if ($difference.Count) { (($difference | Select-Object -First 5 | ForEach-Object { $_.SideIndicator + " " + $_.InputObject }) -join "; ") } else { "" })

# Check both architectures here, including ARM64 packages verified on an x64 PC.
try {
    $qml = [Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $appDir "Qt6Qml.dll"))
    $module = "qtdeclarative-{0}.{1}.{2}" -f $qml.FileMajorPart, $qml.FileMinorPart, $qml.FileBuildPart
    $notice = Join-Path $appDir "licenses\qt\$module.spdx"
    if (-not (Select-String -LiteralPath $notice -Pattern "^DocumentName: $([regex]::Escape($module))$" -Quiet)) {
        throw "No matching SPDX document name in $notice"
    }
    $noticeParams = @{ Directory = $appDir }
    if ($QtSbomDir) { $noticeParams.QtDeclarativeNotice = Join-Path $QtSbomDir "$module.spdx" }
    & (Join-Path $PSScriptRoot "verify-license-notices.ps1") @noticeParams
    Write-Step $true "package license texts and Qt QML notice"
} catch {
    Write-Step $false "package license texts and Qt QML notice" $_.Exception.Message
}

# 4b. Explorer must also have a friendly name for portable copies, which never run
#     the installer. Read the actual executable resource, not the source template.
$appVersion = [Diagnostics.FileVersionInfo]::GetVersionInfo((Join-Path $appDir "patchy.exe"))
$metadataOk = $appVersion.FileDescription -eq "Patchy Image Editor" -and
    $appVersion.ProductName -eq "Patchy" -and
    $appVersion.FileVersion -eq $Version -and
    $appVersion.ProductVersion -eq $Version -and
    $appVersion.OriginalFilename -eq "patchy.exe"
Write-Step $metadataOk "executable display name and version" $(if (-not $metadataOk) {
    "description='$($appVersion.FileDescription)', product='$($appVersion.ProductName)', file version='$($appVersion.FileVersion)', product version='$($appVersion.ProductVersion)', original name='$($appVersion.OriginalFilename)'"
} else { "" })

# 4c. Every shipped executable and DLL is built for the package's processor, except the two
#     legacy plug-in hosts: plug-ins are x86 and x64 code, so those hosts stay x86 and x64
#     in every package (docs/plugin-host.md).
$expectedMachine = @{ "patchy-8bf-host32.exe" = "x86"; "patchy-8bf-host64.exe" = "x64" }
$wrongMachine = @()
$peFiles = @(Get-ChildItem -LiteralPath $appDir -Recurse -File | Where-Object { $_.Extension -in ".exe", ".dll" })
foreach ($file in $peFiles) {
    $want = $(if ($expectedMachine.ContainsKey($file.Name.ToLowerInvariant())) { $expectedMachine[$file.Name.ToLowerInvariant()] } else { $Arch })
    $have = Get-PeArchitecture $file.FullName
    # An ARM64X image runs natively for both x64 and ARM64 callers.
    if ($have -eq "arm64x" -and $want -ne "x86") { continue }
    if ($have -ne $want) { $wrongMachine += ($file.FullName.Substring($prefix.Length) + " is " + $have + ", not " + $want) }
}
Write-Step ($wrongMachine.Count -eq 0) "binaries are $Arch ($($peFiles.Count) files; plug-in hosts x86 and x64)" (($wrongMachine | Select-Object -First 6) -join "; ")

# 5. The tree is self-contained. Every import of every executable and DLL must be in the
#    tree or be part of Windows. Redistributables found only in System32 do not count: the
#    dev box has them, a clean machine does not.
$dumpbin = (Get-Command dumpbin.exe -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if (-not $dumpbin) {
    $vsEnv = Join-Path $repo "scripts\vs-env.bat"
    if (Test-Path -LiteralPath $vsEnv -PathType Leaf) {
        # dumpbin reads any architecture's images; take the tools native to this PC (an ARM64
        # build host may have no x64-hosted ones).
        $toolArch = $(if ($nativeArch -eq "arm64") { "arm64" } else { "x64" })
        $found = & cmd.exe /s /c ('"' + $vsEnv + '" -arch=' + $toolArch + ' -host_arch=' + $toolArch + ' >nul 2>&1 && where dumpbin.exe') 2>$null
        $dumpbin = @($found | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) })[0]
    }
}
if (-not $dumpbin) {
    Write-Step $false "package is self-contained" "dumpbin.exe was not found (run from a Visual Studio build environment)"
} else {
    $inTree = @{}
    Get-ChildItem -LiteralPath $appDir -Recurse -File | ForEach-Object { $inTree[$_.Name.ToLowerInvariant()] = $true }
    $redistributable = '^(qt6|msvcp|vcruntime|concrt|vccorlib|vcomp|mfc|atl)'
    $systemDirs = @($system32, (Join-Path $env:WINDIR "SysWOW64"))
    $unresolved = @()
    $binaries = @(Get-ChildItem -LiteralPath $appDir -Recurse -File | Where-Object { $_.Extension -in ".exe", ".dll" })
    foreach ($binary in $binaries) {
        $lines = & $dumpbin /nologo /dependents $binary.FullName 2>$null
        foreach ($line in $lines) {
            if ($line -notmatch '^\s+(\S+\.(dll|drv|exe))\s*$') { continue }
            $import = $Matches[1].ToLowerInvariant()
            if ($inTree.ContainsKey($import)) { continue }
            if ($import -match '^(api-ms-|ext-ms-)') { continue }
            $inWindows = @($systemDirs | Where-Object { Test-Path -LiteralPath (Join-Path $_ $import) -PathType Leaf }).Count -gt 0
            if ($inWindows -and $import -notmatch $redistributable) { continue }
            $unresolved += ($binary.FullName.Substring($prefix.Length) + " -> " + $import)
        }
    }
    Write-Step ($unresolved.Count -eq 0) "package is self-contained ($($binaries.Count) binaries)" (($unresolved | Select-Object -First 8) -join "; ")
}

# 6. The unpacked application runs the support-file self-test with nothing but Windows on
#    PATH, its own settings folder, and a bounded wait (a missing-plugin message box has
#    no console to print to).
$selfTestScript = Join-Path $repo "packaging\package-selftest.js"
$selfTestOutput = Join-Path $selfTestDir "output.txt"
$fixturePlugins = Join-Path $repo "local-test-fixtures\photoshop-plugins\filter-foundry"
if (-not $canRun) {
    $why = "this PC is " + $(if ($nativeArch) { $nativeArch } else { "of unknown architecture" }) + "; run on an ARM64 PC (verify-remote.ps1 -Target windows-arm64)"
    if ($RequireRun) {
        Write-Step $false "unpacked patchy.exe passes the package self-test" $why
        Write-Step $false "unpacked patchy-mcp.exe --check" $why
    } else {
        Write-Skip "unpacked patchy.exe passes the package self-test" $why
        Write-Skip "unpacked patchy-mcp.exe --check" $why
    }
}
$savedEnv = @{}
foreach ($name in "PATH", "PATCHY_SETTINGS_DIR", "PATCHY_NO_SOUND", "PATCHY_DOWNLOADED_MODELS_DIR", "QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES") {
    $savedEnv[$name] = [Environment]::GetEnvironmentVariable($name, "Process")
}
if ($canRun) { try {
    $env:PATH = $system32 + ";" + $env:WINDIR
    $env:PATCHY_SETTINGS_DIR = Join-Path $selfTestDir "settings"
    $env:PATCHY_NO_SOUND = "1"
    $env:QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES = "1"
    New-Item -ItemType Directory -Force -Path $env:PATCHY_SETTINGS_DIR | Out-Null
    $appArgs = "--headless --run-script " + (Quote $selfTestScript) + " --script-output " + (Quote $selfTestOutput) +
        " --script-arg " + (Quote ("work=" + (Join-Path $selfTestDir "work"))) + " --script-arg " + (Quote ("version=" + $Version))
    if (Test-Path -LiteralPath $fixturePlugins -PathType Container) {
        $appArgs += " --script-arg " + (Quote ("plugins=" + $fixturePlugins))
    }
    if ($Arch -eq "arm64") {
        # Qt 6.8.3 has no PDF module for ARM64: PDF is written, never opened.
        $appArgs += " --script-arg pdfopen=0"
    }
    $run = Invoke-Bounded -FilePath (Join-Path $appDir "patchy.exe") -Arguments $appArgs -TimeoutSeconds 240 -WorkingDirectory $appDir
    $outputLines = @()
    if (Test-Path -LiteralPath $selfTestOutput -PathType Leaf) {
        $outputLines = @(Get-Content -LiteralPath $selfTestOutput | Where-Object { $_ -ne "" })
    }
    $last = $(if ($outputLines.Count) { $outputLines[-1] } else { "(no output file)" })
    $selfTestOk = (-not $run.TimedOut) -and ($run.ExitCode -eq 0) -and ($last -eq "[done]")
    $problem = ""
    if ($run.TimedOut) {
        $problem = "timed out"
    } elseif (-not $selfTestOk) {
        $problem = "exit code " + $run.ExitCode + "; " + (($outputLines | Select-Object -Last 3) -join " | ")
    }
    Write-Step $selfTestOk "unpacked patchy.exe passes the package self-test" $problem

    # 6b. The downloadable text recognition engine (docs/ocr-engines.md, "PP-OCR"): listed as
    #     a download while its models folder is empty, then reading drawn text from this
    #     machine's staged models (.deps\ai-models, scripts\setup-ai-deps.ps1).
    #     PATCHY_DOWNLOADED_MODELS_DIR keeps the runs out of the user's own models folder;
    #     nothing is downloaded.
    $ocrScript = Join-Path $repo "packaging\ocr-models-check.js"
    $stagedModels = Join-Path $repo ".deps\ai-models"
    foreach ($ocrMode in "absent", "present") {
        $ocrStep = "unpacked patchy.exe: text recognition engine, models $ocrMode"
        $ocrModels = Join-Path $selfTestDir "no-models"
        $ocrArgs = "--headless --run-script " + (Quote $ocrScript) + " --script-output " + (Quote (Join-Path $selfTestDir "ocr-$ocrMode.txt"))
        if ($ocrMode -eq "absent") {
            New-Item -ItemType Directory -Force -Path $ocrModels | Out-Null
            $ocrArgs += " --script-arg models=absent"
        } else {
            $ocrModels = $stagedModels
            if (-not (Test-Path -LiteralPath (Join-Path $stagedModels "ppocr_v6_small_det.onnx") -PathType Leaf)) {
                Write-Skip $ocrStep "no staged models in $stagedModels (scripts\setup-ai-deps.ps1)"
                continue
            }
        }
        $env:PATCHY_DOWNLOADED_MODELS_DIR = $ocrModels
        $ocrRun = Invoke-Bounded -FilePath (Join-Path $appDir "patchy.exe") -Arguments $ocrArgs -TimeoutSeconds 240 -WorkingDirectory $appDir
        $ocrLines = @()
        if (Test-Path -LiteralPath (Join-Path $selfTestDir "ocr-$ocrMode.txt") -PathType Leaf) {
            $ocrLines = @(Get-Content -LiteralPath (Join-Path $selfTestDir "ocr-$ocrMode.txt") | Where-Object { $_ -ne "" })
        }
        $ocrLast = $(if ($ocrLines.Count) { $ocrLines[-1] } else { "(no output file)" })
        $ocrOk = (-not $ocrRun.TimedOut) -and ($ocrRun.ExitCode -eq 0) -and ($ocrLast -eq "[done]")
        $ocrProblem = ""
        if ($ocrRun.TimedOut) {
            $ocrProblem = "timed out"
        } elseif (-not $ocrOk) {
            $ocrProblem = "exit code " + $ocrRun.ExitCode + "; " + (($ocrLines | Select-Object -Last 3) -join " | ")
        }
        Write-Step $ocrOk $ocrStep $ocrProblem
    }

    # 7. The connector's own package check, from the unpacked tree.
    $connector = Invoke-Bounded -FilePath (Join-Path $appDir "patchy-mcp.exe") -Arguments "--check" -TimeoutSeconds 120 -WorkingDirectory $appDir
    Write-Step ((-not $connector.TimedOut) -and ($connector.ExitCode -eq 0)) "unpacked patchy-mcp.exe --check" $(if ($connector.TimedOut) { "timed out" } elseif ($connector.ExitCode -ne 0) { "exit code " + $connector.ExitCode } else { "" })
} finally {
    foreach ($name in $savedEnv.Keys) { [Environment]::SetEnvironmentVariable($name, $savedEnv[$name], "Process") }
} }

if ($script:failures.Count -gt 0) {
    Write-Host ""
    Write-Host "Windows package verification FAILED: $($script:failures -join '; ')"
    exit 1
}
Write-Host ""
if ($script:skipped.Count -gt 0) {
    Write-Host "Windows $Arch package verification passed with $($script:skipped.Count) step(s) skipped: $($script:skipped -join '; ')"
} else {
    Write-Host "Windows $Arch package verification passed."
}
exit 0
