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

## Reproducible seed

Every test run is invoked with `--rng-seed 1234567`. The value is
`merge-pipeline.ps1`'s `-RngSeed` parameter (default `1234567`) and must be
non-zero. This is not optional: `tests/test_main.cpp:400-407` only calls
`rng_set_engine_seed` inside `if (seed)`, so `--rng-seed 0` is skipped and the
game RNG keeps each process's own random stream. With a fixed seed the same 10
cases ran twice with identical results (809 assertions/1 failure vs 625
assertions/3 failures without one; identical after pinning `1234567`).
`self-check.ps1` rejects a test log whose command line has no `--rng-seed` or
uses `0`, so a green log is always reproducible.

```sh
# Override the seed only when you need a different fixed stream.
tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -RngSeed 1234567 `
    -ExpectCases 143 -ExpectAssertions 1957
```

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
proof with `TEST_EXIT=0` (including `00`). It also rejects a test log whose
command line lacks `--rng-seed` or uses `0` (see "Reproducible seed" above).
A green log must also hold a Catch2 summary line (`All tests passed (...)`,
`Passed all N test cases with M assertions` or `Passed N test cases with M
assertions`); the `test cases:` / `assertions:` table alone is not a summary. A
red proof accepts real Catch2
output: `path(line): FAILED:` with `REQUIRE(`/`CHECK(` on the same line or
within the next three lines, plus a failed summary (`Failed X test cases`,
`test cases: N | M passed | K failed` or `test cases: N | M failed`) and a
non-zero `TEST_EXIT`.

`selftest.ps1` runs the regression cases for these checks without a build:

```sh
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ci/selftest.ps1
```
