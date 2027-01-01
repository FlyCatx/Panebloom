# 独立更新助手。宿主正常退出后复核摘要；便携版在同卷暂存，失败按相反顺序恢复。
param([int]$ParentId,[string]$Package,[string]$Root,[string]$Digest,[string]$ReadyEvent)
$ErrorActionPreference='Stop'
# 仅以新旧发行清单的交集判断可覆盖文件，用户文件与目录不能作为更新目标。
function Read-ReleaseFiles([string]$Folder) {
    $Path=Join-Path $Folder 'resources\apply-update.ps1'
    $legacy=Test-Path -LiteralPath (Join-Path $Folder 'release-files.txt')
    if ($legacy) {$Path=Join-Path $Folder 'release-files.txt'}
    $file=Get-Item -LiteralPath $Path -Force
    if ($file.Length -gt 1MB -or ($file.Attributes -band 1024)) {throw 'Invalid manifest'}
    $files=@{}
    if ($legacy) {$files['release-files.txt']=$true}
    foreach ($line in [IO.File]::ReadAllLines($Path)) {
        if (!$legacy -and !$line.StartsWith('# PaneBloomFile: ')) {continue}
        if (!$legacy) {$line=$line.Substring('# PaneBloomFile: '.Length)}
        $key=$line.Replace('/','\')
        if (!$key -or $files[$key] -or $files.Count -ge 4096) {throw 'Invalid manifest entry'}
        $files[$key]=$true
    }
    if (!$files.Count) {throw 'Missing release inventory'}
    return $files
}

# 子进程仅在成功载入数据后确认版本。超时仍在运行时保留完整备份，避免边运行边回退。
function Start-VerifiedRelease([string]$Folder,[string]$Version) {
    $ack=Join-Path $Folder ('.panebloom-ack-'+[guid]::NewGuid().ToString('N'))
    $info=New-Object Diagnostics.ProcessStartInfo
    $info.FileName=Join-Path $Folder 'panebloom.exe'
    $info.WorkingDirectory=$Folder
    $info.UseShellExecute=$false
    $info.EnvironmentVariables['PANEBLOOM_UPDATE_ACK']=$ack
    $process=[Diagnostics.Process]::Start($info)
    try {
        for ($i=0;$i -lt 180;$i++) {
            if ($process.WaitForExit(250)) {throw 'New version exited before startup confirmation'}
            if ([IO.File]::Exists($ack)) {
                try {$reported=[IO.File]::ReadAllText($ack).Trim()} catch {continue}
                if (!$reported) {continue}
                if ($reported -ne $Version) {throw 'Startup version mismatch'}
                if ($process.WaitForExit(2500)) {throw 'New version exited during startup'}
                return
            }
        }
        throw 'Startup confirmation timed out'
    } catch {
        if (!$process.HasExited) {
            [void]$process.CloseMainWindow()
            if (!$process.WaitForExit(10000)) { $script:running=$true }
        }
        throw
    } finally {
        $process.Dispose()
        if ([IO.File]::Exists($ack)) {[IO.File]::Delete($ack)}
    }
}
$parent=Get-Process -Id $ParentId -ErrorAction SilentlyContinue

$Root=[IO.Path]::GetFullPath($Root)
$Package=[IO.Path]::GetFullPath($Package)
$lock=[IO.File]::Open($Package,'Open','Read','Read')
try {
    if ((Get-FileHash -LiteralPath $Package -Algorithm SHA256).Hash -ne $Digest) {throw 'Digest mismatch'}
    if ($ReadyEvent) {
        if (!$parent) {throw 'Host exited before handoff'}
        $ready=[Threading.EventWaitHandle]::OpenExisting($ReadyEvent)
        try { [void]$ready.Set() } finally { $ready.Dispose() }
    }
    if ($parent -and !$parent.WaitForExit(90000)) {throw 'Application still running'}
    if ([IO.Path]::GetExtension($Package) -eq '.exe') {
        if (!(Test-Path -LiteralPath "$Root\installed.ini")) {throw 'Installation not found'}
        Start-Process -FilePath $Package -ArgumentList "/DIR=""$Root""" -Wait
        return
    }
    if (Test-Path -LiteralPath "$Root\installed.ini") {throw 'Not a portable folder'}
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $zip=[IO.Compression.ZipFile]::OpenRead($Package)
    $temp=Join-Path $Root ('.update-'+[guid]::NewGuid().ToString('N'))
    $plan=@()
    $seen=@{}
    $size=0L
    try {
        foreach ($entry in $zip.Entries) {
            $path=$entry.FullName.Replace('/','\')
            if ($path -notmatch '^PaneBloom-([\d.]+(?:-build\d+)?)\\(.+)$') {throw 'Invalid archive root'}
            $version=$Matches[1]
            $rel=$Matches[2]
            if ("PaneBloom-$($Matches[1])-win64.zip" -ne [IO.Path]::GetFileName($Package)) {throw 'Version mismatch'}
            if ($rel -match '^(data|installed\.ini|logs|cache)(\\|$)' -or $seen[$rel]) {throw 'Invalid target'}
            $seen[$rel]=$true
            $target=$Root
            foreach ($part in $rel.Split('\')) {
                if (!$part -or $part -match '[:*?"<>|]|[. ]$|^(con|prn|aux|nul|com\d|lpt\d)(\.|$)') {throw 'Invalid component'}
                $target=Join-Path $target $part
                if (([IO.File]::GetAttributes($Root) -band 1024) -or
                    ((Test-Path -LiteralPath $target) -and ([IO.File]::GetAttributes($target) -band 1024))) {throw 'Reparse point'}
            }
            $size+=$entry.Length
            if ($size -gt 1GB -or $plan.Count -ge 4096) {throw 'Oversized archive'}
            $stage=Join-Path "$temp\new" $rel
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($stage))
            [IO.Compression.ZipFileExtensions]::ExtractToFile($entry,$stage)
            $plan+=@{rel=$rel;file=$target;stage=$stage;backup=(Join-Path "$temp\old" $rel)}
        }
        foreach ($required in 'panebloom.exe','panebloom_login.exe','plugin_worker.exe','resources\language.ini','resources\apply-update.ps1','config\widget.json') {
            if (!$seen[$required]) {throw 'Incomplete package'}
        }
    } finally {$zip.Dispose()}
    $old=Read-ReleaseFiles $Root
    $new=Read-ReleaseFiles "$temp\new"
    if ($seen.Count -ne $new.Count) {throw 'Incomplete manifest'}
    foreach ($p in $plan) {
        if (!$new[$p.rel]) {throw 'Unlisted package file'}
        if ((Test-Path -LiteralPath $p.file) -and !$old[$p.rel]) {throw 'User file conflict'}
    }
    if ([Diagnostics.FileVersionInfo]::GetVersionInfo("$temp\new\panebloom.exe").ProductVersion -ne $version) {
        throw 'Product version mismatch'
    }
    $script:running=$false
    $done=New-Object Collections.Stack
    try {
        foreach ($p in $plan) {
            [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($p.file))
            if ([IO.File]::Exists($p.file)) {
                if (!$old[$p.rel]) {throw 'User file conflict'}
                [void][IO.Directory]::CreateDirectory([IO.Path]::GetDirectoryName($p.backup))
                [IO.File]::Replace($p.stage,$p.file,$p.backup)
            } else {[IO.File]::Move($p.stage,$p.file)}
            $done.Push($p)
        }
        Start-VerifiedRelease $Root $version
    } catch {
        if ($script:running) {throw "New version still in use. Backup retained in $temp"}
        foreach ($p in $done) {
            [IO.File]::Move($p.file,$p.stage)
            if ([IO.File]::Exists($p.backup)) {[IO.File]::Move($p.backup,$p.file)}
        }
        throw
    }
} finally {$lock.Dispose()}
