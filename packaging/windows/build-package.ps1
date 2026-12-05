# Baut JusticeViewer unter Windows und stellt dist\JusticeViewer-Windows zusammen
# (siehe WINDOWS_BUILD.md). Mit -Installer entsteht daraus zusätzlich der Installer.
#
#   powershell -ExecutionPolicy Bypass -File packaging\windows\build-package.ps1 [-Installer]
#
# Die Pfade lassen sich über Parameter anpassen. Zusätzliche Tesseract-Sprachdaten, die der
# installierten Fassung fehlen, werden aus -ExtraTessdata in das Paket kopiert.
param(
    [string]$QtDir = 'C:\Qt\6.8.3\msvc2022_64',
    [string]$VcpkgDir = 'C:\vcpkg',
    [string]$TesseractDir = 'C:\Program Files\Tesseract-OCR',
    [string]$ExtraTessdata = '',
    [switch]$Installer
)
$ErrorActionPreference = 'Stop'
$root = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
$build = Join-Path $root 'build'
$dist = Join-Path $root 'dist\JusticeViewer-Windows'
$vcpkgBin = Join-Path $VcpkgDir 'installed\x64-windows\bin'
$langs = 'deu ita ron eng fra spa ell ukr rus chi_sim nld pol tur hun ces por'.Split(' ')

function Invoke-Checked([string]$what, [scriptblock]$block) {
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# --- 1. Compiler-Umgebung (x64) der neuesten Visual-Studio-Installation mit C++-Werkzeugen laden
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
# (verlangt auch die CMake-Komponente: sie bringt cmake und ninja in den PATH)
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 `
    Microsoft.VisualStudio.Component.VC.CMake.Project -property installationPath | Select-Object -First 1
if (-not $vs) { throw 'No Visual Studio installation with the C++ tools and CMake was found.' }
$vcvars = Join-Path $vs 'VC\Auxiliary\Build\vcvars64.bat'
cmd /c "`"$vcvars`" >nul && set" | ForEach-Object {
    if ($_ -match '^([^=]+)=(.*)$') { Set-Item -Path "env:$($Matches[1])" -Value $Matches[2] }
}

# --- 2. Kompilieren
Invoke-Checked 'cmake configure' {
    cmake -S $root -B $build -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_PREFIX_PATH=$QtDir" `
        "-DCMAKE_TOOLCHAIN_FILE=$VcpkgDir\scripts\buildsystems\vcpkg.cmake" -DVCPKG_TARGET_TRIPLET=x64-windows
}
Invoke-Checked 'cmake build' { cmake --build $build }

# --- 3. Paketordner von Grund auf neu
if (Test-Path $dist) { Remove-Item -Recurse -Force $dist }
New-Item -ItemType Directory -Force $dist | Out-Null
Copy-Item (Join-Path $build 'JusticeViewer.exe') $dist
Invoke-Checked 'windeployqt' {
    & (Join-Path $QtDir 'bin\windeployqt.exe') --release --no-translations --no-system-d3d-compiler --no-opengl-sw `
        --no-system-dxc-compiler --no-compiler-runtime (Join-Path $dist 'JusticeViewer.exe')
}

# MSVC-Laufzeit als DLLs neben die exe (statt des Installationsprogramms vc_redist.x64.exe),
# damit der Ordner auch auf einem frischen Windows ohne weitere Installation läuft.
$crt = Get-ChildItem (Join-Path $env:VCToolsRedistDir 'x64') -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
if (-not $crt) { throw "MSVC runtime not found below $env:VCToolsRedistDir" }
Copy-Item (Join-Path $crt.FullName '*.dll') $dist

# qpdf mit zlib und jpeg, OpenSSL für den Sync (TLS mit vorab geteiltem Schlüssel)
# (die zlib-DLL heißt je nach vcpkg-Stand zlib1.dll oder libz.dll)
foreach ($pattern in 'qpdf*.dll', 'zlib*.dll;libz*.dll', 'jpeg*.dll', 'libssl-3-x64.dll', 'libcrypto-3-x64.dll') {
    $found = $pattern.Split(';') | ForEach-Object { Get-ChildItem $vcpkgBin -Filter $_ }
    if (-not $found) { throw "Missing in ${vcpkgBin}: $pattern" }
    $found | Copy-Item -Destination $dist
}
$tls = Join-Path $dist 'tls'
if (-not (Test-Path (Join-Path $tls 'qopensslbackend.dll'))) {
    New-Item -ItemType Directory -Force $tls | Out-Null
    Copy-Item (Join-Path $QtDir 'plugins\tls\qopensslbackend.dll') $tls
}

# Texterkennung: der ganze Tesseract-Ordner, aber nur die Sprachdaten, die das Programm verwendet
$tess = Join-Path $dist 'Tesseract-OCR'
Copy-Item $TesseractDir $tess -Recurse
Get-ChildItem $tess -Filter 'unins*' | Remove-Item -Force
foreach ($lang in $langs) {
    $target = Join-Path $tess "tessdata\$lang.traineddata"
    if (-not (Test-Path $target) -and $ExtraTessdata) {
        $extra = Join-Path $ExtraTessdata "$lang.traineddata"
        if (Test-Path $extra) { Copy-Item $extra $target }
    }
    if (-not (Test-Path $target)) { throw "Tesseract language data missing: $lang" }
}

# --- 4. Fehlende DLLs? Alles, was die exe und die mitgelieferten DLLs importieren, muss im
#        Paket liegen oder zu Windows gehören.
$present = @{}
Get-ChildItem $dist -Recurse -Include *.dll, *.exe | ForEach-Object { $present[$_.Name.ToLower()] = $true }
$missing = @{}
Get-ChildItem $dist -Recurse -Include *.dll, *.exe | Where-Object { $_.FullName -notlike "$tess\*" } | ForEach-Object {
    $file = $_
    (dumpbin /nologo /dependents $file.FullName) | Where-Object { $_ -match '^\s+(\S+\.dll)\s*$' } | ForEach-Object {
        $name = $Matches[1].ToLower()
        if ($present[$name] -or $name -like 'api-ms-*' -or $name -like 'ext-ms-*') { return }
        # Die MSVC-Laufzeit liegt auf dem Baurechner in System32, gehört aber nicht zu Windows.
        $runtime = $name -match '^(msvcp|vcruntime|concrt|vcomp|vccorlib)\d'
        if (-not $runtime -and (Test-Path (Join-Path $env:WINDIR "System32\$name"))) { return }
        $missing[$name] = $file.Name
    }
}
if ($missing.Count) {
    $missing.GetEnumerator() | ForEach-Object { Write-Host "MISSING: $($_.Key) (needed by $($_.Value))" }
    throw 'The package is incomplete.'
}
Write-Host "Package ready: $dist"

# --- 5. Installer
if ($Installer) {
    $iscc = @("$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe", "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe") |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $iscc) { throw 'Inno Setup 6 (ISCC.exe) was not found.' }
    $version = (Select-String -Path (Join-Path $root 'CMakeLists.txt') -Pattern 'project\(JusticeViewer VERSION ([0-9.]+)').Matches[0].Groups[1].Value
    Invoke-Checked 'ISCC' { & $iscc "/DAppVersion=$version" (Join-Path $PSScriptRoot 'JusticeViewer.iss') }
}
