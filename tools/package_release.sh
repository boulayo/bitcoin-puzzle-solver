#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Builds and packages the release archives, without GitHub Actions.
#
#   tools/package_release.sh                 build and package Linux x86-64 and Windows x86-64 into dist-release/
#   tools/package_release.sh linux           only the Linux x86-64 package
#   tools/package_release.sh windows         only the Windows x86-64 package (needs MinGW-w64, see WINCC and WINCXX)
#   tools/package_release.sh --pack DIR OS ARCH
#                                            package the programs already built in the build folder DIR (what the release
#                                            workflow does on every runner); OS is linux, macos or windows, ARCH is x86_64 or arm64
#   tools/package_release.sh --sums          (re)write SHA256SUMS for the archives in dist-release/
#
# Output (OUT, default dist-release/; <version> is <version>-test.<commit> for a test build, see PZ_VERSION below):
#   pzsolve-<version>-linux-x86_64.tar.gz     one top folder per archive, with the three programs (pzsolve, pzpeer, pzsign),
#   pzsolve-<version>-windows-x86_64.zip      README.md, LICENSE (if the repository has one), CHANGELOG.md, the user documents,
#   SHA256SUMS                                licenses/ (those of libsecp256k1, cb-mpc and OpenSSL, which pzpeer and pzsign hold)
#                                             and BUILD-INFO.txt
#
# The user documents are docs/USAGE.md, docs/RENTED.md, docs/ALGORITHMS.md, docs/PZPEER.md, docs/NETWORK.md and docs/img (the DOCS
# list of this script: what README.md and they link to with a relative link). The ones for developers (RESEARCH, ARCHITECTURE,
# RELEASING, CONTRIBUTING, tools/) stay in the repository, and the shipped files link to them by their github.com address.
#
# The builds are the ones of the Makefile, from scratch, in build/release/<target>: Linux dynamic against glibc, needing nothing newer
# than glibc 2.34 so that the programs start on older distributions (checked below): pzsolve avoids the newer symbols in its code, but
# pzpeer, pzsign and the OpenSSL and libgcc they hold take those of the machine that builds them, so the Linux package is built on
# Ubuntu 22.04, as the release workflow does; Windows static with MinGW-w64 (only system DLLs; checked below). Release builds never use -march=native, the program picks its SIMD
# engine at run time. The Makefile builds with -g (the build/ folders keep the debug information for gdb, valgrind and the
# sanitizers); the binary that goes into an archive is a copy with the debug information and the symbol table stripped (strip,
# `strip -x` on macOS, the MinGW strip for Windows; a missing strip only warns and the package is then simply bigger).
# Environment: OUT, JOBS, WINCC and WINCXX (default x86_64-w64-mingw32-gcc-posix and -g++-posix), SKIP_TESTS=1 (skip the self-tests),
# PZ_VERSION (the version of the archives and of the binaries the script builds; see VERSION below).
set -euo pipefail
cd "$(dirname "$0")/.."

OUT=${OUT:-dist-release}
# the version in the names of the archives is the one the binaries report: PZ_VERSION when it is set (the release workflow sets it for
# --pack), otherwise the one the Makefile gives a build of this checkout (VERSION for the commit tagged vVERSION or outside git,
# VERSION-test.COMMIT for any other commit: a test build; docs/RELEASING.md), which the builds below are then given
VERSION=${PZ_VERSION:-$(make -s print-version 2>/dev/null || tr -d '[:space:]' < VERSION)}
WINCC=${WINCC:-x86_64-w64-mingw32-gcc-posix}
WINCXX=${WINCXX:-x86_64-w64-mingw32-g++-posix}
JOBS=${JOBS:-$( (nproc || sysctl -n hw.ncpu || echo 2) 2>/dev/null | head -1)}
export COPYFILE_DISABLE=1          # macOS tar: no ._* AppleDouble files in the archives
DOCS=(docs/USAGE.md docs/RENTED.md docs/ALGORITHMS.md docs/PZPEER.md docs/NETWORK.md docs/img)
PROGRAMS=(pzsolve pzpeer pzsign)
# the licenses of the code that pzpeer and pzsign hold besides the project's: its name in licenses/, then the file
LICENSES=(libsecp256k1.txt lib/secp256k1/COPYING cb-mpc.md signer/vendor/cb-mpc/LICENSE.md OpenSSL.txt signer/openssl-LICENSE.txt)

# owner of the archive members: root, whoever built the package (GNU tar and bsdtar spell the options differently)
TAROPTS=()
if tar --version 2>/dev/null | grep -q 'GNU tar'; then TAROPTS=(--owner=0 --group=0 --numeric-owner)
elif tar --version 2>/dev/null | grep -q bsdtar; then TAROPTS=(--uid 0 --gid 0 --numeric-owner); fi

die() { echo "package_release: $*" >&2; exit 1; }
warn() { echo "package_release: warning: $*" >&2; }
say() { echo "== $*"; }

sha256_files() { if command -v sha256sum >/dev/null 2>&1; then sha256sum "$@"; else shasum -a 256 "$@"; fi; }

STAGES=()
cleanup() { if [ ${#STAGES[@]} -gt 0 ]; then rm -rf "${STAGES[@]}"; fi; }
trap cleanup EXIT

# strip_binary FILE OS: strips the staged copy of a binary in place; it never fails the packaging (it warns and leaves the file as it was)
strip_binary() {
  local f=$1 os=$2 tool="" t before signed=0 flags
  flags=()
  case "$os" in
    macos)   tool=strip; flags=(-x) ;;                                # keeps the global symbols, drops the local ones and the debug map
    windows) for t in "${WINCC%gcc*}strip" x86_64-w64-mingw32-strip; do
               if command -v "$t" >/dev/null 2>&1; then tool=$t; break; fi
             done
             case "$(uname -s)" in MINGW*|MSYS*|CYGWIN*) [ -n "$tool" ] || tool=strip ;; esac ;;
    *)       tool=strip ;;
  esac
  if [ -z "$tool" ] || ! command -v "$tool" >/dev/null 2>&1; then warn "no strip tool for $os: the binary keeps its debug information"; return 0; fi
  # a macOS binary that is signed (the release workflow signs it before packaging) loses its signature when it is modified
  if [ "$os" = macos ] && command -v codesign >/dev/null 2>&1 && codesign -v "$f" >/dev/null 2>&1; then signed=1; fi
  before=$(wc -c < "$f" | tr -d ' ')
  cp "$f" "$f.unstripped"
  if ! "$tool" ${flags[@]+"${flags[@]}"} "$f" >/dev/null 2>&1; then
    warn "$tool failed on $(basename "$f"): the binary keeps its debug information"
    mv "$f.unstripped" "$f"; return 0
  fi
  if [ $signed = 1 ] && ! codesign -s - --force "$f" >/dev/null 2>&1; then
    warn "could not sign the stripped binary again: the binary keeps its debug information"
    mv "$f.unstripped" "$f"; return 0
  fi
  # the stripped copy must still start wherever the original starts (it cannot be tried when the binary is for another system)
  if "$f.unstripped" version >/dev/null 2>&1 && ! "$f" version >/dev/null 2>&1; then
    rm -f "$f.unstripped"; die "the stripped $(basename "$f") does not start"
  fi
  rm -f "$f.unstripped"
  echo "  stripped $(basename "$f"): $before -> $(wc -c < "$f" | tr -d ' ') bytes"
}

# pack DIR OS ARCH: stages <name>/ with the programs of the build folder DIR and writes <name>.tar.gz (linux, macos) or <name>.zip
# (windows) into $OUT
pack() {
  local dir=$1 os=$2 arch=$3 ext="" p
  case "$os" in linux|macos|windows) ;; *) die "unknown OS '$os' (linux, macos or windows)" ;; esac
  [ "$os" = windows ] && ext=.exe
  for p in "${PROGRAMS[@]}"; do [ -f "$dir/$p$ext" ] || die "no $p$ext in $dir"; done
  local name="pzsolve-$VERSION-$os-$arch"
  local stage; stage=$(mktemp -d "${TMPDIR:-/tmp}/pzpack.XXXXXX")
  STAGES+=("$stage")
  local d="$stage/$name"
  mkdir -p "$d/licenses" "$OUT"
  for p in "${PROGRAMS[@]}"; do
    cp "$dir/$p$ext" "$d/$p$ext"
    chmod 755 "$d/$p$ext"
    strip_binary "$d/$p$ext" "$os"
  done
  local i
  for ((i = 0; i < ${#LICENSES[@]}; i += 2)); do cp "${LICENSES[i + 1]}" "$d/licenses/${LICENSES[i]}" || die "missing license: ${LICENSES[i + 1]}"; done
  cp README.md "$d/"
  for f in LICENSE LICENSE.md LICENSE.txt COPYING NOTICE CHANGELOG.md; do [ -f "$f" ] && cp "$f" "$d/"; done
  local doc
  for doc in "${DOCS[@]}"; do
    [ -e "$doc" ] || die "missing document: $doc"
    mkdir -p "$d/$(dirname "$doc")"
    cp -R "$doc" "$d/$doc"
  done
  {
    echo "pzsolve, pzpeer and pzsign $VERSION"
    echo "platform:  $os-$arch"
    echo "commit:    $(git rev-parse --short HEAD 2>/dev/null || echo unknown)"
    echo "built:     $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "builder:   $(uname -sm)"
  } > "$d/BUILD-INFO.txt"
  find "$d" -type d -exec chmod 755 {} +
  find "$d" -type f ! -name 'pz*' -exec chmod 644 {} +
  rm -f "$OUT/$name.tar.gz" "$OUT/$name.zip"
  local abs_out; abs_out=$(cd "$OUT" && pwd)
  if [ "$os" = windows ]; then
    command -v zip >/dev/null 2>&1 || die "zip is not installed"
    (cd "$stage" && zip -q -X -r "$abs_out/$name.zip" "$name")
    echo "  $OUT/$name.zip"
  else
    (cd "$stage" && tar ${TAROPTS[@]+"${TAROPTS[@]}"} -czf "$abs_out/$name.tar.gz" "$name")
    echo "  $OUT/$name.tar.gz"
  fi
}

write_sums() {
  [ -d "$OUT" ] || die "no $OUT folder"
  ( cd "$OUT"
    local files=()
    for f in pzsolve-*.tar.gz pzsolve-*.zip; do [ -f "$f" ] && files+=("$f"); done
    [ ${#files[@]} -gt 0 ] || die "no archives in $OUT"
    sha256_files "${files[@]}" > SHA256SUMS
    cat SHA256SUMS )
}

build_linux() {
  if [ "$(uname -s)" != Linux ] || [ "$(uname -m)" != x86_64 ]; then die "the Linux x86-64 package is built on a Linux x86-64 machine"; fi
  local dir=build/release/linux
  say "Linux x86-64: build ($(${CC:-cc} --version | head -1))"
  rm -rf "$dir"
  make -s BUILD="$dir" PZ_VERSION="$VERSION" -j"$JOBS" all peer signer
  if [ -z "${SKIP_TESTS:-}" ]; then
    say "Linux x86-64: self-tests"
    "$dir/pzsolve" selftest | tail -2
    "$dir/pzsign" selftest | tail -1
    "$dir/pzpeer" version
  fi
  if command -v objdump >/dev/null 2>&1; then
    local r p
    for p in "${PROGRAMS[@]}"; do r=$(tools/check_binary.sh linux "$dir/$p" 2>&1) || die "$p: $r"; echo "  $p, glibc: $r"; done
  fi
  say "Linux x86-64: package"
  pack "$dir" linux x86_64
}

build_windows() {
  command -v "$WINCC" >/dev/null 2>&1 || die "$WINCC not found (Debian/Ubuntu: apt install gcc-mingw-w64-x86-64-posix)"
  local dir=build/release/windows
  say "Windows x86-64: build ($($WINCC --version | head -1))"
  rm -rf "$dir"
  make -s CC="$WINCC" CXX="$WINCXX" BUILD="$dir" PZ_VERSION="$VERSION" -j"$JOBS" all peer signer
  local objdump=${WINCC%gcc*}objdump
  if command -v "$objdump" >/dev/null 2>&1; then
    local r p
    for p in "${PROGRAMS[@]}"; do r=$(OBJDUMP="$objdump" tools/check_binary.sh windows "$dir/$p.exe" 2>&1) || die "$p.exe: $r"; echo "  $p.exe $r"; done
  fi
  if [ -z "${SKIP_TESTS:-}" ] && command -v wine >/dev/null 2>&1; then
    say "Windows x86-64: self-tests under Wine"
    WINEDEBUG=-all wine "$dir/pzsolve.exe" selftest 2>&1 | tr -d '\r' | tail -2
    WINEDEBUG=-all wine "$dir/pzsign.exe" selftest 2>&1 | tr -d '\r' | tail -1
  fi
  say "Windows x86-64: package"
  pack "$dir" windows x86_64
}

case "${1:-all}" in
  -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
  --pack)    [ $# -ge 4 ] || die "usage: $0 --pack DIR OS ARCH"; pack "$2" "$3" "$4"; exit 0 ;;
  --sums)    write_sums; exit 0 ;;
  linux)     build_linux ;;
  windows)   build_windows ;;
  all)       build_linux; build_windows ;;
  *)         die "unknown argument '$1' (see --help)" ;;
esac
say "checksums"
write_sums
