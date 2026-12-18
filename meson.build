project('docs', 'c',
  version: '1.7.2',
  license: 'AGPL-3.0-or-later',
  default_options: ['c_std=gnu17', 'warning_level=2', 'buildtype=release', 'b_ndebug=if-release'])

gnome = import('gnome')
cc = meson.get_compiler('c')

sys = host_machine.system()
is_win = sys == 'windows'
is_linux = sys == 'linux'
is_mac = sys == 'darwin'

deps = [
  dependency('gtk+-3.0'),
  dependency('librsvg-2.0'),
  dependency('mupdf'),
  dependency('ddjvuapi'),
  dependency('libarchive'),
  dependency('libxml-2.0'),
  dependency('md4c'),
  dependency('libgsf-1'),
  dependency('fontconfig'),
  dependency('json-glib-1.0'),
  dependency('libsoup-3.0'),
  dependency('libcrypto'),
  dependency('enchant-2'),
  cc.find_library('m', required: false),
]

conf = []
foreach d : [['gio-unix-2.0', 'OD_HAVE_GIO_UNIX'], ['gtk+-unix-print-3.0', 'OD_HAVE_UNIX_PRINT'], ['libsecret-1', 'OD_HAVE_LIBSECRET']]
  dep = is_win or (is_mac and d[1] == 'OD_HAVE_LIBSECRET') ? disabler() : dependency(d[0], required: false)
  if dep.found()
    deps += dep
    conf += '-D' + d[1]
  endif
endforeach
if is_mac
  deps += dependency('appleframeworks', modules: ['CoreFoundation', 'Security'])
  intl = dependency('intl', required: false)
  deps += intl.found() ? intl : cc.find_library('intl', dirs: ['/opt/homebrew/lib', '/usr/local/lib'])
endif
if is_win
  deps += cc.find_library('advapi32')
  add_project_arguments('-include', meson.current_source_dir() / 'src/platform/compat-win.h', '-D_WIN32_WINNT=0x0A00', language: 'c')
endif
add_project_arguments(conf, language: 'c')

add_project_arguments('-Wno-unused-parameter', '-Wno-missing-field-initializers',
  '-Wno-sign-compare', '-Wno-clobbered', '-DG_LOG_DOMAIN="docs"',
  '-DOD_VERSION="@0@"'.format(meson.project_version()),
  '-DOD_DATA_DIR="@0@"'.format(get_option('prefix') / get_option('datadir') / 'docs'),
  '-DOD_BIN_PATH="@0@"'.format(get_option('prefix') / get_option('bindir') / 'docs'), language: 'c')

res_xml = custom_target('gresource-xml',
  output: 'docs.gresource.xml',
  input: files('tools/gen-gresource.sh'),
  command: ['sh', '@INPUT@', meson.current_source_dir() / 'data', '@OUTPUT@'],
  build_always_stale: true)

resources = gnome.compile_resources('docs-resources', res_xml,
  source_dir: 'data',
  c_name: 'od_res')

sources = files(
  'src/main.c',
  'src/platform/platform.c',
  'src/platform/keys.c',
  'src/shell.c',
  'src/home.c',
  'src/logo.c',
  'src/mode.c',
  'src/theme.c', 'src/cover.c',
  'src/settings-look.c',
  'src/pixel/px.c',
  'src/pixel/mascot.c',
  'src/pixel/cat.c',
  'src/pixel/words.c',
  'src/pixel/desk.c',
  'src/pixel/leap.c',
  'src/pixel/workshop.c',
  'src/pixel/shelf.c',
  'src/pixel/sun.c',
  'src/pixel/scene.c',
  'src/pixel/nauryz.c',
  'src/pixel/weather.c',
  'src/pixel/life.c',
  'src/pixel/acts.c',
  'src/outside.c',
  'src/settings-city.c',
  'src/pixel/backdrop.c',
  'src/pixel/figure.c',
  'src/pixel/splash.c',
  'src/pixel/cheer.c',
  'src/fonts.c',
  'src/i18n.c',
  'src/ui.c',
  'src/iconmotion.c', 'src/iconmoves.c',
  'src/util.c',
  'src/emf.c',
  'src/pageview.c',
  'src/src-mupdf.c',
  'src/src-djvu.c',
  'src/pdfedit.c',
  'src/pdf-slides.c',
  'src/pdf-out.c',
  'src/pdf-merge.c',
  'src/pdf-form.c',
  'src/pdf-sign.c',
  'src/pdf-new.c',
  'src/pdf-pages.c',
  'src/words.c',
  'src/ocr.c',
  'src/textdoc.c',
  'src/textimport.c',
  'src/mathtex.c',
  'src/mdmath.c',
  'src/mathml.c',
  'src/mermaid.c', 'src/mermaid-graph.c', 'src/mermaid-seq.c', 'src/mermaid-misc.c', 'src/mermaid-more.c',
  'src/settings.c',
  'src/store.c',
  'src/spell.c',
  'src/hint.c',
  'src/crash.c',
  'src/confine.c',
  'src/probe.c',
  'src/print.c',
  'src/draft.c',
  'src/ai/aimark.c',
  'src/ai/aitest.c',
  'src/ai/find.c',
  'src/ai/folder.c',
  'src/ai/service.c',
  'src/ai/net.c',
  'src/ai/logo-net.c',
  'src/ai/mdview.c',
  'src/ai/agent.c',
  'src/ai/cli.c',
  'src/ai/mcp.c',
  'src/ai/chat.c',
  'src/ai/motion.c',
  'src/ai/settings-ai.c',
  'src/chart/chart.c',
  'src/chart/chart-parse.c',
  'src/chart/chart-fmt.c',
  'src/chart/chart-draw.c',
  'src/chart/chart-plot.c',
  'src/chart/chart-cx.c',
  'src/chart/chart-geo.c',
)

subdir('src/crypt')
if get_option('slides')
  subdir('src/media')
endif

foreach m : ['sheet', 'word', 'slides']
  if get_option(m)
    subdir('src' / m)
  else
    sources += files('src/stubs' / m + '-stub.c')
  endif
endforeach

if is_win
  v = meson.project_version().split('.')
  rc = configure_file(input: 'packaging/windows/docs.rc.in', output: 'docs.rc', configuration: {
    'ICON': meson.current_source_dir() / 'data/brand/io.github.milord_x.Docs.ico',
    'MANIFEST': meson.current_source_dir() / 'packaging/windows/docs.manifest',
    'VERSION': meson.project_version(), 'V1': v[0], 'V2': v[1], 'V3': v[2]})
  sources += import('windows').compile_resources(rc)
endif

docs = executable('docs', sources, resources,
  dependencies: deps,
  c_args: get_variable('media_ok', false) ? ['-DOD_HAVE_MEDIA'] : [],
  include_directories: include_directories('src'),
  win_subsystem: 'windows',
  install: true)

install_data('data/brand/io.github.milord_x.Docs.svg', install_dir: get_option('datadir') / 'icons/hicolor/scalable/apps')
install_data('data/brand/io.github.milord_x.Docs-symbolic.svg', install_dir: get_option('datadir') / 'icons/hicolor/symbolic/apps')
install_subdir('data/hunspell', install_dir: get_option('datadir') / 'docs')
install_data('data/io.github.milord_x.Docs.desktop', install_dir: get_option('datadir') / 'applications')
install_data('data/io.github.milord_x.Docs.metainfo.xml', install_dir: get_option('datadir') / 'metainfo')
install_data('LICENSE', install_dir: get_option('datadir') / 'licenses/docs')
install_data('data/pixel.font.LICENSE', 'THIRD-PARTY.md', install_dir: get_option('datadir') / 'licenses/docs')

if find_program('Xvfb', required: false).found()
  test('documents', files('tools/test.py'), args: [docs, files('tests/plan.docx'), files('tests/plan.odt'), files('tests/plan.pptx'), files('tests/sales.xlsx'), files('tests/plan.pdf'), files('tests/list.md')], timeout: 120)
  if find_program('xdotool', required: false).found()
    test('window', files('tools/smoke.py'), args: [docs], timeout: 900, is_parallel: false)
  endif
endif
test('translations', files('tools/i18n.py'))
