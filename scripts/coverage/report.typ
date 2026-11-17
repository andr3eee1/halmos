// The coverage report of the judge (scripts/coverage.sh, issue #35 step 4).
// Reads the run's data from --input data=<path> (relative to --root) and
// draws every chart with plain Typst shapes: no packages, nothing fetched.

#let data = json(sys.inputs.at("data", default: "/.verify/coverage/report-data.json"))
#let run = data.run
#let cov = data.coverage
#let sum = cov.summary
#let entries = cov.entries
#let history = data.history

// ------------------------------------------------------------- palette

#let ink = rgb("#1d2433")
#let muted = rgb("#6b7385")
#let faint = rgb("#e9ecf2")
#let paper = rgb("#f7f8fb")
#let accent = rgb("#3b5bdb")
#let good = rgb("#2b8a57")
#let bad = rgb("#c92a2a")

#let verdict-color = (
  halmos: rgb("#2b8a57"),
  partial: rgb("#e0a526"),
  wrong_answer: rgb("#c92a2a"),
  unproven_goal: rgb("#868e96"),
  domain_error: rgb("#e8590c"),
  parse_error: rgb("#862e9c"),
  review: rgb("#3b5bdb"),
)
#let verdict-label = (
  halmos: "HALMOS",
  partial: "Partial",
  wrong_answer: "Wrong",
  unproven_goal: "Unproven goal",
  domain_error: "Domain error",
  parse_error: "Parse error",
  review: "Review",
)
// The review hints (proof_check.cpp, add_hints), as the Review page names them.
#let hint-label = (
  step_too_large: "step too large",
  unsupported_assumption: "assumption the problem does not give",
  contradiction_not_shown: "contradiction not shown",
  incomplete_cases: "cases that miss values",
  unverified: "step the judge cannot check",
  reader_doubt: "model reading not confirmed",
)
#let hlabel(h) = hint-label.at(h, default: h.replace("_", " "))
#let vcolor(v) = verdict-color.at(v, default: muted)
#let vlabel(v) = verdict-label.at(v, default: v)

#let status-color = (
  ok: rgb("#2b8a57"),
  case: rgb("#51cf66"),
  note: rgb("#adb5bd"),
  gap: rgb("#e0a526"),
  wrong: rgb("#c92a2a"),
  domain: rgb("#e8590c"),
  review: rgb("#3b5bdb"),
  parse: rgb("#862e9c"),
  unchecked: rgb("#ced4da"),
  invalid: rgb("#fa5252"),
  circular: rgb("#a61e4d"),
)

// ------------------------------------------------------------- helpers

#let pct(a, b) = if b == 0 { "–" } else { str(int(calc.round(100 * a / b))) + "%" }
#let fmt(x, digits: 1) = str(calc.round(x, digits: digits))
#let total(arr) = arr.fold(0, (a, b) => a + b)

// Counts of key(e) over the entries, as a dictionary.
#let count-by(arr, key) = {
  let d = (:)
  for e in arr {
    let k = key(e)
    d.insert(k, d.at(k, default: 0) + 1)
  }
  d
}

// Sum of dictionaries of counts (one per entry).
#let merge(dicts) = {
  let d = (:)
  for m in dicts {
    for (k, v) in m {
      d.insert(k, d.at(k, default: 0) + v)
    }
  }
  d
}

#let by-size(d) = d.pairs().sorted(key: p => -p.at(1))

#let chip(v) = box(
  fill: vcolor(v).lighten(82%),
  inset: (x: 4pt, y: 1.5pt),
  radius: 2pt,
  text(fill: vcolor(v).darken(25%), size: 7pt, weight: "bold", vlabel(v)),
)

// Horizontal bars: (label, value) pairs, each value against the largest.
#let hbars(pairs, color: accent, colors: none, unit: "") = {
  if pairs.len() == 0 {
    return text(fill: muted, size: 8.5pt)[none]
  }
  let mx = calc.max(..pairs.map(p => p.at(1)), 1)
  grid(
    columns: (auto, 1fr, auto),
    column-gutter: 8pt,
    row-gutter: 5pt,
    align: (right + horizon, left + horizon, right + horizon),
    ..pairs
      .map(p => {
        let c = if colors == none { color } else { colors.at(p.at(0), default: color) }
        (
          text(size: 8.5pt, p.at(0).replace("_", " ")),
          box(width: 100%, rect(width: p.at(1) / mx * 100%, height: 8pt, fill: c, radius: 1.5pt)),
          text(size: 8.5pt, font: "DejaVu Sans Mono", str(p.at(1)) + unit),
        )
      })
      .flatten()
  )
}

// One bar split into parts: (label, value, color).
#let stacked(parts, height: 14pt) = {
  let parts = parts.filter(p => p.at(1) > 0)
  let all = total(parts.map(p => p.at(1)))
  if all == 0 {
    return box(width: 100%, height: height, fill: faint, radius: 3pt)
  }
  box(
    width: 100%,
    height: height,
    radius: 3pt,
    clip: true,
    stack(dir: ltr, ..parts.map(p => rect(width: p.at(1) / all * 100%, height: height, fill: p.at(2)))),
  )
}

// Swatches for (label, count, color); a count of none shows no number.
#let legend(parts) = {
  set text(size: 8pt)
  parts
    .filter(p => p.at(1) == none or p.at(1) > 0)
    .map(p => box[#box(width: 7pt, height: 7pt, fill: p.at(2), radius: 1.5pt) #h(2pt) #p.at(0) #if p.at(1) != none { text(fill: muted, str(p.at(1))) }])
    .join(h(10pt))
}

// A small progress bar for a ratio.
#let meter(a, b, color: accent, width: 3cm) = box(
  width: width,
  height: 6pt,
  fill: faint,
  radius: 3pt,
  clip: true,
  rect(width: if b == 0 { 0% } else { a / b * 100% }, height: 6pt, fill: color),
)

#let tile(label, value, note, color: ink) = rect(
  width: 100%,
  inset: 10pt,
  radius: 5pt,
  fill: paper,
  stroke: 0.6pt + faint,
)[
  #set par(justify: false)
  #text(size: 7.5pt, fill: muted, tracking: 0.6pt, upper(label)) \
  #v(2pt)
  #text(size: 22pt, weight: "bold", fill: color, value) \
  #text(size: 7.5pt, fill: muted, note)
]

#let card(title, body) = block(
  width: 100%,
  inset: 12pt,
  radius: 5pt,
  stroke: 0.6pt + faint,
  breakable: false,
)[
  #text(size: 9pt, weight: "bold", fill: ink, upper(title))
  #v(4pt)
  #body
]

// A line chart: series of (label, values, color), values in 0..1.
#let trend(series, labels, width: 16cm, height: 4cm) = {
  let n = labels.len()
  let x(i) = if n <= 1 { width / 2 } else { i / (n - 1) * width }
  let y(v) = height - v * height
  box(width: width, height: height + 14pt, {
    for g in (0, 0.25, 0.5, 0.75, 1) {
      place(dx: 0pt, dy: y(g), line(length: width, stroke: 0.4pt + faint))
      place(dx: -22pt, dy: y(g) - 4pt, text(size: 6.5pt, fill: muted, str(int(g * 100)) + "%"))
    }
    for s in series {
      let vals = s.at(1)
      for i in range(1, vals.len()) {
        place(line(start: (x(i - 1), y(vals.at(i - 1))), end: (x(i), y(vals.at(i))), stroke: 1.4pt + s.at(2)))
      }
      for (i, v) in vals.enumerate() {
        place(dx: x(i) - 2pt, dy: y(v) - 2pt, circle(radius: 2pt, fill: s.at(2)))
      }
    }
    let step = calc.max(1, calc.ceil(n / 8))
    for (i, l) in labels.enumerate() {
      if calc.rem(i, step) == 0 or i == n - 1 {
        place(dx: x(i) - 12pt, dy: height + 4pt, text(size: 6pt, fill: muted, l))
      }
    }
  })
}

// ------------------------------------------------------------- numbers

#let n = sum.solutions
#let decided = sum.decided
#let expected = sum.expected
#let review = sum.review
#let verdicts = count-by(entries, e => e.got)
#let statuses = merge(entries.map(e => e.status))
#let tactics = merge(entries.map(e => e.tactics))
#let points-off = {
  let d = (:)
  for e in entries {
    for x in e.deductions {
      d.insert(x.kind, d.at(x.kind, default: 0) + x.points)
    }
  }
  d
}
#let hint-rules = count-by(entries.map(e => e.hints).flatten(), h => h)
#let mismatches = entries.filter(e => e.got != e.expect)
#let in-review = entries.filter(e => e.got == "review")
#let total-ms = total(entries.map(e => e.ms))
#let total-evals = total(entries.map(e => e.evaluations))
#let words = sum.lines - sum.math_lines

#let areas = {
  let order = ()
  for e in entries {
    if e.section not in order { order.push(e.section) }
  }
  order
}

// ------------------------------------------------------------- document

#set document(title: "Judge coverage report", author: "halmos.gg")
#set page(
  paper: "a4",
  margin: (x: 2cm, top: 2.2cm, bottom: 2cm),
  header: context {
    if counter(page).get().first() > 1 {
      set text(size: 7.5pt, fill: muted)
      [halmos.gg · judge coverage #h(1fr) #run.commit · #run.date.slice(0, 10)]
      v(-4pt)
      line(length: 100%, stroke: 0.4pt + faint)
    }
  },
  footer: context {
    set text(size: 7.5pt, fill: muted)
    h(1fr)
    counter(page).display("1 / 1", both: true)
  },
)
#set text(font: "Libertinus Serif", size: 10pt, fill: ink)
#set par(justify: true, leading: 0.6em)
#show heading.where(level: 1): it => block(sticky: true, above: 16pt, below: 8pt)[
  #text(size: 14pt, weight: "bold", it.body)
  #v(-6pt)
  #line(length: 100%, stroke: 0.8pt + accent)
]
#show heading.where(level: 2): it => text(size: 11pt, weight: "bold", it.body) + v(2pt)
#set table(stroke: none)
#set text(hyphenate: false)

// ---- title

#block(width: 100%, inset: (y: 6pt))[
  #text(size: 8pt, fill: accent, weight: "bold", tracking: 1.2pt)[HALMOS.GG · ISSUE \#35 · STEP 4]
  #v(-2pt)
  #text(size: 26pt, weight: "bold")[Judge coverage report]
  #v(-8pt)
  #text(size: 11pt, fill: muted)[
    How the proof checker does on #n labelled solutions of `engine-cpp/tests/corpus.txt`
  ]
  #v(4pt)
  #set text(size: 8pt, fill: muted)
  #grid(
    columns: 5,
    column-gutter: 14pt,
    [*Date* #run.date.replace("T", " ").replace("Z", " UTC")],
    [*Commit* #raw(run.commit)#if run.dirty [ (+ local changes)]],
    [*Branch* #raw(run.branch)],
    [*Build* #cov.build],
    [*Model reader* #if sum.model [on] else [off]],
  )
]

#v(6pt)
#grid(
  columns: (1fr, 1fr, 1fr, 1fr),
  column-gutter: 8pt,
  tile("as expected", pct(expected, n), [#expected of #n get their label], color: if expected == n { good } else { bad }),
  tile("decided alone", pct(decided, n), [#decided settled, #review to review], color: accent),
  tile("false HALMOS", str(sum.false_halmos), [wrong proofs accepted: must be 0], color: if sum.false_halmos == 0 { good } else { bad }),
  tile("missed HALMOS", str(sum.missed_halmos), [correct proofs not accepted], color: if sum.missed_halmos == 0 { good } else { verdict-color.partial }),
)

#v(8pt)
#card("Issue #35 · done when")[
  #let ok(b) = if b { text(fill: good, weight: "bold")[✓] } else { text(fill: bad, weight: "bold")[✗] }
  #set text(size: 9pt)
  #grid(
    columns: (14pt, 1fr, auto),
    row-gutter: 6pt,
    ok(decided * 2 >= n), [At least half of the solutions are decided without a person], [#pct(decided, n) decided],
    ok(sum.false_halmos == 0), [Zero false HALMOS on the labelled set], [#sum.false_halmos],
    ok(expected == n), [Every solution gets its labelled verdict#if sum.model [ (model on: same verdicts as without it)]], [#expected / #n],
  )
]

#v(4pt)
#card("Verdicts")[
  #let parts = by-size(verdicts).map(p => (vlabel(p.at(0)), p.at(1), vcolor(p.at(0))))
  #stacked(parts, height: 16pt)
  #v(4pt)
  #legend(parts)
]

// ---- correctness

= Does the judge agree with the labels?

Every solution in the benchmark carries the verdict a jury would give it. The judge must reproduce it exactly; *review* is a known gap (a right solution the judge cannot check yet), never a wrong verdict.

#v(4pt)
#let labels = {
  let all = ()
  for e in entries {
    if e.expect not in all { all.push(e.expect) }
    if e.got not in all { all.push(e.got) }
  }
  let rank = ("halmos", "partial", "wrong_answer", "unproven_goal", "domain_error", "parse_error", "review")
  all.sorted(key: v => { let i = rank.position(x => x == v); if i == none { 99 } else { i } })
}
#let cell(exp, got) = entries.filter(e => e.expect == exp and e.got == got).len()
#card("Confusion matrix · labelled (rows) against judged (columns)")[
  #set text(size: 8.5pt)
  #align(center, table(
    columns: (auto,) + (1.8cm,) * labels.len(),
    align: center + horizon,
    inset: 5pt,
    table.header([], ..labels.map(l => text(weight: "bold", fill: vcolor(l), vlabel(l)))),
    ..labels
      .map(exp => (
        align(right, text(weight: "bold", fill: vcolor(exp), vlabel(exp))),
        ..labels.map(got => {
          let c = cell(exp, got)
          let base = if exp == got { good } else { bad }
          let fill = if c == 0 { paper } else { base.lighten(calc.max(20%, 88% - c * 3%)) }
          table.cell(fill: fill, text(weight: if c > 0 { "bold" } else { "regular" }, fill: if c == 0 { muted } else { ink }, str(c)))
        }),
      ))
      .flatten()
  ))
]

#v(4pt)
#card("Solutions that missed their label")[
  #if mismatches.len() == 0 {
    text(fill: good)[None: every solution got the verdict it is labelled with.]
  } else {
    set text(size: 8.5pt)
    table(
      columns: (1fr, auto, auto, auto),
      inset: 4pt,
      table.header([*Solution*], [*Area*], [*Label*], [*Judged*]),
      ..mismatches.map(e => (raw(e.name), e.section, chip(e.expect), chip(e.got))).flatten()
    )
  }
]

// ---- areas

= By area

#card("Decided alone and as expected, per area of the benchmark")[
  #set text(size: 8.5pt)
  #table(
    columns: (1fr, auto, auto, auto, auto, auto, auto),
    align: (left, right, left, right, right, right, right),
    inset: (x: 5pt, y: 4pt),
    fill: (_, y) => if y > 0 and calc.odd(y) { paper },
    table.header([*Area*], [*n*], [*Decided*], [*Expected*], [*HALMOS*], [*Steps / proof*], [*ms / proof*]),
    ..areas
      .map(a => {
        let es = entries.filter(e => e.section == a)
        let k = es.len()
        let d = es.filter(e => e.got != "review").len()
        (
          a,
          str(k),
          [#meter(d, k, width: 2.4cm) #h(3pt) #pct(d, k)],
          [#es.filter(e => e.got == e.expect).len() / #k],
          str(es.filter(e => e.got == "halmos").len()),
          fmt(total(es.map(e => e.steps)) / k),
          fmt(total(es.map(e => e.ms)) / k, digits: 2),
        )
      })
      .flatten()
  )
]

#v(4pt)
#grid(
  columns: (1fr, 1fr),
  column-gutter: 8pt,
  card("Kind of problem")[
    #hbars(by-size(count-by(entries, e => e.goal)), color: accent)
  ],
  card("Domain")[
    #let doms = count-by(entries.map(e => if e.domain.len() == 0 { ("real numbers",) } else { e.domain }).flatten(), d => d)
    #hbars(by-size(doms), color: rgb("#5f3dc4"))
  ],
)

#v(4pt)
#card("Verdicts per area")[
  #set text(size: 8pt)
  #grid(
    columns: (3.4cm, 1fr),
    column-gutter: 8pt,
    row-gutter: 5pt,
    align: (right + horizon, left + horizon),
    ..areas
      .map(a => {
        let es = entries.filter(e => e.section == a)
        (a, stacked(by-size(count-by(es, e => e.got)).map(p => (vlabel(p.at(0)), p.at(1), vcolor(p.at(0)))), height: 9pt))
      })
      .flatten()
  )
  #v(4pt)
  #legend(by-size(verdicts).map(p => (vlabel(p.at(0)), p.at(1), vcolor(p.at(0)))))
]

// ---- reading

= What the judge reads

A line of a proof is *checked* when the judge found a claim in it (a formula, or words the rules turn into one), *read by the model* when the optional reader translated it, and *words only* otherwise: connecting prose, or a step the judge does not understand yet.

#v(4pt)
#card("Lines of the proofs")[
  #let parts = (
    ("checked by the rules", sum.math_lines - sum.read_lines, good),
    ("read by the model", sum.read_lines, accent),
    ("words only", words, rgb("#ced4da")),
  )
  #stacked(parts, height: 16pt)
  #v(4pt)
  #legend(parts)
  #h(1fr) #text(size: 8pt, fill: muted)[#sum.lines lines · #pct(sum.math_lines, sum.lines) with a claim]
]

#v(4pt)
#grid(
  columns: (1fr, 1fr),
  column-gutter: 8pt,
  card("Steps, by outcome (" + str(sum.steps) + ")")[
    #hbars(by-size(statuses), colors: status-color)
  ],
  card("How verified steps were proved")[
    #hbars(by-size(tactics), color: good)
  ],
)

#v(4pt)
#grid(
  columns: (1fr, 1fr),
  column-gutter: 8pt,
  card("Points taken off, by rule")[
    #hbars(by-size(points-off), color: verdict-color.partial, unit: " pt")
  ],
  card("Why proofs went to review")[
    #if hint-rules.len() == 0 {
      text(fill: muted, size: 8.5pt)[No hints: nothing in review.]
    } else {
      hbars(by-size(hint-rules).map(p => (hlabel(p.at(0)), p.at(1))), color: verdict-color.review)
    }
  ],
)

#v(4pt)
#card("The review queue (" + str(in-review.len()) + ")")[
  #if in-review.len() == 0 {
    text(fill: good, size: 8.5pt)[Empty: the judge decides every solution on its own.]
  } else {
    set text(size: 8.5pt)
    table(
      columns: (auto, auto, 1fr),
      inset: 4pt,
      table.header([*Solution*], [*Area*], [*What the reviewer is asked*]),
      ..in-review
        .map(e => (raw(e.name), e.section, if e.hints.len() == 0 { text(fill: muted)[no hint] } else { e.hints.map(hlabel).join(", ") }))
        .flatten()
    )
  }
]

#v(4pt)
#let unread = entries.filter(e => e.lines > e.math_lines)
#card("Solutions with lines the judge does not read yet (" + str(unread.len()) + ")")[
  #if unread.len() == 0 {
    text(fill: good, size: 8.5pt)[None: the judge finds a claim on every line of every solution.]
  } else {
    set text(size: 8.5pt)
    table(
      columns: (1fr, auto, auto, auto),
      inset: 4pt,
      align: (left, left, right, left),
      table.header([*Solution*], [*Area*], [*Unread lines*], [*Judged*]),
      ..unread
        .sorted(key: e => e.math_lines - e.lines)
        .map(e => (raw(e.name), e.section, str(e.lines - e.math_lines) + " of " + str(e.lines), chip(e.got)))
        .flatten()
    )
  }
]

// ---- speed

= Speed

#let buckets = (
  ("< 1 ms", e => e.ms < 1),
  ("1–5 ms", e => e.ms >= 1 and e.ms < 5),
  ("5–20 ms", e => e.ms >= 5 and e.ms < 20),
  ("20–100 ms", e => e.ms >= 20 and e.ms < 100),
  ("100–500 ms", e => e.ms >= 100 and e.ms < 500),
  ("≥ 500 ms", e => e.ms >= 500),
)
#grid(
  columns: (1fr, 1fr),
  column-gutter: 8pt,
  card("Time per proof (" + cov.build + " build)")[
    #hbars(buckets.map(b => (b.at(0), entries.filter(b.at(1)).len())), color: rgb("#0b7285"))
    #v(4pt)
    #text(size: 8pt, fill: muted)[
      #fmt(total-ms / 1000, digits: 2) s in all · #fmt(total-ms / calc.max(n, 1), digits: 2) ms a proof · #total-evals expression evaluations
    ]
  ],
  card("Slowest solutions")[
    #set text(size: 8.5pt)
    #table(
      columns: (1fr, auto, auto),
      inset: 3pt,
      align: (left, right, right),
      table.header([*Solution*], [*ms*], [*evaluations*]),
      ..entries.sorted(key: e => -e.ms).slice(0, calc.min(8, n)).map(e => (raw(e.name), fmt(e.ms), str(e.evaluations))).flatten()
    )
  ],
)

// ---- history

= Trend

#if history.len() < 2 [
  #text(fill: muted)[The trend starts with the second run: every run of `scripts/coverage.sh` adds a point (`.verify/coverage/history.jsonl`).]
] else [
  #let pts = history
  #card("Last " + str(pts.len()) + " runs")[
    #pad(left: 24pt, top: 4pt, trend(
      (
        ("as expected", pts.map(h => h.summary.expected / h.summary.solutions), good),
        ("decided alone", pts.map(h => h.summary.decided / h.summary.solutions), accent),
        ("lines with a claim", pts.map(h => h.summary.math_lines / calc.max(1, h.summary.lines)), rgb("#e0a526")),
      ),
      pts.map(h => h.run.commit),
      width: 14.6cm,
    ))
    #v(4pt)
    #legend((
      ("as expected", none, good),
      ("decided alone", none, accent),
      ("lines with a claim", none, rgb("#e0a526")),
    ))
  ]
  #v(4pt)
  #set text(size: 8pt)
  #table(
    columns: (auto, auto, auto, auto, auto, auto, auto),
    align: (left, left, right, right, right, right, right),
    inset: 3.5pt,
    fill: (_, y) => if y > 0 and calc.odd(y) { paper },
    table.header([*Date*], [*Commit*], [*Solutions*], [*Expected*], [*Decided*], [*False HALMOS*], [*Model*]),
    ..pts.rev().slice(0, calc.min(12, pts.len())).map(h => (
      h.run.date.slice(0, 16).replace("T", " "),
      raw(h.run.commit),
      str(h.summary.solutions),
      str(h.summary.expected),
      str(h.summary.decided),
      text(fill: if h.summary.false_halmos == 0 { good } else { bad }, str(h.summary.false_halmos)),
      if h.summary.model [on] else [off],
    )).flatten()
  )
]

// ---- appendix

#pagebreak()
= Every solution

#set text(size: 7.5pt)
#table(
  columns: (auto, 1fr, auto, auto, auto, auto, auto, auto, auto),
  align: (right, left, left, left, left, right, right, right, right),
  inset: (x: 3.5pt, y: 2.6pt),
  fill: (_, y) => if y > 0 and calc.odd(y) { paper },
  table.header(
    [*\#*], [*Solution*], [*Area*], [*Label*], [*Judged*], [*Score*], [*Lines*], [*Steps*], [*ms*],
  ),
  ..entries
    .enumerate()
    .map(((i, e)) => (
      text(fill: muted, str(i + 1)),
      if e.got == e.expect { raw(e.name) } else { text(fill: bad, weight: "bold", raw(e.name)) },
      e.section,
      chip(e.expect),
      chip(e.got),
      if e.got == "review" { text(fill: muted)[–] } else { str(e.score) + "/7" },
      str(e.math_lines) + "/" + str(e.lines),
      str(e.steps),
      fmt(e.ms),
    ))
    .flatten()
)
