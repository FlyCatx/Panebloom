# 从已验证的白名单暂存目录编译；只解包固定版本工具，不注册或运行安装器。
param([Parameter(Mandatory)][string]$Stage, [Parameter(Mandatory)][string]$ReleaseDir,
      [Parameter(Mandatory)][string]$Version, [string]$ArtifactsRoot)
. (Join-Path $PSScriptRoot common.ps1)
$cache = Ensure-Directory (Join-Path (Resolve-ArtifactsRoot $ArtifactsRoot) 'cache\inno')
$stage = (Resolve-Path -LiteralPath $Stage).Path
$releaseDir = (Resolve-Path -LiteralPath $ReleaseDir).Path
if ($Version -notmatch '^\d+\.\d+\.\d+(-build\d+)?(-dirty)?$') {throw 'Invalid version'}
$output = Join-Path $releaseDir "PaneBloom-$Version-win64-Setup.exe"
if (Test-Path -LiteralPath $output) {throw 'Installer already exists'}
foreach ($file in 'panebloom.exe','panebloom_login.exe','plugin_worker.exe','resources\language.ini','resources\apply-update.ps1','config\widget.json') {
    if (!(Test-Path -LiteralPath (Join-Path $stage $file) -PathType Leaf)) {throw "Missing $file"}
}
foreach ($file in 'installed.ini','data','logs','cache') {
    if (Test-Path -LiteralPath (Join-Path $stage $file)) {throw "Unexpected $file"}
}
function Get-PinnedResource($name,$url,$sha) {
    $path = Join-Path $cache $name
    if (!(Test-Path -LiteralPath $path)) { Invoke-WebRequest -UseBasicParsing -Uri $url -OutFile $path -TimeoutSec 90 }
    if ((Get-FileHash -LiteralPath $path -Algorithm SHA256).Hash -ne $sha) { throw "Invalid $name" }
    return $path
}
$archive = Get-PinnedResource 'inno.zip' 'https://api.nuget.org/v3-flatcontainer/tools.innosetup/6.7.3/tools.innosetup.6.7.3.nupkg' 'F780898E402FF80612CC8D9FCB8C6E02932BD1CB4C900FFDAA31F9341CFB49F4'
$zh = Get-PinnedResource 'zh.isl' 'https://raw.githubusercontent.com/kira-96/Inno-Setup-Chinese-Simplified-Translation/1ff90acc4ed4aee82b1cda43253243deee3daed4/ChineseSimplified.isl' 'BF0751FA176569C6FAA2F6E17ED2734617BEF325D5CC06EAE030FDD0258EE778'
$toolDir = Join-Path $cache (New-RunId)
Add-Type -AssemblyName System.IO.Compression.FileSystem
[IO.Compression.ZipFile]::ExtractToDirectory($archive,$toolDir)
$compiler = Join-Path $toolDir 'tools\ISCC.exe'
& $compiler '/Q' "/DStage=$stage" "/DVersion=$Version" "/DChinese=$zh" "/O$releaseDir" (Join-Path $RepoRoot 'installer\PaneBloom.iss')
if ($LASTEXITCODE -ne 0 -or !(Test-Path -LiteralPath $output)) {throw 'Inno Setup compilation failed'}
Write-Host "Inno Setup 6.7.3 $output"
