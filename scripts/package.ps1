param(
    [string]$Version = '',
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
if (-not $Version) { $Version = $versionFile }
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
$stage = Join-Path $stagingParent "PaneBloom-$effectiveVersion"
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
    ReleaseOnly = [bool]$SkipTests
}
& (Join-Path $PSScriptRoot 'build.ps1') @buildParameters
if ($LASTEXITCODE -ne 0) { throw 'release-candidate build failed' }

# 2. Automated tests from the same build.
$testCode = $null
if (-not $SkipTests) {
    $testCode = Invoke-External -FilePath $ctest -Arguments @(
        '--test-dir', $buildDir, '-C', 'Release', '--output-on-failure', '-V'
    ) -LogPath (Join-Path $releaseDir 'ctest.log') -AllowFailure
    if ($testCode -ne 0) { throw "release-candidate tests failed with exit code $testCode" }
} else {
    Write-PackageLog 'WARNING: -SkipTests supplied; acceptance cannot be called complete.'
}

$glass = Join-Path $buildDir 'liquid_glass.cso'
$glassHash = (Get-FileHash -LiteralPath $glass).Hash
$legacyShader = Join-Path $RepoRoot 'third_party/liquidglass_clone/shader_00.cso'
# 3. Install-rule staging (explicit whitelist, never a build directory).
Invoke-External -FilePath $cmake -Arguments @(
    '--install', $buildDir, '--config', 'Release', '--prefix', $stage
) -LogPath (Join-Path $releaseDir 'install.log')
foreach ($required in @('panebloom.exe', 'PawnIOLib.dll', 'plugin_worker.exe', 'config\widget.json',
                        'config\theme.json', 'schemas\widget.schema.json',
                        'plugins\sample_rect\sample_rect.dll', 'resources\language.ini', 'licenses\LICENSE')) {
    if (-not (Test-Path -LiteralPath (Join-Path $stage $required))) {
        throw "staging whitelist is missing $required"
    }
}
$binaryEncoding = [Text.Encoding]::GetEncoding(28591)
$exeBytes = $binaryEncoding.GetString([IO.File]::ReadAllBytes((Join-Path $stage 'panebloom.exe')))
$shaderBytes = $binaryEncoding.GetString([IO.File]::ReadAllBytes($glass))
if (!$shaderBytes.StartsWith('DXBC') -or !$exeBytes.Contains($shaderBytes) -or
    $exeBytes.Contains($binaryEncoding.GetString([IO.File]::ReadAllBytes($legacyShader))) -or
    (Get-ChildItem $stage -Recurse -Filter '*.cso')) {
    throw 'Unexpected or missing embedded glass shader'
}
Write-PackageLog "Embedded PaneGlass SHA256 $glassHash"
# 安装后和冒烟运行后均检查同一套文件及默认配置约束。
function Assert-StagedTemplate {
    $resourceVersion = (Get-Item -LiteralPath (Join-Path $stage 'panebloom.exe')).VersionInfo.ProductVersion
    if ($resourceVersion -ne $Version) { throw "Windows product version $resourceVersion differs from $Version" }
    $unexpected = Get-ChildItem -LiteralPath $stage -Recurse -File | Where-Object {
        $_.Name -notin @('apply-update.ps1','LICENSE','THIRD_PARTY_NOTICES.md') -and $_.Extension -notin @('.exe','.dll','.json','.ini')
    }
    if ($unexpected) { throw "Unexpected release files: $($unexpected.Name)" }
    $stagedWidgets = Get-Content -LiteralPath (Join-Path $stage 'config\widget.json') -Raw
    if ($stagedWidgets -match '"note_id"\s*:' -or $stagedWidgets -match '"list_id"\s*:') {
        throw 'staged config/widget.json contains a developer note_id/list_id reference'
    }
}
Assert-StagedTemplate

$validateCode = $null
$stagingProcess = $unpackedProcess = @{ExitCode=$null}
$unpacked = $null
if (-not $SkipTests) {
# 4. Staging acceptance from an independent working directory and data root.
# Run acceptance against a copy so the staged template is never rewritten.
$stagingDataDir = "$runtimeRoot\staging-data"
$stagingConfig = "$runtimeRoot\staging-config"
Ensure-Directory $stagingDataDir | Out-Null
Ensure-Directory $stagingConfig | Out-Null
Copy-Item -LiteralPath (Join-Path $stage 'config\theme.json') -Destination $stagingConfig -Force
Copy-Item -LiteralPath (Join-Path $stage 'config\widget.json') -Destination $stagingConfig -Force
$validateCode = Invoke-External -FilePath (Join-Path $stage 'panebloom.exe') -Arguments @(
    '--validate', '--config', $stagingConfig, '--schemas', (Join-Path $stage 'schemas'),
    '--data-dir', $stagingDataDir
) -WorkingDirectory $runtimeRoot -LogPath (Join-Path $releaseDir 'staging-validate.log') -AllowFailure
if ($validateCode -ne 0) { throw "staging --validate failed with exit code $validateCode" }

$stagingDiagnostics = Join-Path $stagingDataDir 'staging-diagnostics.json'
$stagingProcess = Start-Process -FilePath (Join-Path $stage 'panebloom.exe') -ArgumentList @(
    '--config', $stagingConfig,
    '--schemas', (Join-Path $stage 'schemas'),
    '--plugins', (Join-Path $stage 'plugins'),
    '--worker', (Join-Path $stage 'plugin_worker.exe'),
    '--data-dir', $stagingDataDir,
    '--no-tray',
    '--exit-after', '6000',
    '--diagnostics', $stagingDiagnostics
) -WorkingDirectory $runtimeRoot -WindowStyle Hidden -PassThru
if (-not $stagingProcess.WaitForExit(30000)) {
    $stagingProcess.Kill()
    throw 'staging smoke test timed out'
}
if ($stagingProcess.ExitCode -ne 0) {
    throw "staging smoke test exited with $($stagingProcess.ExitCode)"
}
$stagingLog = Join-Path $stagingDataDir 'logs\panebloom.log'
if (-not (Test-Path -LiteralPath $stagingLog)) { throw 'staging smoke test produced no log' }
$stagingLogText = Get-Content -LiteralPath $stagingLog -Raw
if ($stagingLogText -notmatch 'plugin\.catalog\.ready') {
    throw 'staging smoke did not initialize the plugin catalog'
}
Copy-Item -LiteralPath $stagingLog -Destination (Join-Path $releaseDir 'staging-smoke.log') -Force

# 冒烟运行使用配置副本，但仍在打包前再次确认 staging 模板未被写回。
Assert-StagedTemplate
}
# 验证 Lite 词典和引擎摘要，模型独立验收。
& (Join-Path $PSScriptRoot 'offline.ps1') -ArtifactsRoot $ArtifactsRoot -Destination (Join-Path $stage 'offline')
# 清单随更新助手保存，升级时只按文本读取，避免额外的根目录清单。
$inventory = Get-ChildItem -LiteralPath $stage -File -Recurse | ForEach-Object {
    $_.FullName.Substring($stage.Length).TrimStart('\')
}
$helper = Join-Path $stage 'resources\apply-update.ps1'
$entries = $inventory | Sort-Object | ForEach-Object { "# PaneBloomFile: $_" }
[IO.File]::AppendAllLines($helper, [string[]](@('') + $entries), [Text.UTF8Encoding]::new($false))
& (Join-Path $PSScriptRoot 'build-installer.ps1') -Stage $stage -ReleaseDir $releaseDir -Version $effectiveVersion -ArtifactsRoot $ArtifactsRoot
$setup = Join-Path $releaseDir "PaneBloom-$effectiveVersion-win64-Setup.exe"
$setupHash = (Get-FileHash -LiteralPath $setup -Algorithm SHA256).Hash
# 5. Zip only the staging directory, then smoke-test the unpacked archive.
$zip = Join-Path $releaseDir "PaneBloom-$effectiveVersion-win64.zip"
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

if (-not $SkipTests) {
$unpackedRoot = Ensure-Directory (Join-Path $runtimeRoot 'unpacked')
[System.IO.Compression.ZipFile]::ExtractToDirectory($zip, $unpackedRoot)
$unpacked = Join-Path $unpackedRoot "PaneBloom-$effectiveVersion"
if (-not (Test-Path -LiteralPath (Join-Path $unpacked 'panebloom.exe'))) {
    throw 'unpacked archive does not contain panebloom.exe'
}
$unpackedData = "$runtimeRoot\unpacked-data"
$unpackedConfig = "$runtimeRoot\unpacked-config"
Ensure-Directory $unpackedData | Out-Null
Ensure-Directory $unpackedConfig | Out-Null
Copy-Item -LiteralPath (Join-Path $unpacked 'config\theme.json') -Destination $unpackedConfig -Force
# 仅在解压验收副本启用示例实例，验证按需启动，不修改发行默认布局。
$smokeConfig = Get-Content (Join-Path $unpacked 'config\widget.json') -Raw -Encoding UTF8 | ConvertFrom-Json
$fixture = Get-Content (Join-Path $RepoRoot 'tests\fixtures\evidence\widget.json') -Raw -Encoding UTF8 | ConvertFrom-Json
$smokeConfig.widgets += @($fixture.widgets | Where-Object { $_.id -eq 'plugin-rect' })
[IO.File]::WriteAllText((Join-Path $unpackedConfig 'widget.json'), ($smokeConfig | ConvertTo-Json -Depth 40), [Text.UTF8Encoding]::new($false))
$unpackedProcess = Start-Process -FilePath (Join-Path $unpacked 'panebloom.exe') -ArgumentList @(
    '--config', $unpackedConfig,
    '--schemas', (Join-Path $unpacked 'schemas'),
    '--plugins', (Join-Path $unpacked 'plugins'),
    '--worker', (Join-Path $unpacked 'plugin_worker.exe'),
    '--data-dir', $unpackedData,
    '--no-tray',
    '--exit-after', '4000',
    '--diagnostics', (Join-Path $unpackedData 'unpacked-diagnostics.json')
) -WorkingDirectory $runtimeRoot -WindowStyle Hidden -PassThru
if (-not $unpackedProcess.WaitForExit(30000)) {
    $unpackedProcess.Kill()
    throw 'unpacked smoke test timed out'
}
if ($unpackedProcess.ExitCode -ne 0) {
    throw "unpacked smoke test exited with $($unpackedProcess.ExitCode)"
}
Copy-Item -LiteralPath (Join-Path $unpackedData 'logs\panebloom.log') `
    -Destination (Join-Path $releaseDir 'unpacked-smoke.log') -Force
if ((Get-Content (Join-Path $releaseDir 'unpacked-smoke.log') -Raw) -notmatch 'plugin\.worker\.ready') {
    throw 'unpacked sample plugin worker did not become ready'
}

& (Join-Path $buildDir 'bin/Release/dw_offline_smoke.exe') (Join-Path $unpacked 'offline') |
    Set-Content -LiteralPath (Join-Path $releaseDir 'offline-ipc.log') -Encoding UTF8
if($LASTEXITCODE -ne 0){throw "Unpacked offline IPC test failed"}
Write-PackageLog "Unpacked Lite dictionary: PASS"
}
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
        glass_shader_sha256 = $glassHash
    }
    tests = [ordered]@{
        skipped = [bool]$SkipTests
        exit_code = $testCode
        log = if (!$SkipTests) {Join-Path $releaseDir 'ctest.log'}
    }
    acceptance = [ordered]@{
        staging_validate_exit_code = $validateCode
        staging_smoke_exit_code = $stagingProcess.ExitCode
        unpacked_smoke_exit_code = $unpackedProcess.ExitCode
        staging_log = if (!$SkipTests) {Join-Path $releaseDir 'staging-smoke.log'}
        unpacked_log = if (!$SkipTests) {Join-Path $releaseDir 'unpacked-smoke.log'}
        source_path_leaks = $sourcePathLeaks
    }
    artifacts = [ordered]@{
        stage = $stage
        zip = $zip
        setup = $setup
        setup_sha256 = $setupHash
        zip_sha256 = $zipHash
        unpacked = $unpacked
    }
    git_status = $git.status
}
Write-JsonFile -Path (Join-Path $releaseDir 'metadata.json') -Value $metadata

# 从仓库更新日志取本版条目，避免打包脚本维护第二份历史。
$history = Get-Content -LiteralPath (Join-Path $RepoRoot 'CHANGELOG.md') -Raw -Encoding UTF8
$heading = [regex]::Escape($Version)
$changes = [regex]::Match($history, "(?ms)^## $heading(?:[ \t]+[^\r\n]*)?\r?\n(.*?)(?=^## |\z)").Groups[1].Value.Trim()
if (-not $changes) { throw "No changelog entry for $Version" }
$notes = @"
# PaneBloom $effectiveVersion

Commit: $($git.full) ($($git.short))
Built: $((Get-Date).ToString('o'))
Platform: Windows x64
Build: Release, MSVC $($toolchain.msvc), Windows SDK $($toolchain.windows_sdk)
Tests: $(if ($SkipTests) { 'SKIPPED' } else { "PASS (exit $testCode)" })
Runtime checks: $(if ($SkipTests) { 'SKIPPED' } else { 'PASS' })

## Installation

Run the Windows x64 installer or extract the ZIP and run ``panebloom.exe``. The ``config`` directory next to
the executable contains the default widgets and theme; ``plugins`` contains the
sample native plugin packages. The host never loads a community plugin DLL in
process: ``plugin_worker.exe`` does.

## Changes in $effectiveVersion

$changes

## Behavior notes

- Double-click weather, clock or schedule cards to open their windows. Click a note to open Notes.
- Click the world map to choose nearby cities. Shift-click for the time preview.
- System Monitor is available from the tray or --monitor. Local application usage tracking
  is opt-in and independent of metric history. Process lists are never written to history.

- Open calendar, tasks, notes and clock from the tray. Dated tasks appear on the calendar.
- Back up your data directory before upgrading. Content is saved in schema v3.
  Restore the original backup if returning to an older release.

- Desktop widgets draw a Gaussian-blurred copy of the system wallpaper with a
  translucent neutral scrim; the management center and editor shell stay
  solid. No Mica, acrylic, private DWM API or live desktop capture is used.
- Liquid glass uses the native PaneGlass ps_5_0 shader embedded in the executable:
  wallpaper crop -> Gaussian blur -> refraction/fresnel/glare. The global material
  mode, blur strength and background transparency apply to component cards.
  No .NET runtime or managed glass DLL is shipped.
- Countdown, Pomodoro, weather and media offer size-specific controls.
- Plugin isolation is a process/Job fault boundary, not a security sandbox.

## Known limitations

- The offline clock catalog uses a curated city list. GPU shows the busiest engine and
  disk traffic is aggregated. Live device changes, media handover and mixed-DPI touch
  interactions require additional hardware validation.

- Reminders require the application to be running. Clock sharing covers the first
  top-level stopwatch and focus widgets. Notes support file attachments and line
  formatting, with no inline table or embedded image editor.

Automated checks cover the recorded build environment. Additional Windows versions,
physical GPU removal, screen reader output and mixed-DPI input need separate verification.
"@
$notes | Set-Content -LiteralPath (Join-Path $releaseDir 'release-notes.md') -Encoding UTF8

# 7. Optional dist copy (explicit user request), never a replacement for the
# unique release record.
if (-not [string]::IsNullOrWhiteSpace($OutputRoot)) {
    $distRoot = [System.IO.Path]::GetFullPath($OutputRoot)
    Ensure-Directory $distRoot | Out-Null
    $distFolder = Join-Path $distRoot "PaneBloom-$effectiveVersion"
    if (Test-Path -LiteralPath $distFolder) {
        if (-not $ForceOutput) { throw "output folder already exists: $distFolder (pass -ForceOutput)" }
        Remove-Item -LiteralPath $distFolder -Recurse -Force
    }
    Copy-Item -LiteralPath $stage -Destination $distFolder -Recurse -Force
    Copy-Item -LiteralPath $setup -Destination $distRoot
    foreach($package in @($setup,$zip)){
        $leaf=Split-Path $package -Leaf
        "$((Get-FileHash -LiteralPath $package).Hash)  $leaf" | Set-Content -LiteralPath (Join-Path $distRoot "$leaf.sha256") -Encoding ascii
    }
    Copy-Item -LiteralPath $zip -Destination (Join-Path $distRoot (Split-Path $zip -Leaf)) -Force
    # 诊断和发布记录只保留在 releases 目录。
    Write-PackageLog "Dist: $distFolder"
    Write-PackageLog "Dist ZIP: $(Join-Path $distRoot (Split-Path $zip -Leaf))"
}

Write-PackageLog "Release directory: $releaseDir"
Write-PackageLog "ZIP SHA-256: $zipHash"
Write-PackageLog "Source-path leaks in text files: $(if ($sourcePathLeaks.Count -eq 0) { 'none' } else { ($sourcePathLeaks -join ', ') })"
Write-Host "Package complete: $zip"
