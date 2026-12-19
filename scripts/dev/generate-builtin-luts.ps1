<#
.SYNOPSIS
Regenerates packaging\luts\*.cube, the built-in Color Lookup tables, from their formulas.

.DESCRIPTION
Builds the patchy_write_builtin_luts tool in an already configured build folder (default
build\opt-dev) and runs it on packaging\luts. The formulas live in
src\core\builtin_color_lookups.cpp; docs\builtin-luts.md lists them. The core test
builtin_color_lookup_files_match_their_formulas fails until the committed files match the
formulas byte for byte, so rerun this after a deliberate formula change and commit both.
A file name is a persisted id: never rename or remove a shipped table.

.EXAMPLE
pwsh -File scripts\dev\generate-builtin-luts.ps1
pwsh -File scripts\dev\generate-builtin-luts.ps1 -BuildDir build\opt-dev -Jobs 20
#>
param(
  [string]$BuildDir = 'build\opt-dev',
  [int]$Jobs = 20
)
$ErrorActionPreference = 'Stop'
$repo = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
if (-not (Test-Path (Join-Path $repo 'CMakeLists.txt'))) {
  throw "Not the repository root: $repo"
}
$build = Join-Path $repo $BuildDir
if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
  throw "Configure $build first (cmake --preset opt-dev)."
}
Push-Location $repo
try {
  cmd /s /c "scripts\vs-env.bat -arch=x64 -host_arch=x64 >nul && scripts\run-throttled.bat cmake --build `"$build`" --target patchy_write_builtin_luts -j $Jobs"
  if ($LASTEXITCODE -ne 0) {
    throw "Building patchy_write_builtin_luts failed (exit $LASTEXITCODE)."
  }
  $tool = Get-ChildItem -Path $build -Filter 'patchy_write_builtin_luts*' -File |
    Where-Object { $_.Extension -in '.exe', '' } | Select-Object -First 1
  if ($null -eq $tool) {
    throw "patchy_write_builtin_luts was not found in $build."
  }
  & $tool.FullName (Join-Path $repo 'packaging\luts')
  if ($LASTEXITCODE -ne 0) {
    throw "patchy_write_builtin_luts failed (exit $LASTEXITCODE)."
  }
} finally {
  Pop-Location
}
