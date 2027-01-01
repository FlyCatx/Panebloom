# Lite 仅内置词典和 Bergamot WASM，模型与运行时在设置中按需下载。
param([string]$ArtifactsRoot,[string]$Destination)
$ErrorActionPreference='Stop'
$cache=Join-Path $ArtifactsRoot 'cache'
New-Item -ItemType Directory -Path $cache,$Destination -Force | Out-Null
function Get-PinnedFile($name,$url,$hash){
    $file=Join-Path $cache $name
    if(!(Test-Path $file)){Invoke-WebRequest -Uri $url -OutFile $file -TimeoutSec 240}
    if((Get-FileHash -LiteralPath $file).Hash -ne $hash){throw "Invalid offline asset $name"}
    return $file
}
$source='https://raw.githubusercontent.com/skywind3000/ECDICT/master'
$csv=Get-PinnedFile ecdict.csv "$source/ecdict.csv" D1ECBDF9EE2B920AFB6F430CA6B6BB9F559588CF0DFF86E04BD255F9390843CC
Copy-Item (Get-PinnedFile LICENSE "$source/LICENSE" F8552DD246F61A4E064569EAE6194A01C6B3D63B03BF27C6CA863593C549ED0F) "$Destination/ECDICT-LICENSE.txt"
node "$PSScriptRoot/dictionary.cjs" $csv "$Destination/dictionary.tsv"
if($LASTEXITCODE){throw 'Dictionary generation failed'}
$archive=Get-PinnedFile berg.tgz 'https://registry.npmjs.org/@browsermt/bergamot-translator/-/bergamot-translator-0.4.9.tgz' 9011BE93222D839D7448FFDF00549D53CE8F541FD782FFC79779D1756397C41F
tar.exe -xf $archive -C $Destination package/worker package/package.json package/translator.js
if($LASTEXITCODE){throw 'Bergamot extraction failed'}
$worker="$Destination/package/worker"
'{"type":"commonjs"}'|Set-Content "$worker/package.json" -Encoding ascii
$js=[IO.File]::ReadAllText("$worker/translator-worker.js").Replace('readFile(url.pathname)',"readFile(require('node:url').fileURLToPath(url))").Replace('new URL(`file://${__filename}`)',"require('node:url').pathToFileURL(__filename)")
[IO.File]::WriteAllText("$worker/translator-worker.js",$js)
Copy-Item "$PSScriptRoot/translate.mjs","$PSScriptRoot/packs.json" $Destination
