# 只用专用配置运行，不触碰用户托管文件、语言或启动设置。
param([Parameter(Mandatory)][string]$Package,[Parameter(Mandatory)][string]$ArtifactsRoot,
      [int]$Seconds=15,[switch]$Baseline,[switch]$Minimize,[switch]$TwelveClocks,[switch]$GpuCounters)
. (Join-Path $PSScriptRoot common.ps1)
if($Seconds -lt 8 -or $Seconds -gt 180){throw 'Expected 8..180 seconds'}
$run=Ensure-Directory (Join-Path $ArtifactsRoot "runtime/acceptance/$(New-RunId)")
$exe=Join-Path $Package 'panebloom.exe'
$config=Join-Path $run 'config'
Copy-Item -LiteralPath (Join-Path $Package 'config') -Destination $config -Recurse
$data=Ensure-Directory (Join-Path $run 'data')
$diag=Join-Path $run 'diagnostics.json'
$log=Join-Path $data 'logs/panebloom.log'
$defaults=Get-Content -LiteralPath "$config/widget.json" -Raw -Encoding utf8|ConvertFrom-Json
$defaults.widgets=@($defaults.widgets|Where-Object { $_.type -in 'clock','liquid-glass','note','todo' })
if(!($defaults.widgets|Where-Object type -eq 'clock')){throw 'Missing test clock'}
if($TwelveClocks){
  $template=$defaults.widgets|Where-Object type -eq clock|Select-Object -First 1|ConvertTo-Json -Depth 32
  $defaults.widgets=@(foreach($i in 0..11){
    $one=$template|ConvertFrom-Json
    $one.id="bench-clock-$i"
    $one.anchor="top-left"
    $one.offset.x=24+($i%4)*200
    $one.offset.y=24+[Math]::Floor($i/4)*200
    $one
  })
}
[IO.File]::WriteAllText("$config/widget.json",($defaults|ConvertTo-Json -Depth 64),[Text.UTF8Encoding]::new($false))
[IO.File]::WriteAllText("$data/settings.json",'{"glass":{"mode":"glass","background_opacity":1.0},"open_manager_on_start":false}',[Text.UTF8Encoding]::new($false))
if($Minimize -and !('PaneBloomTestWindow' -as [type])){
Add-Type -TypeDefinition @"
using System;
using System.Runtime.InteropServices;
public class PaneBloomTestWindow {
 [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr FindWindowEx(IntPtr p, IntPtr prev, string name, string title);
 [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr w, out uint id);
 [DllImport("user32.dll")] public static extern bool ShowWindowAsync(IntPtr w,int mode);
 [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr w);
 public static IntPtr Find(int pid) {
   IntPtr w=IntPtr.Zero; uint id;
   while ((w=FindWindowEx(IntPtr.Zero,w,"DesktopWidget.ManagementCenter.UI",null))!=IntPtr.Zero) {
     GetWindowThreadProcessId(w,out id); if(id==pid)return w;
   }
   return IntPtr.Zero;
 }
}
"@
}
$arguments=@('--config',('"'+$config+'"'),'--data-dir',('"'+$data+'"'),'--no-tray','--exit-after',($Seconds*1000),'--diagnostics',('"'+$diag+'"'))
if($Minimize){$arguments+='--open-manager'}
$p=Start-Process -FilePath $exe -ArgumentList $arguments -WorkingDirectory $run -WindowStyle Hidden -PassThru
try{
  Start-Sleep -Seconds 3
  if($Minimize){
    $hwnd=[PaneBloomTestWindow]::Find($p.Id)
    if(!$hwnd){throw 'Settings not created'}
    [void][PaneBloomTestWindow]::ShowWindowAsync($hwnd,8)
    Start-Sleep -Milliseconds 200
    [void][PaneBloomTestWindow]::ShowWindowAsync($hwnd,6)
    for($i=0;$i -lt 20 -and ![PaneBloomTestWindow]::IsIconic($hwnd);$i++){Start-Sleep -Milliseconds 100}
    if(![PaneBloomTestWindow]::IsIconic($hwnd)){throw 'Settings not minimized'}
  }
  $began=[DateTimeOffset]::Now
  $p.Refresh()
  $cpu=$p.CPU
  $timer=[Diagnostics.Stopwatch]::StartNew()
  $gpu=@()
  if($GpuCounters -and $Seconds -ge 16){
    $pattern="pid_$($p.Id)_*engtype_3D"
    $gpu=@(Get-Counter '\GPU Engine(*)\Utilization Percentage' -SampleInterval 1 -MaxSamples 7 -ErrorAction SilentlyContinue | ForEach-Object {
      $sample=$_.CounterSamples | Where-Object InstanceName -Like $pattern
      if($sample){($sample|Measure-Object CookedValue -Sum).Sum}
    })
  }
  $delay=($Seconds-5)*1000-$timer.ElapsedMilliseconds
  if($delay -gt 0){Start-Sleep -Milliseconds $delay}
  $p.Refresh()
  $time=$timer.Elapsed.TotalSeconds
  $used=$p.CPU-$cpu
  $handles=$p.HandleCount
  $mem=$p.PrivateMemorySize64
  if($Minimize -and ![PaneBloomTestWindow]::IsIconic($hwnd)){throw 'Settings unexpectedly restored'}
  $ended=[DateTimeOffset]::Now
  if(!$p.WaitForExit(18000) -or $p.ExitCode){throw 'Widget host failed or timed out'}
  $before=0
  $after=@(Select-String -LiteralPath $log -SimpleMatch 'wallpaper.live.frames'|Where-Object{
    $when=[DateTimeOffset]::Parse([regex]::Match($_.Line,'"ts":"([^"]+)"').Groups[1].Value)
    $when -ge $began -and $when -le $ended
  }).Count
  $d=Get-Content -LiteralPath $diag -Raw -Encoding utf8|ConvertFrom-Json
  if(!$d.windows -or ($d.windows|Where-Object {!$_.last_ok -or $_.presents -lt 1})){throw 'Invalid rendered frames'}
  if(!$Baseline -and $d.wallpaper.active_sessions -ne 1){throw 'Expected one wallpaper session'}
  # 静止视频源会去重。独立检查最小化期间的计时器和实际组件提交次数。
  if(!$Baseline -and $Minimize){
    if($d.wallpaper.minimized_ticks -lt ($time * 0.65) -or $d.wallpaper.minimized_presents -lt ($time * 0.5)){throw 'Desktop loop stalled while minimized'}
    if($d.wallpaper.live_frames -ge 60 -and $before -eq $after){throw 'Moving wallpaper stalled'}
  }
  if($TwelveClocks -and $d.windows.Count -ne 12){throw 'Expected 12 clocks'}
  $summary=[ordered]@{gpu3dSamples=$gpu;version=$d.version;run=$run;minimized=[bool]$Minimize;seconds=$time;cpuSeconds=$used;cpuPercent=100*$used/($time*[Environment]::ProcessorCount);privateBytes=$mem;handles=$handles;wallpaper=$d.wallpaper;milestones=$after-$before;widgets=$d.windows}
  $summary|ConvertTo-Json -Depth 8|Set-Content -LiteralPath "$run/result.json" -Encoding utf8
  $summary|ConvertTo-Json -Depth 8
}finally{if(!$p.HasExited){$p.Kill()}}
