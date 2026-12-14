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

Both scripts carry localized (Chinese) CI messages, so they are stored as UTF-8
**with BOM**: Windows PowerShell 5.1 parses a BOM-less file as ANSI, which
garbles or breaks non-ASCII literals. Keep the BOM when editing them.

## MSVC build environment

Build steps must run inside the MSVC developer environment; a bare shell makes
`cmake --build` reconfigure with `No CMAKE_C_COMPILER could be found.`, which is
an environment failure and not a source error.

`merge-pipeline.ps1` resolves `vcvars64.bat` in this order:

1. `-VcVars <path>` (explicit; a missing path is a hard stop, no fall-through)
2. `$env:CBN_VCVARS`
3. `$env:VSINSTALLDIR` (`<dir>\VC\Auxiliary\Build\vcvars64.bat`)
4. `vswhere.exe` with the VC tools component, then any product
5. the usual VS 2022/2019 `BuildTools`/`Enterprise`/`Professional`/`Community`
   roots under `%ProgramFiles(x86)%` and `%ProgramFiles%`

Before the merge, `preflight-env` runs `cl` inside that environment and logs the
vcvars path, its source, and the cl version. A missing environment, or a vcvars
that cannot run `cl.exe`, STOPS with `NEXT: 环境未就绪: ...` (environment not
ready) and never suggests touching the source. Every build is then executed as:

```sh
cmd /c ""<vcvars64.bat>" && cd /d <repo> && cmake --build <builddir> --config Release --target cata_test-tiles --parallel"
```

The wrapper runs in a child process, so this shell never inherits
`PATH`/`INCLUDE`/`LIB`. `-DryRun` prints the same wrapped command after running
the environment probe, and stops if the environment is missing.

```sh
# Force one specific Visual Studio install.
tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -SkipFull `
    -VcVars "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" `
    -ExpectCases 143 -ExpectAssertions 1957
```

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
red proof accepts both real Catch2 reporter formats: the console/header
two-line form `path(line): FAILED:` with `REQUIRE(`/`CHECK(` on the same line or
within the next three lines, and the compact single-line form
`path(line): failed: <expression>` (case-insensitive marker). Either one needs a
failed summary (`Failed X test cases`, `test cases: N | M passed | K failed` or
`test cases: N | M failed`) and a non-zero `TEST_EXIT`.

A red proof may also declare which fix files were reverted in the working tree
(`commit=<sha> preverify=reverted(<files>)`); see "Red-proof header" below for
that shape and the extra file-set check it adds.

`selftest.ps1` runs the regression cases for these checks without a build:

```sh
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ci/selftest.ps1
```

## Red-proof header

A red proof is the log of a run that fails without the fix. Its first line names
the commit the run belongs to. Two header shapes are accepted, and nothing else:

```text
commit=<40-char sha>
commit=<40-char sha> preverify=reverted(<file>[,<file>...])
```

- **Old shape, no `preverify=`.** The commit must be a *strict ancestor* of
  `-Base` (never `-Base` itself), and the log must hold a failed summary, a
  failing assertion line and a non-zero `TEST_EXIT`. No file check is made.
- **New shape, `preverify=reverted(...)`.** The commit is the *fix* commit and
  the list declares which files were reverted in the working tree when the red
  run happened. That run is not a commit, so no throwaway red commit is needed.
  The commit must still resolve and be a strict ancestor of `-Base`, and the
  listed paths must equal the commit's changed-file set exactly:
  `git show --name-only --first-parent --pretty=format: <commit>`
  (`--first-parent` so a merge fix commit is measured against its first parent,
  where a plain `git show` prints no file at all). One missing file, one extra
  file, a duplicate entry or an unparsable `preverify=` FAILS the red-proof row,
  and the FAIL row names the offending path. The failed summary, failing
  assertion and non-zero `TEST_EXIT` rules are unchanged.

```text
# red run taken with the fix reverted in the working tree
commit=1f0c...40-chars... preverify=reverted(src/panels.cpp,src/panels.h)
```

Paths are repo-relative and comma-separated; `\` and a leading `./` are
normalised, and matching is case-insensitive. Logs are read as UTF-8 (that is
what `merge-pipeline.ps1` writes), and `git show` output is decoded as UTF-8
too, so a non-ASCII path matches regardless of the console code page. A path
that git would C-escape is compared in its literal form, because the check runs
`git show` with `core.quotepath=false`.

## Timeouts

Builds and the targeted test run must have a timeout. A targeted run once stayed
silent for 46 minutes; nothing looked wrong until it was killed by hand, and the
kill revealed it had crashed with SIGSEGV. Without a deadline the only symptom
of a hang or a crash is silence, so both steps are now bounded:

- `-TestTimeoutSec` (default `900`): the targeted run is killed, treated as a
  failure, and `NEXT: 超时: ...` points at the flaky/hung case (SIGSEGV or a
  deadlock) instead of leaving someone to guess from the elapsed time.
- `-BuildTimeoutSec` (default `1800`): each build target gets the same
  treatment (stuck MSBuild/linker, locked output file).

A timed-out step is killed as a whole process tree (`taskkill /T /F`, so the
`cmd.exe -> cmake -> cl.exe/link.exe` chain dies too). Its partial stdout/stderr
is written to the log before the process is reaped, followed by a
`TIMEOUT>Ns` marker (for example `TIMEOUT>900s`) and `timeout_elapsed=<n>s`.
Exit code and output after that point are not trustworthy evidence of a real
test result. Pass `0` to disable a timeout; do not use `0` for unattended runs.

```sh
tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -SkipFull `
    -TestTimeoutSec 900 -BuildTimeoutSec 1800 `
    -ExpectCases 143 -ExpectAssertions 1957
```

## Full suite gate

`run-full-sharded.ps1` runs the whole `cata_test-tiles` suite as one serial
process or as two shards in parallel, giving each shard its own working
directory (junctions to the read-only resources, private `--user-dir`) and
reading results back from a per-shard JUnit report.

```sh
# the gate: 2 shards, fixed seed, balanced with the pinned plan
powershell -NoProfile -ExecutionPolicy Bypass -File tools/ci/run-full-sharded.ps1 `
    -Mode sharded -Plan tools/ci/full-plan.tsv `
    -KnownFailures tools/ci/full-known-failures.txt
```

`full-plan.tsv` is the duration table from a serial run (`<seconds>\t<name>`,
lines that do not parse are ignored). It is pinned because the verified 2-shard
failure set was measured with this split; a different composition is not
equivalent. A `-Plan` that does not exist is an error, never a silent fallback.

`-KnownFailures` lists the cases that already fail on this tree (the same 5 the
serial run fails, so those stay expected and any other failed case turns the run
red). Without it every failed case makes the run red. The script reads the file
line by line, so it holds case names only: a case that starts passing again is
deleted from it, never commented out.

`failed save load blocks saving over the broken save` was on that list because
`tests/data/save/broken_load_save/#QnJva2VuU2F2ZQ==.sav` was never committed and
only existed in some local checkouts, so `tests/savegame_test.cpp` failed on a
missing fixture instead of on the code. The fixture is tracked now, and
`.gitignore` re-includes it by exact path after the backup-file rule `\#*`, so
any clone or worktree finds it and the case passes without being known-failing.

Defaults matter: `-ShardCount 2` and `-RngSeed 1234567`. Two shards are the only
parallel configuration that is both memory-safe and equivalent to the serial
run: one process peaks at 10.36 GB working set, so a 23.66 GB host fits 2, and
with the same seed the 2-shard failure set is exactly the serial one (5 cases)
while 4 shards add 9 failures and 4 shards plus a serial bucket is unstable
(12 then 14 failures). A larger `-ShardCount` is refused before anything runs,
printing the safe count and the peak/total memory, and exits with code 2. That
equivalence was measured on a 1,237-case suite, so re-measure it when the suite
grows: on the 1,339-case suite at commit `8f33b340b0` shard 1 already fails six
cases the serial run passes (the `scanned_books_*` pair, `adjacent_electricity_*`,
`electricity_energizes_a_connected_puddle_once`,
`water_puddles_extinguish_fire_on_the_same_tile` and
`fire_isolated_between_dimensions`), and they fail there without the save fixture
involved at all.

The run log records the commit, the exe and its timestamp, the seed and the
full command line of every shard, so a green log is reproducible.
