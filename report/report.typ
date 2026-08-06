#let palette = (
  rgb("#d65d0e"),
  rgb("#2878b5"),
  rgb("#2a9d68"),
  rgb("#7656a7"),
  rgb("#c23b53"),
  rgb("#168c99"),
)
#let ink = rgb("#20242b")
#let muted = rgb("#667085")
#let rule = rgb("#d9dee7")
#let paper = rgb("#f5f7fa")
#let winner = rgb("#137a4b")
#let winner-paper = rgb("#eaf7f0")
#let behind = rgb("#b5473c")
#let behind-paper = rgb("#fff5f3")
#import "stats.typ": change-from-best, ranked, summary

#set page(
  paper: "a4",
  margin: (x: 17mm, top: 16mm, bottom: 17mm),
)
#set text(size: 9pt, fill: ink)
#set par(leading: 0.62em)
#set heading(numbering: none)
#set table.cell(breakable: false)
#show heading.where(level: 1): it => block(above: 18pt, below: 8pt, sticky: true)[
  #text(size: 18pt, weight: "bold", fill: ink)[#it.body]
]
#show heading.where(level: 2): it => block(above: 14pt, below: 6pt, sticky: true)[
  #text(size: 12pt, weight: "bold", fill: ink)[#it.body]
]

#let document = json(sys.inputs.at("data"))
#let results = document.results
#assert(results.len() > 0, message: "the report needs at least one result")
#let scenario = results.first().scenario
#assert(results.all(result => result.scenario == scenario), message: "all results must use the same scenario")
#set std.document(
  title: [YDB SDK benchmark — #scenario.name],
  description: [Benchmark comparison of YDB SDK implementations for the #scenario.name scenario],
  keywords: ("YDB", "SDK", "benchmark", scenario.workload.kind),
)
#pdf.attach(
  "/data.json",
  read(sys.inputs.at("data"), encoding: none),
  relationship: "data",
  mime-type: "application/json",
  description: "Benchmark results used to generate this report",
)
#let language-labels = (
  rust: "Rust",
  cpp: "C++",
  go: "Go",
  java: "Java",
  python: "Python",
  dotnet: ".NET",
)
#let language-order = (rust: 0, cpp: 1)
#let implementation-label(implementation) = language-labels.at(
  implementation.language,
  default: implementation.language,
)
#let implementations = results.fold((), (found, result) => {
  let implementation = result.implementation
  if found.any(existing => existing == implementation) {
    found
  } else {
    found + (implementation,)
  }
}).sorted(key: implementation => language-order.at(implementation.language, default: 100))
#assert(implementations.len() >= 2, message: "the report needs at least two implementations")
#let groups = implementations.enumerate().map(pair => {
  let index = pair.first()
  let implementation = pair.last()
  (
    implementation: implementation,
    label: implementation-label(implementation),
    color: palette.at(calc.rem(index, palette.len())),
    results: results.filter(result => result.implementation == implementation),
  )
})
#let run-count = groups.first().results.len()
#assert(groups.all(group => group.results.len() == run-count), message: "every implementation needs the same number of runs")

#let workload-kind = scenario.workload.kind
#let latency-fields = (
  (field: "p50", label: "p50"),
  (field: "p95", label: "p95"),
  (field: "p99", label: "p99"),
  (field: "p99_9", label: "p99.9"),
)
#let workload-specs = (
  topic: (
    throughput: (
      (key: "write_messages_per_second", label: "Write messages", unit: "msg/s"),
      (key: "write_bytes_per_second", label: "Write bandwidth", unit: "MiB/s", scale: 1048576),
      (key: "read_messages_per_second", label: "Read messages", unit: "msg/s"),
      (key: "read_bytes_per_second", label: "Read bandwidth", unit: "MiB/s", scale: 1048576),
    ),
    latency: (
      (key: "topic.write_ack", label: "Write acknowledgement"),
      (key: "topic.end_to_end", label: "End-to-end delivery"),
      (key: "topic.commit_ack", label: "Commit acknowledgement"),
    ),
  ),
  query: (
    throughput: (
      (key: "queries_per_second", label: "Queries", unit: "query/s"),
      (key: "rows_per_second", label: "Decoded rows", unit: "row/s"),
      (key: "payload_bytes_per_second", label: "Payload bandwidth", unit: "MiB/s", scale: 1048576),
    ),
    latency: (
      (key: "query.execute", label: "Query execution"),
    ),
  ),
  query_tx: (
    throughput: (
      (key: "transactions_per_second", label: "Transactions", unit: "tx/s"),
    ),
    latency: (
      (key: "query_tx.transaction", label: "Transaction"),
      (key: "query_tx.end_to_end", label: "End-to-end transaction"),
    ),
  ),
)
#assert(workload-kind in workload-specs, message: "unsupported workload kind: " + workload-kind)
#let specs = workload-specs.at(workload-kind)

#let decimals(value, digits: 1) = {
  let factor = calc.pow(10, digits)
  str(calc.round(value * factor) / factor)
}

#let compact(value) = {
  if value >= 1000000 {
    decimals(value / 1000000) + "M"
  } else if value >= 1000 {
    decimals(value / 1000) + "k"
  } else {
    decimals(value)
  }
}

#let throughput-values(selected, spec) = {
  let scale = spec.at("scale", default: 1)
  selected.map(result => result.metrics.at(spec.key) / scale)
}

#let latency-values(selected, spec, field) = selected.map(
  result => result.metrics.at(spec.key).latency_us,
).filter(
  latency => latency != none,
).map(
  latency => latency.at(field) / 1000,
)

#let result-cell(item, best-value, unit, higher-is-better: true) = {
  if item.summary == none {
    table.cell()[—]
  } else {
    let item-value = item.summary.at("median")
    let is-best = item-value == best-value
    let difference = change-from-best(item-value, best-value)
    let marker = if is-best {
      box(
        inset: (x: 3.5pt, y: 1.5pt),
        radius: 2pt,
        fill: winner,
        text(size: 6.5pt, fill: white, weight: "bold")[BEST],
      )
    } else if difference == none {
      text(size: 7.5pt, fill: muted)[—]
    } else {
      let sign = if difference > 0 { "+" } else { "−" }
      text(size: 7.5pt, fill: behind, weight: "bold")[#sign#decimals(calc.abs(difference))%]
    }
    table.cell(fill: if is-best { winner-paper } else { behind-paper })[
      #grid(
        columns: (1fr, 42pt),
        column-gutter: 3pt,
        align: (right, right),
        [
          #compact(item-value) #unit
          #linebreak()
          #text(size: 7.5pt, fill: muted)[
            #compact(item.summary.at("minimum"))–#compact(item.summary.at("maximum"))
          ]
        ],
        marker,
      )
    ]
  }
}

#let metric-row(label, unit, values-for, higher-is-better: true) = {
  let items = groups.map(group => (
    group: group,
    summary: summary(values-for(group)),
  ))
  let ordered = ranked(items, higher-is-better: higher-is-better)
  let best-value = if ordered.len() == 0 { none } else { ordered.first().summary.at("median") }
  let values = items.map(item => result-cell(
    item,
    best-value,
    unit,
    higher-is-better: higher-is-better,
  ))
  ([#label], ..values)
}

#let metric-table(rows) = {
  set text(number-width: "tabular")
  let columns = (1.45fr,) + groups.map(_ => 1fr)
  let alignments = (left,) + groups.map(_ => right)
  let headers = groups.map(group => text(weight: "bold", fill: group.color)[#group.label median])
  let header = (text(weight: "bold")[Metric],) + headers
  table(
    columns: columns,
    inset: (x: 7pt, y: 6pt),
    align: alignments,
    stroke: (x: none, y: 0.5pt + rule),
    fill: (_, row) => if row == 0 { paper } else { none },
    table.header(..header),
    ..rows.flatten(),
  )
}

#align(left)[
  #text(size: 9pt, fill: muted, weight: "bold")[YDB SDK BENCHMARK]
  #v(5pt)
  #text(size: 27pt, weight: "bold")[#scenario.name]
  #v(4pt)
  #text(size: 10pt, fill: muted)[
    #workload-kind · #run-count runs per SDK · generated #document.generated_at
  ]
]

#v(12pt)
#grid(
  columns: (1fr, 1fr, 1fr),
  gutter: 7pt,
  block(inset: 9pt, radius: 5pt, fill: paper)[
    #text(size: 7.5pt, fill: muted, weight: "bold")[WORKERS]
    #linebreak()
    #text(size: 16pt, weight: "bold")[#scenario.execution.worker_threads]
  ],
  block(inset: 9pt, radius: 5pt, fill: paper)[
    #text(size: 7.5pt, fill: muted, weight: "bold")[MEASUREMENT]
    #linebreak()
    #text(size: 16pt, weight: "bold")[#scenario.execution.measurement_seconds s]
  ],
  block(inset: 9pt, radius: 5pt, fill: paper)[
    #text(size: 7.5pt, fill: muted, weight: "bold")[SDKs]
    #linebreak()
    #text(size: 16pt, weight: "bold")[#groups.len()]
  ],
)

#let throughput-rows = specs.throughput.map(spec => metric-row(
  spec.label,
  spec.unit,
  group => throughput-values(group.results, spec),
))
#heading(level: 1)[Throughput]
#metric-table(throughput-rows)

#for (index, latency-spec) in specs.latency.enumerate() {
  let rows = latency-fields.map(field => metric-row(
    field.label,
    "ms",
    group => latency-values(group.results, latency-spec, field.field),
    higher-is-better: false,
  ))
  if index == 0 {
    block(sticky: true)[
      #heading(level: 1)[Latency]
      #text(fill: muted)[Lower is better. Values are milliseconds; the smaller line is the run-to-run minimum–maximum range.]
      #v(5pt)
    ]
  }
  heading(level: 2)[#latency-spec.label]
  metric-table(rows)
}

#pagebreak()
= Scenario

#text(fill: muted)[The complete scenario is embedded so the report remains independently interpretable.]
#v(7pt)
#block(width: 100%, inset: 10pt, fill: paper, radius: 5pt)[
  #raw(json.encode(scenario, pretty: true), lang: "json", block: true)
]
