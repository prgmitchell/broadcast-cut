[CmdletBinding()]
param(
    [string]$SourceDirectory = 'release/RelWithDebInfo/broadcast-cut',
    [string]$OutputDirectory = 'release',
    [string]$CompilerPath,
    [switch]$Signed
)

$ErrorActionPreference = 'Stop'
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$source = (Resolve-Path -LiteralPath $SourceDirectory).Path
$output = [IO.Directory]::CreateDirectory($ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($OutputDirectory)).FullName
$version = (Get-Content -Raw -LiteralPath "$root/buildspec.json" | ConvertFrom-Json).version
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw 'Expected a three-part numeric plugin version.' }
if (!$CompilerPath) {
    if ($env:GITHUB_ACTIONS -eq 'true' -and !(Test-Path -LiteralPath "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe")) {
        choco install innosetup --version=6.4.3 --yes --no-progress
        if ($LASTEXITCODE -ne 0) { throw 'Could not install Inno Setup.' }
    }
    $CompilerPath = @(
        "$env:LOCALAPPDATA/Programs/Inno Setup 6/ISCC.exe"
        "${env:ProgramFiles(x86)}/Inno Setup 6/ISCC.exe"
        (Get-Command ISCC.exe -ErrorAction SilentlyContinue).Source
    ) | Where-Object { $_ -and (Test-Path -LiteralPath $_ -PathType Leaf) } | Select-Object -First 1
}
if (!$CompilerPath) { throw 'Install Inno Setup 6 or supply -CompilerPath.' }

$base = "broadcast-cut-$version-windows-x64"
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath())
$temp = Join-Path $tempRoot ('broadcast-cut-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $temp -ErrorAction Stop | Out-Null
try {
    $payload = New-Item -ItemType Directory -Path "$temp/broadcast-cut"
    Copy-Item -LiteralPath "$source/broadcast-cut.dll","$source/LICENSE","$source/README.md" -Destination $payload
    $locale = New-Item -ItemType Directory -Path "$payload/data/locale" -Force
    Copy-Item -LiteralPath "$source/data/locale/en-US.ini" -Destination $locale
    $name = "$base-setup"
    $argsISCC = @("/DSourceDir=$payload", "/DOutputDir=$temp", "/DPackageVersion=$version")
    if ($Signed) {
        $signer = Join-Path $PSScriptRoot 'Sign-Windows.ps1'
        & $signer -Path "$payload/broadcast-cut.dll"
        $command = '$q{0}$q -NoProfile -NonInteractive -File $q{1}$q -Path $f' -f (Get-Command pwsh).Source, $signer
        $argsISCC += '/DSignedBuild', "/Sartifact=$command"
    } else {
        $name += '-unsigned'
    }
    & $CompilerPath @argsISCC "/DOutputName=$name" "$root/installer/broadcast-cut.iss"
    if ($LASTEXITCODE -ne 0) { throw "Installer compilation failed ($LASTEXITCODE)." }
    Compress-Archive -LiteralPath $payload.FullName -DestinationPath "$temp/$base.zip" -CompressionLevel Optimal
    Copy-Item -LiteralPath "$temp/$name.exe","$temp/$base.zip" -Destination $output -Force
} finally {
    $actual = (Resolve-Path -LiteralPath $temp).Path
    if ($actual -eq $temp -and [IO.Path]::GetDirectoryName($actual) -eq $tempRoot.TrimEnd('\','/')) {
        Remove-Item -LiteralPath $actual -Recurse -Force
    }
}
