#!/bin/bash
# SPDX-License-Identifier: GPL-2.0-or-later
# h264-gen-streams.sh DIR [subset|full] — make the H.264 test streams of the virtual video engine and the
# reference decode of each, with the host's ffmpeg (libx264). Nothing binary is kept in the repository: the
# streams are made on every run from ffmpeg's own test sources, with one thread and -bitexact, so that the same
# ffmpeg and libx264 give the same bytes. Used by emulator/h700-test.sh (subset); `full` is for a longer run by hand.
#   FFMPEG=<path>   the ffmpeg to use (default: ffmpeg); it needs the libx264 encoder
# Output in DIR: NAME.h264 (Annex B) and NAME.nv12 (ffmpeg's decode: NV12, output order, visible size), and a
# last line "h264-streams: set=... streams=N pictures=N bytes=N" on stdout. Exit status 3: no libx264 in this ffmpeg.
#
# The reference decode runs with `-cpuflags 0`: ffmpeg's plain C code. The two are the same on every stream that
# keeps the standard's rules; they differ on a stream that breaks them (a transform intermediate beyond 16 bits,
# ITU-T H.264 8.5.12.2; weight sums outside 7.4.3.2), where the SIMD code wraps and the C code, like the model,
# does not. The C path also makes the reference independent of the host's CPU.
#
# subset (7 streams with 138 pictures to decode, and neg-mbaff; what the automated test uses):
#   base-ip               baseline: CAVLC, I and P pictures, one reference
#   main-cabac-ip         main: CABAC, I and P pictures, 3 references
#   main-cabac-b-slices3  main: CABAC, I, P and B pictures, 3 slices per picture, 320x240
#   high-cavlc-8x8-b      high: CAVLC, 8x8 transform, B pictures
#   high-veryslow         high: CABAC, 8x8 transform, 5 references, all partition sizes, B pictures
#   high-crop-320x200     high: a picture size that needs cropping (320x200 in 320x208)
#   main-pcm-cabac        I_PCM macroblocks (noise at a very low quantiser)
#   neg-mbaff             MBAFF (interlaced coding): outside the model, every slice must end with the error status
# full (32 streams + neg-mbaff): adds intra-only, low and high quantiser, 4 slices, constrained intra, direct
#   spatial and temporal, B pyramid with implicit weights, weighted P, scaling matrices, I_PCM with CAVLC, 1280x720,
#   and six streams whose headers h264-rewrite.py changes to reach what libx264 never writes (explicit weights in
#   P and B slices, disable_deblocking_filter_idc 2, direct_8x8_inference_flag 0).
set -e
HERE=$(dirname "$(readlink -f "$0")")
D=${1:?usage: h264-gen-streams.sh DIR [subset|full]}; SET=${2:-subset}
case "$SET" in subset|full) ;; *) echo "unknown set: $SET" >&2; exit 2 ;; esac
FFB=${FFMPEG:-ffmpeg}
"$FFB" -hide_banner -encoders 2>/dev/null | grep -q ' libx264 ' || { echo "h264-streams: no libx264 encoder in $FFB" >&2; exit 3; }
mkdir -p "$D"; cd "$D"
FF="$FFB -nostdin -v error -y"
SRC1="-f lavfi -i testsrc2=size=176x144:rate=25"
SRC2="-f lavfi -i mandelbrot=size=320x240:rate=25"
SRC3="-f lavfi -i testsrc=size=176x144:rate=25"
X="-c:v libx264 -pix_fmt yuv420p -threads 1 -flags +bitexact -fflags +bitexact -bsf:v h264_mp4toannexb -f h264"
SUBSET=" base-ip main-cabac-ip main-cabac-b-slices3 high-cavlc-8x8-b high-veryslow high-crop-320x200 main-pcm-cabac neg-mbaff "
want() { [ "$SET" = full ] || [[ "$SUBSET" == *" $1 "* ]]; }
# mk NAME <ffmpeg input and encoder arguments>: the stream NAME.h264
mk() { local n=$1; shift; want "$n" || return 0; $FF "$@" "$n.h264"; }
# rw NAME <h264-rewrite.py arguments> -- <ffmpeg arguments>: a stream whose headers are rewritten (full set only)
rw() {
	local n=$1 a=() t; shift; want "$n" || return 0
	while [ "$1" != -- ]; do a+=("$1"); shift; done; shift
	t=$(mktemp -d); $FF "$@" "$t/in.h264"; python3 -I "$HERE/h264-rewrite.py" "$t/in.h264" "$n.h264" "${a[@]}"; rm -rf "$t"
}
# baseline, CAVLC
mk base-i-nodeblock $SRC1 -frames:v 6 $X -profile:v baseline -g 1 -qp 28 -x264-params no-deblock=1
mk base-i $SRC1 -frames:v 6 $X -profile:v baseline -g 1 -qp 30
mk base-ip $SRC1 -frames:v 24 $X -profile:v baseline -g 12 -qp 26 -refs 1
mk base-ip-refs4 $SRC2 -frames:v 24 $X -profile:v baseline -g 24 -crf 24 -refs 4 -preset veryslow
mk base-ip-lowqp $SRC1 -frames:v 12 $X -profile:v baseline -g 6 -qp 12
mk base-ip-highqp $SRC1 -frames:v 12 $X -profile:v baseline -g 6 -qp 46
mk base-slices4 $SRC2 -frames:v 16 $X -profile:v baseline -g 8 -crf 26 -x264-params slices=4
mk base-constrained-intra $SRC1 -frames:v 12 $X -profile:v baseline -g 6 -qp 30 -x264-params constrained-intra=1
# main, CABAC and CAVLC, B pictures
mk main-cabac-i $SRC1 -frames:v 6 $X -profile:v main -g 1 -qp 28
mk main-cabac-ip $SRC1 -frames:v 24 $X -profile:v main -g 12 -bf 0 -qp 27 -refs 3
mk main-cabac-b-spatial $SRC2 -frames:v 30 $X -profile:v main -g 15 -bf 2 -crf 24 -x264-params direct=spatial:weightb=0:b-pyramid=none
mk main-cabac-b-temporal $SRC2 -frames:v 30 $X -profile:v main -g 15 -bf 2 -crf 24 -x264-params direct=temporal:weightb=0:b-pyramid=none
mk main-cabac-b-pyramid-weightb $SRC2 -frames:v 30 $X -profile:v main -g 30 -bf 3 -crf 23 -refs 4 -preset veryslow -x264-params weightb=1:b-pyramid=normal
mk main-cavlc-b $SRC1 -frames:v 24 $X -profile:v main -coder 0 -g 12 -bf 2 -qp 27
mk main-weightp $SRC1 -frames:v 24 -vf "fade=in:0:20" $X -profile:v main -g 24 -bf 0 -qp 26 -x264-params weightp=2
mk main-weightp-b $SRC1 -frames:v 24 -vf "fade=in:0:20" $X -profile:v main -g 24 -bf 2 -qp 26 -x264-params weightp=2:weightb=1:direct=temporal
mk main-cabac-b-slices3 $SRC2 -frames:v 20 $X -profile:v main -g 10 -bf 2 -crf 25 -x264-params slices=3
# high: 8x8 transform, scaling matrices
mk high-i-8x8 $SRC1 -frames:v 6 $X -profile:v high -g 1 -qp 27 -x264-params 8x8dct=1
mk high-8x8-b $SRC2 -frames:v 30 $X -profile:v high -g 15 -bf 2 -crf 23 -x264-params 8x8dct=1
mk high-cavlc-8x8-b $SRC1 -frames:v 24 $X -profile:v high -coder 0 -g 12 -bf 2 -qp 27 -x264-params 8x8dct=1
mk high-cqm-jvt $SRC2 -frames:v 20 $X -profile:v high -g 10 -bf 2 -crf 24 -x264-params 8x8dct=1:cqm=jvt
mk high-veryslow $SRC3 -frames:v 30 $X -profile:v high -g 30 -bf 3 -crf 22 -refs 5 -preset veryslow -x264-params partitions=all:8x8dct=1
mk high-crop-320x200 $SRC2 -frames:v 12 $X -profile:v high -g 12 -bf 1 -crf 23 -s 320x200
# I_PCM: noise in the left half at a very low quantiser, rate-distortion decision without psycho-visual terms
PCM='nullsrc=size=176x144:rate=25,geq=if(lt(X\,88)\,random(1)*255\,X):if(lt(X\,44)\,random(2)*255\,X):if(lt(X\,44)\,random(3)*255\,128)'
mk main-pcm-cabac -f lavfi -i "$PCM" -frames:v 4 $X -profile:v main -g 2 -bf 0 -qp 1 -x264-params psy-rd=0.0,0.0:subme=9:trellis=0:aq-mode=0
mk base-pcm-cavlc -f lavfi -i "$PCM" -frames:v 4 $X -profile:v baseline -g 2 -qp 1 -x264-params psy-rd=0.0,0.0:subme=9:trellis=0:aq-mode=0
# paths libx264 never produces: headers rewritten by h264-rewrite.py, macroblock data kept (see that file)
rw rw-explicit-weights-cabac --explicit-weights 1 -- $SRC2 -frames:v 24 $X -profile:v main -g 12 -bf 2 -crf 24 -refs 3 -x264-params weightp=0:weightb=0:direct=spatial
rw rw-explicit-weights-cavlc --explicit-weights 2 -- $SRC1 -frames:v 24 $X -profile:v main -coder 0 -g 12 -bf 2 -qp 27 -refs 3 -x264-params weightp=0:weightb=0:direct=temporal
rw rw-deblock-idc2-slices4 --deblock-idc 2 -- $SRC2 -frames:v 16 $X -profile:v main -g 8 -bf 2 -crf 25 -x264-params slices=4
rw rw-direct4x4-spatial --direct8x8-inference 0 -- $SRC2 -frames:v 24 $X -profile:v main -g 12 -bf 2 -crf 24 -x264-params direct=spatial:weightb=0:partitions=all
rw rw-direct4x4-temporal --direct8x8-inference 0 -- $SRC2 -frames:v 24 $X -profile:v main -g 12 -bf 3 -crf 24 -refs 3 -x264-params direct=temporal:weightb=1:partitions=all:b-pyramid=normal
rw rw-direct4x4-cavlc --direct8x8-inference 0 -- $SRC1 -frames:v 24 $X -profile:v main -coder 0 -g 12 -bf 2 -qp 26 -x264-params direct=auto:weightb=0:partitions=all
# a larger picture, for the decode time against the driver's 2 s watchdog
mk big-720p -f lavfi -i testsrc2=size=1280x720:rate=25 -frames:v 4 $X -profile:v high -g 4 -bf 1 -crf 23
# not decodable by the model (interlaced coding, MBAFF): every slice must end with the error status
mk neg-mbaff $SRC1 -frames:v 4 $X -profile:v main -g 4 -bf 0 -qp 28 -flags +ildct+ilme -x264-params interlaced=1
# the reference: ffmpeg's own decode with its C code, as NV12 in output order
n=0; pics=0; bytes=0
for f in *.h264; do
	b=${f%.h264}
	$FF -cpuflags 0 -threads 1 -flags +bitexact -i "$f" -fps_mode passthrough -pix_fmt nv12 -f rawvideo "$b.nv12"
	case $b in neg-*) continue ;; esac
	n=$((n + 1)); bytes=$((bytes + $(stat -c %s "$f")))
	pics=$((pics + $($FFB -nostdin -v error -cpuflags 0 -threads 1 -i "$f" -map 0:v -f framecrc - | grep -c '^0,')))
done
echo "h264-streams: set=$SET streams=$n pictures=$pics bytes=$bytes md5=$(cat *.h264 | md5sum | cut -c1-12)"
