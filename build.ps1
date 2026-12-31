# Build TCRepoBranch.wdx (32-bit) and TCRepoBranch.wdx64 (64-bit) plus the probe,
# then pack a TC-installable zip into dist\.
#
# Requires: CMake + Visual Studio 2019 (or newer) with the C++ workload.

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
$dist = Join-Path $root 'dist'

$targets = @(
    @{ Dir = 'build32'; Arch = 'Win32'; Suffix = '.wdx';   SubDir = 'Release' },
    @{ Dir = 'build64'; Arch = 'x64';   Suffix = '.wdx64'; SubDir = 'Release' }
)

if (Test-Path -LiteralPath $dist) { Remove-Item -LiteralPath $dist -Recurse -Force }
New-Item -ItemType Directory -Path $dist | Out-Null

foreach ($t in $targets) {
    $buildDir = Join-Path $root $t.Dir
    Write-Host "== configure $($t.Arch) -> $buildDir"
    cmake -S $root -B $buildDir -G 'Visual Studio 16 2019' -A $t.Arch `
        "-DPLUGIN_SUFFIX=$($t.Suffix)" -DBUILD_PROBE=ON
    if ($LASTEXITCODE -ne 0) { throw "cmake configure failed for $($t.Arch)" }

    Write-Host "== build $($t.Arch)"
    cmake --build $buildDir --config Release
    if ($LASTEXITCODE -ne 0) { throw "cmake build failed for $($t.Arch)" }

    $dll = Join-Path $buildDir "Release\TCRepoBranch$($t.Suffix)"
    if (-not (Test-Path -LiteralPath $dll)) { throw "missing output: $dll" }
    Copy-Item -LiteralPath $dll -Destination $dist
}

$probe = Join-Path $root 'build64\Release\wdxprobe.exe'
if (Test-Path -LiteralPath $probe) { Copy-Item -LiteralPath $probe -Destination $dist }

Copy-Item -LiteralPath (Join-Path $root 'pluginst.inf') -Destination $dist
Copy-Item -LiteralPath (Join-Path $root 'README.md') -Destination $dist

$zip = Join-Path $root 'dist\TCRepoBranch.zip'
Compress-Archive -Path (Join-Path $dist '*') -DestinationPath $zip -Force

Write-Host ''
Write-Host "done:"
Get-ChildItem -LiteralPath $dist | Select-Object Name, Length
Write-Host "package: $zip"
