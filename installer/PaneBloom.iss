; 当前用户安装。目录决定卸载标识和升级归属；安装器从不递归删除用户数据。
[Setup]
AppId={code:SetupId}
AppName=PaneBloom
AppVersion={#Version}
DefaultDirName={localappdata}\Programs\PaneBloom
UsePreviousAppDir=no
UsePreviousLanguage=no
UsePreviousTasks=no
DisableDirPage=no
DisableProgramGroupPage=yes
DisableWelcomePage=yes
ShowLanguageDialog=yes
WizardStyle=modern
SetupIconFile=..\resources\PaneBloom.ico
UninstallDisplayIcon={app}\panebloom.exe
UninstallDisplayName=PaneBloom ({app})
OutputBaseFilename=PaneBloom-{#Version}-win64-Setup
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
CloseApplications=no
RestartApplications=no
Compression=lzma2
SolidCompression=yes
[Languages]
Name: "zh"; MessagesFile: "{#Chinese}"
Name: "en"; MessagesFile: "compiler:Default.isl"
[CustomMessages]
zh.StartMenu=创建开始菜单快捷方式
en.StartMenu=Create a Start menu shortcut
zh.Busy=请正常退出此目录中的 PaneBloom，再重试。无法移除启动项时，请先在应用中关闭自启动。
en.Busy=Exit PaneBloom in this folder and retry. If startup removal failed, disable startup in the app first.
zh.Foreign=请选择空目录或原有 PaneBloom 安装目录。
en.Foreign=Choose an empty folder or an existing PaneBloom installation.
[Tasks]
Name: "desktop"; Description: "{cm:CreateDesktopIcon}"
Name: "startmenu"; Description: "{cm:StartMenu}"
[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs
[INI]
Filename: "{app}\installed.ini"; Section: "Install"; Key: "Language"; String: "{code:Locale}"; Flags: createkeyifdoesntexist uninsdeleteentry
Filename: "{app}\installed.ini"; Section: "Install"; Key: "Instance"; String: "{code:Instance}"; Flags: uninsdeleteentry uninsdeletesectionifempty
[UninstallDelete]
Type: files; Name: "{app}\installed.ini"
[Icons]
Name: "{userdesktop}\PaneBloom"; Filename: "{app}\panebloom.exe"; WorkingDir: "{app}"; Tasks: desktop; Check: CanLink('desktop'); Flags: uninsneveruninstall
Name: "{userprograms}\PaneBloom"; Filename: "{app}\panebloom.exe"; WorkingDir: "{app}"; Tasks: startmenu; Check: CanLink('startmenu'); Flags: uninsneveruninstall
[Run]
Filename: "{app}\panebloom.exe"; WorkingDir: "{app}"; Description: "{cm:LaunchProgram,PaneBloom}"; Flags: postinstall nowait skipifsilent
[Code]
function Instance(Param: String): String;
begin
  Result := 'PaneBloom-' + GetSHA256OfString(Lowercase(RemoveBackslashUnlessRoot(ExpandConstant('{app}'))));
end;

// Inno 在创建向导之前查询一次 AppId，此时目录常量尚不可用。
function SetupId(Param: String): String;
begin
  Result := '';
  if Assigned(WizardForm) then
    Result := 'PaneBloom-' + GetSHA256OfString(Lowercase(RemoveBackslashUnlessRoot(WizardDirValue)));
end;

function Suffix(Param: String): String;
begin
  Result := Copy(Instance(''),11,10);
end;

function Locale(Param: String): String;
begin
  if ActiveLanguage = 'zh' then Result := 'zh-CN' else Result := 'en-US';
end;

// 只管理本目录的快捷方式。另一个实例已占用同名链接时保留它。
function LinkPath(Task: String): String;
begin
  if Task = 'desktop' then Result := ExpandConstant('{userdesktop}\PaneBloom.lnk')
  else Result := ExpandConstant('{userprograms}\PaneBloom.lnk');
end;

function OwnLink(Path: String): Boolean;
var Shell, Link: Variant; Target: String;
begin
  Result := False;
  if not FileExists(Path) then Exit;
  try
    Shell := CreateOleObject('WScript.Shell');
    Link := Shell.CreateShortcut(Path);
    Target := Link.TargetPath;
    Result := (CompareText(Target, ExpandConstant('{app}\panebloom.exe')) = 0) or
              (CompareText(Target, ExpandConstant('{app}\desktop_widget.exe')) = 0);
  except
    Result := False;
  end;
end;

function CanLink(Task: String): Boolean;
begin
  Result := not FileExists(LinkPath(Task)) or OwnLink(LinkPath(Task));
end;

procedure RemoveLink(Task: String);
begin
  if OwnLink(LinkPath(Task)) then DeleteFile(LinkPath(Task));
end;

procedure CurPageChanged(CurPageID: Integer);
var Tasks: String;
begin
  if (CurPageID = wpSelectTasks) and FileExists(ExpandConstant('{app}\installed.ini')) then begin
    Tasks := '';
    if OwnLink(LinkPath('desktop')) or FileExists(ExpandConstant('{userdesktop}\PaneBloom (') + Suffix('') + ').lnk') then
      Tasks := 'desktop';
    if OwnLink(LinkPath('startmenu')) or FileExists(ExpandConstant('{userprograms}\PaneBloom (') + Suffix('') + ').lnk') then
      Tasks := Tasks + ',startmenu';
    WizardSelectTasks(Tasks);
  end;
end;

function InUse(Exe: String): Boolean;
var F: TFileStream;
begin
  Result := FileExists(Exe);
  if Result then begin
    try
      F := TFileStream.Create(Exe, fmOpenReadWrite or fmShareExclusive);
      F.Free;
      Result := False;
    except
      Result := True;
    end;
  end;
end;

function Busy: Boolean;
begin
  Result := InUse(ExpandConstant('{app}\panebloom.exe')) or
            InUse(ExpandConstant('{app}\desktop_widget.exe'));
end;

function DirIsEmpty(Dir: String): Boolean;
var Entry: TFindRec;
begin
  Result := True;
  if FindFirst(Dir + '\*', Entry) then begin
    repeat
      if (Entry.Name <> '.') and (Entry.Name <> '..') then Result := False;
    until not FindNext(Entry);
    FindClose(Entry);
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
var Dir: String;
begin
  Result := '';
  Dir := ExpandConstant('{app}');
  if DirExists(Dir) and not DirIsEmpty(Dir) and
    (GetIniString('Install','Instance','',Dir + '\installed.ini') <> Instance('')) then
    Result := CustomMessage('Foreign')
  else if Busy then Result := CustomMessage('Busy');
end;

// 旧版登录服务的命令由系统管理，保留其固定入口时也使用新版程序。
function UsesLegacyService: Boolean;
var Names: TArrayOfString; I: Integer; Cmd: String;
begin
  Result := False;
  if not RegGetSubkeyNames(HKLM, 'SYSTEM\CurrentControlSet\Services', Names) then Exit;
  for I := 0 to GetArrayLength(Names)-1 do
    if (Pos('PaneBloom-', Names[I]) = 1) and
       RegQueryStringValue(HKLM, 'SYSTEM\CurrentControlSet\Services\' + Names[I], 'ImagePath', Cmd) and
       (Pos(Lowercase(ExpandConstant('"{app}\desktop_widget.exe"')), Lowercase(Cmd)) > 0) then begin
      Result := True;
      Exit;
    end;
end;

// 仅安装成功后清理本实例取消勾选的快捷方式，取消安装保留原状。
procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep <> ssDone then Exit;
  if not WizardIsTaskSelected('desktop') then RemoveLink('desktop');
  if not WizardIsTaskSelected('startmenu') then RemoveLink('startmenu');
  if CanLink('desktop') then DeleteFile(ExpandConstant('{userdesktop}\PaneBloom (') + Suffix('') + ').lnk');
  if CanLink('startmenu') then DeleteFile(ExpandConstant('{userprograms}\PaneBloom (') + Suffix('') + ').lnk');
  if FileExists(ExpandConstant('{app}\desktop_widget.exe')) then begin
    if UsesLegacyService then
      CopyFile(ExpandConstant('{app}\panebloom.exe'), ExpandConstant('{app}\desktop_widget.exe'), False)
    else
      DeleteFile(ExpandConstant('{app}\desktop_widget.exe'));
  end;
  DeleteFile(ExpandConstant('{app}\UPGRADE.md'));
  DeleteFile(ExpandConstant('{app}\VERSION'));
  DeleteFile(ExpandConstant('{app}\release-files.txt'));
end;

function InitializeUninstall: Boolean;
begin
  Result := not Busy;
  if not Result then MsgBox(CustomMessage('Busy'), mbError, MB_OK);
end;

// 用户确认卸载前仅检查占用，不改动系统启动项。
procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var Code: Integer;
begin
  if CurUninstallStep <> usUninstall then Exit;
  if Busy then RaiseException(CustomMessage('Busy'));
  if FileExists(ExpandConstant('{app}\panebloom.exe')) then
    if not Exec(ExpandConstant('{app}\panebloom.exe'), '--remove-startup',
      ExpandConstant('{app}'), SW_HIDE, ewWaitUntilTerminated, Code) or (Code <> 0) then
      RaiseException(CustomMessage('Busy'));
  RemoveLink('desktop');
  RemoveLink('startmenu');
end;
