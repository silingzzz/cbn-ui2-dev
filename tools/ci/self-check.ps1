#requires -Version 5.1
<#
.SYNOPSIS
  Worker self-check for a perf/UI change: clean tree, log commit matches the
  tested commit, targeted tests passed with enough cases, and a red-proof log
  exists from a commit that is an ancestor of the fix.

.DESCRIPTION
  Reads logs whose first line is `commit=<sha> built=<time>` (the format written
  by tools/ci/merge-pipeline.ps1). Logs without that header are ignored.

  Exit code 0 when every check passes, 1 otherwise.

.EXAMPLE
  tools/ci/self-check.ps1 -Base 1741acf -ExpectCases 142

.EXAMPLE
  tools/ci/self-check.ps1 -Base 1741acf -ExpectCases 142 -TestLog _out/ci/test-20261212-120000.log
#>
[CmdletBinding()]
param(
    # Commit that was actually tested / fixed. Defaults to HEAD.
    [string]$Base = "",

    # Minimum test case count for the targeted run (baseline 1741acf: 142).
    [int]$ExpectCases = 142,

    # Repository to inspect. Defaults to the repo containing this script.
    [string]$RepoPath = "",

    # Directory holding step logs. Defaults to <RepoPath>/_out/ci.
    [string]$LogDir = "",

    # Explicit targeted test log. Defaults to the newest test-*.log in LogDir.
    [string]$TestLog = "",

    # Explicit red-proof log. Defaults to the first log whose commit is a strict ancestor of Base.
    [string]$ProofLog = ""
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = "Stop"

if (-not $RepoPath) { $RepoPath = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path }
$RepoPath = (Resolve-Path -LiteralPath $RepoPath).Path
if (-not $LogDir) { $LogDir = Join-Path $RepoPath "_out\ci" }

$results = New-Object System.Collections.Generic.List[object]

function Add-Result {
    param([string]$Name, [bool]$Ok, [string]$Detail)
    $results.Add([pscustomobject]@{ Name = $Name; Ok = $Ok; Detail = $Detail }) | Out-Null
}

function Invoke-Git {
    param([string[]]$ArgList)
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & git -C $RepoPath @ArgList 2>&1
    }
    finally {
        $ErrorActionPreference = $previous
    }
    return [pscustomobject]@{
        Code   = $LASTEXITCODE
        Output = (($output | ForEach-Object { "$_" }) -join "`n")
    }
}

function Get-LogCommit {
    param([string]$Path)
    $first = Get-Content -LiteralPath $Path -TotalCount 1 -ErrorAction SilentlyContinue
    if (-not $first) { return "" }
    $first = $first.TrimStart([char]0xFEFF)
    $m = [regex]::Match($first, "^commit=([0-9a-fA-F]{7,40})\b")
    if ($m.Success) { return $m.Groups[1].Value.ToLowerInvariant() }
    return ""
}

function Resolve-Commit {
    param([string]$Rev)
    if (-not $Rev) { return "" }
    $res = Invoke-Git -ArgList @("rev-parse", "--verify", ("{0}^{{commit}}" -f $Rev))
    if ($res.Code -ne 0) { return "" }
    return $res.Output.Trim().ToLowerInvariant()
}

function Test-PrefixMatch {
    param([string]$A, [string]$B)
    if (-not $A -or -not $B) { return $false }
    if ($A.Length -le $B.Length) { return $B.StartsWith($A) }
    return $A.StartsWith($B)
}

Write-Host ("self-check: repo={0} logdir={1}" -f $RepoPath, $LogDir)

# 1. clean worktree (untracked _out/out/.mimosa tool dirs are allowed)
$status = Invoke-Git -ArgList @("status", "--porcelain=v1")
if ($status.Code -ne 0) {
    Add-Result "clean-worktree" $false "git status failed: $($status.Output)"
}
else {
    $allowedUntracked = @("_out/", "out/", ".mimosa/")
    $dirty = @()
    foreach ($line in ($status.Output -split "`n")) {
        if (-not $line.Trim()) { continue }
        $pathText = $line.Substring(3).Trim().Trim('"')
        if ($line.StartsWith("??") -and ($allowedUntracked | Where-Object { $pathText.StartsWith($_) })) { continue }
        $dirty += $line
    }
    if ($dirty.Count -eq 0) {
        Add-Result "clean-worktree" $true "no tracked changes"
    }
    else {
        Add-Result "clean-worktree" $false ("uncommitted: " + ($dirty -join " | "))
    }
}

# 2. resolve the expected commit
$baseFull = Resolve-Commit $Base
if (-not $Base) {
    $baseFull = Resolve-Commit "HEAD"
}
if (-not $baseFull) {
    Add-Result "base-commit" $false ("cannot resolve Base '$Base'")
}
else {
    Add-Result "base-commit" $true $baseFull
}

# 3. pick the targeted test log
$resolvedTestLog = ""
if ($TestLog) {
    if (Test-Path -LiteralPath $TestLog) { $resolvedTestLog = (Resolve-Path -LiteralPath $TestLog).Path }
}
elseif (Test-Path -LiteralPath $LogDir) {
    $candidate = Get-ChildItem -LiteralPath $LogDir -Filter "test-*.log" -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending | Select-Object -First 1
    if ($candidate) { $resolvedTestLog = $candidate.FullName }
}

if (-not $resolvedTestLog) {
    Add-Result "test-log" $false ("no test-*.log under $LogDir; pass -TestLog")
}
else {
    Add-Result "test-log" $true $resolvedTestLog
}

# 4. test log commit equals the tested commit
$testCommit = ""
if ($resolvedTestLog) {
    $testCommit = Get-LogCommit $resolvedTestLog
    if (-not $testCommit) {
        Add-Result "test-log-commit" $false "first line has no 'commit=<sha>' header"
    }
    elseif (-not $baseFull) {
        Add-Result "test-log-commit" $false "no Base commit to compare against"
    }
    elseif (Test-PrefixMatch $testCommit $baseFull) {
        Add-Result "test-log-commit" $true ("{0} == {1}" -f $testCommit, $baseFull)
    }
    else {
        Add-Result "test-log-commit" $false ("log commit {0} != tested commit {1}" -f $testCommit, $baseFull)
    }
}

# 5. targeted run passed and had enough cases
$content = ""
if ($resolvedTestLog) { $content = Get-Content -LiteralPath $resolvedTestLog -Raw }
if (-not $resolvedTestLog) {
    Add-Result "test-passed" $false "no test log to inspect"
    Add-Result "test-case-count" $false "no test log to inspect"
}
else {
    $passed = $content -match "All tests passed"
    Add-Result "test-passed" $passed ($(if ($passed) { "found 'All tests passed'" } else { "no 'All tests passed' line" }))

    $m = [regex]::Match($content, "All tests passed \((\d+) assertions in (\d+) test cases\)")
    if (-not $m.Success) {
        Add-Result "test-case-count" $false "no 'All tests passed (N assertions in M test cases)' line"
    }
    else {
        $cases = [int]$m.Groups[2].Value
        Add-Result "test-case-count" ($cases -ge $ExpectCases) ("{0} cases (expected >= {1})" -f $cases, $ExpectCases)
    }
}

# 6. red proof: a log from a strict ancestor of the fix commit
$resolvedProof = ""
if ($ProofLog) {
    if (Test-Path -LiteralPath $ProofLog) { $resolvedProof = (Resolve-Path -LiteralPath $ProofLog).Path }
}
elseif ($baseFull -and (Test-Path -LiteralPath $LogDir)) {
    foreach ($file in (Get-ChildItem -LiteralPath $LogDir -Filter "*.log" -File -ErrorAction SilentlyContinue | Sort-Object LastWriteTimeUtc)) {
        if ($resolvedTestLog -and $file.FullName -eq $resolvedTestLog) { continue }
        $sha = Get-LogCommit $file.FullName
        $full = Resolve-Commit $sha
        if (-not $full) { continue }
        if ($full -eq $baseFull) { continue }
        $ancestor = Invoke-Git -ArgList @("merge-base", "--is-ancestor", $full, $baseFull)
        if ($ancestor.Code -eq 0) {
            $resolvedProof = $file.FullName
            break
        }
    }
}

if (-not $resolvedProof) {
    Add-Result "red-proof" $false "no log with an earlier commit found in $LogDir; pass -ProofLog if the red run lives elsewhere"
}
else {
    $proofSha = Get-LogCommit $resolvedProof
    Add-Result "red-proof" $true ("{0} (commit {1})" -f (Split-Path -Leaf $resolvedProof), $proofSha)
}

# ---------------------------------------------------------------------------
# report
# ---------------------------------------------------------------------------

Write-Host ""
$failed = 0
foreach ($r in $results) {
    if ($r.Ok) {
        Write-Host ("PASS {0} - {1}" -f $r.Name, $r.Detail) -ForegroundColor Green
    }
    else {
        Write-Host ("FAIL {0} - {1}" -f $r.Name, $r.Detail) -ForegroundColor Red
        $failed++
    }
}
Write-Host ""
if ($failed -eq 0) {
    Write-Host "RESULT: PASS (all $($results.Count) checks)"
    exit 0
}
Write-Host ("RESULT: FAIL ({0} of {1} checks failed)" -f $failed, $results.Count)
exit 1
