#requires -Version 5.1
<#
.SYNOPSIS
  Regression tests for tools/ci/merge-pipeline.ps1 and tools/ci/self-check.ps1.

.DESCRIPTION
  Covers the review blockers:
    1. -ExpectCases/-ExpectAssertions are required and the baseline is enforced
       (a forged 47-case / 120-assertion log must fail against 143 / 1,957);
    2. Catch2 count sources must agree (summary line vs `test cases:` table);
    3. TEST_EXIT is parsed as an integer (TEST_EXIT=00 is zero, not non-zero);
    4. preflight ignores same-named processes from other worktrees and stops
       with "cannot confirm" when process information is unreadable.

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

Write-Host ""
if ($script:failures -eq 0) {
    Write-Host ("RESULT: PASS ({0} cases)" -f $script:passes) -ForegroundColor Green
    exit 0
}
Write-Host ("RESULT: FAIL ({0} of {1} cases failed)" -f $script:failures, ($script:passes + $script:failures)) -ForegroundColor Red
exit 1
