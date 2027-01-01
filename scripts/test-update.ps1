# 在唯一的测试目录构造损坏包与路径穿越；不执行安装、应用或快捷方式操作。
param([string]$ArtifactsRoot)
. (Join-Path $PSScriptRoot common.ps1)
$work = Ensure-Directory (Join-Path (Resolve-ArtifactsRoot $ArtifactsRoot) "test-runs\$(New-RunId)\update")
$root = Ensure-Directory (Join-Path $work 'portable')
$file = Join-Path $work 'PaneBloom-1.0.0-build025-win64.zip'
Add-Type -AssemblyName System.IO.Compression.FileSystem
$zip = [IO.Compression.ZipFile]::Open($file,'Create')
try { [void]$zip.CreateEntry('PaneBloom-1.0.0-build025/../unsafe') } finally {$zip.Dispose()}
$helper = Join-Path $RepoRoot 'installer\apply-update.ps1'
foreach ($case in @(@{digest=('0'*64);reason='Digest mismatch'},@{digest=(Get-FileHash $file).Hash;reason='Invalid component'})) {
    try { & $helper -1 $file $root $case.digest; throw 'Unexpectedly accepted invalid package' }
    catch { if ($_.Exception.Message -ne $case.reason) {throw} }
}
if (Get-ChildItem -LiteralPath $root -Force) {throw 'Target was modified'}
Write-Host "Rejected invalid digest and traversal in $work"
# 测试夹具只有确认版本和立即退出两种行为，不加载实际应用或真实用户设置。
$fixture = Join-Path $work 'PaneBloom-1.0.0-build025'
$fixtureDir = Ensure-Directory $fixture
$probe = Join-Path $work 'probe.cs'
@"
using System;
using System.IO;
using System.Reflection;
[assembly: AssemblyInformationalVersion("1.0.0-build025")]
class Probe {
    static void Main() {
        if (!File.Exists("ack.enabled")) return;
        File.WriteAllText(Environment.GetEnvironmentVariable("PANEBLOOM_UPDATE_ACK"),"1.0.0-build025");
        System.Threading.Thread.Sleep(3200);
    }
}
"@ | Set-Content -LiteralPath $probe -Encoding UTF8
& "$env:windir\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe "/out:$fixtureDir\panebloom.exe" $probe
if ($LASTEXITCODE -ne 0) {throw 'Failed to compile the startup probe'}
$files=@('panebloom_login.exe','plugin_worker.exe','resources\language.ini','resources\apply-update.ps1','config\widget.json','panebloom.exe')
foreach ($item in $files) {
    $target=Join-Path $fixtureDir $item
    [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($target))
    if (!(Test-Path -LiteralPath $target)) {[IO.File]::WriteAllText($target,'fixture')}
}
@("") + ($files | ForEach-Object {"# PaneBloomFile: $_"}) | Add-Content -LiteralPath "$fixtureDir\resources\apply-update.ps1" -Encoding UTF8
$payload=Join-Path (Ensure-Directory "$work\checked") 'PaneBloom-1.0.0-build025-win64.zip'
[IO.Compression.ZipFile]::CreateFromDirectory($fixtureDir,$payload,'Optimal',$true)
$hash=(Get-FileHash -LiteralPath $payload).Hash
[IO.File]::WriteAllText("$root\panebloom.exe",'original')
[IO.File]::WriteAllText("$root\plugin_worker.exe",'user')
'panebloom.exe' | Set-Content -LiteralPath "$root\release-files.txt" -Encoding UTF8
try { & $helper -1 $payload $root $hash; throw 'User file replaced' }
catch { if ($_.Exception.Message -ne 'User file conflict') {throw} }
if ([IO.File]::ReadAllText("$root\plugin_worker.exe") -ne 'user') {throw 'User file changed'}
[IO.File]::Move("$root\plugin_worker.exe","$root\personal.txt")
# 已占用的旧文件不能导致一半文件留在新版本。
$busy=[IO.File]::Open("$root\panebloom.exe",'Open','Read','None')
try {
    try { & $helper -1 $payload $root $hash; throw 'Overwrote a locked target' }
    catch { if ($_.Exception.GetBaseException() -isnot [IO.IOException]) {throw} }
} finally { $busy.Dispose() }
if ([IO.File]::ReadAllText("$root\panebloom.exe") -ne 'original' -or
    (Test-Path -LiteralPath "$root\plugin_worker.exe")) {throw 'Locked target rollback failed'}
try { & $helper -1 $payload $root $hash; throw 'Missing startup acknowledgement' }
catch { if ($_.Exception.Message -ne 'New version exited before startup confirmation') {throw} }
if ([IO.File]::ReadAllText("$root\panebloom.exe") -ne 'original' -or
    (Test-Path -LiteralPath "$root\plugin_worker.exe")) {throw 'Rollback failed'}
[IO.File]::WriteAllText("$root\ack.enabled",'yes')
& $helper -1 $payload $root $hash
if ([IO.File]::ReadAllText("$root\personal.txt") -ne 'user' -or
    [IO.File]::ReadAllText("$root\plugin_worker.exe") -ne 'fixture') {throw 'Portable update failed'}
Write-Host "Verified file conflict, locked file, rollback and startup acknowledgement in $work"
