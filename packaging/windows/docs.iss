#ifndef Version
  #define Version "0.0.0"
#endif
#ifndef Stage
  #define Stage "stage"
#endif
#ifndef Out
  #define Out "."
#endif

[Setup]
AppId={{D493371A-7817-4108-85A5-55669A38CC35}
AppName=Docs
AppVersion={#Version}
AppVerName=Docs {#Version}
AppPublisher=milord-x
AppPublisherURL=https://github.com/milord-x/Docs
AppSupportURL=https://github.com/milord-x/Docs/issues
AppUpdatesURL=https://github.com/milord-x/Docs/releases
VersionInfoVersion={#Version}
DefaultDirName={autopf}\Docs
DefaultGroupName=Docs
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.17763
ChangesAssociations=yes
CloseApplications=yes
RestartApplications=no
UninstallDisplayIcon={app}\bin\docs.exe
UninstallDisplayName=Docs
SetupIconFile=..\..\data\brand\io.github.milord_x.Docs.ico
WizardStyle=modern
Compression=lzma2/ultra64
SolidCompression=yes
LZMANumBlockThreads=4
OutputDir={#Out}
OutputBaseFilename=Docs-{#Version}-windows-x64-setup

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "ru"; MessagesFile: "compiler:Languages\Russian.isl"
Name: "uk"; MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "tr"; MessagesFile: "compiler:Languages\Turkish.isl"
Name: "de"; MessagesFile: "compiler:Languages\German.isl"
Name: "fr"; MessagesFile: "compiler:Languages\French.isl"
Name: "es"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "pt"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "it"; MessagesFile: "compiler:Languages\Italian.isl"
Name: "pl"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "zh"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "ja"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "ko"; MessagesFile: "compiler:Languages\Korean.isl"

[CustomMessages]
Description=Documents, spreadsheets, presentations and books
ru.Description=Документы, таблицы, презентации и книги
uk.Description=Документи, таблиці, презентації та книги
tr.Description=Belgeler, tablolar, sunular ve kitaplar
de.Description=Dokumente, Tabellen, Präsentationen und Bücher
fr.Description=Documents, tableurs, présentations et livres
es.Description=Documentos, hojas de cálculo, presentaciones y libros
pt.Description=Documentos, planilhas, apresentações e livros
it.Description=Documenti, fogli di calcolo, presentazioni e libri
pl.Description=Dokumenty, arkusze, prezentacje i książki
zh.Description=文档、表格、演示文稿和图书
ja.Description=文書、表計算、プレゼンテーション、本
ko.Description=문서, 스프레드시트, 프레젠테이션, 책

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "icons\*.ico"; DestDir: "{app}\share\docs\icons"; Flags: ignoreversion

[InstallDelete]
Type: filesandordirs; Name: "{app}\bin"
Type: filesandordirs; Name: "{app}\lib"

[Icons]
Name: "{autoprograms}\Docs"; Filename: "{app}\bin\docs.exe"; Comment: "{cm:Description}"; AppUserModelID: "io.github.milord_x.Docs"
Name: "{autodesktop}\Docs"; Filename: "{app}\bin\docs.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\bin\docs.exe"; Description: "{cm:LaunchProgram,Docs}"; Flags: nowait postinstall skipifsilent

#include "assoc.iss"
