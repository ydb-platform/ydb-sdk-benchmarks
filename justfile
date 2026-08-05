set shell := ["bash", "-euo", "pipefail", "-c"]

# Native developer commands. Nix supplies the YDB C++ SDK dependency stack.

default:
    @just --list

# Run repeated measurements for every configured SDK and preserve their results.
compare scenario="scenarios/topic-smoke.json" repeat="5": rust-build cpp-build
    @python3 tools/benchctl.py compare {{ quote(scenario) }} {{ quote(repeat) }}

# Regenerate the Typst report for a completed comparison.
report run_dir:
    @python3 tools/benchctl.py report {{ quote(run_dir) }}

# Test benchmark orchestration and Typst report statistics.
bench-tools-test:
    @mkdir -p .cache
    @typst compile --root . report/stats-test.typ .cache/report-stats-test.pdf
    @python3 -m unittest tools.test_benchctl

# Run orchestration and report tests.
test: bench-tools-test

# Run the release Rust benchmark and emit result JSON on stdout.
rust-run scenario="scenarios/topic-smoke.json":
    @bash scripts/run-benchmark {{ quote(scenario) }} \
        cargo run --quiet --release --manifest-path rust/Cargo.toml --

# Build the release Rust benchmark without running it.
rust-build:
    @cargo build --quiet --release --manifest-path rust/Cargo.toml

# Build the release benchmark and its local YDB C++ SDK.
cpp-build:
    @just _cpp-native-build native

# Build and run the release benchmark. Defaults to local YDB.
cpp-run scenario="scenarios/topic-smoke.json":
    @just _cpp-native-build native >&2
    @just _cpp-native-run native {{ quote(scenario) }}

# Run native ASan and UBSan; defaults to the one-reader smoke scenario.
cpp-asan scenario="scenarios/topic-smoke.json":
    @just _cpp-native-build native-asan >&2
    @ASAN_OPTIONS=abort_on_error=1:detect_leaks=0:symbolize=1 \
        UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
        just _cpp-native-run native-asan {{ quote(scenario) }}

# Run native TSan on AMD64.
cpp-tsan scenario="scenarios/topic-smoke.json":
    @if [[ "$(uname -m)" != x86_64 ]]; then \
        echo "TSan requires a native AMD64 host; use 'just cpp-asan' on this machine" >&2; \
        exit 2; \
    fi
    @just _cpp-native-build native-tsan >&2
    @TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1 \
        just _cpp-native-run native-tsan {{ quote(scenario) }}

_cpp-native-build preset:
    #!/usr/bin/env bash
    set -euo pipefail
    cd cpp
    cmake --preset "{{ preset }}"
    cmake --build --preset "{{ preset }}"
    if [[ "{{ preset }}" == native ]]; then
        ln -sfn cpp/build/native/compile_commands.json \
            ../compile_commands.json
    fi

_cpp-native-run preset scenario:
    @bash scripts/run-benchmark {{ quote(scenario) }} \
        cpp/build/{{ preset }}/ydb-sdk-compare
