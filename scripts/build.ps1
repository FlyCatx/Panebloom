param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [string]$ArtifactsRoot = '',
    [string]$BuildDir = '',
    [ValidateRange(1, 32)][int]$Parallelism = 4,
    [switch]$Clean,
    [switch]$ReleaseOnly,
    [bool]$StrictWarnings = $true,
    [switch]$WithTestPlugins
)

. (Join-Path $PSScriptRoot 'common.ps1')

$RepoRoot = Get-RepoRoot
$ArtifactsRoot = Resolve-ArtifactsRoot $ArtifactsRoot
if ([string]::IsNullOrWhiteSpace($BuildDir)) {
    $name = if ($Configuration -eq 'Debug') { 'dev-debug' } else { 'dev-release' }
    $BuildDir = Join-Path $ArtifactsRoot "build\$name"
}
$BuildDir = [System.IO.Path]::GetFullPath($BuildDir)
if (Test-PathWithin $RepoRoot $BuildDir) {
    throw "in-source builds are forbidden: $BuildDir"
}
if (-not (Test-PathWithin $ArtifactsRoot $BuildDir)) {
    throw "build directory must live under the artifacts root: $BuildDir"
}

if ($Clean -and (Test-Path -LiteralPath $BuildDir)) {
    $safe = Assert-SafeDeleteTarget -ArtifactsRoot $ArtifactsRoot -Target $BuildDir
    Write-Host "Removing build directory: $safe"
    Remove-Item -LiteralPath $safe -Recurse -Force
}

$runId = New-RunId
$logDir = Ensure-Directory (Join-Path $ArtifactsRoot "logs\build-$runId")
$logPath = Join-Path $logDir 'build.log'
$cmake = Get-CMakePath
$cmakeVersion = (& $cmake --version 2>$null | Select-Object -First 1)
$git = Get-GitInfo
$toolchain = Get-ToolchainInfo

$configureArguments = @(
    '-S', $RepoRoot,
    '-B', $BuildDir,
    '-G', 'Visual Studio 18 2026',
    '-A', 'x64',
    "-DDW_STRICT_WARNINGS=$(if ($StrictWarnings) { 'ON' } else { 'OFF' })",
    "-DDW_BUILD_TESTS=$(if ($ReleaseOnly) { 'OFF' } else { 'ON' })",
    "-DDW_BUILD_TEST_PLUGINS=$(if ($ReleaseOnly) { 'OFF' } else { 'ON' })"
)
$buildArguments = @('--build', $BuildDir, '--config', $Configuration, '--parallel', $Parallelism)

Write-Host "Building $Configuration into $BuildDir"
Invoke-External -FilePath $cmake -Arguments $configureArguments -LogPath $logPath
Invoke-External -FilePath $cmake -Arguments $buildArguments -LogPath $logPath

$metadata = [ordered]@{
    run_id = $runId
    configuration = $Configuration
    build_dir = $BuildDir
    artifacts_root = $ArtifactsRoot
    repository = $RepoRoot
    git = $git
    toolchain = $toolchain
    cmake_version = if ($cmakeVersion) { $cmakeVersion.Trim() } else { 'unknown' }
    started = (Get-Date).ToString('o')
    log = $logPath
    command = @{
        configure = $configureArguments
        build = $buildArguments
    }
}
Write-JsonFile -Path (Join-Path $logDir 'build-metadata.json') -Value $metadata
Write-Host "Build succeeded: $BuildDir"
Write-Host "Log: $logPath"
Write-Host "Metadata: $(Join-Path $logDir 'build-metadata.json')"
