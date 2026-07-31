# YDB SDK benchmarks

Run the same workload against the same YDB through different SDKs. A benchmark
reads one scenario JSON and prints one result JSON.

## Run

From the repository root:

Record a named run using the smoke scenario:

```bash
just run baseline
```

Pass another scenario when needed:

```bash
just run baseline scenarios/topic-multi-thread.json
just run query-baseline scenarios/query-smoke.json
```

Each run is stored under `results/<name>-<UTC timestamp>/`. The
`results/latest` symlink points to the most recently completed run:

```text
results/
├── baseline-20260731T142530Z/
│   ├── rust.json
│   └── cpp.json
├── query-baseline-20260731T143012Z/
│   ├── rust.json
│   └── cpp.json
└── latest -> query-baseline-20260731T143012Z
```

Each recorded run contains Rust and C++ results for the selected workload.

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

Use a `*-smoke.json` scenario to verify the setup. Use the corresponding
`*-single-thread.json` or `*-multi-thread.json` scenario for measurements.
QueryTx currently has only a Rust implementation, so run its scenarios with
`just rust-run` rather than the cross-SDK `just run` recipe.

View the latest metrics with `jq .metrics results/latest/*.json`.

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
    table_name: string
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

Each QueryTx worker owns one row-and-Topic chain. A transaction reads the
current event and commits its consumer offset, deletes the table row named by
that event, upserts the successor row, and publishes the successor event. The
same payload is stored in the table and Topic. It starts with the successor
transaction submission time as an eight-byte, little-endian nanosecond offset
from the benchmark schedule origin, followed by the successor row ID. The
predecessor deletion keeps one live table row per worker instead of growing the
table for the duration of the benchmark. QueryTx uses the SDK's interactive
transaction API with retries disabled; any failed transaction fails the
benchmark run.

Lower latency and higher throughput are better. Compare only results produced
from the same scenario and equivalent environments.
