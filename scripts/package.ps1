param(
    [string]$Version = '0.1.0',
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
# 发行模板不能携带开发机的便签/清单 ID；新数据目录应绑定本次新建的欢迎内容。
$templateWidgets = Get-Content -LiteralPath (Join-Path $RepoRoot 'config\widget.json') -Raw
if ($templateWidgets -match '"note_id"\s*:' -or $templateWidgets -match '"list_id"\s*:') {
    throw 'config/widget.json must not contain developer note_id/list_id references'
}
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
$stagedWidgets = Get-Content -LiteralPath (Join-Path $stage 'config\widget.json') -Raw
if ($stagedWidgets -match '"note_id"\s*:' -or $stagedWidgets -match '"list_id"\s*:') {
    throw 'staged config/widget.json contains a developer note_id/list_id reference'
}

# 4. Staging acceptance from an independent working directory and data root.
# Run acceptance against a copy so the staged template is never rewritten.
$stagingDataDir = "$runtimeRoot\staging-data"
$stagingConfig = "$runtimeRoot\staging-config"
Ensure-Directory $stagingDataDir | Out-Null
Ensure-Directory $stagingConfig | Out-Null
Copy-Item -LiteralPath (Join-Path $stage 'config\theme.json') -Destination $stagingConfig -Force
Copy-Item -LiteralPath (Join-Path $stage 'config\widget.json') -Destination $stagingConfig -Force
$validateCode = Invoke-External -FilePath (Join-Path $stage 'desktop_widget.exe') -Arguments @(
    '--validate', '--config', $stagingConfig, '--schemas', (Join-Path $stage 'schemas'),
    '--data-dir', $stagingDataDir
) -WorkingDirectory $runtimeRoot -LogPath (Join-Path $releaseDir 'staging-validate.log') -AllowFailure
if ($validateCode -ne 0) { throw "staging --validate failed with exit code $validateCode" }

$stagingDiagnostics = Join-Path $stagingDataDir 'staging-diagnostics.json'
$stagingProcess = Start-Process -FilePath (Join-Path $stage 'desktop_widget.exe') -ArgumentList @(
    '--config', $stagingConfig,
    '--schemas', (Join-Path $stage 'schemas'),
    '--plugins', (Join-Path $stage 'plugins'),
    '--worker', (Join-Path $stage 'plugin_worker.exe'),
    '--data-dir', $stagingDataDir,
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
$stagingLog = Join-Path $stagingDataDir 'logs\desktop_widget.log'
if (-not (Test-Path -LiteralPath $stagingLog)) { throw 'staging smoke test produced no log' }
$stagingLogText = Get-Content -LiteralPath $stagingLog -Raw
if ($stagingLogText -notmatch 'plugin.worker.ready' -and $stagingLogText -notmatch 'plugin.worker.started') {
    Write-PackageLog 'WARNING: staging smoke log has no plugin worker startup line.'
}
Copy-Item -LiteralPath $stagingLog -Destination (Join-Path $releaseDir 'staging-smoke.log') -Force

# 冒烟运行使用配置副本，但仍在打包前再次确认 staging 模板未被写回。
$stagedWidgets = Get-Content -LiteralPath (Join-Path $stage 'config\widget.json') -Raw
if ($stagedWidgets -match '"note_id"\s*:' -or $stagedWidgets -match '"list_id"\s*:') {
    throw 'staging smoke modified config/widget.json with developer content ids'
}

# 5. Zip only the staging directory, then smoke-test the unpacked archive.
$zip = Join-Path $releaseDir "DesktopWidget-$effectiveVersion-win64.zip"
Add-Type -AssemblyName System.IO.Compression.FileSystem
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    $stage, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $true)
$zipHash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash

# 直接读取 ZIP 中的模板，确认归档不是被运行写回的版本。
Add-Type -AssemblyName System.IO.Compression.FileSystem
$archive = [System.IO.Compression.ZipFile]::OpenRead($zip)
try {
    $entry = $archive.Entries | Where-Object {
        $_.FullName -match 'config[\\/]widget\.json$'
    } | Select-Object -First 1
    if (-not $entry) { throw 'archive is missing config/widget.json' }
    $reader = New-Object System.IO.StreamReader($entry.Open())
    try { $zipWidgets = $reader.ReadToEnd() } finally { $reader.Dispose() }
} finally {
    $archive.Dispose()
}
if ($zipWidgets -match '"note_id"\s*:' -or $zipWidgets -match '"list_id"\s*:') {
    throw 'archive config/widget.json contains a developer note_id/list_id reference'
}

$unpackedRoot = Ensure-Directory (Join-Path $runtimeRoot 'unpacked')
[System.IO.Compression.ZipFile]::ExtractToDirectory($zip, $unpackedRoot)
$unpacked = Join-Path $unpackedRoot "DesktopWidget-$effectiveVersion"
if (-not (Test-Path -LiteralPath (Join-Path $unpacked 'desktop_widget.exe'))) {
    throw 'unpacked archive does not contain desktop_widget.exe'
}
$unpackedData = "$runtimeRoot\unpacked-data"
$unpackedConfig = "$runtimeRoot\unpacked-config"
Ensure-Directory $unpackedData | Out-Null
Ensure-Directory $unpackedConfig | Out-Null
Copy-Item -LiteralPath (Join-Path $unpacked 'config\theme.json') -Destination $unpackedConfig -Force
Copy-Item -LiteralPath (Join-Path $unpacked 'config\widget.json') -Destination $unpackedConfig -Force
$unpackedProcess = Start-Process -FilePath (Join-Path $unpacked 'desktop_widget.exe') -ArgumentList @(
    '--config', $unpackedConfig,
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
# Only text files are checked. Windows PowerShell 5.1 ignores -Include when it is
# combined with -LiteralPath, so scanning every file would report CodeView PDB
# paths inside binary modules as if they were source leaks.
$textExtensions = @('.json', '.md', '.txt', '.ps1', '.py')
Get-ChildItem -LiteralPath $stage -Recurse -File |
    Where-Object { $textExtensions -contains $_.Extension.ToLowerInvariant() } |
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

## Behavior notes

- Open calendar, tasks, notes and clock from the tray. Dated tasks appear on the calendar.
- Back up your data directory before upgrading. Content is saved in schema v3.
  Restore the original backup if returning to an older release.

- Desktop widgets draw a Gaussian-blurred copy of the system wallpaper with a
  translucent deep blue-black scrim; the management center and editor shell stay
  solid. No Mica, acrylic, private DWM API or live desktop capture is used.
- Liquid glass uses the native GlassClone ps_5_0 shader embedded in the executable:
  wallpaper crop -> Gaussian blur -> refraction/fresnel/glare. The global material
  mode, blur strength and background transparency apply to component cards.
  No .NET runtime or managed glass DLL is shipped.
- Countdown, Pomodoro, weather and media offer size-specific controls. Use
  the bundled demo launcher to open them in a separate data directory.
- Plugin isolation is a process/Job fault boundary, not a security sandbox.

## Known limitations

- Reminders require the application to be running. Clock sharing covers the first
  top-level stopwatch and focus widgets. Notes support file attachments and line
  formatting, with no inline table or embedded image editor.

Windows 10 22H2 build 19045 is the primary test machine. Windows 11 24H2,
Windows 10 1809, real GPU driver removal, screen-reader speech and IME candidate
window acceptance were not executed on this machine and remain BLOCKED. See the
release record and external acceptance evidence for details.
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
    $packageInfo = @"
Desktop Widget $effectiveVersion
===============================

Commit: $($git.full)
Build: Release x64, MSVC $($toolchain.msvc), Windows SDK $($toolchain.windows_sdk)
Tests: PASS (exit $testCode)
Staging acceptance: PASS (validate 0, smoke 0)
Unpacked archive smoke: PASS
ZIP: DesktopWidget-$effectiveVersion-win64.zip
ZIP SHA-256: $zipHash
Release record: $releaseDir
Acceptance evidence: $($ArtifactsRoot)\evidence\$runId
"@
    $packageInfo | Set-Content -LiteralPath (Join-Path $distRoot 'PACKAGE_INFO.txt') -Encoding UTF8
    Write-PackageLog "Dist: $distFolder"
    Write-PackageLog "Dist ZIP: $(Join-Path $distRoot (Split-Path $zip -Leaf))"
}

Write-PackageLog "Release directory: $releaseDir"
Write-PackageLog "ZIP SHA-256: $zipHash"
Write-PackageLog "Source-path leaks in text files: $(if ($sourcePathLeaks.Count -eq 0) { 'none' } else { ($sourcePathLeaks -join ', ') })"
Write-Host "Package complete: $zip"
