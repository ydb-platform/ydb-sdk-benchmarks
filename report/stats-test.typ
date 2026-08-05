#import "stats.typ": change-from-best, median, ranked, summary

#let close(actual, expected) = calc.abs(actual - expected) < 0.0001
#let item(name, value) = (name: name, summary: (median: value))

#assert(median((1, 7, 3)) == 3)
#assert(median((1, 7, 3, 5)) == 4)
#assert(summary(()) == none)
#assert(summary((3, 1, 2)) == (minimum: 1, median: 2, maximum: 3))

#assert(close(change-from-best(100, 120), -16.6666667))
#assert(close(change-from-best(66.4, 37.3), 78.0160858))
#assert(change-from-best(120, 120) == 0)

#let throughput = ranked((item("go", 90), item("rust", 120), item("cpp", 100)))
#assert(throughput.map(entry => entry.name) == ("rust", "cpp", "go"))

#let latency = ranked(
  (item("go", 80), item("rust", 40), item("cpp", 60)),
  higher-is-better: false,
)
#assert(latency.map(entry => entry.name) == ("rust", "cpp", "go"))

#let tied = ranked((item("rust", 100), item("cpp", 100)))
#assert(tied.first().summary.median == tied.last().summary.median)
