# Shared helpers for build/test/package/clean scripts.
# The repository is located from this file's own location; the process working
# directory is never used to find the repository.

$ErrorActionPreference = 'Stop'
$script:RepoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$script:DefaultArtifactsRoot = Join-Path (Split-Path $script:RepoRoot -Parent) 'Desktop-widget-local'

# The .NET NativeAOT Windows link step calls vswhere.exe to locate MSVC. A normal
# PowerShell session usually lacks the Visual Studio Installer directory, so a
# clean build fails there. Add it to PATH for this script process only; the
# system environment and a Developer PowerShell prompt are not required.
$script:VsInstallerDir = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer'
if ((Test-Path -LiteralPath (Join-Path $script:VsInstallerDir 'vswhere.exe')) -and
    (($env:PATH -split ';') -notcontains $script:VsInstallerDir)) {
    $env:PATH = "$script:VsInstallerDir;$env:PATH"
}

function Get-RepoRoot { return $script:RepoRoot }

function Resolve-ArtifactsRoot {
    param([string]$ArtifactsRoot)
    if ([string]::IsNullOrWhiteSpace($ArtifactsRoot)) {
        $ArtifactsRoot = $script:DefaultArtifactsRoot
    }
    return [System.IO.Path]::GetFullPath($ArtifactsRoot)
}

function Ensure-Directory {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Container)) {
        New-Item -ItemType Directory -Force -Path $Path | Out-Null
    }
    return $Path
}

function New-RunId {
    $stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
    $suffix = [guid]::NewGuid().ToString('N').Substring(0, 6)
    return "$stamp-$suffix"
}

function Test-PathWithin {
    param([string]$Base, [string]$Candidate, [switch]$AllowEqual)
    $baseFull = [System.IO.Path]::GetFullPath($Base).TrimEnd('\')
    $candidateFull = [System.IO.Path]::GetFullPath($Candidate).TrimEnd('\')
    if ($AllowEqual -and $candidateFull -ieq $baseFull) { return $true }
    $prefix = $baseFull + '\'
    return $candidateFull.StartsWith($prefix, [System.StringComparison]::OrdinalIgnoreCase)
}

function Test-PathHasReparsePoint {
    param([string]$Root, [string]$Target)
    $rootFull = [System.IO.Path]::GetFullPath($Root).TrimEnd('\')
    $targetFull = [System.IO.Path]::GetFullPath($Target).TrimEnd('\')
    $relative = $targetFull.Substring($rootFull.Length).TrimStart('\')
    $current = $rootFull
    foreach ($part in ($relative -split '\\' | Where-Object { $_ })) {
        $current = Join-Path $current $part
        if (-not (Test-Path -LiteralPath $current)) { continue }
        $item = Get-Item -LiteralPath $current -Force
        if (($item.Attributes -band [System.IO.FileAttributes]::ReparsePoint) -ne 0) {
            return $true
        }
    }
    return $false
}

function Assert-SafeDeleteTarget {
    param([string]$ArtifactsRoot, [string]$Target)
    $root = [System.IO.Path]::GetFullPath($ArtifactsRoot).TrimEnd('\')
    $repo = $script:RepoRoot.TrimEnd('\')
    $full = [System.IO.Path]::GetFullPath($Target).TrimEnd('\')
    $userProfile = [System.IO.Path]::GetFullPath($env:USERPROFILE).TrimEnd('\')
    $driveRoot = [System.IO.Path]::GetPathRoot($full).TrimEnd('\')

    if ($full -ieq $root) { throw "refusing to delete the artifacts root itself: $full" }
    if ($full -ieq $repo) { throw "refusing to delete the repository: $full" }
    if (Test-PathWithin $repo $full) { throw "refusing to delete a path inside the repository: $full" }
    if (Test-PathWithin $full $repo) { throw "refusing to delete an ancestor of the repository: $full" }
    if ($full -ieq $userProfile -or (Test-PathWithin $full $userProfile)) {
        throw "refusing to delete the user profile or an ancestor: $full"
    }
    if ($full -ieq $driveRoot -or $full.Length -le 3) {
        throw "refusing to delete a drive root: $full"
    }
    if (-not (Test-PathWithin $root $full)) {
        throw "refusing to delete a path outside the artifacts root: $full"
    }
    if (Test-PathHasReparsePoint -Root $root -Target $full) {
        throw "refusing to follow a reparse point while deleting: $full"
    }
    return $full
}

function Get-VsInstallPath {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null
        if ($LASTEXITCODE -eq 0 -and $path) { return ($path | Select-Object -First 1) }
    }
    return $null
}

function Get-CMakePath {
    if ($env:CMAKE -and (Test-Path -LiteralPath $env:CMAKE)) { return $env:CMAKE }
    $command = Get-Command cmake -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $vs = Get-VsInstallPath
    if ($vs) {
        $candidate = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
        if (Test-Path -LiteralPath $candidate) { return $candidate }
    }
    throw 'cmake was not found. Install Visual Studio C++ tools or set $env:CMAKE.'
}

function Get-CTestPath {
    $cmake = Get-CMakePath
    $ctest = Join-Path (Split-Path $cmake -Parent) 'ctest.exe'
    if (Test-Path -LiteralPath $ctest) { return $ctest }
    $command = Get-Command ctest -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    throw 'ctest was not found.'
}

function Invoke-External {
    param(
        [Parameter(Mandatory = $true)][string]$FilePath,
        [string[]]$Arguments = @(),
        [string]$LogPath,
        [string]$WorkingDirectory,
        [switch]$AllowFailure
    )
    $display = '"' + $FilePath + '"'
    foreach ($argument in $Arguments) {
        if ($argument -match '\s') { $display += ' "' + $argument + '"' } else { $display += ' ' + $argument }
    }
    if ($LogPath) {
        Ensure-Directory (Split-Path $LogPath -Parent) | Out-Null
        Add-Content -LiteralPath $LogPath -Value ("`n$ " + $display) -Encoding UTF8
    }
    Write-Host "> $display"
    $previous = Get-Location
    try {
        if ($WorkingDirectory) { Set-Location -LiteralPath $WorkingDirectory }
        & $FilePath @Arguments 2>&1 | Tee-Object -FilePath $LogPath -Append | Out-Host
        $code = $LASTEXITCODE
    } finally {
        Set-Location -LiteralPath $previous
    }
    if ($null -eq $code) { $code = 0 }
    if ($code -ne 0 -and -not $AllowFailure) {
        throw "command failed with exit code $code : $display"
    }
    return $code
}

function Get-GitInfo {
    $full = (& git -C $script:RepoRoot rev-parse HEAD 2>$null)
    $short = (& git -C $script:RepoRoot rev-parse --short HEAD 2>$null)
    $status = @(& git -C $script:RepoRoot status --porcelain 2>$null)
    $dirty = $status.Count -gt 0
    return [ordered]@{
        full = if ($full) { $full.Trim() } else { 'unknown' }
        short = if ($short) { $short.Trim() } else { 'unknown' }
        dirty = $dirty
        status = $status
    }
}

function Get-ToolchainInfo {
    $cmake = Get-CMakePath
    $cmakeVersion = (& $cmake --version 2>$null | Select-Object -First 1)
    $gitVersion = (& git --version 2>$null)
    $vs = Get-VsInstallPath
    $vsVersion = $null
    if ($vs) {
        $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
        if (Test-Path -LiteralPath $vswhere) {
            $vsVersion = (& $vswhere -latest -products * -property installationVersion 2>$null | Select-Object -First 1)
        }
    }
    $sdk = Get-ChildItem 'C:\Program Files (x86)\Windows Kits\10\Include' -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name | Select-Object -Last 1
    $localDotnet = Join-Path (Split-Path $script:RepoRoot -Parent) 'Desktop-widget-local\tooling\dotnet10\dotnet.exe'
    $dotnet = Get-Command dotnet -ErrorAction SilentlyContinue
    $dotnetPath = if (Test-Path -LiteralPath $localDotnet) { $localDotnet } elseif ($dotnet) {
        $dotnet.Source
    } else { $localDotnet }
    $dotnetVersion = $null
    if (Test-Path -LiteralPath $dotnetPath) {
        $dotnetVersion = (& $dotnetPath --version 2>$null | Select-Object -First 1)
    }
    $msvc = $null
    if ($vs) {
        $tools = Get-ChildItem (Join-Path $vs 'VC\Tools\MSVC') -Directory -ErrorAction SilentlyContinue |
            Sort-Object Name | Select-Object -Last 1
        if ($tools) { $msvc = $tools.Name }
    }
    return [ordered]@{
        cmake = if ($cmakeVersion) { $cmakeVersion.Trim() } else { 'unknown' }
        cmake_path = $cmake
        git = if ($gitVersion) { $gitVersion.Trim() } else { 'unknown' }
        visual_studio = if ($vsVersion) { $vsVersion.Trim() } else { 'unknown' }
        visual_studio_path = if ($vs) { $vs } else { 'unknown' }
        msvc = if ($msvc) { $msvc } else { 'unknown' }
        windows_sdk = if ($sdk) { $sdk.Name } else { 'unknown' }
        dotnet_sdk = if ($dotnetVersion) { $dotnetVersion.Trim() } else { 'unknown' }
        dotnet_path = if (Test-Path -LiteralPath $dotnetPath) { $dotnetPath } else { 'unknown' }
        powershell = $PSVersionTable.PSVersion.ToString()
        os = "$([System.Environment]::OSVersion.VersionString) build $((Get-CimInstance Win32_OperatingSystem).BuildNumber)"
        timezone = [System.TimeZoneInfo]::Local.Id
    }
}

function Write-JsonFile {
    param([string]$Path, [object]$Value, [int]$Depth = 10)
    Ensure-Directory (Split-Path $Path -Parent) | Out-Null
    $Value | ConvertTo-Json -Depth $Depth | Set-Content -LiteralPath $Path -Encoding UTF8
}

function Get-RepoStatusLines {
    return @(& git -C $script:RepoRoot status --porcelain 2>$null)
}

function Assert-InsideArtifacts {
    param([string]$ArtifactsRoot, [string]$Path)
    $root = [System.IO.Path]::GetFullPath($ArtifactsRoot)
    $full = [System.IO.Path]::GetFullPath($Path)
    if (-not (Test-PathWithin $root $full)) {
        throw "path is outside the artifacts root: $full"
    }
    return $full
}

Write-Host "Repository: $script:RepoRoot"
