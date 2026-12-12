# CI helpers

`merge-pipeline.ps1` merges a branch into the main worktree, builds, runs the
targeted tests and optionally pushes. `self-check.ps1` validates the resulting
logs before merge. Both require the expected counts explicitly; there are no
defaults.

Current targeted baseline (filters `[aim],[snapshot],[ui],[pickup],[character]`):

- `-ExpectCases 143`
- `-ExpectAssertions 1957`

For a full run, read the exact case count from the current `full-*.log`
(`All tests passed (...)` or `test cases:` line) and pass that number. The full
baseline is at least 142 cases.

```sh
tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -SkipFull `
    -ExpectCases 143 -ExpectAssertions 1957
tools/ci/self-check.ps1 -Base HEAD -ExpectCases 143 -ExpectAssertions 1957
```

`self-check.ps1` rejects logs whose Catch2 count sources disagree, whose
`TEST_EXIT` is not an integer, a green log with `TEST_EXIT != 0`, and a red
proof with `TEST_EXIT=0` (including `00`). A green log must also hold a Catch2
summary line (`All tests passed (...)`, `Passed all N test cases with M
assertions` or `Passed N test cases with M assertions`); the `test cases:` /
`assertions:` table alone is not a summary.

`selftest.ps1` runs the regression cases for these checks without a build:

```sh
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ci/selftest.ps1
```
