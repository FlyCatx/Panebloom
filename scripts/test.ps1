param(
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [string]$ArtifactsRoot = '',
    [string]$BuildDir = '',
    [string]$Filter = '',
    [switch]$SkipBuild,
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

$runId = New-RunId
$testRun = Ensure-Directory (Join-Path $ArtifactsRoot "test-runs\$runId")
$runtime = Ensure-Directory (Join-Path $ArtifactsRoot "runtime\acceptance\$runId")
$logPath = Join-Path $testRun 'test.log'
$ctest = Get-CTestPath
$gitBefore = Get-GitInfo
$started = (Get-Date).ToString('o')

if (-not $SkipBuild) {
    $buildParameters = @{
        Configuration = $Configuration
        ArtifactsRoot = $ArtifactsRoot
        BuildDir = $BuildDir
    }
    if ($WithTestPlugins) { $buildParameters['WithTestPlugins'] = $true }
    & (Join-Path $PSScriptRoot 'build.ps1') @buildParameters
    if ($LASTEXITCODE -ne 0) { throw 'build failed' }
}

$ctestArguments = @('--test-dir', $BuildDir, '-C', $Configuration, '--output-on-failure', '-V')
if (-not [string]::IsNullOrWhiteSpace($Filter)) {
    $ctestArguments += @('-R', $Filter)
}
$testCode = 0
try {
    $testCode = Invoke-External -FilePath $ctest -Arguments $ctestArguments -LogPath $logPath -AllowFailure
} catch {
    $_ | Out-String | Add-Content -LiteralPath $logPath -Encoding UTF8
    $testCode = 1
}

$resultsDir = Ensure-Directory (Join-Path $testRun 'results')
$resultFiles = Get-ChildItem -LiteralPath (Join-Path $BuildDir "test-work\$Configuration") -Filter '*-results.json' -ErrorAction SilentlyContinue
foreach ($file in $resultFiles) {
    Copy-Item -LiteralPath $file.FullName -Destination (Join-Path $resultsDir $file.Name) -Force
}

$gitAfter = Get-GitInfo
$changed = $false
if (($gitBefore.status -join "`n") -ne ($gitAfter.status -join "`n")) {
    $changed = $true
    Add-Content -LiteralPath $logPath -Value 'WARNING: git status changed during the test run.' -Encoding UTF8
}

$environment = [ordered]@{
    run_id = $runId
    configuration = $Configuration
    build_dir = $BuildDir
    artifacts_root = $ArtifactsRoot
    runtime_dir = $runtime
    test_run = $testRun
    started = $started
    finished = (Get-Date).ToString('o')
    command = @{
        ctest = $ctestArguments
    }
    exit_code = $testCode
    git_before = $gitBefore
    git_after = $gitAfter
    repository_changed_by_tests = $changed
    toolchain = Get-ToolchainInfo
    log = $logPath
}
Write-JsonFile -Path (Join-Path $testRun 'test-summary.json') -Value $environment

Write-Host "Test run: $testRun"
Write-Host "CTest exit code: $testCode"
if ($changed) {
    Write-Host 'Tests changed the repository worktree; see test-summary.json.'
    exit 1
}
exit $testCode
