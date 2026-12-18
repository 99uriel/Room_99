<#
    Compila Room 99.

    .\build.ps1                 compila en Release
    .\build.ps1 -Config Debug   compila en Debug
    .\build.ps1 -Run            compila y abre la app
    .\build.ps1 -KeepGoing      sigue compilando aunque falle un archivo (para ver todos los errores)

    Usa Visual Studio Build Tools 2019 (C++), Ninja de esa instalación y CMake 4.5 portátil
    de D:\URIEL PROGRAMAS\PROYECTOS IA\CLAUDE\herramientas. No instala nada en el sistema;
    si falta el paquete de WebView2 (no va en el repo), lo baja de nuget.org a third_party.
#>
param(
    [ValidateSet('Debug', 'Release')] [string] $Config = 'Release',
    [switch] $Run,
    [switch] $KeepGoing,
    [int] $Jobs = 12
)

# Native tools print warnings to stderr; only exit codes decide failure.
$ErrorActionPreference = 'Continue'
$root  = $PSScriptRoot
$cmake = Join-Path $root '..\herramientas\cmake-4.5.1-windows-x86_64\bin\cmake.exe'
$vs    = 'C:\Program Files (x86)\Microsoft Visual Studio\2019\BuildTools'
$ninja = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe'
$build = Join-Path $root "build\$Config"

foreach ($p in $cmake, $ninja, "$vs\VC\Auxiliary\Build\vcvars64.bat") {
    if (-not (Test-Path $p)) { throw "Falta: $p" }
}

if (-not (Test-Path (Join-Path $root 'third_party\tracktion_engine\modules\juce\CMakeLists.txt'))) {
    throw 'Falta el motor. Ejecuta: git -c url."https://github.com/".insteadOf="git@github.com:" submodule update --init --recursive --depth 1'
}

# The WebView2 SDK isn't in the repo: fetch the exact version from nuget.org if it's missing.
$webView2Version = '1.0.4402.50'
$webView2 = Join-Path $root "third_party\Microsoft.Web.WebView2.$webView2Version"
if (-not (Test-Path (Join-Path $webView2 'build\native\include\WebView2.h'))) {
    $zip = Join-Path $env:TEMP "Microsoft.Web.WebView2.$webView2Version.zip"
    Write-Host "Bajando WebView2 $webView2Version de nuget.org..."
    Invoke-WebRequest "https://www.nuget.org/api/v2/package/Microsoft.Web.WebView2/$webView2Version" -OutFile $zip
    Expand-Archive $zip -DestinationPath $webView2 -Force
    Remove-Item $zip
}

# Load the MSVC x64 environment into this PowerShell process.
$env:R99_VCVARS = "$vs\VC\Auxiliary\Build\vcvars64.bat"
$vars = cmd /s /c --% ""%R99_VCVARS%" >nul 2>&1 && set"
foreach ($line in $vars) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -Path "Env:$($Matches[1])" -Value $Matches[2] }
}

if (-not (Test-Path (Join-Path $build 'build.ninja'))) {
    & $cmake -S $root -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$Config" "-DCMAKE_MAKE_PROGRAM=$ninja"
    if ($LASTEXITCODE -ne 0) { throw 'Falló la configuración de CMake' }
}

$ninjaArgs = @("-j$Jobs")
if ($KeepGoing) { $ninjaArgs += '-k0' }

& $cmake --build $build -- @ninjaArgs
if ($LASTEXITCODE -ne 0) { throw 'Falló la compilación' }

$exe = Join-Path $build "Room99_artefacts\$Config\Room 99.exe"
Write-Host "Listo: $exe"

if ($Run) { Start-Process -FilePath $exe }
