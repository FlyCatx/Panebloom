# 独立实例往返测试。使用全新路径，不创建快捷方式，不启动用户界面。
param([Parameter(Mandatory)][string]$Installer,[Parameter(Mandatory)][string]$ArtifactsRoot)
. (Join-Path $PSScriptRoot common.ps1)
$ErrorActionPreference='Stop'
$run=Ensure-Directory (Join-Path $ArtifactsRoot "runtime/acceptance/$(New-RunId)")
$dest=Join-Path $run '安装 test'
$uninstaller=Join-Path $dest 'unins000.exe'
function Invoke-SetupTest([string]$File,[string]$Name,[string[]]$Options){
    $log=Join-Path $run "$Name.log"
    $arguments=@('/VERYSILENT','/SUPPRESSMSGBOXES','/NORESTART',"/LOG=""$log""")+$Options
    $proc=Start-Process -FilePath $File -ArgumentList $arguments -WindowStyle Hidden -PassThru
    if(!$proc.WaitForExit(60000)){throw "Timed out: $log"}
    if($proc.ExitCode -ne 0){throw "Exit $($proc.ExitCode): $log"}
}
if(Test-Path -LiteralPath $dest){throw 'Test target exists'}
try{
    foreach($lang in 'zh','en'){
        Invoke-SetupTest $Installer "setup-$lang" @("/LANG=$lang","/DIR=""$dest""",'/MERGETASKS=!desktop,!startmenu')
        $ini=Get-Content -LiteralPath "$dest/installed.ini" -Raw
        if($ini -notmatch 'Instance=(PaneBloom-[a-f0-9]{64})'){throw "Missing instance ID in $run"}
        $id=$Matches[1]
        # Inno shortens long app IDs in uninstall key names.
        $keys=@(Get-ChildItem 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall' |
          Where-Object { $_.PSChildName.StartsWith($id.Substring(0,32)) -and
            ([string]$_.GetValue('InstallLocation')).TrimEnd('\') -eq $dest })
        if($keys.Count -ne 1){throw "Invalid registration $id"}
        $reg=$keys[0].PSPath
        if(!(Test-Path -LiteralPath "$dest/panebloom.exe") -or $ini -notmatch 'Language=zh-CN'){throw 'Missing files or lost install language'}
    }
}finally{
    if(Test-Path -LiteralPath $uninstaller){Invoke-SetupTest $uninstaller 'uninstall' @()}
}
# Inno 删除自身的操作由卸载进程退出后的清理步骤完成。
for($i=0;$i -lt 100;++$i){
    if(!(Test-Path -LiteralPath $dest) -and !(Test-Path -LiteralPath $reg)){break}
    Start-Sleep -Milliseconds 100
}
if((Test-Path -LiteralPath $uninstaller) -or (Test-Path -LiteralPath "$dest/panebloom.exe") -or
   (Test-Path -LiteralPath $reg)){throw 'Uninstall incomplete'}
"Installer and upgrade passed: $run"
