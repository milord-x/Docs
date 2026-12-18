#!/usr/bin/env python3
import plistlib, sys, pathlib

APP = 'io.github.milord_x.Docs'
KINDS = [
    ('document', 'Document', 'Editor', ['org.openxmlformats.wordprocessingml.document', 'org.openxmlformats.wordprocessingml.template',
     'com.microsoft.word.doc', 'org.oasis-open.opendocument.text', 'org.oasis-open.opendocument.text-template', 'public.rtf'],
     'docx docm dotx dotm doc dot odt ott fodt rtf'),
    ('spreadsheet', 'Spreadsheet', 'Editor', ['org.openxmlformats.spreadsheetml.sheet', 'org.openxmlformats.spreadsheetml.template',
     'com.microsoft.excel.xls', 'org.oasis-open.opendocument.spreadsheet', 'org.oasis-open.opendocument.spreadsheet-template',
     'public.comma-separated-values-text', 'public.tab-separated-values-text'],
     'xlsx xlsm xltx xltm xlsb xls ods ots fods csv tsv'),
    ('presentation', 'Presentation', 'Editor', ['org.openxmlformats.presentationml.presentation', 'org.openxmlformats.presentationml.slideshow',
     'org.openxmlformats.presentationml.template', 'com.microsoft.powerpoint.ppt', 'org.oasis-open.opendocument.presentation',
     'org.oasis-open.opendocument.presentation-template'],
     'pptx pptm ppsx ppsm potx potm ppt pps pot odp otp fodp'),
    ('pdf', 'PDF document', 'Editor', ['com.adobe.pdf'], 'pdf xps oxps'),
    ('djvu', 'DjVu document', 'Viewer', [], 'djvu djv'),
    ('book', 'E-book', 'Viewer', ['org.idpf.epub-container'], 'epub fb2 mobi azw3'),
    ('comics', 'Comic book', 'Viewer', [], 'cbz cbr cb7 cbt'),
    ('markdown', 'Markdown', 'Editor', ['net.daringfireball.markdown'], 'md markdown'),
    ('text', 'Text', 'Editor', ['public.plain-text'], 'txt log rst org adoc'),
    ('mail', 'Message', 'Viewer', ['com.apple.mail.email'], 'eml ipynb'),
]

IMPORTED = [
    ('com.lizardtech.djvu', 'DjVu document', ['public.data', 'public.content'], 'djvu djv', 'image/vnd.djvu'),
    ('org.gribuser.fictionbook', 'FictionBook', ['public.xml'], 'fb2', 'application/x-fictionbook+xml'),
    ('com.amazon.mobi', 'Mobipocket e-book', ['public.data', 'public.content'], 'mobi azw3', 'application/x-mobipocket-ebook'),
    ('io.github.milord_x.docs.comics', 'Comic book', ['public.data', 'public.archive'], 'cbz cbr cb7 cbt', 'application/vnd.comicbook+zip'),
    ('com.microsoft.xps', 'XPS document', ['public.data', 'public.content'], 'xps oxps', 'application/oxps'),
]
UTI_OF_EXT = {e: uti for uti, _, _, exts, _ in IMPORTED for e in exts.split()}

USAGE = {
    'NSDesktopFolderUsageDescription': ('Docs opens the documents you choose on the Desktop.', 'Docs открывает документы, которые вы выбираете на Рабочем столе.'),
    'NSDocumentsFolderUsageDescription': ('Docs opens the documents you choose in Documents.', 'Docs открывает документы, которые вы выбираете в папке «Документы».'),
    'NSDownloadsFolderUsageDescription': ('Docs opens the documents you choose in Downloads.', 'Docs открывает документы, которые вы выбираете в папке «Загрузки».'),
    'NSRemovableVolumesUsageDescription': ('Docs opens documents on the drives you connect.', 'Docs открывает документы на подключённых дисках.'),
    'NSNetworkVolumesUsageDescription': ('Docs opens documents on network drives.', 'Docs открывает документы на сетевых дисках.'),
}


def main():
    version, minos, res = sys.argv[1], sys.argv[2], pathlib.Path(sys.argv[3])
    types = []
    for icon, name, role, utis, exts in KINDS:
        own = [UTI_OF_EXT[e] for e in exts.split() if e in UTI_OF_EXT]
        types.append({
            'CFBundleTypeName': name,
            'CFBundleTypeRole': role,
            'CFBundleTypeIconFile': icon + '.icns',
            'LSHandlerRank': 'Alternate',
            'LSItemContentTypes': list(dict.fromkeys(utis + own)),
            'CFBundleTypeExtensions': exts.split(),
        })
    imported = [{
        'UTTypeIdentifier': uti,
        'UTTypeDescription': desc,
        'UTTypeConformsTo': conforms,
        'UTTypeTagSpecification': {'public.filename-extension': exts.split(), 'public.mime-type': mime},
    } for uti, desc, conforms, exts, mime in IMPORTED]
    plist = {
        'CFBundleDevelopmentRegion': 'en',
        'CFBundleDisplayName': 'Docs',
        'CFBundleName': 'Docs',
        'CFBundleExecutable': 'docs',
        'CFBundleIdentifier': APP,
        'CFBundleIconFile': 'Docs.icns',
        'CFBundleInfoDictionaryVersion': '6.0',
        'CFBundlePackageType': 'APPL',
        'CFBundleShortVersionString': version,
        'CFBundleVersion': version,
        'CFBundleLocalizations': ['en', 'ru', 'kk', 'uk', 'uz', 'tr', 'de', 'fr', 'es', 'pt', 'it', 'pl', 'zh-Hans', 'ja', 'ko'],
        'CFBundleDocumentTypes': types,
        'UTImportedTypeDeclarations': imported,
        'LSApplicationCategoryType': 'public.app-category.productivity',
        'LSMinimumSystemVersion': minos,
        'NSHighResolutionCapable': True,
        'NSSupportsAutomaticGraphicsSwitching': True,
        'NSRequiresAquaSystemAppearance': False,
        'NSPrincipalClass': 'NSApplication',
        'NSHumanReadableCopyright': 'Copyright © 2026 milord-x. AGPL-3.0-or-later.',
    }
    plist.update({k: v[0] for k, v in USAGE.items()})
    sys.stdout.buffer.write(plistlib.dumps(plist, sort_keys=False))
    for lang, i in (('en', 0), ('ru', 1)):
        d = res / f'{lang}.lproj'
        d.mkdir(parents=True, exist_ok=True)
        lines = ['"CFBundleDisplayName" = "Docs";'] + [f'"{k}" = "{v[i]}";' for k, v in USAGE.items()]
        (d / 'InfoPlist.strings').write_text('\n'.join(lines) + '\n', encoding='utf-16')


main()
