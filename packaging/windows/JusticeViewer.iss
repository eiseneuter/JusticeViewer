; Installer für JusticeViewer (Inno Setup 6).
; Aufruf aus dem Projektordner, nachdem dist\JusticeViewer-Windows zusammengestellt ist:
;   ISCC.exe /DAppVersion=2.0.0 packaging\windows\JusticeViewer.iss
; Ergebnis: dist\JusticeViewer-Setup-<Version>.exe
;
; Installiert wird ohne Administratorrechte in das Benutzerprofil; wer für alle Benutzer
; installieren will, wählt das im ersten Dialog (dann fragt Windows nach Administratorrechten).

#ifndef AppVersion
  #define AppVersion "2.0.0"
#endif
#define SourceDir "..\..\dist\JusticeViewer-Windows"

[Setup]
AppId={{6E0C0B7E-3C55-4B3C-9E0B-5A1E3C2D7F41}
AppName=JusticeViewer
AppVersion={#AppVersion}
AppPublisher=JusticeViewer
DefaultDirName={autopf}\JusticeViewer
DefaultGroupName=JusticeViewer
; Alle üblichen Seiten zeigen: Sprache, Begrüßung, Zielordner, Startmenü-Ordner, Aufgaben, Zusammenfassung.
DisableWelcomePage=no
DisableDirPage=no
DisableProgramGroupPage=no
AllowNoIcons=yes
ShowLanguageDialog=yes
UsePreviousLanguage=no
UninstallDisplayIcon={app}\JusticeViewer.exe
SetupIconFile=..\..\resources\icon.ico
OutputDir=..\..\dist
OutputBaseFilename=JusticeViewer-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
WizardStyle=modern
CloseApplications=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: recursesubdirs createallsubdirs ignoreversion

[Icons]
Name: "{group}\JusticeViewer"; Filename: "{app}\JusticeViewer.exe"
Name: "{group}\{cm:UninstallProgram,JusticeViewer}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\JusticeViewer"; Filename: "{app}\JusticeViewer.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\JusticeViewer.exe"; Description: "{cm:LaunchProgram,JusticeViewer}"; Flags: nowait postinstall skipifsilent
