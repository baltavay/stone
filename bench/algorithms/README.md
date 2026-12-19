# Algorithm benchmarks

This directory contains the same four CPU-bound workloads implemented in
Tash, C, C++, Rust, Crystal, and Zig. Each implementation reads the `BENCH`
environment variable, runs one workload, and prints a checksum. The harness
verifies every checksum and reports median wall-clock time over repeated runs.

## Workloads

| Workload | Algorithm | Size |
|---|---|---:|
| `fib` | Naive recursive Fibonacci | `fib(40)` |
| `sieve` | Sieve of Eratosthenes with 64-bit integer flags | `n = 20,000,000` |
| `matmul` | Flat-array integer matrix multiplication | `500 × 500` |
| `qsort` | Recursive quicksort on an LCG-filled array | `n = 2,000,000` |

All numeric arrays are 64-bit signed integers in every language, so the
workloads exercise the same arithmetic and memory-access patterns.
Checksums are also identical across languages:

| Workload | Checksum |
|---|---:|
| `fib` | `102334155` |
| `sieve` | `1270607` |
| `matmul` | `263997317419` |
| `qsort` | `10144280061` |

## Running

```sh
bash bench/algorithms/run.sh
```

Useful environment variables:

- `RUNS=5` — timed repeats per language/workload (default 5; one warmup is
  always run first).
- `PIN_CPU=2` — pin each run to a CPU core with `taskset` for lower noise.
- `ZIG=/path/to/zig` — Zig executable if it is not on `PATH`.
- `TASHC=/path/to/tashc` — compiler path if not at `build/tashc`.
- `BUILD_DIR=...` — output and timing directory (default `build/algorithms`).

Build modes used by the harness:

- Tash: `tashc --release` (`cc -O2`)
- C: `gcc -O2 -std=c11`
- C++: `g++ -O2 -std=c++17`
- Rust: `rustc -C opt-level=2`
- Crystal: `crystal build --release`
- Zig: `zig build-exe -O ReleaseSafe`

Timings are external wall-clock milliseconds including process startup. For
smaller workloads, process startup is a non-negligible fraction of the result;
the selected sizes keep workload time well above startup on the test machine.

## Sample results

Environment: AMD Ryzen 5 3500X (6 cores), Linux 7.3.6, GCC 16.2.1,
rustc 1.94.1, Crystal 1.21.0, `RUNS=5`, `PIN_CPU=2`. Zig was not installed
for this rerun, so its column is `n/a`.

| Workload | Tash | C | C++ | Rust | Crystal | Zig | Fastest |
|---|---:|---:|---:|---:|---:|---:|---|
| fib | 252.4 | 264.9 | 261.8 | 428.2 | 575.7 | n/a | Tash |
| sieve | 496.1 | 477.0 | 460.8 | 446.5 | 516.5 | n/a | Rust |
| matmul | 174.4 | 175.2 | 177.7 | 165.2 | 229.5 | n/a | Rust |
| qsort | 257.0 | 254.1 | 251.1 | 246.5 | 324.6 | n/a | Rust |

Tash compiles to C and uses `cc -O2`; array-heavy workloads use preallocated
`Array(Int).new`, inline checked access fast paths, and loop versioning that
hoists array bounds guards out of simple counted loops. Remaining array
overhead is mostly arithmetic in loops that cannot be guarded up front.
