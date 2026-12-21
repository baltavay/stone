#!/usr/bin/env bash
set -euo pipefail

# Build and benchmark stone against C, C++, Rust, Crystal, and Zig.
# Usage:
#   bash bench/algorithms/run.sh
#   RUNS=5 PIN_CPU=2 ZIG=/path/to/zig bash bench/algorithms/run.sh
#
# All implementations read the same BENCH env var and print one checksum.

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/../.." && pwd)"
BUILD_DIR="${BUILD_DIR:-$ROOT/build/algorithms}"
RUNS="${RUNS:-5}"
STONEC="${STONEC:-$ROOT/build/stonec}"
ZIG="${ZIG:-zig}"
PIN_CPU="${PIN_CPU:-}"

mkdir -p "$BUILD_DIR"
mkdir -p "$BUILD_DIR/bin"
mkdir -p "$BUILD_DIR/timings"
rm -f "$BUILD_DIR/timings"/*.txt

languages=(stone c cpp rust crystal zig)
declare -A available=()
declare -A binary=()
declare -A label=(
  [stone]="stone"
  [c]="C"
  [cpp]="C++"
  [rust]="Rust"
  [crystal]="Crystal"
  [zig]="Zig"
)

build_one() {
  local lang="$1"
  local out="$BUILD_DIR/bin/$lang"
  mkdir -p "$out"
  binary[$lang]="$out/bench"
  case "$lang" in
    stone)
      if [[ -x "$STONEC" ]]; then
        "$STONEC" --release "$SCRIPT_DIR/stone/bench.stone" -o "$out/bench"
        available[$lang]=1
      else
        echo "warning: skipping stone: missing $STONEC" >&2
      fi
      ;;
    c)
      if command -v gcc >/dev/null 2>&1; then
        gcc -O2 -std=c11 "$SCRIPT_DIR/c/bench.c" -o "$out/bench"
        available[$lang]=1
      else
        echo "warning: skipping C: gcc not found" >&2
      fi
      ;;
    cpp)
      if command -v g++ >/dev/null 2>&1; then
        g++ -O2 -std=c++17 "$SCRIPT_DIR/cpp/bench.cpp" -o "$out/bench"
        available[$lang]=1
      else
        echo "warning: skipping C++: g++ not found" >&2
      fi
      ;;
    rust)
      if command -v rustc >/dev/null 2>&1; then
        rustc -C opt-level=2 "$SCRIPT_DIR/rust/bench.rs" -o "$out/bench"
        available[$lang]=1
      else
        echo "warning: skipping Rust: rustc not found" >&2
      fi
      ;;
    crystal)
      if command -v crystal >/dev/null 2>&1; then
        crystal build --release "$SCRIPT_DIR/crystal/bench.cr" -o "$out/bench"
        available[$lang]=1
      else
        echo "warning: skipping Crystal: crystal not found" >&2
      fi
      ;;
    zig)
      if command -v "$ZIG" >/dev/null 2>&1 || [[ -x "$ZIG" ]]; then
        "$ZIG" build-exe "$SCRIPT_DIR/zig/bench.zig" -O ReleaseSafe \
          -femit-bin="$out/bench" \
          --cache-dir "$BUILD_DIR/zig-cache" \
          --global-cache-dir "$BUILD_DIR/zig-global-cache"
        available[$lang]=1
      else
        echo "warning: skipping Zig: '$ZIG' not found" >&2
      fi
      ;;
  esac
}

run_bench() {
  local lang="$1"
  local workload="$2"
  if [[ -n "$PIN_CPU" ]] && command -v taskset >/dev/null 2>&1; then
    taskset -c "$PIN_CPU" env BENCH="$workload" "${binary[$lang]}"
  else
    env BENCH="$workload" "${binary[$lang]}"
  fi
}

time_ns() {
  date +%s%N
}

expected_for() {
  case "$1" in
    fib) echo "102334155" ;;
    sieve) echo "1270607" ;;
    matmul) echo "263997317419" ;;
    qsort) echo "10144280061" ;;
    *) echo "unknown workload: $1" >&2; return 1 ;;
  esac
}

workloads=(fib sieve matmul qsort)

echo "Building benchmark binaries in $BUILD_DIR..." >&2
for lang in "${languages[@]}"; do
  build_one "$lang"
done

declare -A median_ns=()
declare -A median_ms=()

echo "Running warmups..." >&2
for lang in "${languages[@]}"; do
  [[ -n "${available[$lang]:-}" ]] || continue
  for workload in "${workloads[@]}"; do
    expected="$(expected_for "$workload")"
    got="$(run_bench "$lang" "$workload")"
    if [[ "$got" != "$expected" ]]; then
      echo "checksum mismatch: $lang/$workload expected $expected got $got" >&2
      exit 1
    fi
  done
done

echo "Measuring ${RUNS} run(s) per language/workload..." >&2
for lang in "${languages[@]}"; do
  [[ -n "${available[$lang]:-}" ]] || continue
  for workload in "${workloads[@]}"; do
    expected="$(expected_for "$workload")"
    timing_file="$BUILD_DIR/timings/${lang}_${workload}.txt"
    : > "$timing_file"
    for ((r = 1; r <= RUNS; r++)); do
      start="$(time_ns)"
      got="$(run_bench "$lang" "$workload")"
      end="$(time_ns)"
      if [[ "$got" != "$expected" ]]; then
        echo "checksum mismatch: $lang/$workload expected $expected got $got" >&2
        exit 1
      fi
      echo "$((end - start))" >> "$timing_file"
    done
  done
done

median_ns_for() {
  sort -n "$1" | awk '{ a[NR] = $1 } END {
    if (NR == 0) { print 0; exit }
    if (NR % 2 == 1) printf "%.0f", a[(NR + 1) / 2];
    else printf "%.0f", (a[NR / 2] + a[NR / 2 + 1]) / 2;
  }'
}

for workload in "${workloads[@]}"; do
  for lang in "${languages[@]}"; do
    [[ -n "${available[$lang]:-}" ]] || continue
    timing_file="$BUILD_DIR/timings/${lang}_${workload}.txt"
    ns="$(median_ns_for "$timing_file")"
    median_ns["${lang}_${workload}"]="$ns"
    median_ms["${lang}_${workload}"]="$(awk -v ns="$ns" 'BEGIN { printf "%.1f", ns / 1000000.0 }')"
  done
done

echo
echo "| Workload | stone | C | C++ | Rust | Crystal | Zig | Fastest |"
echo "|---|---:|---:|---:|---:|---:|---:|---|"
for workload in "${workloads[@]}"; do
  printf "| %s |" "$workload"
  best_lang=""
  best_ns=""
  for lang in "${languages[@]}"; do
    if [[ -n "${available[$lang]:-}" ]]; then
      printf " %s |" "${median_ms[${lang}_${workload}]}"
      ns="${median_ns[${lang}_${workload}]}"
      if [[ -z "$best_ns" || "$ns" -lt "$best_ns" ]]; then
        best_ns="$ns"
        best_lang="${label[$lang]}"
      fi
    else
      printf " n/a |"
    fi
  done
  printf " %s |\n" "$best_lang"
done
echo
echo "Times are median wall-clock milliseconds including process startup (RUNS=$RUNS)."
echo "Toolchain modes: stone --release (-O2), C/C++ -O2, Rust -C opt-level=2, Crystal --release, Zig -O ReleaseSafe."
