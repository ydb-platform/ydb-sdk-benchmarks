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

_record-results scenario output_dir:
    @just rust-run {{ quote(scenario) }} > {{ quote(output_dir + "/rust.json") }}
