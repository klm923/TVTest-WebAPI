param(
    [ValidateSet("Debug", "Release", "Release_static")]
    [string]$Configuration = "Release",

    [ValidateSet("Win32", "x64", "all")]
    [string]$Platform = "all"
)

$ErrorActionPreference = "Stop"

$root = $PSScriptRoot
if (-not $root) {
    $root = Split-Path -Parent $MyInvocation.MyCommand.Path
}

function Find-MSBuild {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (Test-Path $vswhere) {
        $path = & $vswhere -latest -products * `
            -requires Microsoft.Component.MSBuild `
            -find "MSBuild\**\Bin\MSBuild.exe" |
            Select-Object -First 1
        if ($path) {
            return $path
        }
    }

    $command = Get-Command MSBuild.exe -ErrorAction SilentlyContinue
    if ($command) {
        return $command.Source
    }

    throw "MSBuild.exe が見つかりません。Visual Studio の C++ デスクトップ開発をインストールしてください。"
}

$msbuild = Find-MSBuild
$platforms = if ($Platform -eq "all") { @("Win32", "x64") } else { @($Platform) }

Write-Host "MSBuild: $msbuild"
Write-Host "Configuration: $Configuration"

foreach ($p in $platforms) {
    Write-Host "Building $p..."
    & $msbuild (Join-Path $root "WebAPI.sln") `
        /m /nologo /v:minimal `
        /p:Configuration=$Configuration /p:Platform=$p
    if ($LASTEXITCODE -ne 0) {
        throw "ビルドに失敗しました。($p / $Configuration)"
    }
}

Write-Host ""
Write-Host "ビルドが完了しました。"
foreach ($p in $platforms) {
    Write-Host "  bin\$p\$Configuration\WebAPI.tvtp"
}
