#!/usr/bin/env bash
# Builds the shared ReXGlue SDK for Linux (<shared>/linux-amd64): the same runtime as the Windows base install, built
# here from source, with Any360's code generator in bin/rexglue.
#
#   sdk/build-rexglue-linux.sh --base-repo DIR [--shared DIR] [--work DIR] [--mirror DIR] [--jobs N]
#   sdk/build-rexglue-linux.sh --check --base-repo DIR [--shared DIR] [--work DIR]
#
# The runtime tree is the pinned release (sdk/rexglue-sdk/baseline.env) with the base patches and then Any360's Linux
# runtime patches (sdk/rexglue-sdk/runtime-linux). The base patches are those of the Windows base install
# (sdk/rexglue-sdk/base): the Crackdown port's patches/rexglue-sdk at BASE_COMMIT (DIR is a clone of it that has the
# commit), with the files of sdk/rexglue-sdk/base in place of its own; every NNNN-name.patch and NNNN-name.linux.patch,
# in name order (.windows.patch skipped). The non-.linux ones must be exactly windows-base.txt: same names, same
# SHA-256. Its install (Debug, Release and RelWithDebInfo, as the release archive) is the
# shared install (built without the release's tests, whose PowerPC assembler needs glibc 2.33); its unit tests tagged
# [any360] must pass. The code generator tree is the release with only
# Any360's series (sdk/rexglue-sdk/patches); its Release rexglue replaces bin/rexglue. The install patches
# (sdk/rexglue-sdk/install, paths of the install) apply to the installed files last.
# --mirror is a local clone of the release with its submodules (the Windows <shared>/src): the source is cloned from
# it instead of the network. --work (default ~/.cache/any360-rexglue) holds both trees and their builds; keep it on a
# Linux file system. The build host's glibc is the install's floor (Ubuntu 20.04: 2.31). Needs git, clang-20,
# clang++-20, lld-20, cmake 3.25+, ninja and the release's Linux build packages.
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
ROOT="$(cd "$HERE/.." && pwd)"
SERIES="$HERE/rexglue-sdk"
CC=clang-20
CXX=clang++-20
STAMP_NAME=any360-rexglue.txt

fail() { echo "ERROR: $*" >&2; exit 1; }
baseline() { sed -n "s|^$1=||p" "$SERIES/baseline.env" | tr -d '\r'; }
sha() { sha256sum "$1" | cut -d' ' -f1 | tr a-f A-F; }

BASE_REPO= SHARED="${ANY360_REXGLUE_DIR:-}" WORK="$HOME/.cache/any360-rexglue" MIRROR= JOBS= CHECK=
while [ $# -gt 0 ]; do
  case "$1" in
    --base-repo) BASE_REPO="$2"; shift 2 ;;
    --shared) SHARED="$2"; shift 2 ;;
    --work) WORK="$2"; shift 2 ;;
    --mirror) MIRROR="$2"; shift 2 ;;
    --jobs) JOBS="$2"; shift 2 ;;
    --check) CHECK=1; shift ;;
    *) fail "unknown argument $1" ;;
  esac
done
[ -n "$SHARED" ] || SHARED="$(cd "$ROOT/.." && pwd)/rexglue-sdk"
[ -d "$BASE_REPO" ] || fail "--base-repo: no folder '$BASE_REPO'"
INSTALL="$SHARED/linux-amd64"
BASE_SPEC="$SERIES/base/windows-base.txt"
base_env() { sed -n "s|^$1=||p" "$SERIES/base/base.env" | tr -d '\r'; }
BASE_COMMIT="$(base_env BASE_COMMIT)" BASE_PATCH_DIR="$(base_env BASE_PATCH_DIR)"
[ -n "$BASE_COMMIT" ] && [ -n "$BASE_PATCH_DIR" ] || fail "sdk/rexglue-sdk/base/base.env lacks the base commit"
git -c safe.directory="$BASE_REPO" -C "$BASE_REPO" cat-file -e "$BASE_COMMIT^{commit}" 2>/dev/null || fail "$BASE_REPO does not have $BASE_COMMIT"
BASE_PATCHES="$WORK/base-patches"
rm -rf "$BASE_PATCHES"
mkdir -p "$BASE_PATCHES"
git -c safe.directory="$BASE_REPO" -C "$BASE_REPO" archive "$BASE_COMMIT" "$BASE_PATCH_DIR" |
  tar -x -C "$BASE_PATCHES" --strip-components="$(tr -cd / <<< "$BASE_PATCH_DIR/" | wc -c)"
cp "$SERIES"/base/*.patch "$BASE_PATCHES/"

SDK_VERSION="$(baseline SDK_VERSION)" SDK_TAG="$(baseline SDK_TAG)" SDK_COMMIT="$(baseline SDK_COMMIT)"
SDK_REPO="$(baseline SDK_REPO)" BUILD_FLAGS="$(baseline BUILD_FLAGS)"
[ -n "$SDK_VERSION" ] && [ -n "$SDK_COMMIT" ] || fail "sdk/rexglue-sdk/baseline.env lacks the release pin"

mapfile -t BASE < <(cd "$BASE_PATCHES" && ls -1 | grep -E '^[0-9]{4}-[a-z0-9-]+(\.linux)?\.patch$' | LC_ALL=C sort)
mapfile -t RUNTIME < <(cd "$SERIES/runtime-linux" && ls -1 *.patch | LC_ALL=C sort)
mapfile -t INSTALLED < <(cd "$SERIES/install" && ls -1 *.patch | LC_ALL=C sort)
mapfile -t CODEGEN < <(cd "$SERIES/patches" && ls -1 *.patch | LC_ALL=C sort)
[ "${#BASE[@]}" -gt 0 ] || fail "no patches in $BASE_PATCHES"

# The base patch set is the Windows base's: same names and hashes, .linux patches aside.
declare -A STAMPED=()
while IFS='=' read -r key value; do
  STAMPED["$key"]="$(tr -d '\r' <<< "$value")"
done < "$BASE_SPEC"
[ "${#STAMPED[@]}" -gt 0 ] || fail "$BASE_SPEC lists no patch"
declare -A SEEN=()
for name in "${BASE[@]}"; do
  case "$name" in *.linux.patch) continue ;; esac
  [ -n "${STAMPED[$name]:-}" ] || fail "$name is not in the Windows base ($BASE_SPEC)"
  [ "${STAMPED[$name]}" = "$(sha "$BASE_PATCHES/$name")" ] || fail "$name differs from the Windows base's"
  SEEN["$name"]=1
done
for name in "${!STAMPED[@]}"; do
  [ -n "${SEEN[$name]:-}" ] || fail "the Windows base was built with $name, which $BASE_PATCHES lacks"
done

inputs() {
  echo "baseline=$SDK_TAG $SDK_COMMIT"
  echo "base commit=$BASE_COMMIT"
  for name in "${BASE[@]}"; do echo "base $name=$(sha "$BASE_PATCHES/$name")"; done
  for name in "${RUNTIME[@]}"; do echo "runtime-linux $name=$(sha "$SERIES/runtime-linux/$name")"; done
  for name in "${CODEGEN[@]}"; do echo "patch $name=$(sha "$SERIES/patches/$name")"; done
  for name in "${INSTALLED[@]}"; do echo "install $name=$(sha "$SERIES/install/$name")"; done
  echo "toolchain=$("$CXX" --version | sed -n 1p); flags $BUILD_FLAGS"
  echo "glibc=$(ldd --version | sed -n '1s/.* //p')"
}

if [ -n "$CHECK" ]; then
  [ -f "$INSTALL/$STAMP_NAME" ] || fail "$INSTALL has no $STAMP_NAME (run sdk/build-rexglue-linux.sh)"
  diff <(grep -v '^rexglue=' "$INSTALL/$STAMP_NAME") <(inputs) >/dev/null ||
    fail "$INSTALL was built from other inputs than the current series and base"
  [ "$(grep '^rexglue=' "$INSTALL/$STAMP_NAME")" = "rexglue=$(sha "$INSTALL/bin/rexglue")" ] ||
    fail "$INSTALL/bin/rexglue is not the one built from the series"
  echo "rexglue-sdk install: $INSTALL is current"
  exit 0
fi

for tool in git "$CC" "$CXX" ld.lld-20 cmake ninja sha256sum readelf; do
  command -v "$tool" >/dev/null || fail "$tool is required"
done
PARALLEL=(--parallel)
[ -n "$JOBS" ] && PARALLEL=(--parallel "$JOBS")

# A clone of the release with its submodules, from the mirror when there is one.
clone() {
  local from="$1" dest="$2"
  if [ ! -d "$dest/.git" ]; then
    mkdir -p "$(dirname "$dest")"
    git clone -q --no-checkout "$from" "$dest"
  fi
  git -C "$dest" -c advice.detachedHead=false checkout -q "$SDK_COMMIT"
  git -C "$dest" checkout -q -- .
  git -C "$dest" clean -fdq -e out
  git -C "$dest" submodule init -q
  if [ "$from" != "$SDK_REPO" ]; then
    local key name
    while read -r key _; do
      name="${key#submodule.}"; name="${name%.path}"
      git -C "$dest" config "submodule.$name.url" "$from/.git/modules/$name"
    done < <(git -C "$dest" config -f .gitmodules --get-regexp '\.path$')
  fi
  git -C "$dest" -c protocol.file.allow=always submodule update -q --init
}

apply_all() {
  local tree="$1" dir="$2"; shift 2
  local name
  for name in "$@"; do
    git -C "$tree" apply --check "$dir/$name" || fail "$name no longer applies to ReXGlue $SDK_TAG"
    git -C "$tree" apply "$dir/$name"
  done
}

configure() {
  local tree="$1"; shift
  local flags="$BUILD_FLAGS -ffile-prefix-map=$tree=."
  (cd "$tree" && cmake --preset linux-amd64 "-DCMAKE_C_COMPILER=$CC" "-DCMAKE_CXX_COMPILER=$CXX" \
    "-DCMAKE_C_FLAGS=$flags" "-DCMAKE_CXX_FLAGS=$flags" "$@" >/dev/null)
}

RT="$WORK/runtime"
CG="$WORK/codegen"
SOURCE="${MIRROR:-$SDK_REPO}"
echo "== Source $SDK_TAG ($SDK_COMMIT) from $SOURCE"
clone "$SOURCE" "$RT"
clone "$RT" "$CG"

echo "== Runtime: ${#BASE[@]} base patches, ${#RUNTIME[@]} Linux runtime patches"
apply_all "$RT" "$BASE_PATCHES" "${BASE[@]}"
apply_all "$RT" "$SERIES/runtime-linux" "${RUNTIME[@]}"
configure "$RT" -DREXGLUE_BUILD_TESTS=OFF
cmake --build "$RT/out/build/linux-amd64" --target install "${PARALLEL[@]}"
configure "$RT" -DREXGLUE_BUILD_TESTS=ON
cmake --build "$RT/out/build/linux-amd64" --config RelWithDebInfo --target unit_tests "${PARALLEL[@]}"
UNIT="$(find "$RT/out" -type f -name unit_tests -path '*RelWithDebInfo*' | head -1)"
[ -x "$UNIT" ] || fail "unit_tests was not built"
"$UNIT" '[any360]'

echo "== Code generator: ${#CODEGEN[@]} patches"
apply_all "$CG" "$SERIES/patches" "${CODEGEN[@]}"
configure "$CG" -DCMAKE_BUILD_WITH_INSTALL_RPATH=ON
cmake --build "$CG/out/build/linux-amd64" --config Release --target rexglue "${PARALLEL[@]}"
BUILT="$CG/out/linux-amd64/Release/rexglue"
[ -x "$BUILT" ] || fail "the code generator build output is missing: $BUILT"

echo "== Install $INSTALL"
NEXT="$INSTALL.next"
rm -rf "$NEXT"
mkdir -p "$SHARED"
cp -a "$RT/out/install/linux-amd64" "$NEXT"
cp "$BUILT" "$NEXT/bin/rexglue"
for name in "${INSTALLED[@]}"; do
  (cd "$NEXT" && GIT_CEILING_DIRECTORIES="$SHARED" git apply "$SERIES/install/$name") ||
    fail "$name does not apply to the install"
done
sed -i -e 's|^prefix=.*|prefix=${pcfiledir}/../..|' -e 's|^exec_prefix=.*|exec_prefix=${prefix}|' "$NEXT"/lib/pkgconfig/*.pc
if grep -rlI -e "$WORK" -e "$SHARED" "$NEXT/lib/cmake" "$NEXT/lib/pkgconfig" "$NEXT/share" ||
   readelf -d "$NEXT/bin/rexglue" | grep -E 'R(UN)?PATH' | grep -v "\[\$ORIGIN"; then
  fail "the install names a path of the build machine"
fi
VERSION="$(LD_LIBRARY_PATH="$NEXT/lib" "$NEXT/bin/rexglue" --version 2>&1 | tr -d '\r')"
[ "$VERSION" = "$SDK_VERSION" ] || fail "the installed rexglue does not start ('$VERSION')"
elf_files() {
  local file
  while IFS= read -r -d '' file; do
    if [ "$(head -c 4 "$file" | od -An -tx1 | tr -d ' ')" = 7f454c46 ]; then printf '%s\0' "$file"; fi
  done < <(find "$NEXT/bin" "$NEXT/lib" -type f -print0)
}
FLOOR="$(elf_files | xargs -0 readelf -V | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)"
[ -n "$FLOOR" ] || fail "no glibc version found in the install's binaries"
while IFS= read -r -d '' library; do
  python3 -c 'import ctypes, sys; ctypes.CDLL(sys.argv[1], mode=ctypes.RTLD_LOCAL | 2)' "$library" ||
    fail "$library does not load with every symbol resolved"
done < <(find "$NEXT/lib" -maxdepth 1 -type f -name '*.so' -print0)
GLIBC="$(ldd --version | sed -n '1s/.* //p')"
[ "$(printf '%s\n%s\n' "${FLOOR#GLIBC_}" "$GLIBC" | sort -V | tail -1)" = "$GLIBC" ] ||
  fail "the install needs $FLOOR, above the build host's glibc $GLIBC"
{ inputs; echo "rexglue=$(sha "$NEXT/bin/rexglue")"; } > "$NEXT/$STAMP_NAME"
if [ -d "$INSTALL" ]; then
  rm -rf "$INSTALL.old"
  mv "$INSTALL" "$INSTALL.old"
  mv "$NEXT" "$INSTALL"
  rm -rf "$INSTALL.old"
else
  mv "$NEXT" "$INSTALL"
fi
echo "rexglue-sdk install: $INSTALL ($SDK_VERSION, needs $FLOOR)"
