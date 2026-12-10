# One-shot world-side trace runner (item 117).
#
# Starts cataclysm-bn-tiles with CBN_IMGUI_TRACE pointing at a fresh file whose
# first line records the build provenance. The game appends to that same file.
# This script never drives input: the operator runs the Tab x3 + Space scene.
#
#   powershell -ExecutionPolicy Bypass -File tools/run-world-trace.ps1
#
# Options:
#   -TraceFile <path>  use a specific log path (default _out/accept/<date>-world-trace/imgui-trace-world.txt)
#   -NoLaunch          only write the header/env, do not start the game

param(
    [string]$TraceFile = "",
    [switch]$NoLaunch
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$exe = Join-Path $root 'out/build/windows-tiles-sounds-x64-msvc/src/Release/cataclysm-bn-tiles.exe'
if (-not (Test-Path -LiteralPath $exe)) {
    throw "game binary not found: $exe (build first)"
}

$commit = (git -C $root rev-parse HEAD).Trim()
if (-not $TraceFile) {
    $dir = Join-Path $root ('_out/accept/' + (Get-Date -Format 'yyyy-MM-dd') + '-world-trace')
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $TraceFile = Join-Path $dir 'imgui-trace-world.txt'
} else {
    $parent = Split-Path -Parent $TraceFile
    if ($parent) {
        New-Item -ItemType Directory -Force -Path $parent | Out-Null
    }
}

# Line 1 must be the build provenance. The exe mtime is the actual build time
# for this commit, since the build runs after the commit.
$built = (Get-Item -LiteralPath $exe).LastWriteTime.ToString('yyyy-MM-ddTHH:mm:ss')
$header = "commit=$commit built=$built`r`n"
[System.IO.File]::WriteAllText($TraceFile, $header, (New-Object System.Text.UTF8Encoding($false)))

$env:CBN_IMGUI = '1'
$env:CBN_IMGUI_TRACE = $TraceFile

Write-Host "trace file : $TraceFile"
Write-Host "commit     : $commit"
Write-Host "built      : $built"
Write-Host "CBN_IMGUI=$env:CBN_IMGUI  CBN_IMGUI_TRACE=$env:CBN_IMGUI_TRACE"

if ($NoLaunch) {
    Write-Host "header written; launch the game yourself from $root"
    return
}

Start-Process -FilePath $exe -WorkingDirectory $root
Write-Host "game launched; run the Tab x3 + Space scene, then quit normally"
