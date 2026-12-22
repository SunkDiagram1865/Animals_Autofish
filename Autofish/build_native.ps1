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

Write-Output "[1/4] dotnet publish (single-file, win-x64)"
dotnet publish -c Release -p:Platform=x64 -r win-x64 --self-contained true -o $stage -v:q -clp:ErrorsOnly
if ($LASTEXITCODE -ne 0) { Write-Output "PUBLISH FAILED"; exit 1 }
$stageExe = Join-Path $stage "Autofish.exe"
if (-not (Test-Path $stageExe)) { Write-Output "PUBLISH FAILED: no exe"; exit 1 }

Write-Output "[2/4] copy Assets next to the published exe"
$binAssets = Join-Path $PSScriptRoot "bin\x64\Release\net10.0-windows10.0.26100.0\win-x64\Assets"
$stageAssets = Join-Path $stage "Assets"
[System.IO.Directory]::CreateDirectory($stageAssets) | Out-Null
foreach ($f in Get-ChildItem $binAssets) {
    [System.IO.File]::Copy($f.FullName, (Join-Path $stageAssets $f.Name), $true)
}

$final = Join-Path $PSScriptRoot "publish"
[System.IO.Directory]::CreateDirectory($final) | Out-Null
$finalAssets = Join-Path $final "Assets"
[System.IO.Directory]::CreateDirectory($finalAssets) | Out-Null
$targetExe = Join-Path $final "Autofish.exe"

Write-Output "[3/4] replace exe in publish (delete or rename old first, never overwrite in place)"
if (Test-Path $targetExe) {
    $removed = $false
    try {
        [System.IO.File]::Delete($targetExe)
        $removed = $true
    } catch {
        $removed = $false
    }
    if (-not $removed) {
        $bak = Join-Path $final "Autofish.old.exe"
        if (Test-Path $bak) {
            try { [System.IO.File]::Delete($bak) } catch { }
        }
        Rename-Item $targetExe "Autofish.old.exe" -ErrorAction Stop
        Write-Output "NOTE: previous exe was running; moved to Autofish.old.exe"
    }
}
[System.IO.File]::Copy($stageExe, $targetExe, $true)

$srcHash = (Get-FileHash $stageExe -Algorithm SHA256).Hash
$dstHash = (Get-FileHash $targetExe -Algorithm SHA256).Hash
if ($srcHash -ne $dstHash) {
    Write-Output ("COPY VERIFY FAILED: src=" + (Get-Item $stageExe).Length + " dst=" + (Get-Item $targetExe).Length)
    exit 1
}

$stagePdb = Join-Path $stage "Autofish.pdb"
if (Test-Path $stagePdb) { [System.IO.File]::Copy($stagePdb, (Join-Path $final "Autofish.pdb"), $true) }
foreach ($asset in Get-ChildItem $stageAssets) {
    $dst = Join-Path $finalAssets $asset.Name
    if (Test-Path $dst) {
        try { [System.IO.File]::Delete($dst) } catch { }
    }
    try { [System.IO.File]::Copy($asset.FullName, $dst, $true) } catch { }
}

Write-Output "[4/4] cleanup stage"
try { [System.IO.Directory]::Delete($stage, $true) } catch { }
$oldBak = Join-Path $final "Autofish.old.exe"
if (Test-Path $oldBak) {
    try {
        [System.IO.File]::Delete($oldBak)
    } catch {
        Write-Output "NOTE: Autofish.old.exe is still in use; it will be removed on next build"
    }
}

$size = [math]::Round((Get-Item $targetExe).Length / 1MB, 1)
Write-Output ("BUILD OK Autofish.exe " + $size + " MB (sha256 " + $dstHash.Substring(0,12) + ")")
