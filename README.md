# YDB SDK benchmarks

Run the same workload against the same YDB through different SDKs. A benchmark
reads one scenario JSON and prints one result JSON.

## Compare the SDKs

Enter the reproducible development environment and run five independent
processes per SDK:

```bash
nix develop .#cpp
just compare scenarios/query-single-thread.json
```

Pass a different repetition count as the second argument:

```bash
just compare scenarios/topic-multi-thread.json 10
```

Every configured benchmark is built once. Each repetition runs the SDKs
sequentially, rotating which SDK runs first to balance execution position. A
successful comparison prints the generated PDF path and stores its artifacts
under the scenario name:

```text
results/
└── query-single-thread/
    ├── 20260803T120000Z-42117/
    │   ├── raw/
    │   │   ├── rust-001.json
    │   │   ├── cpp-001.json
    │   │   └── ...
    │   ├── logs/
    │   │   ├── rust-001.stderr.log
    │   │   ├── cpp-001.stderr.log
    │   │   └── ...
    │   ├── scenario.json
    │   └── query-single-thread.pdf
    └── latest -> 20260803T120000Z-42117
```

The PDF gives every SDK its own column with the median and minimum–maximum run
range. “Best” names the leading SDK and its margin over the runner-up: higher
throughput or lower latency. Reports accept any two or more implementations as
long as every implementation has the same scenario and run count. The complete
scenario is embedded in the report.

Raw native JSON remains the source of truth. Regenerate the PDF from it at any
time:

```bash
just report results/query-single-thread/latest
```

The run directory becomes `latest` only after every native run and Typst
compilation succeed. Work starts under
`results/incomplete/<scenario>/<run-id>/` and moves into the scenario directory
only after success. A failed or interrupted comparison leaves its diagnostics
under `results/incomplete/` without cluttering completed runs or replacing
`latest`.

Benchmark orchestration uses the Python standard library; report rendering uses
Typst. Both are provided by the Nix development environment. There is no Python
environment to install and no downloaded Typst package.

Use a `*-smoke.json` scenario and one repetition to verify the setup quickly:

```bash
just compare scenarios/topic-smoke.json 1
```

Use the corresponding `*-single-thread.json` or `*-multi-thread.json` scenario
for measurements.

## Run individual measurements

Run only the Rust implementation and emit its result JSON on stdout:

```bash
just rust-run scenarios/topic-smoke.json
just rust-run scenarios/query-tx-smoke.json
```

Run only the C++ implementation and emit its result JSON on stdout:

```bash
nix develop .#cpp
just cpp-run scenarios/topic-smoke.json
```

## YDB connection

The default is the anonymous local database at
`grpc://localhost:2136/local`. To use another YDB installation, put its
connection string and credentials in the ignored `.envrc.local`, for example:

```bash
export YDB_CONNECTION_STRING='grpcs://example.ydb.cloud:2135/my/database'
export YDB_ACCESS_TOKEN_CREDENTIALS='...'
```

Both SDKs also accept `YDB_SERVICE_ACCOUNT_KEY_FILE_CREDENTIALS` and
`YDB_METADATA_CREDENTIALS`. Explicit environment values are passed through
unchanged; anonymous credentials are added automatically only for the default
local connection.

## Scenario schema

Every field is required. Unknown fields are rejected.

```text
Scenario {
  name: string

  execution {
    worker_threads: integer
    warmup_seconds: integer
    measurement_seconds: integer
    drain_timeout_seconds: integer
  }

  workload: Topic | Query | QueryTx
}

Topic {
    kind: "topic"
    topic_name: string
    consumer_name: string
    partition_count: integer
    writers_per_partition: integer
    reader_count: integer
    message_size_bytes: integer
    max_in_flight_per_writer: integer
    write_batch_target_bytes: integer
    write_batch_max_delay_ms: integer
    partition_write_speed_bytes_per_second: integer
}

Query {
    kind: "query"
    concurrent_requests: integer
    row_count: integer
    payload_size_bytes: integer
}

QueryTx {
    kind: "query_tx"
    topic_name: string
    consumer_name: string
    table_name: string  # base name; each worker appends its numeric ID
    concurrent_transactions: integer
    payload_size_bytes: integer
}
```

Ready-to-run scenarios are in [`scenarios/`](scenarios/).

`write_batch_target_bytes` is a payload-byte target. Implementations whose SDK
only exposes a message-count threshold derive it as
`ceil(write_batch_target_bytes / message_size_bytes)`; exact wire sizes can
differ because SDK and protocol overheads differ.

## Result schema

```text
Result {
  scenario: Scenario

  implementation {
    language: string
    build_profile: string
  }

  metrics {
    # Topic workload
    "topic.write_ack": Latency
    "topic.end_to_end": Latency
    "topic.commit_ack": Latency
    write_messages_per_second: number
    write_bytes_per_second: number
    read_messages_per_second: number
    read_bytes_per_second: number

    # Query workload
    "query.execute": Latency
    queries_per_second: number
    rows_per_second: number
    payload_bytes_per_second: number

    # QueryTx workload
    "query_tx.transaction": Latency
    "query_tx.end_to_end": Latency
    transactions_per_second: number
  }
}

Latency {
  count: integer
  latency_us: null | {
    min: integer
    max: integer
    mean: number
    p50: integer
    p95: integer
    p99: integer
    p99_9: integer
  }
}
```

- `topic.write_ack`: write submission to server acknowledgement.
- `topic.end_to_end`: write submission to reader delivery.
- `topic.commit_ack`: commit submission to server acknowledgement.
- `query.execute`: generated-row query execution and full result decoding latency.
- `queries_per_second`: completed generated-row queries per second.
- `rows_per_second`: fully decoded result rows per second.
- `payload_bytes_per_second`: decoded payload bytes per second.
- `query_tx.transaction`: transactional Topic read, stale table-row deletion,
  timestamped successor upsert, transactional Topic write, and commit.
- `query_tx.end_to_end`: successor transaction submission timestamp to its
  Topic delivery in the following transaction.
- `transactions_per_second`: successfully committed QueryTx transactions per
  measurement second.

Each QueryTx worker owns one table and one partition of the shared Topic. A
transaction reads the current event and commits its consumer offset, deletes
the row named by that event from the worker's table, upserts the successor row,
and publishes the successor event. The same payload is stored in the table and
Topic. It starts with the successor
transaction submission time as an eight-byte, little-endian nanosecond offset
from the benchmark schedule origin, followed by the successor row ID. The
predecessor deletion keeps one live row in each worker table instead of growing
the tables for the duration of the benchmark. QueryTx uses each SDK's native
interactive-transaction retry helper; errors the SDK classifies as retriable
repeat the complete transaction attempt.

Lower latency and higher throughput are better. Compare only results produced
from the same scenario and equivalent environments.
