# CI helpers

`merge-pipeline.ps1` merges a branch into the main worktree, builds, runs the
targeted tests, then runs `self-check.ps1` with the same counts before it pushes.
`self-check.ps1` validates the resulting logs before merge. Both require the
expected counts explicitly; there are no defaults.

Current targeted baseline (filters `[aim],[snapshot],[ui],[pickup],[character]`):

- `-ExpectCases 143`
- `-ExpectAssertions 1957`

For a full run, read the exact case count from the current `full-*.log`
(`All tests passed (...)` or `test cases:` line) and pass that number. The full
baseline is at least 142 cases.

```sh
tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -SkipFull `
    -ExpectCases 143 -ExpectAssertions 1957 `
    -ProofLog _out/ci/red-20261212-110000.log
tools/ci/self-check.ps1 -Base HEAD -ExpectCases 143 -ExpectAssertions 1957
```

`merge-pipeline.ps1` exits non-zero (and never suggests `-Push`) when its
automatic self-check fails. Without `-ProofLog` the red-proof row normally fails,
so the NEXT line tells you to pass one.

`self-check.ps1` rejects logs whose Catch2 count sources disagree, whose
`TEST_EXIT` is not an integer, a green log with `TEST_EXIT != 0`, and a red
proof with `TEST_EXIT=0` (including `00`). A green log must also hold a Catch2
summary line (`All tests passed (...)`, `Passed all N test cases with M
assertions` or `Passed N test cases with M assertions`); the `test cases:` /
`assertions:` table alone is not a summary. A red proof accepts real Catch2
output: `path(line): FAILED:` with `REQUIRE(`/`CHECK(` on the same line or
within the next three lines, plus a failed summary (`Failed X test cases`,
`test cases: N | M passed | K failed` or `test cases: N | M failed`) and a
non-zero `TEST_EXIT`.

`selftest.ps1` runs the regression cases for these checks without a build:

```sh
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ci/selftest.ps1
```
