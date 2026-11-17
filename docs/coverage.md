# Judge coverage report

How well the proof checker does, in numbers (issue #35, step 4). Every
solution of the benchmark, `engine-cpp/tests/corpus.txt`, carries the verdict
a jury would give it; the report runs them all through a release build of
the checker and shows how many it gets right, how many it decides without a
person, and how it gets there.

```bash
bash scripts/coverage.sh            # the rules alone (the model is off)
bash scripts/coverage.sh --reader   # with the judge-reader model too
```

`scripts/verify.sh` runs it with the other checks and prints the summary at
the end.

## What it writes

Everything goes to `.verify/coverage/` (not committed):

| File | What |
| --- | --- |
| `coverage.txt` | The summary printed in the terminal. |
| `coverage.pdf` | The full report, compiled from `scripts/coverage/report.typ` with Typst (the `ghcr.io/typst/typst` image, pinned; no packages, nothing fetched). |
| `coverage.json` | One record per solution: area, label, verdict, score, lines, steps by outcome, tactics, points off, review hints, evaluations, time. |
| `summary.json` | The headline numbers of this run. |
| `history.jsonl` | The headline numbers of every run, with date, commit and branch: the trend chart reads the last 30. |

## The numbers

- **As expected**: solutions that get exactly their labelled verdict. The
  run fails below 100%.
- **Decided alone**: solutions with a verdict, not sent to review. #35 asks
  for at least half.
- **False HALMOS**: wrong solutions the judge accepted. It must stay 0; any
  other number fails the run.
- **Missed HALMOS**: correct solutions the judge did not accept (review or
  a verdict below HALMOS).
- **Lines**: a line is *checked* when the judge finds a claim in it (a
  formula, or words the rules turn into one), *read by the model* when the
  reader translated it, *words only* otherwise. The "lines the judge does
  not read yet" list shows where new phrasings are needed.
- **Steps** by outcome (ok, gap, wrong, review, ...) and by the tactic that
  verified them (identity, residues, an LP certificate, ...).
- **Points off** by grading rule (slip, lemma gap, missing base case, ...)
  and **review hints** by kind (docs/proof-engine.md, section 6).
- **Speed**: time per proof on the release build, the slowest solutions,
  expression evaluations.

## The PDF

1. Headline tiles, the #35 "done when" checklist and the verdict mix.
2. The confusion matrix (labelled against judged) and the solutions that
   missed their label.
3. Per area: decided, as expected, HALMOS, steps and time per proof; the
   kind of problem and its domain; the verdict mix per area.
4. What the judge reads: lines, steps by outcome, tactics, points off,
   review reasons, the review queue, unread lines.
5. Speed, and the trend over the last runs.
6. Every solution, one row each.

## Adding solutions

Add an entry to `engine-cpp/tests/corpus.txt` under its area heading (`#
---- area`): the report picks up new entries and new areas by itself.
