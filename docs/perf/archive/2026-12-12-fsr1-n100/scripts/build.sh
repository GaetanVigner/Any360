#!/usr/bin/env bash
# Linux build for the FSR 1 measure on the N100, in WSL Ubuntu 20.04 (clang-20), in its own folders (~/lx/fsr):
#   1. Any360 at the fsr-n100 commit (git archive of the worktree), layer/sys built on its own: gfx_render_tests,
#      gfx_fsr_bench;
#   2. Crackdown port dfab703 (the tree of the last build played on the N100, ~/lx/pc0/crackdown, with its patched
#      ReXGlue SDK) on that Any360; packed as crackdown-fsr.tar (crackdown, librexruntime.so, librexgpu-xenos.so).
#   wsl -d Ubuntu-20.04 -- bash build.sh /mnt/f/Any360/wt-fsr-n100
set -uo pipefail
WT="${1:?Any360 worktree (WSL path)}"
LX="$HOME/lx/fsr"
mkdir -p "$LX/deploy"

echo "== Any360 snapshot $(date +%T)"
rev=$(git -C "$WT" rev-parse --short HEAD)
rm -rf "$LX/any360"; mkdir -p "$LX/any360"
git -C "$WT" archive --format=tar HEAD | tar -xf - -C "$LX/any360"
echo "$rev" > "$LX/any360.rev"
# VERSION + commit count for the version header (tools/any360_version.py reads git; the archive has none).
python3 "$WT/tools/any360_version.py" > "$LX/any360.version" 2>/dev/null || true

echo "== gfx tests configure $(date +%T)"
cmake -S "$LX/any360/layer/sys" -B "$LX/gfx" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_C_COMPILER=clang-20 -DCMAKE_CXX_COMPILER=clang++-20 > "$LX/gfx-configure.log" 2>&1 \
  || { tail -30 "$LX/gfx-configure.log"; exit 1; }
echo "== gfx tests build $(date +%T)"
cmake --build "$LX/gfx" --target gfx_render_tests gfx_fsr_bench > "$LX/gfx-build.log" 2>&1 \
  || { grep -E 'error:|FAILED:' "$LX/gfx-build.log" | head -40; exit 1; }
tar -cf "$LX/deploy/gfx-fsr-tests.tar" -C "$LX/gfx/gfx" gfx_render_tests gfx_fsr_bench
ls -la "$LX/deploy/gfx-fsr-tests.tar"

echo "== Crackdown snapshot $(date +%T)"
if [ ! -d "$LX/crackdown" ]; then
  rsync -a --exclude out "$HOME/lx/pc0/crackdown/" "$LX/crackdown/"
fi
cd "$LX/crackdown"
bash tools/build-patched-rexruntime.sh --check "$PWD/tools/rexglue/linux-amd64" || exit 1
echo "== Crackdown configure $(date +%T)"
cmake --preset linux-amd64-release -DCRACKDOWN_ANY360_DIR="$LX/any360" -DANY360_FFMPEG_INCLUDE="$HOME/lx/ffmpeg-headers" \
  > "$LX/crackdown-configure.log" 2>&1 || { tail -30 "$LX/crackdown-configure.log"; exit 1; }
echo "== Crackdown build $(date +%T)"
if cmake --build --preset linux-amd64-release -- -k 0 > "$LX/crackdown-build.log" 2>&1; then
  echo "BUILD OK"
else
  echo "BUILD FAILED"; grep -E 'error:|FAILED:|undefined reference' "$LX/crackdown-build.log" | sort | uniq -c | sort -rn | head -40; exit 1
fi
B=out/build/linux-amd64-release
tar -cf "$LX/deploy/crackdown-fsr-$rev.tar" -C "$B" crackdown librexruntime.so librexgpu-xenos.so
sha1sum "$B/crackdown" "$LX/deploy/crackdown-fsr-$rev.tar"
echo "== done $(date +%T)"
