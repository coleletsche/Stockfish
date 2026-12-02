#!/usr/bin/env bash
# Run from the harness checkout on a native Linux x86-64 host.
set -euo pipefail
export LC_ALL=C
arch=${1:?Pass x86-64-avx2 or x86-64-avx512icl}
out=${2:?Pass an output directory}
mkdir -p "$out"
out=$(cd "$out" && pwd)
base=96b1f64ec4b4bf725e6e5443fe99d14bac003f81
compact=cd5d8c554cf3dd92a858367a4ad1e68950932185
lscpu | tee "$out/cpu.txt"
cxx=${CXX:-g++}
"$cxx" --version | tee "$out/compiler.txt"
native=$(sh scripts/get_native_properties.sh)
model=$(awk -F ': ' '/^model name/{print $2;exit}' /proc/cpuinfo)
printf '%s\n' "$native" "$model" "$arch" "$base" "$compact" > "$out/config.txt"
summary=${GITHUB_STEP_SUMMARY:-/dev/stdout}
echo "### $arch on $model ($native)" >> "$summary"

case "$arch" in
  x86-64-avx512icl) supported=$([[ $native == x86-64-avx512icl ]] && echo yes || echo no);;
  x86-64-avx2) supported=$(grep -qw avx2 /proc/cpuinfo && echo yes || echo no);;
  *) exit 2;;
esac
if [[ $(uname -m) != x86_64 || $supported != yes ]]; then
    echo "Unsupported CPU for $arch; no timings collected." | tee "$out/unsupported.txt" >> "$summary"
    exit 0
fi

scratch=$(mktemp -d)
jobs=$(nproc)
if (( jobs > 4 )); then jobs=4; fi
for name in base compact; do
    ref=$base
    if [[ $name == compact ]]; then ref=$compact; fi
    mkdir "$scratch/$name"
    git archive "$ref" | tar -x -C "$scratch/$name"
    if [[ $name == compact ]]; then
        cp "$scratch/base/src/nn-cffaa7088d7d.nnue" "$scratch/compact/src/"
    fi
    make -C "$scratch/$name/src" -j"$jobs" profile-build ARCH="$arch" COMP=gcc COMPCXX="$cxx" > "$out/build-$name.log" 2>&1 || { tail -60 "$out/build-$name.log"; exit 1; }
done
python3 tools/native-bench/measure.py "$scratch/base/src/stockfish" "$scratch/compact/src/stockfish" "$out"
cat "$out/result.json" >> "$summary"
