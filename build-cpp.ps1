param(
    [string]$QtDirectory = $env:QT_DIR
)

$ErrorActionPreference = 'Stop'

if ([String]::IsNullOrWhiteSpace($QtDirectory)) {
    throw "Provide the Qt 6.12.1 MSVC x64 directory with -QtDirectory or set QT_DIR."
}

$root = $PSScriptRoot
$qt = [System.IO.Path]::GetFullPath($QtDirectory)
$qtDeploy = Join-Path $qt 'bin\windeployqt.exe'
$build = Join-Path $root 'build\cpp'
$release = Join-Path $build 'Release'
$resources = Join-Path $release 'resources'

cmake -S (Join-Path $root 'cpp') -B $build `
    -G 'Visual Studio 17 2022' -A x64 `
    "-DCMAKE_PREFIX_PATH=$qt"
if ($LASTEXITCODE -ne 0) { throw 'C++ CMake configuration failed.' }

cmake --build $build --config Release --parallel 2
if ($LASTEXITCODE -ne 0) { throw 'C++ build failed.' }

& $qtDeploy --no-translations --release --no-compiler-runtime `
    (Join-Path $resources 'IpeLibraryCore.exe')
if ($LASTEXITCODE -ne 0) { throw 'Qt deployment failed.' }

$config = Join-Path $release 'ipe-library.ini'
if (-not (Test-Path -LiteralPath $config)) {
    Copy-Item -LiteralPath (Join-Path $root 'cpp\ipe-library.ini.example') -Destination $config
}
$ipelet = Join-Path $resources 'ipelet'
New-Item -ItemType Directory -Path $ipelet -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $root 'ipelet\ipe_library_bridge.lua') -Destination $ipelet -Force

Write-Output (Join-Path $release 'IpeLibrary.exe')
