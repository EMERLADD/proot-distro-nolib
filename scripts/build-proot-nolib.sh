#!/bin/sh
set -eu

PROJECT_ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
: "${NDK_PATH:?Set NDK_PATH to an Android NDK installation}"
CC=${CC:-clang}
AR=${AR:-llvm-ar}
STRIP=${STRIP:-llvm-strip}
OBJCOPY=${OBJCOPY:-llvm-objcopy}
OBJDUMP=${OBJDUMP:-llvm-objdump}
READELF=${READELF:-readelf}
API_LEVEL=${API_LEVEL:-24}
OUT_DIR=${OUT_DIR:-$PROJECT_ROOT/build/proot-distro-nolib/arm64}
mkdir -p "$OUT_DIR"
OUT_DIR=$(CDPATH= cd -- "$OUT_DIR" && pwd)
WORK_DIR=$(mktemp -d "$OUT_DIR/work.XXXXXX")
trap 'rm -rf "$WORK_DIR"' EXIT

set -- "$NDK_PATH"/toolchains/llvm/prebuilt/*/sysroot
[ "$#" -eq 1 ] && [ -d "$1" ] || {
    echo "Expected exactly one NDK sysroot at $NDK_PATH/toolchains/llvm/prebuilt/*/sysroot" >&2
    exit 1
}
SYSROOT=$1
set -- "${SYSROOT%/sysroot}"/lib/clang/*
[ "$#" -eq 1 ] && [ -d "$1" ] || {
    echo "Expected exactly one Clang resource directory under ${SYSROOT%/sysroot}/lib/clang" >&2
    exit 1
}
RESOURCE_DIR=$1

CC_FLAGS="--target=aarch64-linux-android$API_LEVEL --sysroot=$SYSROOT -resource-dir=$RESOURCE_DIR"
if "$CC" --help | grep -q -- '-fno-termux-rpath'; then
    CC_FLAGS="$CC_FLAGS -fno-termux-rpath"
fi
CC_FLAGS="$CC_FLAGS -ffile-prefix-map=$PROJECT_ROOT=. -ffile-prefix-map=$NDK_PATH=ndk"
TALLOC_SRC=$PROJECT_ROOT/vendor/samba/lib/talloc
export PROJECT_ROOT CC_FLAGS SYSROOT CC
sh "$PROJECT_ROOT/scripts/build-pdn-deps.sh"
PDN_DEPS=$PROJECT_ROOT/build/proot-distro-nolib/deps/install

"$CC" $CC_FLAGS -O2 -DNO_CONFIG_H=1 -D__STDC_WANT_LIB_EXT1__=1 \
    -I"$PROJECT_ROOT/src/proot/lib/talloc" -I"$TALLOC_SRC" \
    -c "$TALLOC_SRC/talloc.c" -o "$WORK_DIR/talloc.o"
"$AR" rcs "$WORK_DIR/libtalloc.a" "$WORK_DIR/talloc.o"

cp -R "$PROJECT_ROOT/src/proot/src" "$WORK_DIR/src"
make -C "$WORK_DIR/src" clean
make -C "$WORK_DIR/src" -j"${JOBS:-2}" \
    PDN_WITH_INSTALL=1 CC="$CC $CC_FLAGS" AR="$AR" STRIP="$STRIP" \
    OBJCOPY="$OBJCOPY" OBJDUMP="$OBJDUMP" GIT=true \
    CFLAGS="-Wall -Wextra -O2 -I$TALLOC_SRC -I$PDN_DEPS/include ${EXTRA_CFLAGS:-}" \
    LDFLAGS="-L$WORK_DIR -ltalloc -L$PDN_DEPS/lib -lcurl -larchive -llzma -lzstd -lmbedtls -lmbedx509 -lmbedcrypto -lz -Wl,-z,noexecstack,-z,max-page-size=16384 ${EXTRA_LDFLAGS:-}" \
    proot

# Standalone manager and kernel backend. Keep PRoot and talloc out of this link.
(
    cd "$WORK_DIR/src"
    "$CC" $CC_FLAGS -Wall -Wextra -O2 -D_GNU_SOURCE -D_FILE_OFFSET_BITS=64 \
        -DPDN_WITH_INSTALL -DPDN_CHROOT_ONLY -I. -I"$PDN_DEPS/include" \
        ${EXTRA_CFLAGS:-} cli/pdn.c cli/pdn_chroot.c cli/pdn_config.c cli/pdn_events.c \
        cli/pdn_install.c cli/pdn_oci.c cli/pdn_backup.c cli/pdn_instance.c \
        cli/pdn_recovery.c cli/pdn_remove.c -L"$PDN_DEPS/lib" -lcurl -larchive \
        -llzma -lzstd -lmbedtls -lmbedx509 -lmbedcrypto -lz \
        -Wl,-z,noexecstack,-z,max-page-size=16384 ${EXTRA_LDFLAGS:-} -o chdn
    "$STRIP" -o "$OUT_DIR/chdn" chdn
)
cp "$OUT_DIR/chdn" "$OUT_DIR/chroot-distro-nolib"
chmod 755 "$OUT_DIR/chdn" "$OUT_DIR/chroot-distro-nolib"
"$READELF" -d "$OUT_DIR/chdn" > "$OUT_DIR/chdn-dynamic.txt"
if grep -E 'RPATH|RUNPATH' "$OUT_DIR/chdn-dynamic.txt" >&2 ||
    grep NEEDED "$OUT_DIR/chdn-dynamic.txt" | grep -Ev '\[(libc|libdl)\.so\]' >&2; then
    echo 'Unexpected dynamic dependency or search path in chdn' >&2
    exit 1
fi

cp "$WORK_DIR/src/proot" "$OUT_DIR/proot-distro-nolib.debug"
"$STRIP" -o "$OUT_DIR/proot-distro-nolib" "$WORK_DIR/src/proot"
"$STRIP" -o "$OUT_DIR/proot-loader" "$WORK_DIR/src/loader/loader"
chmod 755 "$OUT_DIR/proot-distro-nolib" "$OUT_DIR/proot-loader"

"$READELF" -d "$OUT_DIR/proot-distro-nolib" > "$OUT_DIR/dynamic.txt"
if grep -E 'RPATH|RUNPATH' "$OUT_DIR/dynamic.txt" >&2; then
    echo 'Unexpected RPATH or RUNPATH in proot-distro-nolib' >&2
    exit 1
fi
if grep NEEDED "$OUT_DIR/dynamic.txt" | grep -Ev '\[(libc|libdl)\.so\]' >&2; then
    echo 'Unexpected NEEDED entry in proot-distro-nolib (allowed: libc.so, libdl.so)' >&2
    exit 1
fi
if LC_ALL=C grep -aiE 'termux|/data/data/|/data/user/|/home/' \
    "$OUT_DIR/proot-distro-nolib" "$OUT_DIR/proot-loader" "$OUT_DIR/chdn" > /dev/null; then
    echo 'Unexpected host path or dependency in release binaries' >&2
    exit 1
fi
cp -R "$PDN_DEPS/licenses" "$OUT_DIR/"
cp "$OUT_DIR/proot-distro-nolib" "$OUT_DIR/pdn"
mkdir -p "$OUT_DIR/jniLibs/arm64-v8a"
cp "$OUT_DIR/pdn" "$OUT_DIR/jniLibs/arm64-v8a/libpdn.so"
cp "$OUT_DIR/proot-loader" "$OUT_DIR/jniLibs/arm64-v8a/libproot-loader.so"
(cd "$OUT_DIR" && sha256sum proot-distro-nolib pdn chdn chroot-distro-nolib proot-loader \
    jniLibs/arm64-v8a/libpdn.so jniLibs/arm64-v8a/libproot-loader.so > SHA256SUMS)
echo "Built: $OUT_DIR/proot-distro-nolib"
