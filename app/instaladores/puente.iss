; Instalador de Windows. Se hace con hacer-instalador.cmd, que pasa Version y Paquete. Necesita Inno Setup 6.3 o posterior.
#ifndef Version
  #error Usa hacer-instalador.cmd
#endif
#define Puerto "47810"

[Setup]
; No cambiar nunca: es lo que permite actualizar y desinstalar
AppId={{9F55C8CB-B8D3-4982-B4A8-7FC721991589}
AppName=Puente
AppVersion={#Version}
AppPublisher=Puente
VersionInfoVersion={#Version}
DefaultDirName={autopf}\Puente
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Windows 10 1809, lo mínimo de Qt 6.8
MinVersion=10.0.17763
OutputBaseFilename=Puente-{#Version}-instalador
SetupIconFile=..\puente.ico
UninstallDisplayIcon={app}\Puente.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"

[CustomMessages]
en.Arranque=Start Puente when Windows starts
es.Arranque=Abrir Puente al iniciar Windows
en.Cortafuegos=Allowing Puente on private networks...
es.Cortafuegos=Permitiendo Puente en las redes privadas...
en.Pantallas=Installing the virtual displays...
es.Pantallas=Instalando las pantallas virtuales...
en.Abierto=Puente is open. Close it to continue.
es.Abierto=Puente está abierto. Ciérralo para continuar.
en.Datos=Do you also want to delete this computer's identity and its paired computers? If you install Puente again, you will have to pair them again.
es.Datos=¿Quieres borrar también la identidad de este equipo y sus equipos emparejados? Si vuelves a instalar Puente, habrá que emparejarlos otra vez.

[Tasks]
Name: "arranque"; Description: "{cm:Arranque}"; Flags: unchecked

[InstallDelete]
; Las de FFmpeg llevan la versión en el nombre: al actualizar no deben quedar las viejas
Type: files; Name: "{app}\avcodec-*.dll"
Type: files; Name: "{app}\avutil-*.dll"
Type: files; Name: "{app}\swresample-*.dll"
Type: files; Name: "{app}\swscale-*.dll"

[Files]
Source: "{#Paquete}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs

[Icons]
Name: "{autoprograms}\Puente"; Filename: "{app}\Puente.exe"

[Registry]
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; ValueName: "Puente"; ValueData: """{app}\Puente.exe"""; Flags: uninsdeletevalue; Tasks: arranque
Root: HKLM; Subkey: "Software\Microsoft\Windows\CurrentVersion\Run"; ValueType: none; ValueName: "Puente"; Flags: deletevalue; Tasks: not arranque

[Run]
; Primero se quitan las de este programa: al actualizar no se repiten, y desaparece el bloqueo que crea Windows si se rechazó su aviso
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=all program=""{app}\Puente.exe"""; Flags: runhidden; StatusMsg: "{cm:Cortafuegos}"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Puente (TCP)"" dir=in action=allow program=""{app}\Puente.exe"" protocol=TCP localport={#Puerto} profile=private"; Flags: runhidden; StatusMsg: "{cm:Cortafuegos}"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall add rule name=""Puente (UDP)"" dir=in action=allow program=""{app}\Puente.exe"" protocol=UDP localport={#Puerto} profile=private"; Flags: runhidden; StatusMsg: "{cm:Cortafuegos}"
; Crea los monitores virtuales al usar los de otro equipo. Si falla, Puente sigue pudiendo prestar
Filename: "{app}\puente-pantallas.exe"; Parameters: "--instalar"; Flags: runhidden; StatusMsg: "{cm:Pantallas}"
Filename: "{app}\Puente.exe"; Description: "{cm:LaunchProgram,Puente}"; Flags: nowait postinstall skipifsilent runasoriginaluser

[UninstallDelete]
Type: filesandordirs; Name: "{app}\pantallas"

[UninstallRun]
Filename: "{app}\puente-pantallas.exe"; Parameters: "--quitar"; Flags: runhidden; RunOnceId: "Pantallas"
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=all program=""{app}\Puente.exe"""; Flags: runhidden; RunOnceId: "Cortafuegos"

[Code]
// Con el programa abierto no se pueden borrar sus archivos. Al instalar ya lo resuelve Inno; al desinstalar, no.
function Abierto(const Ruta: String): Boolean;
var
  F: TFileStream;
begin
  Result := False;
  if not FileExists(Ruta) then Exit;
  try
    F := TFileStream.Create(Ruta, 2); // 2: leer y escribir
    F.Free;
  except
    Result := True;
  end;
end;

// Al actualizar, el servicio puede tener su programa en uso
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  R: Integer;
begin
  Result := '';
  if FileExists(ExpandConstant('{app}\puente-pantallas.exe')) then
    Exec(ExpandConstant('{app}\puente-pantallas.exe'), '--quitar', '', SW_HIDE, ewWaitUntilTerminated, R);
end;

function InitializeUninstall: Boolean;
begin
  Result := True;
  while Result and Abierto(ExpandConstant('{app}\Puente.exe')) do
    Result := SuppressibleMsgBox(CustomMessage('Abierto'), mbError, MB_RETRYCANCEL, IDCANCEL) = IDRETRY;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
var
  Datos: String;
begin
  if CurUninstallStep <> usPostUninstall then Exit;
  Datos := ExpandConstant('{localappdata}\puente-app');
  if DirExists(Datos) and (SuppressibleMsgBox(CustomMessage('Datos'), mbConfirmation, MB_YESNO or MB_DEFBUTTON2, IDNO) = IDYES) then begin
    DelTree(Datos, True, True, True);
    DelTree(ExpandConstant('{localappdata}\cache\puente-app'), True, True, True);
  end;
end;
