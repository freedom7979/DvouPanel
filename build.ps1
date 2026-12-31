param([string] $ToolchainBin)

$ErrorActionPreference = 'Stop'
$src = Join-Path $PSScriptRoot 'src'
$build = (New-Item -ItemType Directory -Force (Join-Path $PSScriptRoot 'build')).FullName
$exe = Join-Path $PSScriptRoot 'DvouPanel.exe'
$sources = @('Main.cpp', 'Pane.cpp', 'Transfer.cpp', 'TransferQueueView.cpp', 'Places.cpp', 'ShellLocations.cpp', 'LocationInput.cpp', 'Settings.cpp', 'TabInput.cpp', 'FileActions.cpp', 'Viewer.cpp', 'CommandLine.cpp', 'CommandHistoryDialog.cpp', 'FolderViews.cpp', 'ViewEditor.cpp', 'Search.cpp', 'Compare.cpp', 'DiffViewer.cpp', 'DiffFileSave.cpp', 'Sync.cpp', 'Localize.cpp', 'PanelSelection.cpp', 'PanelClipboard.cpp', 'PanelCompare.cpp', 'PathBar.cpp', 'EnteredPath.cpp', 'Appearance.cpp', 'MenuAppearance.cpp', 'CommandIcons.cpp', 'CommandToolbar.cpp', 'ToolbarCommands.cpp', 'ToolbarEditor.cpp', 'SvgGallery.cpp', 'ExternalTools.cpp', 'Registry.cpp', 'RegistryIcons.cpp', 'RegistryPane.cpp', 'RegistrySearch.cpp') | ForEach-Object { Join-Path $src $_ }
$libraries = @('gdi32', 'comctl32', 'shell32', 'uuid', 'ole32', 'user32', 'shlwapi', 'pathcch', 'comdlg32', 'propsys', 'uxtheme', 'dwmapi', 'advapi32', 'runtimeobject', 'd2d1', 'd3d11', 'xmllite')

# Prefer the active Visual Studio developer environment when no toolchain is specified.
$cl = Get-Command cl.exe -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
if ($cl -and !$ToolchainBin) {
    $rc = (Get-Command rc.exe -CommandType Application -ErrorAction Stop | Select-Object -First 1).Source
    Push-Location $build
    try {
        & $rc /nologo /c65001 /I $src /fo app.res (Join-Path $src 'app.rc')
        if ($LASTEXITCODE) { throw "rc.exe failed ($LASTEXITCODE)." }
        $linkLibraries = $libraries | ForEach-Object { "$_.lib" }
        & $cl.Source /nologo /std:c++17 /EHsc /utf-8 /O2 /MT /W4 /DUNICODE /D_UNICODE /DNOMINMAX /D_WIN32_WINNT=0x0A00 $sources app.res "/Fe:$exe" /link /SUBSYSTEM:WINDOWS /MANIFEST:NO $linkLibraries
        if ($LASTEXITCODE) { throw "cl.exe failed ($LASTEXITCODE)." }
    } finally { Pop-Location }
} else {
    $compilerName = 'x86_64-w64-mingw32-clang++.exe'
    if ($ToolchainBin) {
        $bin = (Resolve-Path -LiteralPath $ToolchainBin).Path
    } else {
        $compiler = Get-Command $compilerName -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1
        if (!$compiler) { throw 'Use an MSVC developer PowerShell, add LLVM-MinGW to PATH, or pass -ToolchainBin with its bin directory.' }
        $bin = Split-Path -Parent $compiler.Source
    }

    $resource = Join-Path $build 'app-res.o'
    Push-Location $src
    try {
        & (Join-Path $bin 'x86_64-w64-mingw32-windres.exe') --codepage=65001 app.rc -o $resource
        if ($LASTEXITCODE) { throw "windres failed ($LASTEXITCODE)." }
        $linkLibraries = $libraries | ForEach-Object { "-l$_" }
        & (Join-Path $bin $compilerName) -std=c++17 -DUNICODE -D_UNICODE -DNOMINMAX -D_WIN32_WINNT=0x0A00 -O2 -Wall -Wextra -municode -mwindows -static $sources $resource -o $exe $linkLibraries
        if ($LASTEXITCODE) { throw "clang++ failed ($LASTEXITCODE)." }
    } finally { Pop-Location }
}

Write-Host "Built $exe"
