#let median(values) = {
  let ordered = values.sorted()
  let middle = calc.floor(ordered.len() / 2)
  if calc.rem(ordered.len(), 2) == 1 {
    ordered.at(middle)
  } else {
    (ordered.at(middle - 1) + ordered.at(middle)) / 2
  }
}

#let summary(values) = if values.len() == 0 {
  none
} else {
  (
    minimum: calc.min(..values),
    median: median(values),
    maximum: calc.max(..values),
  )
}

#let ranked(items, higher-is-better: true) = {
  let ordered = items.filter(item => item.summary != none).sorted(
    key: item => item.summary.at("median"),
  )
  if higher-is-better {
    ordered.rev()
  } else {
    ordered
  }
}

#let change-from-best(value, best) = {
  if value == best {
    0
  } else {
    if best == 0 { none } else { (value - best) / best * 100 }
  }
}
