param(
    [string]$ArtifactsRoot = '',
    [string[]]$Targets = @('build', 'test-runs', 'runtime', 'staging', 'cache', 'logs'),
    [switch]$Apply,
    [switch]$IncludeReleases
)

. (Join-Path $PSScriptRoot 'common.ps1')

$RepoRoot = Get-RepoRoot
$ArtifactsRoot = Resolve-ArtifactsRoot $ArtifactsRoot
Write-Host "Artifacts root: $ArtifactsRoot"
if (-not (Test-Path -LiteralPath $ArtifactsRoot)) {
    Write-Host 'Artifacts root does not exist; nothing to clean.'
    exit 0
}
if ($IncludeReleases) { $Targets += 'releases' }

$failed = $false
foreach ($target in $Targets) {
    $path = Join-Path $ArtifactsRoot $target
    try {
        $safe = Assert-SafeDeleteTarget -ArtifactsRoot $ArtifactsRoot -Target $path
        if (-not (Test-Path -LiteralPath $safe)) {
            Write-Host "SKIP   $safe (does not exist)"
            continue
        }
        $size = (Get-ChildItem -LiteralPath $safe -Recurse -File -ErrorAction SilentlyContinue |
            Measure-Object -Property Length -Sum).Sum
        if ($null -eq $size) { $size = 0 }
        if ($Apply) {
            Write-Host ("DELETE {0} ({1:N2} MiB)" -f $safe, ($size / 1MB))
            Remove-Item -LiteralPath $safe -Recurse -Force
        } else {
            Write-Host ("PREVIEW {0} ({1:N2} MiB) - pass -Apply to delete" -f $safe, ($size / 1MB))
        }
    } catch {
        $failed = $true
        Write-Host "REFUSED $path"
        Write-Host "        $($_.Exception.Message)"
    }
}

if (-not $Apply) {
    Write-Host 'Preview only. No files were deleted.'
}
if ($failed) { exit 1 }
exit 0
