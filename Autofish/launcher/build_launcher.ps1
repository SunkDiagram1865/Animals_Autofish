param(
    [Parameter(Mandatory = $true)][string]$OutFile
)

$ErrorActionPreference = "Stop"

$launcherDir = $PSScriptRoot
$appRoot = Split-Path -Parent $launcherDir
$src = Join-Path $launcherDir "launcher.cpp"
$icon = Join-Path $appRoot "Assets\icon.ico"

$vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
$vsPath = $null
if (Test-Path -LiteralPath $vswhere) {
    $vsPath = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null | Select-Object -First 1
}
if (-not $vsPath) {
    foreach ($candidate in @(
        (Join-Path ${env:ProgramFiles} "Microsoft Visual Studio\2022\Community"),
        (Join-Path ${env:ProgramFiles} "Microsoft Visual Studio\2022\Professional"),
        (Join-Path ${env:ProgramFiles} "Microsoft Visual Studio\2022\Enterprise"))) {
        if (Test-Path -LiteralPath (Join-Path $candidate "VC\Tools\MSVC")) { $vsPath = $candidate; break }
    }
}
if (-not $vsPath) { throw "Visual Studio 2022 with C++ tools not found" }

$msvcDir = Get-ChildItem -LiteralPath (Join-Path $vsPath "VC\Tools\MSVC") -Directory |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $msvcDir) { throw "MSVC toolset not found under $vsPath" }

$sdkRoot = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10"
$sdkDir = Get-ChildItem -LiteralPath (Join-Path $sdkRoot "Include") -Directory |
    Sort-Object { [version]$_.Name } -Descending | Select-Object -First 1
if (-not $sdkDir) { throw "Windows SDK not found under $sdkRoot" }

$sdkVer = $sdkDir.Name
$msvcBin = Join-Path $msvcDir.FullName "bin\HostX64\x64"
$cl = Join-Path $msvcBin "cl.exe"
$rc = Join-Path $sdkRoot "bin\$sdkVer\x64\rc.exe"

$env:INCLUDE = @(
    (Join-Path $msvcDir.FullName "include"),
    (Join-Path $sdkRoot "Include\$sdkVer\ucrt"),
    (Join-Path $sdkRoot "Include\$sdkVer\shared"),
    (Join-Path $sdkRoot "Include\$sdkVer\um")
) -join ';'
$env:LIB = @(
    (Join-Path $msvcDir.FullName "lib\x64"),
    (Join-Path $sdkRoot "Lib\$sdkVer\ucrt\x64"),
    (Join-Path $sdkRoot "Lib\$sdkVer\um\x64")
) -join ';'
$env:PATH = "$msvcBin;$(Join-Path $sdkRoot "bin\$sdkVer\x64");$env:PATH"

$objDir = Join-Path $env:TEMP ("af_launcher_obj_" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $objDir | Out-Null
try {
    Copy-Item -LiteralPath $icon -Destination (Join-Path $objDir "icon.ico") -Force
    $rcFile = Join-Path $objDir "launcher.rc"
    [System.IO.File]::WriteAllText($rcFile, '1 ICON "icon.ico"' + "`r`n", [System.Text.Encoding]::ASCII)

    Push-Location $objDir
    try {
        & $rc /nologo /fo "launcher.res" "launcher.rc"
        if ($LASTEXITCODE -ne 0) { throw "rc.exe failed ($LASTEXITCODE)" }
    } finally {
        Pop-Location
    }

    & $cl /nologo /O2 /MT /EHsc /std:c++17 /utf-8 /DUNICODE /D_UNICODE /Fo"$objDir\launcher.obj" /c "$src"
    if ($LASTEXITCODE -ne 0) { throw "cl.exe compile failed ($LASTEXITCODE)" }

    $outDir = Split-Path -Parent $OutFile
    if ($outDir -and -not (Test-Path -LiteralPath $outDir)) {
        New-Item -ItemType Directory -Force -Path $outDir | Out-Null
    }
    if (Test-Path -LiteralPath $OutFile) {
        try { [System.IO.File]::Delete($OutFile) }
        catch { throw "cannot replace $OutFile (in use?): $($_.Exception.Message)" }
    }

    & $cl /nologo "$objDir\launcher.obj" "$objDir\launcher.res" /Fe:"$OutFile" /link `
        /SUBSYSTEM:WINDOWS user32.lib shell32.lib advapi32.lib
    if ($LASTEXITCODE -ne 0) { throw "cl.exe link failed ($LASTEXITCODE)" }

    Write-Output ("LAUNCHER OK " + $OutFile + " " + (Get-Item -LiteralPath $OutFile).Length + " bytes")
} finally {
    try { Remove-Item -LiteralPath $objDir -Recurse -Force -ErrorAction Stop } catch { }
}
