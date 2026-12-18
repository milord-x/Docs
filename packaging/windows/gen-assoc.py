#!/usr/bin/env python3
import pathlib
KINDS = [
    ('document', 'Document', 'docx docm dotx dotm doc dot odt ott fodt rtf'),
    ('spreadsheet', 'Spreadsheet', 'xlsx xlsm xltx xltm xlsb xls ods ots fods csv tsv'),
    ('presentation', 'Presentation', 'pptx pptm ppsx ppsm potx potm ppt pps pot odp otp fodp'),
    ('pdf', 'PDF document', 'pdf xps oxps'),
    ('djvu', 'DjVu document', 'djvu djv'),
    ('book', 'E-book', 'epub fb2 mobi azw3'),
    ('comics', 'Comic book', 'cbz cbr cb7 cbt'),
    ('markdown', 'Markdown', 'md markdown'),
    ('text', 'Text', 'txt log rst org adoc'),
    ('mail', 'Message', 'eml ipynb'),
]
APP = 'io.github.milord_x.Docs'
L = ['[Registry]']
cap = r'Software\Docs\Capabilities'
L.append(rf'Root: HKA; Subkey: "{cap}"; ValueType: string; ValueName: "ApplicationName"; ValueData: "Docs"; Flags: uninsdeletekey')
L.append(rf'Root: HKA; Subkey: "{cap}"; ValueType: string; ValueName: "ApplicationDescription"; ValueData: "{{cm:Description}}"')
L.append(rf'Root: HKA; Subkey: "Software\RegisteredApplications"; ValueType: string; ValueName: "Docs"; ValueData: "{cap}"; Flags: uninsdeletevalue')
L.append(r'Root: HKA; Subkey: "Software\Classes\Applications\docs.exe"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "Docs"; Flags: uninsdeletekey')
L.append(r'Root: HKA; Subkey: "Software\Classes\Applications\docs.exe\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\bin\docs.exe"" ""%1"""')
for icon, name, exts in KINDS:
    prog = f'{APP}.{icon}'
    k = rf'Software\Classes\{prog}'
    L.append(rf'Root: HKA; Subkey: "{k}"; ValueType: string; ValueName: ""; ValueData: "{name}"; Flags: uninsdeletekey')
    L.append(rf'Root: HKA; Subkey: "{k}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{{app}}\share\docs\icons\{icon}.ico"')
    L.append(rf'Root: HKA; Subkey: "{k}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{{app}}\bin\docs.exe"" ""%1"""')
    for e in exts.split():
        L.append(rf'Root: HKA; Subkey: "Software\Classes\.{e}\OpenWithProgids"; ValueType: string; ValueName: "{prog}"; ValueData: ""; Flags: uninsdeletevalue')
        L.append(rf'Root: HKA; Subkey: "Software\Classes\Applications\docs.exe\SupportedTypes"; ValueType: string; ValueName: ".{e}"; ValueData: ""')
        L.append(rf'Root: HKA; Subkey: "{cap}\FileAssociations"; ValueType: string; ValueName: ".{e}"; ValueData: "{prog}"')
(pathlib.Path(__file__).parent / 'assoc.iss').write_text('\n'.join(L) + '\n')
print(len(L), 'lines')
