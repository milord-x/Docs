#!/bin/sh
set -e
SRC=$1; PREFIX=$2; DEST=$3; B=$SRC/build-${FF_TARGET:-native}
V="h264 hevc vp8 vp9 mpeg4 mpeg1video mpeg2video msmpeg4v1 msmpeg4v2 msmpeg4v3 wmv1 wmv2 wmv3 vc1 mjpeg theora prores gif h263 flv dvvideo png"
A="aac aac_latm mp3float mp2float mp1float ac3 eac3 flac vorbis opus alac wmav1 wmav2 wmapro amrnb amrwb pcm_s16le pcm_s16be pcm_s24le pcm_s24be pcm_s32le pcm_f32le pcm_f64le pcm_u8 pcm_alaw pcm_mulaw adpcm_ms adpcm_ima_wav adpcm_ima_qt gsm_ms"
D="mov mp3 wav ogg flac aac matroska avi asf mpegps mpegts mpegvideo flv aiff au amr w64 caf ac3 eac3 m4v h264 hevc dv gif"
P="h264 hevc vp8 vp9 mpeg4video mpegvideo mpegaudio aac aac_latm ac3 flac vorbis opus vc1 mjpeg dvbsub gif png"
list() { pre=$1; shift; for x in "$@"; do printf ' --enable-%s=%s' "$pre" "$x"; done; }
mkdir -p "$B"; cd "$B"
case $FF_TARGET in
  mingw) TARGET="--cross-prefix=x86_64-w64-mingw32- --target-os=mingw32 --arch=x86_64 --enable-w32threads --disable-pthreads" ;;
  *) TARGET="--enable-pthreads --extra-ldflags=-headerpad_max_install_names" ;;
esac
"$SRC/configure" --prefix="$PREFIX" $TARGET \
  --enable-shared --disable-static --disable-programs --disable-doc --disable-network --disable-autodetect --enable-zlib \
  --disable-everything --disable-avdevice --disable-avfilter --disable-encoders --disable-muxers \
  --enable-swscale --enable-swresample \
  $(list decoder $V $A) $(list demuxer $D) $(list parser $P) --enable-bsf=vp9_superframe_split,h264_mp4toannexb,hevc_mp4toannexb
make -j"$(getconf _NPROCESSORS_ONLN)"
make install ${DEST:+DESTDIR="$DEST"}
