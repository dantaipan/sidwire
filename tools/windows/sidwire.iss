; SIDwire for Windows: the standalone app and the VST3, in one installer.
; Built by tools/make_release_windows.ps1 (and the Windows CI job on a v* tag):
;   iscc /DAppVersion=<version> /DArtefacts=<...\SidBridge_artefacts\Release> /DOutDir=<dist> [/DDriverDir=<...>] sidwire.iss
; DriverDir (optional): an unpacked USBSID-Pico-driver-lib-windows-x86_64 archive. Its DLLs go beside the
; app and into the VST3 bundle, where SIDwire loads them to play USBSID-Pico boards.
; Output: SIDwire-<version>-Setup.exe. Installs for all users (needs admin): the app in
; Program Files\SIDwire, the plug-in in Common Files\VST3, and a firewall rule so the app can
; receive the C64U's audio stream (UDP).

#ifndef AppVersion
  #error Pass /DAppVersion=x.y.z
#endif
#ifndef Artefacts
  #error Pass /DArtefacts=<path to SidBridge_artefacts\Release>
#endif
#ifndef OutDir
  #define OutDir "..\..\dist"
#endif

[Setup]
; never change AppId: it is how Windows knows a new version replaces the old one
AppId={{A11C8594-668A-4CE0-AF49-053EED36DDEB}
AppName=SIDwire
AppVersion={#AppVersion}
AppVerName=SIDwire {#AppVersion}
AppPublisher=dantaipan
AppPublisherURL=https://github.com/dantaipan/sidwire
AppSupportURL=https://github.com/dantaipan/sidwire/issues
AppUpdatesURL=https://github.com/dantaipan/sidwire/releases
DefaultDirName={autopf}\SIDwire
DefaultGroupName=SIDwire
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
OutputDir={#OutDir}
OutputBaseFilename=SIDwire-{#AppVersion}-Setup
SetupIconFile=sidwire.ico
UninstallDisplayIcon={app}\SIDwire.exe
LicenseFile=..\..\LICENSE
InfoAfterFile=readme.txt
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes
RestartApplications=no

[Components]
Name: "app"; Description: "SIDwire app"; Types: full compact custom; Flags: fixed
Name: "vst3"; Description: "VST3 plug-in (for your DAW), in Common Files\VST3"; Types: full

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Artefacts}\Standalone\SIDwire.exe"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "readme.txt"; DestDir: "{app}"; DestName: "Read Me.txt"; Components: app; Flags: ignoreversion
Source: "{#Artefacts}\VST3\SIDwire.vst3\*"; DestDir: "{commoncf64}\VST3\SIDwire.vst3"; Components: vst3; \
    Flags: ignoreversion recursesubdirs createallsubdirs
#ifdef DriverDir
Source: "{#DriverDir}\bin\*.dll"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "{#DriverDir}\LICENSE"; DestDir: "{app}"; DestName: "USBSID-Pico-driver-LICENSE.txt"; Components: app; Flags: ignoreversion
Source: "{#DriverDir}\LICENSE-EXCEPTION"; DestDir: "{app}"; DestName: "USBSID-Pico-driver-LICENSE-EXCEPTION.txt"; Components: app; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#DriverDir}\LICENSE-libusb"; DestDir: "{app}"; DestName: "libusb-LICENSE.txt"; Components: app; Flags: ignoreversion
Source: "libwinpthread-LICENSE.txt"; DestDir: "{app}"; Components: app; Flags: ignoreversion
Source: "{#DriverDir}\bin\*.dll"; DestDir: "{commoncf64}\VST3\SIDwire.vst3\Contents\x86_64-win"; Components: vst3; Flags: ignoreversion
Source: "{#DriverDir}\LICENSE"; DestDir: "{commoncf64}\VST3\SIDwire.vst3\Contents\x86_64-win"; DestName: "USBSID-Pico-driver-LICENSE.txt"; Components: vst3; Flags: ignoreversion
Source: "{#DriverDir}\LICENSE-EXCEPTION"; DestDir: "{commoncf64}\VST3\SIDwire.vst3\Contents\x86_64-win"; DestName: "USBSID-Pico-driver-LICENSE-EXCEPTION.txt"; Components: vst3; Flags: ignoreversion skipifsourcedoesntexist
Source: "{#DriverDir}\LICENSE-libusb"; DestDir: "{commoncf64}\VST3\SIDwire.vst3\Contents\x86_64-win"; DestName: "libusb-LICENSE.txt"; Components: vst3; Flags: ignoreversion
Source: "libwinpthread-LICENSE.txt"; DestDir: "{commoncf64}\VST3\SIDwire.vst3\Contents\x86_64-win"; Components: vst3; Flags: ignoreversion
#endif

[Icons]
Name: "{group}\SIDwire"; Filename: "{app}\SIDwire.exe"
Name: "{group}\SIDwire Read Me"; Filename: "{app}\Read Me.txt"
Name: "{group}\Uninstall SIDwire"; Filename: "{uninstallexe}"
Name: "{autodesktop}\SIDwire"; Filename: "{app}\SIDwire.exe"; Tasks: desktopicon

[Run]
; the app receives the C64U's audio over UDP: let it through without Windows asking
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""SIDwire"""; \
    Flags: runhidden waituntilterminated
Filename: "{sys}\netsh.exe"; \
    Parameters: "advfirewall firewall add rule name=""SIDwire"" dir=in action=allow program=""{app}\SIDwire.exe"" protocol=UDP profile=private,domain enable=yes"; \
    Flags: runhidden waituntilterminated; StatusMsg: "Allowing SIDwire to receive the C64U's audio..."
Filename: "{app}\SIDwire.exe"; Description: "{cm:LaunchProgram,SIDwire}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "{sys}\netsh.exe"; Parameters: "advfirewall firewall delete rule name=""SIDwire"""; \
    Flags: runhidden waituntilterminated; RunOnceId: "SIDwireFirewall"

[UninstallDelete]
Type: filesandordirs; Name: "{commoncf64}\VST3\SIDwire.vst3"
