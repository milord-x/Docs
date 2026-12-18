media_deps = []
media_ok = is_linux or is_win or is_mac
foreach d : ['libavformat', 'libavcodec', 'libavutil', 'libswscale', 'libswresample'] + (is_linux ? ['libpulse'] : [])
  dep = dependency(d, required: false)
  media_ok = media_ok and dep.found()
  media_deps += dep
endforeach
if media_ok
  media_libs = []
  if not is_linux
    media_libs += static_library('miniaudio', 'ma.c', c_args: ['-w'])
    media_deps += is_win ? [cc.find_library('ole32'), cc.find_library('shell32')] : [dependency('appleframeworks', modules: ['CoreFoundation', 'CoreAudio', 'AudioToolbox'])]
  endif
  executable('docs-media', 'main.c',
    dependencies: media_deps + [dependency('threads'), cc.find_library('m')],
    link_with: media_libs,
    c_args: ['-Wno-deprecated-declarations'],
    win_subsystem: 'windows',
    install: true, install_dir: is_win or is_mac ? get_option('bindir') : get_option('libexecdir') / 'docs')
else
  warning('FFmpeg (or libpulse on Linux) not found: videos and sounds in presentations will not play')
endif
