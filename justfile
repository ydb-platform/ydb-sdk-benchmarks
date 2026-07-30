set shell := ["bash", "-euo", "pipefail", "-c"]

default:
    @just --list

# Record a named benchmark run. Defaults to the topic smoke scenario.
run name scenario="scenarios/topic-smoke.json":
    #!/usr/bin/env bash
    set -euo pipefail

    repo_root="$(git rev-parse --show-toplevel)"
    cd "$repo_root"

    name={{ quote(name) }}
    scenario={{ quote(scenario) }}
    if [[ ! "$name" =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ ]]; then
        echo "run name must start with an alphanumeric character and contain only letters, numbers, '.', '_' or '-': $name" >&2
        exit 2
    fi
    if [[ ! -f "$scenario" ]]; then
        echo "scenario does not exist: $scenario" >&2
        exit 2
    fi

    timestamp="$(date -u +%Y%m%dT%H%M%SZ)"
    run_name="${name}-${timestamp}"
    results_dir="$repo_root/results"
    run_dir="$results_dir/$run_name"
    mkdir -p "$results_dir"
    if [[ -e "$run_dir" ]]; then
        echo "result run already exists: $run_dir" >&2
        exit 2
    fi

    staging_dir="$(mktemp -d "$results_dir/.${run_name}.XXXXXX")"
    cleanup() {
        rm -rf -- "$staging_dir"
    }
    trap cleanup EXIT

    just _record-results "$scenario" "$staging_dir"
    mv -- "$staging_dir" "$run_dir"
    trap - EXIT

    ln -sfn "$run_name" "$results_dir/latest"
    echo "$run_dir"

# Run the release Rust benchmark and emit result JSON on stdout.
rust-run scenario="scenarios/topic-smoke.json":
    #!/usr/bin/env bash
    set -euo pipefail

    repo_root="$(git rev-parse --show-toplevel)"
    cd "$repo_root"

    scenario={{ quote(scenario) }}
    if [[ ! -f "$scenario" ]]; then
        echo "scenario does not exist: $scenario" >&2
        exit 2
    fi

    if [[ -z "${YDB_CONNECTION_STRING:-}" ]]; then
        export YDB_CONNECTION_STRING=grpc://localhost:2136/local
        export YDB_ANONYMOUS_CREDENTIALS=1
    fi
    if [[ "$YDB_CONNECTION_STRING" == "grpc://localhost:2136/local" ]]; then
        if ! nc -z localhost 2136 >/dev/null 2>&1; then
            docker compose --project-directory "$repo_root" \
                up -d --wait ydb >&2
        fi
    fi

    cargo run --quiet --release --manifest-path rust/Cargo.toml -- \
        "$scenario"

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
    #!/usr/bin/env bash
    set -euo pipefail
    repo_root="$(git rev-parse --show-toplevel)"
    scenario={{ quote(scenario) }}
    if [[ ! -f "$scenario" ]]; then
        echo "scenario does not exist: $scenario" >&2
        exit 2
    fi

    if [[ -z "${YDB_CONNECTION_STRING:-}" ]]; then
        export YDB_CONNECTION_STRING=grpc://localhost:2136/local
        export YDB_ANONYMOUS_CREDENTIALS=1
    fi
    if [[ "$YDB_CONNECTION_STRING" == "grpc://localhost:2136/local" ]]; then
        if ! nc -z localhost 2136 >/dev/null 2>&1; then
            docker compose --project-directory "$repo_root" \
                up -d --wait ydb >&2
        fi
    fi
    "$repo_root/cpp/build/{{ preset }}/ydb-sdk-compare" \
        "$scenario"

_record-results scenario output_dir:
    #!/usr/bin/env bash
    set -euo pipefail

    scenario={{ quote(scenario) }}
    output_dir={{ quote(output_dir) }}
    workload_kind="$(jq -er '.workload.kind | strings' "$scenario")"

    just rust-run "$scenario" > "$output_dir/rust.json"
    if [[ "$workload_kind" == topic ]]; then
        just cpp-run "$scenario" > "$output_dir/cpp.json"
    fi
