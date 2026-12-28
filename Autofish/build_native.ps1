$ErrorActionPreference = "Stop"
Set-Location $PSScriptRoot
$env:DOTNET_CLI_UI_LANGUAGE = "en"

# Remove leftover staging folders from previous runs via .NET API.
foreach ($d in Get-ChildItem $PSScriptRoot -Directory -Filter "publish_stage*" -ErrorAction SilentlyContinue) {
    try {
        [System.IO.Directory]::Delete($d.FullName, $true)
    } catch {
        Write-Output ("could not remove old stage: " + $d.FullName)
    }
}

$stamp = Get-Date -Format "HHmmss"
$stage = Join-Path $PSScriptRoot ("publish_stage_" + $stamp)

# Clean Release outputs first: MSBuild's Copy task crashes with a stack overflow in this
# environment when it has to overwrite/delete existing files in an incremental build.
foreach ($dir in @("bin\x64\Release", "obj\x64\Release")) {
    $full = Join-Path $PSScriptRoot $dir
    if (Test-Path $full) {
        try {
            [System.IO.Directory]::Delete($full, $true)
        } catch {
            Write-Output ("could not clean " + $dir + ": " + $_.Exception.Message)
        }
    }
}

Write-Output "[1/5] dotnet publish (framework-dependent .NET 10, win-x64)"
# Framework-dependent .NET: requires the .NET 10 Runtime (x64) on the target machine.
# Windows App SDK stays self-contained, so only the .NET runtime is a prerequisite.
dotnet publish -c Release -p:Platform=x64 -r win-x64 --self-contained false `
    -p:EnableSourceControlManagerQueries=false -p:NuGetAudit=false -o $stage -v:q -clp:ErrorsOnly
if ($LASTEXITCODE -ne 0) { Write-Output "PUBLISH FAILED"; exit 1 }
$stageApp = Join-Path $stage "AutofishApp.exe"
if (-not (Test-Path -LiteralPath $stageApp)) { Write-Output "PUBLISH FAILED: no AutofishApp.exe"; exit 1 }

Write-Output "[2/5] build native launcher (Autofish.exe)"
$launcherStage = Join-Path $stage "Autofish.exe"
& (Join-Path $PSScriptRoot "launcher\build_launcher.ps1") -OutFile $launcherStage
if (-not (Test-Path -LiteralPath $launcherStage)) { Write-Output "LAUNCHER BUILD FAILED"; exit 1 }

# Assets are Content items and normally copied by publish; keep a fallback for safety.
$stageAssets = Join-Path $stage "Assets"
if (-not (Test-Path -LiteralPath (Join-Path $stageAssets "icon.ico"))) {
    $binAssets = Join-Path $PSScriptRoot "bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\Assets"
    if (Test-Path -LiteralPath $binAssets) {
        [System.IO.Directory]::CreateDirectory($stageAssets) | Out-Null
        foreach ($f in Get-ChildItem -LiteralPath $binAssets -File) {
            [System.IO.File]::Copy($f.FullName, (Join-Path $stageAssets $f.Name), $true)
        }
    }
}

$final = Join-Path $PSScriptRoot "publish"
[System.IO.Directory]::CreateDirectory($final) | Out-Null
Write-Output "[3/5] sync publish output (preserving user data in publish)"
$stageLen = $stage.Length + 1
foreach ($f in (Get-ChildItem -LiteralPath $stage -Recurse -File)) {
    $rel = $f.FullName.Substring($stageLen)
    $dst = Join-Path $final $rel
    $dstDir = Split-Path -Parent $dst
    if (-not (Test-Path -LiteralPath $dstDir)) {
        [System.IO.Directory]::CreateDirectory($dstDir) | Out-Null
    }
    if (Test-Path -LiteralPath $dst) {
        $removed = $false
        try {
            [System.IO.File]::Delete($dst)
            $removed = $true
        } catch {
            $removed = $false
        }
        if (-not $removed) {
            $bak = $dst + ".old"
            try { if (Test-Path -LiteralPath $bak) { [System.IO.File]::Delete($bak) } } catch { }
            try {
                Move-Item -LiteralPath $dst -Destination $bak -ErrorAction Stop
            } catch {
                throw ("cannot replace " + $rel + " (is the app still running?): " + $_.Exception.Message)
            }
            Write-Output ("NOTE: " + $rel + " was in use; moved to .old")
        }
    }
    [System.IO.File]::Copy($f.FullName, $dst, $true)
    $srcHash = (Get-FileHash -LiteralPath $f.FullName -Algorithm SHA256).Hash
    $dstHash = (Get-FileHash -LiteralPath $dst -Algorithm SHA256).Hash
    if ($srcHash -ne $dstHash) {
        Write-Output ("COPY VERIFY FAILED: " + $rel)
        exit 1
    }
}

Write-Output "[4/5] cleanup stage"
try { [System.IO.Directory]::Delete($stage, $true) } catch { }

Write-Output "[5/5] summary"
$finalLauncher = Join-Path $final "Autofish.exe"
$finalApp = Join-Path $final "AutofishApp.exe"
$dllCount = (Get-ChildItem -LiteralPath $final -Filter *.dll -File -ErrorAction SilentlyContinue | Measure-Object).Count
$totalMb = [math]::Round(((Get-ChildItem -LiteralPath $final -Recurse -File -ErrorAction SilentlyContinue | Measure-Object Length -Sum).Sum / 1MB), 1)
Write-Output ("BUILD OK launcher=" + (Get-Item -LiteralPath $finalLauncher).Length + " bytes app=" + (Get-Item -LiteralPath $finalApp).Length + " bytes dlls=" + $dllCount + " publish_total=" + $totalMb + " MB")
Write-Output "NOTE: target machine needs .NET 10 Runtime (x64); launcher opens https://dotnet.microsoft.com/download/dotnet/10.0 when missing"
