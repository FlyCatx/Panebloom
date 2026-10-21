param(
    [string]$Version = '0.0.1',
    [string]$ArtifactsRoot = '',
    [string]$OutputRoot = '',
    [switch]$AllowDirty,
    [switch]$SkipTests,
    [switch]$ForceOutput
)

. (Join-Path $PSScriptRoot 'common.ps1')

$RepoRoot = Get-RepoRoot
$ArtifactsRoot = Resolve-ArtifactsRoot $ArtifactsRoot
$git = Get-GitInfo
$versionFile = (Get-Content -LiteralPath (Join-Path $RepoRoot 'VERSION') -Raw).Trim()
if ($versionFile -ne $Version) {
    throw "VERSION ($versionFile) does not match -Version ($Version)"
}
if ($git.dirty -and -not $AllowDirty) {
    throw 'the worktree is dirty; a formal release requires a clean commit (use -AllowDirty for a dev candidate)'
}
$effectiveVersion = if ($git.dirty) { "$Version-dirty" } else { $Version }
$runId = New-RunId
$releaseName = "$effectiveVersion-$($git.short)-$runId"
$buildDir = Join-Path $ArtifactsRoot "build\release-candidate\$runId"
$stagingParent = Ensure-Directory (Join-Path $ArtifactsRoot "staging\$releaseName")
$stage = Join-Path $stagingParent "DesktopWidget-$effectiveVersion"
$runtimeRoot = Ensure-Directory (Join-Path $ArtifactsRoot "runtime\acceptance\$runId")
$releaseDir = Ensure-Directory (Join-Path $ArtifactsRoot "releases\$releaseName")
$packageLog = Join-Path $releaseDir 'package.log'
$cmake = Get-CMakePath
$ctest = Get-CTestPath
$toolchain = Get-ToolchainInfo

function Write-PackageLog([string]$Text) {
    Add-Content -LiteralPath $packageLog -Value $Text -Encoding UTF8
    Write-Host $Text
}

Write-PackageLog "Release: $releaseName"
Write-PackageLog "Repository: $RepoRoot"
Write-PackageLog "Commit: $($git.full) (short $($git.short), dirty=$($git.dirty))"
Write-PackageLog "Build: $buildDir"
Write-PackageLog "Staging: $stage"
Write-PackageLog "Runtime: $runtimeRoot"

# 1. Independent release-candidate configure/build.
$buildArguments = @(
    '-Configuration', 'Release',
    '-ArtifactsRoot', $ArtifactsRoot,
    '-BuildDir', $buildDir,
    '-Clean'
)
$buildParameters = @{
    Configuration = 'Release'
    ArtifactsRoot = $ArtifactsRoot
    BuildDir = $buildDir
    Clean = $true
}
& (Join-Path $PSScriptRoot 'build.ps1') @buildParameters
if ($LASTEXITCODE -ne 0) { throw 'release-candidate build failed' }

# 2. Automated tests from the same build.
$testCode = 0
if (-not $SkipTests) {
    $testCode = Invoke-External -FilePath $ctest -Arguments @(
        '--test-dir', $buildDir, '-C', 'Release', '--output-on-failure', '-V'
    ) -LogPath (Join-Path $releaseDir 'ctest.log') -AllowFailure
    if ($testCode -ne 0) { throw "release-candidate tests failed with exit code $testCode" }
} else {
    Write-PackageLog 'WARNING: -SkipTests supplied; acceptance cannot be called complete.'
}

# 3. Install-rule staging (explicit whitelist, never a build directory).
Invoke-External -FilePath $cmake -Arguments @(
    '--install', $buildDir, '--config', 'Release', '--prefix', $stage
) -LogPath (Join-Path $releaseDir 'install.log')
foreach ($required in @('desktop_widget.exe', 'plugin_worker.exe', 'config\widget.json',
                        'config\theme.json', 'schemas\widget.schema.json',
                        'plugins\sample_rect\sample_rect.dll', 'README.md', 'LICENSE')) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $required))) {
        throw "staging whitelist is missing $required"
    }
}

# 4. Staging acceptance from an independent working directory and data root.
$stagingData = Ensure-Directory (Join-Path $runtimeRoot 'staging-data')
$validateCode = Invoke-External -FilePath (Join-Path $stage 'desktop_widget.exe') -Arguments @(
    '--validate', '--config', (Join-Path $stage 'config'), '--schemas', (Join-Path $stage 'schemas'),
    '--data-dir', $stagingData
) -WorkingDirectory $runtimeRoot -LogPath (Join-Path $releaseDir 'staging-validate.log') -AllowFailure
if ($validateCode -ne 0) { throw "staging --validate failed with exit code $validateCode" }

$stagingDiagnostics = Join-Path $stagingData 'staging-diagnostics.json'
$stagingProcess = Start-Process -FilePath (Join-Path $stage 'desktop_widget.exe') -ArgumentList @(
    '--config', (Join-Path $stage 'config'),
    '--schemas', (Join-Path $stage 'schemas'),
    '--plugins', (Join-Path $stage 'plugins'),
    '--worker', (Join-Path $stage 'plugin_worker.exe'),
    '--data-dir', $stagingData,
    '--no-tray',
    '--exit-after', '6000',
    '--diagnostics', $stagingDiagnostics
) -WorkingDirectory $runtimeRoot -PassThru
if (-not $stagingProcess.WaitForExit(30000)) {
    $stagingProcess.Kill()
    throw 'staging smoke test timed out'
}
if ($stagingProcess.ExitCode -ne 0) {
    throw "staging smoke test exited with $($stagingProcess.ExitCode)"
}
$stagingLog = Join-Path $stagingData 'logs\desktop_widget.log'
if (-not (Test-Path -LiteralPath $stagingLog)) { throw 'staging smoke test produced no log' }
$stagingLogText = Get-Content -LiteralPath $stagingLog -Raw
if ($stagingLogText -notmatch 'plugin.worker.ready' -and $stagingLogText -notmatch 'plugin.worker.started') {
    Write-PackageLog 'WARNING: staging smoke log has no plugin worker startup line.'
}
Copy-Item -LiteralPath $stagingLog -Destination (Join-Path $releaseDir 'staging-smoke.log') -Force

# 5. Zip only the staging directory, then smoke-test the unpacked archive.
$zip = Join-Path $releaseDir "DesktopWidget-$effectiveVersion-win64.zip"
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $stage, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $true)
$zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash

$unpackedRoot = Ensure-Directory (Join-Path $runtimeRoot 'unpacked')
[System.IO.Compression.ZipFile]::ExtractToDirectory($zip, $unpackedRoot)
$unpacked = Join-Path $unpackedRoot "DesktopWidget-$effectiveVersion"
if (-not (Test-Path -LiteralPath (Join-Path $unpacked 'desktop_widget.exe'))) {
    throw 'unpacked archive does not contain desktop_widget.exe'
}
$unpackedData = Ensure-Directory (Join-Path $runtimeRoot 'unpacked-data')
$unpackedProcess = Start-Process -FilePath (Join-Path $unpacked 'desktop_widget.exe') -ArgumentList @(
    '--config', (Join-Path $unpacked 'config'),
    '--schemas', (Join-Path $unpacked 'schemas'),
    '--plugins', (Join-Path $unpacked 'plugins'),
    '--worker', (Join-Path $unpacked 'plugin_worker.exe'),
    '--data-dir', $unpackedData,
    '--no-tray',
    '--exit-after', '4000',
    '--diagnostics', (Join-Path $unpackedData 'unpacked-diagnostics.json')
) -WorkingDirectory $runtimeRoot -PassThru
if (-not $unpackedProcess.WaitForExit(30000)) {
    $unpackedProcess.Kill()
    throw 'unpacked smoke test timed out'
}
if ($unpackedProcess.ExitCode -ne 0) {
    throw "unpacked smoke test exited with $($unpackedProcess.ExitCode)"
}
Copy-Item -LiteralPath (Join-Path $unpackedData 'logs\desktop_widget.log') `
    -Destination (Join-Path $releaseDir 'unpacked-smoke.log') -Force

# 6. Hashes and metadata.
$hashLines = New-Object System.Collections.Generic.List[string]
Get-ChildItem -LiteralPath $stage -Recurse -File | Sort-Object FullName | ForEach-Object {
    $relative = $_.FullName.Substring($stage.Length).TrimStart('\')
    $hash = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
    $hashLines.Add("$hash  $relative")
}
$hashLines | Set-Content -LiteralPath (Join-Path $releaseDir 'SHA256SUMS.txt') -Encoding ASCII

$sourcePathLeaks = @()
Get-ChildItem -LiteralPath $stage -Recurse -File -Include *.json, *.md, *.txt, *.ps1, *.py |
    ForEach-Object {
        $text = Get-Content -LiteralPath $_.FullName -Raw -ErrorAction SilentlyContinue
        if ($text -and $text.Contains($RepoRoot)) {
            $sourcePathLeaks += $_.FullName.Substring($stage.Length).TrimStart('\')
        }
    }

$metadata = [ordered]@{
    name = $releaseName
    version = $Version
    effective_version = $effectiveVersion
    commit = $git.full
    short_commit = $git.short
    dirty = $git.dirty
    run_id = $runId
    built_at = (Get-Date).ToString('o')
    timezone = [System.TimeZoneInfo]::Local.Id
    platform = 'Windows x64'
    toolchain = $toolchain
    build = [ordered]@{
        directory = $buildDir
        configuration = 'Release'
        install_prefix = $stage
    }
    tests = [ordered]@{
        skipped = [bool]$SkipTests
        exit_code = $testCode
        log = (Join-Path $releaseDir 'ctest.log')
    }
    acceptance = [ordered]@{
        staging_validate_exit_code = $validateCode
        staging_smoke_exit_code = $stagingProcess.ExitCode
        unpacked_smoke_exit_code = $unpackedProcess.ExitCode
        staging_log = (Join-Path $releaseDir 'staging-smoke.log')
        unpacked_log = (Join-Path $releaseDir 'unpacked-smoke.log')
        source_path_leaks = $sourcePathLeaks
    }
    artifacts = [ordered]@{
        stage = $stage
        zip = $zip
        zip_sha256 = $zipHash
        unpacked = $unpacked
    }
    git_status = $git.status
}
Write-JsonFile -Path (Join-Path $releaseDir 'metadata.json') -Value $metadata

$notes = @"
# Desktop Widget $effectiveVersion

Commit: $($git.full) ($($git.short))
Built: $((Get-Date).ToString('o'))
Platform: Windows x64
Build: Release, MSVC $($toolchain.msvc), Windows SDK $($toolchain.windows_sdk)
Tests: $(if ($SkipTests) { 'SKIPPED' } else { "PASS (exit $testCode)" })
Staging acceptance: PASS
Unpacked archive smoke: PASS

## Installation

Extract the ZIP and run ``desktop_widget.exe``. The ``config`` directory next to
the executable contains the default widgets and theme; ``plugins`` contains the
sample native plugin packages. The host never loads a community plugin DLL in
process: ``plugin_worker.exe`` does.

## Known limitations

See ``docs/LIMITATIONS.md``. This build is a 0.0.1 development release; Windows 11
24H2 and real driver-removal acceptance are BLOCKED on the build machine
(Windows 10 22H2 build 19045).
"@
$notes | Set-Content -LiteralPath (Join-Path $releaseDir 'release-notes.md') -Encoding UTF8

# 7. Optional dist copy (explicit user request), never a replacement for the
# unique release record.
if (-not [string]::IsNullOrWhiteSpace($OutputRoot)) {
    $distRoot = [System.IO.Path]::GetFullPath($OutputRoot)
    Ensure-Directory $distRoot | Out-Null
    $distFolder = Join-Path $distRoot "DesktopWidget-$effectiveVersion"
    if (Test-Path -LiteralPath $distFolder) {
        if (-not $ForceOutput) { throw "output folder already exists: $distFolder (pass -ForceOutput)" }
        Remove-Item -LiteralPath $distFolder -Recurse -Force
    }
    Copy-Item -LiteralPath $stage -Destination $distFolder -Recurse -Force
    Copy-Item -LiteralPath $zip -Destination (Join-Path $distRoot (Split-Path $zip -Leaf)) -Force
    Copy-Item -LiteralPath (Join-Path $releaseDir 'SHA256SUMS.txt') -Destination $distRoot -Force
    Copy-Item -LiteralPath (Join-Path $releaseDir 'metadata.json') -Destination $distRoot -Force
    Copy-Item -LiteralPath (Join-Path $releaseDir 'release-notes.md') -Destination $distRoot -Force
    Write-PackageLog "Dist: $distFolder"
    Write-PackageLog "Dist ZIP: $(Join-Path $distRoot (Split-Path $zip -Leaf))"
}

Write-PackageLog "Release directory: $releaseDir"
Write-PackageLog "ZIP SHA-256: $zipHash"
Write-PackageLog "Source-path leaks in text files: $(if ($sourcePathLeaks.Count -eq 0) { 'none' } else { ($sourcePathLeaks -join ', ') })"
Write-Host "Package complete: $zip"
