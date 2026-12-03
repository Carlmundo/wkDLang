param(
    [string]$LanguageFixtures
)

$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Visual Studio Installer / vswhere is required.' }
$visualStudio = & $vswhere -latest -products '*' -requires Microsoft.Component.MSBuild -property installationPath
if (!$visualStudio) { throw 'No Visual Studio installation with MSBuild was found.' }
$msbuild = Join-Path $visualStudio 'MSBuild\Current\Bin\MSBuild.exe'
$package = Join-Path $PSScriptRoot 'build\package'
New-Item -ItemType Directory -Force -Path $package | Out-Null

Push-Location $PSScriptRoot
try {
    & $msbuild 'wkDLang\wkDLang.vcxproj' /m /p:Configuration=Release /p:Platform=Win32 "/p:OutDir=$package\" /verbosity:minimal /nologo
    if ($LASTEXITCODE) { throw 'wkDLang build failed.' }
    & $msbuild 'tests\true_type_fonts.vcxproj' /m /p:Configuration=Release /p:Platform=Win32 /verbosity:minimal /nologo
    if ($LASTEXITCODE) { throw 'Regression test build failed.' }

    if ($LanguageFixtures) {
        & '.\build\true_type_fonts.exe' $LanguageFixtures 'build\font-preview.bmp' "$package\wkDLang.dll" |
            Tee-Object -FilePath 'build\verification.txt'
    } else {
        & '.\build\true_type_fonts.exe' | Tee-Object -FilePath 'build\verification.txt'
    }
    if ($LASTEXITCODE) { throw 'Font regression tests failed.' }

    Add-Content -LiteralPath 'build\verification.txt' -Value 'Build: Release Win32, v141_xp, static C++ runtime.'
    $dllHash = (Get-FileHash -LiteralPath "$package\wkDLang.dll" -Algorithm SHA256).Hash
    Add-Content -LiteralPath 'build\verification.txt' -Value "wkDLang.dll SHA256: $dllHash"

    Copy-Item -LiteralPath 'wkDLang.ini', 'README.md', 'build\verification.txt' -Destination $package
    Compress-Archive -LiteralPath "$package\wkDLang.dll", "$package\wkDLang.ini", "$package\README.md", "$package\verification.txt" `
        -DestinationPath 'build\wkDLang.zip' -Force
    Write-Host "Package: $package\wkDLang.dll"
} finally {
    Pop-Location
}
