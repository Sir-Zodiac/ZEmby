#!/bin/sh
# Cross build with vbcc (http://www.compilers.de/vbcc.html), NDK 3.2, the AmiSSL 6 SDK and the AHI developer files
# VBCC, NDK, AMISSL_SDK and AHI_SDK can be set in the environment.
: ${VBCC:=/opt/vbcc} ${NDK:=/opt/ndk32} ${AMISSL_SDK:=/opt/AmiSSL/Developer} ${AHI_SDK:=/opt/AHI/Developer}
export VBCC; PATH="$VBCC/bin:$PATH"
mkdir -p build/include/inline bin
python3 tools/make_lang.py || exit 1
# drawn again if the tool has changed
[ -f src/font_data.h ] && [ ! tools/make_font.py -nt src/font_data.h ] || python3 tools/make_font.py || exit 1
# The vbcc header of the AmiSSL 6.2 SDK contains one prototype that no compiler accepts; it is replaced.
sed '/^OPENSSL_STACK \* __OPENSSL_sk_set_cmp_thunks/c\
OPENSSL_STACK * __OPENSSL_sk_set_cmp_thunks(__reg("a6") struct Library * , __reg("a0") OPENSSL_STACK * st , __reg("a1") void * c_thunk ) = "\\tjsr\\t-32004(a6)";' "$AMISSL_SDK/include/inline/amissl_protos.h" > build/include/inline/amissl_protos.h
# -O=1: the higher levels of this compiler produce wrong code for the picture decoder (wrong stripes in the covers).
O=""
for f in main gui skin gfx worker net json image audio player check download prefs util; do
  vc +aos68k -c99 -cpu=68020 -O=1 -DNDEBUG -D__USE_SYSBASE -Ibuild/include -I"$NDK/Include_H" -I"$NDK/SANA+RoadshowTCP-IP/netinclude" -I"$AMISSL_SDK/include" \
     -I"$AHI_SDK/include/C" -dontwarn=51 -dontwarn=153 -c src/$f.c -o build/$f.o || exit 1
  O="$O build/$f.o"
done
vc +aos68k -cpu=68020 -s $O -lamiga -o bin/ZEmby && ls -l bin/ZEmby
