#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (c) 2026 Peter Csaszar (Császár Péter)
# Created: 2026-10-11
# Checks the Debian package against the packaging policy.

# Checks the Debian package against the packaging policy (EMAIL-16): lintian
# clean, dependencies discovered by shlibdeps, gzipped man pages, changelog and
# copyright present, directory modes independent of the caller's umask, and a
# lintian finding makes `manage.sh package deb` fail and leave nothing behind.
# Run from anywhere; it does its own release build.
set -u
cd "$(dirname "$(readlink -f "$0")")/../.." || exit 1
ROOT="$PWD"
PKG="$ROOT/build/packages"
STUBS="$ROOT/build/package-policy-stubs-$$"
PASSED=0; FAILED=0

ok()  { echo "  [PASS] $1"; PASSED=$((PASSED + 1)); }
bad() { echo "  [FAIL] $1"; FAILED=$((FAILED + 1)); }

# 1. Build under a group-writable umask: the package must not inherit it.
out=$( umask 002; "$ROOT/manage.sh" package deb 2>&1 ); rc=$?
[ "$rc" -eq 0 ] && ok "1.1 package deb exits 0" || { bad "1.1 package deb exits $rc"; echo "$out" | tail -8; }
deb=$(ls "$PKG"/email-cli_*_amd64.deb 2>&1 | head -1)
[ -f "$deb" ] || { bad "1.2 no deb built: $deb"; echo "Passed: $PASSED / $((PASSED + FAILED))"; exit 1; }

lintian "$deb"; rc=$?
[ "$rc" -eq 0 ] && ok "1.2 lintian reports nothing" || bad "1.2 lintian exit $rc"

deps=$(dpkg-deb -f "$deb" Depends)
[ "$(echo "$deps" | tr ',' '\n' | grep -vc '^ *libc6')" = "0" ] && [ -n "$deps" ] \
    && ok "1.3 the package depends on the C library alone: $deps" || bad "1.3 Depends is not libc6 alone: '$deps'"
case "$deps" in *"libssl3 "*|*"libcurl4 "*) bad "1.4 hand-written package names in: $deps" ;; *) ok "1.4 no hand-written libssl3/libcurl4" ;; esac
case "$deps" in *"(="*|*"(<<"*|*"(<="*) bad "1.5 exact or upper-bound dependency: $deps" ;; *) ok "1.5 dependencies only look upward" ;; esac

list=$(dpkg-deb -c "$deb")
echo "$list" | grep -q 'usr/share/doc/email-cli/changelog.gz$' && ok "1.6 changelog.gz installed" || bad "1.6 no changelog.gz"
echo "$list" | grep -q 'usr/share/doc/email-cli/copyright$'    && ok "1.7 copyright installed"    || bad "1.7 no copyright"
echo "$list" | grep '^-.*usr/share/man/man1/' | grep -qv '\.1\.gz$' && bad "1.8 an uncompressed man page" || ok "1.8 every man page is gzipped"
[ "$(echo "$list" | grep -c 'usr/share/man/man1/.*\.1\.gz$')" -eq 5 ] && ok "1.9 five man pages" || bad "1.9 man page count"
echo "$list" | grep '^d' | grep -qv '^drwxr-xr-x' && bad "1.10 a directory is not 0755" || ok "1.10 every directory is 0755"

# 1b. The package carries its commit and build date as XB- control fields
# (EMAIL-75).  A tree with uncommitted changes adds "+dirty" to the commit.
head=$(git rev-parse --short=12 HEAD)
commit=$(dpkg-deb -f "$deb" XB-Git-Commit)
case "$commit" in "$head"|"$head+dirty") ok "1.11 XB-Git-Commit is $commit" ;; *) bad "1.11 XB-Git-Commit '$commit', HEAD is $head" ;; esac
bdate=$(dpkg-deb -f "$deb" XB-Build-Date)
echo "$bdate" | grep -Eq '^[0-9]{4}-[0-9]{2}-[0-9]{2}T[0-9]{2}:[0-9]{2}:[0-9]{2}Z$' && ok "1.12 XB-Build-Date is $bdate" || bad "1.12 XB-Build-Date '$bdate'"
[ "$(dpkg-deb -f "$deb" Version)" = "$(dpkg-deb -f "$deb" Version | tr -d '+ ')" ] && ok "1.13 Version carries no build metadata" || bad "1.13 Version polluted"

# 1c. The programs link only the C library dynamically (EMAIL-352): every other
# library is inside, so the shared libraries needed are the C library family
# and the loader, and Depends names libc6.
tmp="$ROOT/build/package-policy-extract-$$"
mkdir -p "$tmp" && dpkg-deb -x "$deb" "$tmp" || { bad "1.14 cannot unpack $deb"; }
needed=$(for b in "$tmp"/usr/bin/*; do readelf -d "$b" 2>&1 | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p'; done | sort -u)
extra=$(echo "$needed" | grep -Ev '^(libc\.so\.6|libm\.so\.6|libdl\.so\.2|libpthread\.so\.0|librt\.so\.1|libutil\.so\.1|libresolv\.so\.2|ld-linux.*)$')
[ -z "$extra" ] && ok "1.14 the binaries need only the C library and the loader" || bad "1.14 other shared libraries needed: $extra"
echo "$needed" | grep -q '^libc\.so\.6$' && ok "1.15 the C library is linked dynamically" || bad "1.15 no libc.so.6 among: $needed"
case "$deps" in libc6*) ok "1.16 Depends names libc6 ($deps)" ;; *) bad "1.16 Depends: '$deps'" ;; esac
for b in "$tmp"/usr/bin/*; do
    n=$(basename "$b")
    out=$("$b" --version 2>&1 | head -1); rcv=$?
    [ -n "$out" ] && ok "1.16c $n runs ($out)" || bad "1.16c $n printed nothing for --version"
done
( cd "$tmp" && rm -rf usr ) && rmdir "$tmp"

# 1d. libemail-client (EMAIL-101): the same build ships the shared library and
# its development files as two more packages, each lintian-clean (checked by
# `package deb`), with dependencies that only look upward.
# EMAIL-328: the SONAME and the package names carry the series (major.minor
# while the major is 0).
pv=$(sed -n 's/^project(email-cli VERSION \([0-9.]*\).*/\1/p' "$ROOT/CMakeLists.txt")
series=$(cmake -DPROJECT_VERSION="$pv" -P "$ROOT/cmake/client_series.cmake")
want=${pv%.*}; case "$pv" in 0.*) ;; *) want=${pv%%.*} ;; esac
[ "$series" = "$want" ] && ok "1.29 the series of $pv is $series" || bad "1.29 series '$series', want '$want'"
got=$(for v in 0.8.3 0.8.9.5 0.9.0 1.2.3 2.0.0; do cmake -DPROJECT_VERSION=$v -P "$ROOT/cmake/client_series.cmake"; done | tr '\n' ' ')
[ "$got" = "0.8 0.8 0.9 1 2 " ] && ok "1.30 only a break place moves the series" || bad "1.30 series rule gave: $got"
rt=$(ls "$PKG"/libemail-client${series}_*_amd64.deb 2>&1 | head -1)
dev=$(ls "$PKG"/libemail-client${series}-dev_*_amd64.deb 2>&1 | head -1)
old=$(find "$PKG" -maxdepth 1 \( -name 'libemail-client0_*' -o -name 'libemail-client-dev_*' \))
[ -z "$old" ] && ok "1.31 the old package names are not built" || bad "1.31 old names built: $old"
[ -f "$rt" ] && ok "1.17 libemail-client$series is built" || bad "1.17 no runtime package: $rt"
[ -f "$dev" ] && ok "1.18 libemail-client$series-dev is built" || bad "1.18 no dev package: $dev"
if [ -f "$rt" ] && [ -f "$dev" ]; then
    [ "$(dpkg-deb -f "$dev" Depends)" = "libemail-client$series (= $(dpkg-deb -f "$rt" Version)), libssl-dev, zlib1g-dev, libzstd-dev" ] \
        && ok "1.19 -dev depends exactly on the runtime package of the same build, and on libssl-dev, zlib1g-dev, libzstd-dev" \
        || bad "1.19 -dev Depends: $(dpkg-deb -f "$dev" Depends)"
    rtdeps=$(dpkg-deb -f "$rt" Depends)
    case "$rtdeps" in *"(="*|*"(<<"*|*"(<="*) bad "1.20 runtime exact or upper-bound: $rtdeps" ;; *) ok "1.20 runtime dependencies only look upward" ;; esac
    lib="$ROOT/build/package-policy-lib-$$"
    mkdir -p "$lib" && dpkg-deb -x "$rt" "$lib" && dpkg-deb -x "$dev" "$lib" && dpkg-deb -e "$rt" "$lib/ctl" \
        || bad "1.21 cannot unpack the library packages"
    grep -qx "libemail-client $series libemail-client$series (>= $(dpkg-deb -f "$rt" Version))" "$lib/ctl/shlibs" \
        && ok "1.21 shlibs asks for at least the version" || bad "1.21 shlibs: $(cat "$lib/ctl/shlibs")"
    [ -f "$lib/ctl/triggers" ] && [ ! -e "$lib/ctl/postinst" ] \
        && ok "1.22 ldconfig by trigger, not by maintainer script" || bad "1.22 ldconfig handling"
    so=$(ls "$lib"/usr/lib/*/libemail-client.so.$(dpkg-deb -f "$rt" Version) 2>&1 | head -1)
    soname=$(readelf -d "$so" | sed -n 's/.*(SONAME).*\[\(.*\)\].*/\1/p')
    [ "$soname" = "libemail-client.so.$series" ] && [ -L "$(dirname "$so")/$soname" ] \
        && ok "1.32 SONAME is $soname, real file ${so##*/}" || bad "1.32 SONAME '$soname' of $so"
    exported=$(nm -D --defined-only "$so" | awk '$2 ~ /^[TDB]$/ {print $3}' | grep -v -E '^(_init|_fini|__bss_start|_edata|_end)$' | sort -u)
    [ -n "$exported" ] && [ -z "$(echo "$exported" | grep -v '^emc_')" ] \
        && ok "1.23 only emc_* symbols are exported" || bad "1.23 exported: $exported"
    needed=$(readelf -d "$so" | sed -n 's/.*Shared library: \[\(.*\)\]/\1/p' | sort -u)
    extra=$(echo "$needed" | grep -v -E '^(libc\.so\.6|libm\.so\.6|ld-linux-[a-z0-9_-]+\.so\.[0-9]+|libssl\.so\.3|libcrypto\.so\.3)$')
    [ -z "$extra" ] && ok "1.24 the library needs only libc (and its loader) and OpenSSL (no libcurl)" || bad "1.24 extra: $extra"
    arch=$(dirname "$so"); devdir="$arch/email-client$series"
    inc="$lib/usr/include/email-client$series"
    # Every file of -dev (but its doc and lintian files) carries the series.
    stray=$(dpkg-deb -c "$dev" | awk '$1 !~ /^d/ {print $6}' | grep -v -E "email-client-?$series/|email-client-$series\.pc$|emailclient${series//./}\.gz$|/libemail-client$series-dev(/|$)")
    [ -z "$stray" ] && ok "1.33 every -dev path carries the series" || bad "1.33 paths without the series: $stray"
    # A program written against the installed header links and runs; its
    # #include line does not name the series.
    printf '#include <email-client.h>\n#include <stdio.h>\nint main(void){puts(emc_version());return 0;}\n' > "$lib/use.c"
    out=$(gcc -o "$lib/use" "$lib/use.c" -I"$inc" -L"$devdir" -lemail-client 2>&1) \
        && ver=$(LD_LIBRARY_PATH="$arch" "$lib/use") \
        && [ "$ver" = "$(dpkg-deb -f "$rt" Version)" ] \
        && ok "1.25 a program links the packaged library and gets $ver" \
        || bad "1.25 link or run failed: $out"
    pc="$arch/pkgconfig/email-client-$series.pc"
    [ -f "$pc" ] && grep -q "^includedir=\${prefix}/include/email-client$series\$" "$pc" \
        && grep -q "^libdir=.*/email-client$series\$" "$pc" \
        && ok "1.26 pkg-config email-client-$series names the series paths" || bad "1.26 pc: $(cat "$pc")"
    # Every module the .pc requires has its -dev package in Depends, so that
    # pkg-config resolves on a host with only -dev installed (EMAIL-345).
    devdeps=$(dpkg-deb -f "$dev" Depends)
    missing=""
    for mod in $(sed -n 's/^Requires\(\.private\)\{0,1\}:[[:space:]]*//p' "$pc" | tr ',' ' '); do
        case "$mod" in
            openssl) want=libssl-dev ;;
            *) want="(no package known for pkg-config module $mod)" ;;
        esac
        case ", $devdeps," in *", $want,"*|*", $want ("*) ;; *) missing="$missing $mod->$want" ;; esac
    done
    [ -z "$missing" ] && ok "1.35 every pkg-config module the .pc requires is a dependency of -dev" \
        || bad "1.35 -dev lacks the packages of:$missing (Depends: $devdeps)"
    # Every library of the static link line (`pkg-config --libs --static`, what
    # a consumer on a host with only -dev installed gets) comes with a
    # dependency of -dev (EMAIL-349).
    libs=$(PKG_CONFIG_PATH="$arch/pkgconfig" pkg-config --libs-only-l --static "email-client-$series") \
        || libs="-lpkg-config-failed"
    missing=""
    for flag in $libs; do
        case "$flag" in
            -lemail-client|-ldl|-lpthread|-pthread) continue ;;
            -lssl|-lcrypto) want=libssl-dev ;;
            -lz) want=zlib1g-dev ;;
            -lzstd) want=libzstd-dev ;;
            *) want="(no package known for $flag)" ;;
        esac
        case ", $devdeps," in *", $want,"*|*", $want ("*) ;; *) missing="$missing $flag->$want" ;; esac
    done
    [ -z "$missing" ] && ok "1.36 every library of the static link line is a dependency of -dev" \
        || bad "1.36 -dev lacks the packages of:$missing (Depends: $devdeps)"
    mkdir -p "$lib/consumer"
    cp "$lib/use.c" "$lib/consumer/use.c"
    printf 'cmake_minimum_required(VERSION 3.20)\nproject(c C)\nfind_package(email-client %s REQUIRED)\nadd_executable(use use.c)\ntarget_link_libraries(use PRIVATE email-client::email-client)\nadd_executable(use_static use.c)\ntarget_link_libraries(use_static PRIVATE email-client::email-client_static)\n' "$series" > "$lib/consumer/CMakeLists.txt"
    out=$(cmake -S "$lib/consumer" -B "$lib/consumer/b" -DCMAKE_PREFIX_PATH="$lib/usr" 2>&1 && cmake --build "$lib/consumer/b" 2>&1) \
        && ver=$(LD_LIBRARY_PATH="$arch" "$lib/consumer/b/use") && ver2=$("$lib/consumer/b/use_static") \
        && [ "$ver" = "$(dpkg-deb -f "$rt" Version)" ] && [ "$ver2" = "$ver" ] \
        && ok "1.34 find_package(email-client $series) builds a shared and a static consumer" \
        || bad "1.34 CMake consumer failed: $out"
    [ -f "$lib/usr/share/man/man3/libemail-client.3emailclient${series//./}.gz" ] \
        && ok "1.27 the man page is in -dev" || bad "1.27 no man page"
    [ -f "$devdir/libemail-client.a" ] \
        && ok "1.28 the static form of the library is in -dev" || bad "1.28 no libemail-client.a"
    ( cd "$lib" && rm -rf usr ctl consumer && rm -f use use.c ) && rmdir "$lib"
fi

# 2. A lintian finding fails the run and leaves build/packages/ empty.
mkdir -p "$STUBS" || exit 1
printf '#!/bin/sh\necho "stub lintian: E: invented-finding" >&2\nexit 1\n' > "$STUBS/lintian"
chmod 755 "$STUBS/lintian"
out=$(PATH="$STUBS:$PATH" "$ROOT/manage.sh" package deb 2>&1); rc=$?
[ "$rc" -ne 0 ] && ok "2.1 a lintian finding exits non-zero" || bad "2.1 exited 0 despite a finding"
[ "$(find "$PKG" -mindepth 1 | wc -l)" -eq 0 ] && ok "2.2 build/packages is empty" || bad "2.2 left: $(ls "$PKG" | tr '\n' ' ')"
echo "$out" | grep -q "lintian findings" && ok "2.3 the failure is explained" || bad "2.3 no explanation"

( cd "$STUBS" && rm -f lintian ) && rmdir "$STUBS"

echo "Passed: $PASSED / $((PASSED + FAILED))"
[ "$FAILED" -eq 0 ]
