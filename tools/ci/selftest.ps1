#requires -Version 5.1
<#
.SYNOPSIS
  Regression tests for tools/ci/merge-pipeline.ps1 and tools/ci/self-check.ps1.

.DESCRIPTION
  Covers the review blockers:
    1. -ExpectCases/-ExpectAssertions are required and the baseline is enforced
       (a forged 47-case / 120-assertion log must fail against 143 / 1,957);
    2. Catch2 count sources must agree (summary line vs `test cases:` table) and
       a counts table without a summary line is rejected; the project's real
       `Passed all N test cases with M assertions.` wording is accepted;
    3. TEST_EXIT is parsed as an integer (TEST_EXIT=00 is zero, not non-zero);
    4. preflight ignores same-named processes from other worktrees, detects a
       process from this repo's own build output, and stops with "cannot
       confirm" when process information is unreadable;
    5. the test command line must pin a non-zero `--rng-seed` so reruns are
       reproducible (missing seed and `--rng-seed 0` are rejected);
    6. build and test steps are bounded by a timeout: a process that never exits
       is killed as a tree, the output it already produced is still logged, and
       `TIMEOUT>Ns` makes the pipeline STOP as a failure;
    7. a red proof may name the fix commit plus `preverify=reverted(<files>)`:
       the list must equal that commit's changed-file set exactly (a missing or
       extra file FAILs), the commit must still be a strict ancestor of Base, a
       malformed `preverify=` never falls back to the old mode, and a header
       without `preverify=` keeps the strict-ancestor rules.

  Runs without a build. Exit code 0 when all cases pass.
#>
[CmdletBinding()]
param()

Set-StrictMode -Version 2.0
$ErrorActionPreference = "Stop"

$repo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$selfCheck = Join-Path $PSScriptRoot "self-check.ps1"
$mergePipeline = Join-Path $PSScriptRoot "merge-pipeline.ps1"
$tempRoot = Join-Path $env:TEMP ("cbn-ci-selftest-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $tempRoot | Out-Null

$script:passes = 0
$script:failures = 0

function Assert-Case {
    param([string]$Name, [bool]$Ok, [string]$Detail)
    if ($Ok) {
        Write-Host ("PASS {0} - {1}" -f $Name, $Detail) -ForegroundColor Green
        $script:passes++
    }
    else {
        Write-Host ("FAIL {0} - {1}" -f $Name, $Detail) -ForegroundColor Red
        $script:failures++
    }
}

function Invoke-PsFile {
    param([string]$File, [string[]]$ArgList)
    $output = & powershell -NoProfile -ExecutionPolicy Bypass -File $File @ArgList 2>&1 | Out-String
    return [pscustomobject]@{ Code = $LASTEXITCODE; Output = $output }
}

function New-FixtureLog {
    param([string]$Name, [string]$Text)
    $path = Join-Path $tempRoot $Name
    Set-Content -LiteralPath $path -Value $Text -Encoding ASCII
    return $path
}

function New-FakeExe {
    # Compile a tiny console app so the pipeline can run its build/test steps
    # without a real cmake build or game test binary.
    param([string]$Path, [string]$Source)

    $parent = Split-Path -Parent $Path
    if (-not (Test-Path -LiteralPath $parent)) { New-Item -ItemType Directory -Force -Path $parent | Out-Null }
    if (Test-Path -LiteralPath $Path) { Remove-Item -LiteralPath $Path -Force }
    Add-Type -TypeDefinition $Source -OutputAssembly $Path -OutputType ConsoleApplication -Language CSharp
}

$head = (& git -C $repo rev-parse HEAD).Trim()
if ($LASTEXITCODE -ne 0) { throw "cannot resolve HEAD in $repo" }
$ancestor = (& git -C $repo rev-parse "$head~1").Trim()
if ($LASTEXITCODE -ne 0) { throw "cannot resolve HEAD~1 in $repo" }

$redLog = New-FixtureLog "red-good.log" @"
commit=$ancestor built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

tests/ui_test.cpp:318: FAILED:
  REQUIRE( panel.rect.x + panel.rect.w <= TERMX )
Failed 1 test case with 1 assertion

exit_code=1
TEST_EXIT=1
TEST_SUMMARY=fail
"@

# 1. required counts: forged 47 cases / 120 assertions must fail 143 / 1957.
$greenLog = New-FixtureLog "green-47-120.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

All tests passed (120 assertions in 47 test cases)

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $greenLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "forged-47-120-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL test-case-count" -and $run.Output -match "FAIL test-assertions") `
    ("exit={0}; expected case/assertion FAIL" -f $run.Code)

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-TestLog", $greenLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "required-ExpectCases" ($run.Code -ne 0 -and $run.Output -match "ExpectCases is required") `
    ("exit={0}; expected a required-parameter error" -f $run.Code)

$run = Invoke-PsFile $mergePipeline @("-Branch", "x", "-Message", "x")
Assert-Case "required-merge-ExpectCases" ($run.Code -ne 0 -and $run.Output -match "ExpectCases is required") `
    ("exit={0}; expected a required-parameter error" -f $run.Code)

# 1b. the current baseline itself passes the count checks (clean-worktree is
# allowed to fail while the test suite itself is uncommitted).
$baselineLog = New-FixtureLog "green-143-1957.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

All tests passed (1957 assertions in 143 test cases)
test cases: 143 | 143 passed | 0 failed
assertions: 1957 | 1957 passed | 0 failed

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $baselineLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "baseline-143-1957-accepted" ($run.Output -match "PASS test-counts" -and $run.Output -match "PASS test-case-count" -and $run.Output -match "PASS test-assertions") `
    ("output must accept 143 cases / 1957 assertions; exit={0}" -f $run.Code)

# 2. count cross-check: summary says 143/1957 but the table says 120 cases.
$mixedLog = New-FixtureLog "green-mixed-counts.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

All tests passed (1957 assertions in 143 test cases)
test cases: 120 | 120 passed | 0 failed
assertions: 1957 | 1957 passed | 0 failed

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $mixedLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "count-sources-must-agree" ($run.Code -ne 0 -and $run.Output -match "FAIL test-counts") `
    ("exit={0}; expected a count cross-check FAIL" -f $run.Code)

# 3. TEST_EXIT=00 parses to zero, so it cannot prove a red run.
$zeroRed = New-FixtureLog "red-exit-00.log" @"
commit=$ancestor built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

tests/ui_test.cpp:318: FAILED:
  REQUIRE( panel.rect.x + panel.rect.w <= TERMX )
Failed 1 test case with 1 assertion

exit_code=0
TEST_EXIT=00
TEST_SUMMARY=fail
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $greenLog, "-ProofLog", $zeroRed, "-LogDir", $tempRoot)
Assert-Case "red-TEST_EXIT-00-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "TEST_EXIT parses to 0") `
    ("exit={0}; expected a red-proof FAIL for 00" -f $run.Code)

# 2b. a counts table without a Catch2 summary line must not satisfy test-passed.
$tableOnlyLog = New-FixtureLog "green-table-only.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

test cases: 143 | 143 passed | 0 failed
assertions: 1957 | 1957 passed | 0 failed

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $tableOnlyLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "table-only-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL test-passed" -and $run.Output -match "without a Catch2 summary line") `
    ("exit={0}; a hand-typed counts table must not pass test-passed" -f $run.Code)

# 3b. the project binary prints "Passed all N test cases with M assertions.".
$realFormatLog = New-FixtureLog "green-real-format.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

Starting the actual test at Sat Dec 12 09:04:48 2026
Passed all 144 test cases with 1957 assertions.

Ended test at Sat Dec 12 09:05:13 2026

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "144", "-ExpectAssertions", "1957",
    "-TestLog", $realFormatLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "real-summary-format-accepted" ($run.Output -match "PASS test-passed" -and $run.Output -match "PASS test-case-count - 144" -and $run.Output -match "PASS test-assertions" -and $run.Output -match "PASS test-exit") `
    ("'Passed all N test cases with M assertions' must satisfy the pass/count checks (clean-worktree may fail before commit); exit={0}" -f $run.Code)

# 3c. a rerun is only reproducible when the command line pins a non-zero seed.
$seededLog = New-FixtureLog "green-seeded.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

All tests passed (1957 assertions in 143 test cases)

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $seededLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "rng-seed-accepted" ($run.Output -match "PASS test-rng-seed - --rng-seed 1234567") `
    ("a non-zero --rng-seed on the command line must pass; exit={0}" -f $run.Code)

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $baselineLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "rng-seed-missing-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL test-rng-seed" -and $run.Output -match "no --rng-seed") `
    ("exit={0}; a command line without --rng-seed must FAIL so runs stay reproducible" -f $run.Code)

$zeroSeedLog = New-FixtureLog "green-seed-zero.log" @"
commit=$head built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 0 [aim]

All tests passed (1957 assertions in 143 test cases)

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $zeroSeedLog, "-ProofLog", $redLog, "-LogDir", $tempRoot)
Assert-Case "rng-seed-zero-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL test-rng-seed" -and $run.Output -match "--rng-seed 0 is ignored") `
    ("exit={0}; --rng-seed 0 is skipped by tests/test_main.cpp and must FAIL" -f $run.Code)

# 4. process matching: a same-named process outside MainRepo\out\build must be ignored.
$ast = [System.Management.Automation.Language.Parser]::ParseFile($mergePipeline, [ref]$null, [ref]$null)
$fn = @($ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq "Get-BuildProcessInventory" }, $true))
if ($fn.Count -eq 1) { Invoke-Expression $fn[0].Extent.Text }
else { throw "Get-BuildProcessInventory not found in $mergePipeline" }

$otherDir = Join-Path $tempRoot "other-worktree\out\build\windows-tiles-sounds-x64-msvc\tests\Release"
New-Item -ItemType Directory -Force -Path $otherDir | Out-Null
$fakeExe = Join-Path $otherDir "cata_test-tiles.exe"
Copy-Item -LiteralPath (Join-Path $env:SystemRoot "System32\cmd.exe") -Destination $fakeExe -Force
$fakeProc = $null
try {
    $fakeProc = Start-Process -FilePath $fakeExe -ArgumentList "/c", "ping", "-n", "10", "127.0.0.1" -PassThru -WindowStyle Hidden
    Start-Sleep -Milliseconds 500
    $inventory = Get-BuildProcessInventory -RepoRoot $repo
    $misMatched = @($inventory.Processes | Where-Object { $_.Id -eq $fakeProc.Id })
    Assert-Case "other-worktree-process-ignored" ($misMatched.Count -eq 0) `
        ("pid {0} from {1} must not be treated as this repo's build output" -f $fakeProc.Id, $fakeExe)
}
finally {
    if ($fakeProc -and -not $fakeProc.HasExited) { Stop-Process -Id $fakeProc.Id -Force -ErrorAction SilentlyContinue }
}

# 4c. positive case: a process from this repo's own build output must be detected
# (the two cases above only prove exclusion, so a scan that always returns
# nothing would still pass them).
function global:Get-CimInstance {
    param($ClassName, $ErrorAction)
    [pscustomobject]@{
        Name           = "cata_test-tiles.exe"
        ProcessId      = 4242
        ExecutablePath = (Join-Path $repo "out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe")
        CommandLine    = '"' + (Join-Path $repo "out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe") + '" [aim]'
    }
}
try {
    $inventory = Get-BuildProcessInventory -RepoRoot $repo
    Assert-Case "own-worktree-process-detected" ($inventory.Processes.Count -eq 1 -and @($inventory.Processes)[0].Id -eq 4242 -and $inventory.Unknown.Count -eq 0) `
        ("a cata_test-tiles.exe under {0}\out\build\...\Release must be reported as occupying the build output" -f $repo)
}
finally {
    Remove-Item function:Get-CimInstance -Force -ErrorAction SilentlyContinue
}

# 4b. unreadable process information means "cannot confirm" (Unknown), not a lock.
function global:Get-CimInstance {
    throw (New-Object System.UnauthorizedAccessException("Access is denied."))
}
try {
    $inventory = Get-BuildProcessInventory -RepoRoot $repo
    Assert-Case "readonly-process-info-unknown" ($inventory.Unknown.Count -gt 0 -and $inventory.Processes.Count -eq 0) `
        "an UnauthorizedAccessException must surface as Unknown so preflight can STOP"
}
finally {
    Remove-Item function:Get-CimInstance -Force -ErrorAction SilentlyContinue
}

# 4d. wiring: the real merge-pipeline preflight must STOP (non-zero) when the
# process query is unreadable. The stub lives in a child session because the
# script ends with `exit 1`.
$stopCmd = @(
    "function global:Get-CimInstance { throw (New-Object System.UnauthorizedAccessException('Access is denied.')) }"
    "& '$mergePipeline' -Branch 'x' -Message 'x' -MainRepo '$repo' -LogRoot '$tempRoot' -DryRun -ExpectCases 143 -ExpectAssertions 1957"
) -join "; "
$stopOutput = (& powershell -NoProfile -ExecutionPolicy Bypass -Command $stopCmd 2>&1 | Out-String)
Assert-Case "preflight-unknown-stops" ($LASTEXITCODE -ne 0 -and $stopOutput -match "cannot confirm whether a build-output process is running" -and $stopOutput -match "STOPPED at step: preflight") `
    ("exit={0}; unreadable process information must stop preflight, not pass it" -f $LASTEXITCODE)

# 5. red-proof parsing must match real Catch2 output: the marker and the
#    expression are on separate lines, and the summary table drops the "passed"
#    column when nothing passed.
$realRedLog = New-FixtureLog "red-real-catch2.log" @"
commit=$ancestor built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

D:\fake\tests\aim_snapshot_test.cpp(3985): FAILED:
  CHECK( shown.ends_with( suffix ) )
test cases: 1 | 1 failed
assertions: 6 | 4 passed | 2 failed

exit_code=2
TEST_EXIT=2
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $baselineLog, "-ProofLog", $realRedLog, "-LogDir", $tempRoot)
Assert-Case "real-catch2-red-proof-accepted" ($run.Output -match "PASS red-proof") `
    ("'path(line): FAILED:' plus the expression on the next line and 'test cases: N | M failed' must satisfy red-proof; exit={0}" -f $run.Code)

# 5b. a FAILED marker with no expression within the next three lines is forged.
$markerOnlyLog = New-FixtureLog "red-marker-only.log" @"
commit=$ancestor built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe [aim]

D:\fake\tests\aim_snapshot_test.cpp(3985): FAILED:
test cases: 1 | 1 failed
assertions: 6 | 4 passed | 2 failed

exit_code=2
TEST_EXIT=2
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $baselineLog, "-ProofLog", $markerOnlyLog, "-LogDir", $tempRoot)
Assert-Case "marker-only-red-proof-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof") `
    ("exit={0}; a FAILED line without a following REQUIRE/CHECK must not prove red" -f $run.Code)

# 5c. the compact reporter prints `path(line): failed: <expression>` on one line
#     (lowercase marker, expression on the same line); merge-pipeline runs Catch2
#     with that reporter, so its own red logs must satisfy red-proof.
$compactRedLog = New-FixtureLog "red-compact.log" @"
commit=$ancestor built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

D:\fake\tests\aim_snapshot_test.cpp(6099): failed: has_lighter for: false
D:\fake\tests\aim_snapshot_test.cpp(6100): failed: !(has_rag) for: !true
Failed 2 test cases, failed 3 assertions.

exit_code=3
TEST_EXIT=3
TEST_SUMMARY=fail
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $baselineLog, "-ProofLog", $compactRedLog, "-LogDir", $tempRoot)
Assert-Case "compact-red-proof-accepted" ($run.Output -match "PASS red-proof") `
    ("compact 'path(line): failed: <expression>' must satisfy red-proof; exit={0}" -f $run.Code)

# 5d. a forged red log with a failing summary but no `failed:` assertion line must
#     not prove red.
$summaryOnlyLog = New-FixtureLog "red-summary-only.log" @"
commit=$ancestor built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

Failed 2 test cases, failed 3 assertions.

exit_code=3
TEST_EXIT=3
TEST_SUMMARY=fail
"@

$run = Invoke-PsFile $selfCheck @("-Base", $head, "-ExpectCases", "143", "-ExpectAssertions", "1957",
    "-TestLog", $baselineLog, "-ProofLog", $summaryOnlyLog, "-LogDir", $tempRoot)
Assert-Case "summary-only-red-proof-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof") `
    ("exit={0}; a failed summary with no 'failed:' assertion line must not prove red" -f $run.Code)

# 5e. `commit=<fix sha> preverify=reverted(<files>)`: the red run happens in a
#     working tree with the fix reverted, so the header names the fix commit and
#     declares which files were reverted instead of inventing a throwaway commit.
#     A dedicated fixture repo keeps the file sets stable.
$pvRepo = Join-Path $tempRoot "preverify-repo"
New-Item -ItemType Directory -Force -Path $pvRepo | Out-Null
$null = & git -C $pvRepo init -q 2>&1
$null = & git -C $pvRepo config user.email "selftest@example.invalid" 2>&1
$null = & git -C $pvRepo config user.name "selftest" 2>&1
Set-Content -LiteralPath (Join-Path $pvRepo "a.cpp") -Value "int a = 0;" -Encoding ASCII
Set-Content -LiteralPath (Join-Path $pvRepo "b.cpp") -Value "int b = 0;" -Encoding ASCII
$null = & git -C $pvRepo add a.cpp b.cpp 2>&1
$null = & git -C $pvRepo commit -q -m "base" 2>&1
$pvRoot = (& git -C $pvRepo rev-parse HEAD).Trim()
$pvBranch = (& git -C $pvRepo rev-parse --abbrev-ref HEAD).Trim()
# the fix commit changes a.cpp and adds c.h
Set-Content -LiteralPath (Join-Path $pvRepo "a.cpp") -Value "int a = 1;" -Encoding ASCII
Set-Content -LiteralPath (Join-Path $pvRepo "c.h") -Value "#pragma once" -Encoding ASCII
$null = & git -C $pvRepo add a.cpp c.h 2>&1
$null = & git -C $pvRepo commit -q -m "fix" 2>&1
$pvFix = (& git -C $pvRepo rev-parse HEAD).Trim()
Set-Content -LiteralPath (Join-Path $pvRepo "d.txt") -Value "d" -Encoding ASCII
$null = & git -C $pvRepo add d.txt 2>&1
$null = & git -C $pvRepo commit -q -m "after fix" 2>&1
$pvBase = (& git -C $pvRepo rev-parse HEAD).Trim()
# a commit that is not an ancestor of Base
$null = & git -C $pvRepo checkout -q -b side $pvRoot 2>&1
Set-Content -LiteralPath (Join-Path $pvRepo "e.txt") -Value "e" -Encoding ASCII
$null = & git -C $pvRepo add e.txt 2>&1
$null = & git -C $pvRepo commit -q -m "side" 2>&1
$pvSide = (& git -C $pvRepo rev-parse HEAD).Trim()
$null = & git -C $pvRepo checkout -q $pvBranch 2>&1
# a fix commit that is a merge: its file set is the diff against the first parent
$null = & git -C $pvRepo checkout -q -b fixmerge $pvBase 2>&1
Set-Content -LiteralPath (Join-Path $pvRepo "f.txt") -Value "f" -Encoding ASCII
$null = & git -C $pvRepo add f.txt 2>&1
$null = & git -C $pvRepo commit -q -m "fix on branch" 2>&1
$null = & git -C $pvRepo checkout -q $pvBranch 2>&1
$null = & git -C $pvRepo merge -q --no-ff -m "merge fix" fixmerge 2>&1
$pvMerge = (& git -C $pvRepo rev-parse HEAD).Trim()
Set-Content -LiteralPath (Join-Path $pvRepo "g.txt") -Value "g" -Encoding ASCII
$null = & git -C $pvRepo add g.txt 2>&1
$null = & git -C $pvRepo commit -q -m "after merge" 2>&1
$pvMergeBase = (& git -C $pvRepo rev-parse HEAD).Trim()

$pvGreen = New-FixtureLog "preverify-green.log" @"
commit=$pvBase built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

All tests passed (1957 assertions in 143 test cases)

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

$pvMergeGreen = New-FixtureLog "preverify-merge-green.log" @"
commit=$pvMergeBase built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

All tests passed (1957 assertions in 143 test cases)

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@

function New-PreverifyRedLog {
    param([string]$Name, [string]$Header)
    return New-FixtureLog $Name @"
$Header
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

D:\fake\tests\ui_test.cpp(318): failed: panel fits for: false
Failed 1 test case, failed 1 assertion.

exit_code=1
TEST_EXIT=1
TEST_SUMMARY=fail
"@
}

function Invoke-PreverifyCheck {
    param([string]$Proof, [string]$Base, [string]$TestLog = $pvGreen)
    return Invoke-PsFile $selfCheck @("-Base", $Base, "-ExpectCases", "143", "-ExpectAssertions", "1957",
        "-RepoPath", $pvRepo, "-LogDir", $pvRepo, "-TestLog", $TestLog, "-ProofLog", $Proof)
}

# 5e-1. exact file set: the whole gate passes.
$pvExact = New-PreverifyRedLog "preverify-exact.log" "commit=$pvFix preverify=reverted(a.cpp,c.h) built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvExact $pvBase
Assert-Case "preverify-exact-match-accepted" ($run.Code -eq 0 -and $run.Output -match "PASS red-proof" -and $run.Output -match "preverify=reverted\(2 files\)") `
    ("exit={0}; a fix commit plus its exact changed-file list must satisfy red-proof" -f $run.Code)

# 5e-2. one file missing from the list: the commit changes c.h but it is unlisted.
$pvMissing = New-PreverifyRedLog "preverify-missing.log" "commit=$pvFix preverify=reverted(a.cpp) built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvMissing $pvBase
Assert-Case "preverify-missing-file-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "does not list it" -and $run.Output -match "c\.h") `
    ("exit={0}; an unlisted changed file must FAIL and be named" -f $run.Code)

# 5e-3. one extra file: b.cpp is listed but this commit does not touch it.
$pvExtra = New-PreverifyRedLog "preverify-extra.log" "commit=$pvFix preverify=reverted(a.cpp,b.cpp,c.h) built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvExtra $pvBase
Assert-Case "preverify-extra-file-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "does not change that file" -and $run.Output -match "b\.cpp") `
    ("exit={0}; a listed file the commit does not change must FAIL and be named" -f $run.Code)

# 5e-4. the declared commit must still be a strict ancestor of Base.
$pvSideLog = New-PreverifyRedLog "preverify-not-ancestor.log" "commit=$pvSide preverify=reverted(e.txt) built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvSideLog $pvBase
Assert-Case "preverify-not-ancestor-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "is not an ancestor of Base") `
    ("exit={0}; preverify must not drop the ancestor check" -f $run.Code)

# 5e-5. the fix commit itself is Base, not its strict ancestor.
$pvEqualsBase = New-PreverifyRedLog "preverify-equals-base.log" "commit=$pvBase preverify=reverted(d.txt) built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvEqualsBase $pvBase
Assert-Case "preverify-equals-base-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "equals Base") `
    ("exit={0}; commit == Base must stay rejected in the preverify mode" -f $run.Code)

# 5e-6. a malformed preverify must not silently fall back to the old mode (the
#       same commit without preverify would pass).
$pvMalformed = New-PreverifyRedLog "preverify-malformed.log" "commit=$pvFix preverify=reverted(a.cpp,c.h built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvMalformed $pvBase
Assert-Case "preverify-malformed-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "is not the required 'preverify=reverted") `
    ("exit={0}; an unparsable preverify must FAIL instead of falling back" -f $run.Code)

# 5e-7. a merge commit as the fix commit uses the first-parent diff (plain
#       `git show --name-only` prints nothing for a merge).
$pvMergeLog = New-PreverifyRedLog "preverify-merge.log" "commit=$pvMerge preverify=reverted(f.txt) built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvMergeLog $pvMergeBase $pvMergeGreen
Assert-Case "preverify-merge-commit-accepted" ($run.Code -eq 0 -and $run.Output -match "PASS red-proof") `
    ("exit={0}; a merge fix commit must be checked against its first parent" -f $run.Code)

# 5e-8. a non-ASCII path must match the log header; the console code page
#       (GBK/936 here) must not turn the git output into different text.
$pvUtf8 = New-Object System.Text.UTF8Encoding($false)
$pvZhName = "说明-红证.md"
Set-Content -LiteralPath (Join-Path $pvRepo $pvZhName) -Value "zh" -Encoding UTF8
$null = & git -C $pvRepo add -- $pvZhName 2>&1
$null = & git -C $pvRepo commit -q -m "fix with a non-ASCII path" 2>&1
$pvZhFix = (& git -C $pvRepo rev-parse HEAD).Trim()
Set-Content -LiteralPath (Join-Path $pvRepo "h.txt") -Value "h" -Encoding ASCII
$null = & git -C $pvRepo add h.txt 2>&1
$null = & git -C $pvRepo commit -q -m "after zh fix" 2>&1
$pvZhBase = (& git -C $pvRepo rev-parse HEAD).Trim()
$pvZhGreen = New-FixtureLog "preverify-zh-green.log" @"
commit=$pvZhBase built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

All tests passed (1957 assertions in 143 test cases)

exit_code=0
TEST_EXIT=0
TEST_SUMMARY=pass
"@
$pvZhLog = Join-Path $tempRoot "preverify-zh-red.log"
[System.IO.File]::WriteAllText($pvZhLog, (@"
commit=$pvZhFix preverify=reverted($pvZhName) built=2026-12-12T00:00:00Z
> D:\fake\out\build\windows-tiles-sounds-x64-msvc\tests\Release\cata_test-tiles.exe --rng-seed 1234567 [aim]

D:\fake\tests\ui_test.cpp(318): failed: panel fits for: false
Failed 1 test case, failed 1 assertion.

exit_code=1
TEST_EXIT=1
TEST_SUMMARY=fail
"@), $pvUtf8)
$run = Invoke-PreverifyCheck $pvZhLog $pvZhBase $pvZhGreen
Assert-Case "preverify-non-ascii-path-accepted" ($run.Code -eq 0 -and $run.Output -match "PASS red-proof") `
    ("exit={0}; a UTF-8 path in preverify must match git's own spelling" -f $run.Code)


# 5f. the old header (no preverify) keeps the strict-ancestor rules: an ancestor
#     still passes, a non-ancestor and Base itself still fail.
$pvOldHeader = New-PreverifyRedLog "old-header-ancestor.log" "commit=$pvFix built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvOldHeader $pvBase
Assert-Case "old-header-ancestor-still-accepted" ($run.Code -eq 0 -and $run.Output -match "PASS red-proof" -and $run.Output -notmatch "preverify=reverted") `
    ("exit={0}; the header without preverify must keep the old strict-ancestor rule" -f $run.Code)

$pvOldSide = New-PreverifyRedLog "old-header-non-ancestor.log" "commit=$pvSide built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvOldSide $pvBase
Assert-Case "old-header-non-ancestor-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "is not an ancestor of Base") `
    ("exit={0}; the old mode must keep rejecting a non-ancestor" -f $run.Code)

$pvOldBase = New-PreverifyRedLog "old-header-base.log" "commit=$pvBase built=2026-12-12T00:00:00Z"
$run = Invoke-PreverifyCheck $pvOldBase $pvBase
Assert-Case "old-header-equals-base-rejected" ($run.Code -ne 0 -and $run.Output -match "FAIL red-proof" -and $run.Output -match "equals Base") `
    ("exit={0}; the old mode must keep rejecting commit == Base" -f $run.Code)

# 6. wiring: merge-pipeline must run self-check after tests. With -ProofLog all
#    12 checks pass; without it red-proof fails, the pipeline exits non-zero and
#    prints how to supply the proof instead of suggesting a push.
$fakeBin = Join-Path $tempRoot "fake-bin"
$fakeBuild = Join-Path $tempRoot "fake-build"
$fakeLogs = Join-Path $tempRoot "fake-logs"
New-Item -ItemType Directory -Force -Path $fakeBin, $fakeBuild, $fakeLogs | Out-Null
New-FakeExe (Join-Path $fakeBin "cmake.exe") 'public class FakeCmake { public static int Main(string[] a) { return 0; } }'
# The pipeline proves cl.exe runs before it builds; a fake vcvars + fake cl keep
# the real-run cases independent of the host's Visual Studio install.
$fakeVcVars = Join-Path $fakeBin "fake-vcvars64.bat"
Set-Content -LiteralPath $fakeVcVars -Value "@echo off`r`nexit /b 0" -Encoding ASCII
New-FakeExe (Join-Path $fakeBin "cl.exe") 'public class FakeCl { public static int Main(string[] a) { System.Console.WriteLine("Microsoft (R) C/C++ Optimizing Compiler Version 19.99.00000 for x64"); return 0; } }'
$fakeTestExe = Join-Path $fakeBin "cata_test-tiles.exe"
New-FakeExe $fakeTestExe 'public class FakeTest { public static int Main(string[] a) { System.Console.WriteLine("All tests passed (1958 assertions in 144 test cases)"); return 0; } }'

$pipelineRepo = Join-Path $tempRoot "pipeline-repo"
New-Item -ItemType Directory -Force -Path $pipelineRepo | Out-Null
$null = & git -C $pipelineRepo init -q 2>&1
$null = & git -C $pipelineRepo config user.email "selftest@example.invalid" 2>&1
$null = & git -C $pipelineRepo config user.name "selftest" 2>&1
Set-Content -LiteralPath (Join-Path $pipelineRepo "f.txt") -Value "one" -Encoding ASCII
$null = & git -C $pipelineRepo add f.txt 2>&1
$null = & git -C $pipelineRepo commit -q -m "first" 2>&1
$pipelineBase = (& git -C $pipelineRepo rev-parse HEAD).Trim()
$pipelineBranch = (& git -C $pipelineRepo rev-parse --abbrev-ref HEAD).Trim()
$null = & git -C $pipelineRepo checkout -q -b "feat/selftest" 2>&1
Set-Content -LiteralPath (Join-Path $pipelineRepo "f.txt") -Value "two" -Encoding ASCII
$null = & git -C $pipelineRepo commit -q -am "second" 2>&1
$null = & git -C $pipelineRepo checkout -q $pipelineBranch 2>&1

$pipelineRed = New-FixtureLog "pipeline-red.log" @"
commit=$pipelineBase built=2026-12-12T00:00:00Z
> $fakeTestExe [aim]

tests/fake_test.cpp(1): FAILED:
  REQUIRE( false )
test cases: 1 | 1 failed
assertions: 1 | 1 failed

exit_code=1
TEST_EXIT=1
TEST_SUMMARY=fail
"@

$pipelineArgsBasic = @("-Branch", "feat/selftest", "-Message", "selftest merge", "-MainRepo", $pipelineRepo,
    "-BuildDir", $fakeBuild, "-TestExe", $fakeTestExe, "-LogRoot", $fakeLogs, "-SkipFull", "-AllowDiverged",
    "-ExpectCases", "144", "-ExpectAssertions", "1958")
$pipelineArgs = $pipelineArgsBasic + @("-VcVars", $fakeVcVars)

$oldPath = $env:PATH
try {
    $env:PATH = $fakeBin + ";" + $env:PATH
    $run = Invoke-PsFile $mergePipeline ($pipelineArgs + @("-ProofLog", $pipelineRed))
    Assert-Case "pipeline-runs-self-check" ($run.Code -eq 0 -and $run.Output -match "PASS self-check") `
        ("exit={0}; a green merge + test run must end with a passing self-check" -f $run.Code)

    $run = Invoke-PsFile $mergePipeline $pipelineArgs
    $noPushAdvice = ($run.Output -match "NEXT\s*:\s*rerun with -Push")
    Assert-Case "pipeline-without-proof-stops" ($run.Code -ne 0 -and $run.Output -match "STOPPED at step: self-check" -and $run.Output -match "-ProofLog" -and -not $noPushAdvice) `
        ("exit={0}; a failing self-check must exit non-zero and explain -ProofLog, not suggest a push" -f $run.Code)
}
finally {
    $env:PATH = $oldPath
}

# 7. build steps need the MSVC environment: a missing vcvars64.bat must STOP in
#    preflight-env with 环境未就绪 (environment not ready) before the merge, and
#    must not tell anyone to fix the source. -DryRun keeps this read-only.
$missingVcVars = Join-Path $tempRoot "no-vs\VC\Auxiliary\Build\vcvars64.bat"
$run = Invoke-PsFile $mergePipeline ($pipelineArgsBasic + @("-DryRun", "-VcVars", $missingVcVars))
Assert-Case "env-missing-stops" ($run.Code -ne 0 -and $run.Output -match "STOPPED at step: preflight-env" -and $run.Output -match "环境未就绪" -and $run.Output -notmatch "fix the source|fix the first error") `
    ("exit={0}; a missing vcvars64.bat must STOP before the merge and name the environment" -f $run.Code)

# 8. the resolved vcvars64.bat must appear in the DRY-RUN build command, wrapped
#    in cmd /c. On a host with Visual Studio the real probe result is required;
#    without one the -VcVars override still exercises the same wiring.
$resolveFn = @($ast.FindAll({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq "Resolve-VsDevEnvironment" }, $true))
if ($resolveFn.Count -eq 1) { Invoke-Expression $resolveFn[0].Extent.Text }
else { throw "Resolve-VsDevEnvironment not found in $mergePipeline" }

$detected = Resolve-VsDevEnvironment
if ($detected.Found) {
    $dryArgs = $pipelineArgsBasic + @("-DryRun")
    $expectedVcVars = $detected.Path
}
else {
    $dryArgs = $pipelineArgsBasic + @("-DryRun", "-VcVars", $fakeVcVars)
    $expectedVcVars = $fakeVcVars
}
$run = Invoke-PsFile $mergePipeline $dryArgs
$buildLine = @($run.Output -split "`r?`n" | Where-Object { $_ -match "DRY-RUN build cata_test-tiles: would run" }) | Select-Object -First 1
Assert-Case "env-vcvars-in-build-command" ($run.Code -eq 0 -and $buildLine -and $buildLine.Contains($expectedVcVars) -and $buildLine -match "cmd /c" -and $buildLine -match "cmake --build") `
    ("the wrapped build command must name {0}; line: {1}" -f $expectedVcVars, $buildLine)

# 9. a step that never exits must be killed at its timeout, still log what it
#    printed before the hang, and STOP as a failure (46 minutes of silence once
#    hid a SIGSEGV). Hang binaries print a marker first so the partial-output
#    capture is verified, not just the kill.
$hangBuildBin = Join-Path $tempRoot "fake-bin-hang-build"
New-FakeExe (Join-Path $hangBuildBin "cmake.exe") 'public class FakeHangCmake { public static int Main(string[] a) { System.Console.WriteLine("PARTIAL-BUILD-OUTPUT-BEFORE-HANG"); System.Console.Out.Flush(); System.Threading.Thread.Sleep(3600000); return 0; } }'
$hangTestExe = Join-Path $tempRoot "fake-bin-hang-test\cata_test-tiles.exe"
New-FakeExe $hangTestExe 'public class FakeHangTest { public static int Main(string[] a) { System.Console.WriteLine("PARTIAL-OUTPUT-BEFORE-HANG"); System.Console.Out.Flush(); System.Threading.Thread.Sleep(3600000); return 0; } }'

$timeoutArgsBasic = @("-Branch", "feat/selftest", "-Message", "selftest merge", "-MainRepo", $pipelineRepo,
    "-BuildDir", $fakeBuild, "-SkipFull", "-AllowDiverged", "-VcVars", $fakeVcVars,
    "-ExpectCases", "144", "-ExpectAssertions", "1958")

# 9a. test timeout.
$testTimeoutLogs = Join-Path $tempRoot "logs-test-timeout"
New-Item -ItemType Directory -Force -Path $testTimeoutLogs | Out-Null
try {
    $env:PATH = $fakeBin + ";" + $env:PATH
    $run = Invoke-PsFile $mergePipeline ($timeoutArgsBasic + @("-TestExe", $hangTestExe, "-LogRoot", $testTimeoutLogs, "-TestTimeoutSec", "2"))
}
finally {
    $env:PATH = $oldPath
}
$testTimeoutLog = @(Get-ChildItem -LiteralPath $testTimeoutLogs -Filter "test-*.log" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime | Select-Object -Last 1)
$testTimeoutText = if ($testTimeoutLog.Count -gt 0) { Get-Content -LiteralPath $testTimeoutLog[0].FullName -Raw } else { "" }
$testTimeoutKeptOutput = $testTimeoutText -match "PARTIAL-OUTPUT-BEFORE-HANG"
Assert-Case "test-timeout-kills-and-fails" ($run.Code -ne 0 -and $run.Output -match "STOPPED at step: test" -and $run.Output -match "TIMEOUT>2s" -and $testTimeoutText -match "TIMEOUT>2s" -and $testTimeoutKeptOutput) `
    ("exit={0}; a hung test run must be killed at -TestTimeoutSec, log TIMEOUT>2s plus the partial output, and STOP" -f $run.Code)

# 9b. build timeout: the hang lives in the fake cmake behind cmd/vcvars, so the
#     whole process tree (cmd -> cmake) must die.
$buildTimeoutLogs = Join-Path $tempRoot "logs-build-timeout"
New-Item -ItemType Directory -Force -Path $buildTimeoutLogs | Out-Null
try {
    $env:PATH = $hangBuildBin + ";" + $fakeBin + ";" + $env:PATH
    $run = Invoke-PsFile $mergePipeline ($timeoutArgsBasic + @("-TestExe", $fakeTestExe, "-LogRoot", $buildTimeoutLogs, "-BuildTimeoutSec", "2"))
}
finally {
    $env:PATH = $oldPath
}
$buildTimeoutLog = @(Get-ChildItem -LiteralPath $buildTimeoutLogs -Filter "build-cata_test-tiles-*.log" -ErrorAction SilentlyContinue |
    Sort-Object LastWriteTime | Select-Object -Last 1)
$buildTimeoutText = if ($buildTimeoutLog.Count -gt 0) { Get-Content -LiteralPath $buildTimeoutLog[0].FullName -Raw } else { "" }
$buildTimeoutKeptOutput = $buildTimeoutText -match "PARTIAL-BUILD-OUTPUT-BEFORE-HANG"
Assert-Case "build-timeout-kills-and-fails" ($run.Code -ne 0 -and $run.Output -match "STOPPED at step: build cata_test-tiles" -and $run.Output -match "TIMEOUT>2s" -and $buildTimeoutText -match "TIMEOUT>2s" -and $buildTimeoutKeptOutput) `
    ("exit={0}; a hung build must be killed at -BuildTimeoutSec, log TIMEOUT>2s plus the partial output, and STOP" -f $run.Code)

Write-Host ""
if ($script:failures -eq 0) {
    Write-Host ("RESULT: PASS ({0} cases)" -f $script:passes) -ForegroundColor Green
    exit 0
}
Write-Host ("RESULT: FAIL ({0} of {1} cases failed)" -f $script:failures, ($script:passes + $script:failures)) -ForegroundColor Red
exit 1
