#requires -Version 5.1
<#
.SYNOPSIS
  Worker self-check for a perf/UI change: clean tree, log commit matches the
  tested commit, a real Catch2 pass summary with enough cases and assertions,
  a TEST_EXIT marker consistent with that summary, and a red-proof log from an
  ancestor commit that actually failed.

.DESCRIPTION
  Reads logs whose first line is `commit=<full-sha> built=<time>` (the format
  written by tools/ci/merge-pipeline.ps1). Logs without that header are ignored.

  -ExpectCases and -ExpectAssertions are REQUIRED, with no defaults.
  Current targeted baseline: 143 test cases and 1,957 assertions. For a full
  run, read the exact case count from the current `full-*.log` and pass it
  explicitly (the baseline is at least 142 cases).

  Anti-forgery rules:
    - the header commit is resolved with `git rev-parse` and compared as a full
      40-char SHA; no string prefix comparison, and short headers are rejected;
    - the test log must contain a command line (`> <exe> <args>`) plus at least
      one parsed Catch2 summary line (`All tests passed (N assertions in M test
      cases)`, `Passed all M test cases with N assertions` or `Passed M test
      cases with N assertions`), with N/M checked against -ExpectCases and
      -ExpectAssertions; the `test cases:` / `assertions:` table alone is not
      a summary and cannot satisfy the test-passed check;
    - all Catch2 count sources in the log (summary line, Passed/Failed line and
      the `test cases:` / `assertions:` tables) must agree; conflicting counts
      FAIL even if one source looks good;
    - `TEST_EXIT=` and `TEST_SUMMARY=` markers must be present exactly once and
      must agree with the parsed summary; TEST_EXIT is parsed as an integer, so
      a green log requires `TEST_EXIT=0` and a red log requires a non-zero value
      (a value such as `00` is zero, not non-zero);
    - the red proof must be a strict ancestor commit whose log holds a *failed*
      summary (`Failed X test cases`, `test cases: N | M passed | K failed` or
      Catch2's two-column `test cases: N | M failed`), a failing assertion, and
      an integer non-zero TEST_EXIT. Both Catch2 reporter formats are accepted:
      the console/header two-line `path(line): FAILED:` plus a
      `REQUIRE(`/`CHECK(` within the next three lines, and the compact
      single-line `path(line): failed: <expression>` (case-insensitive marker);
    - a red proof may instead declare a working-tree revert of the fix:
      `commit=<40-char fix sha> preverify=reverted(<file>[,<file>...])`. The
      commit is still resolved and must still be a strict ancestor of Base, the
      listed repo-relative paths must equal the commit's changed-file set exactly
      (`git show --name-only --first-parent --pretty=format:`), and the failed
      summary/assertion/TEST_EXIT rules above are unchanged. A header that
      carries `preverify=` in any other shape is rejected instead of falling back
      to the strict-ancestor mode.

  LIMITS: none of this proves a log was not hand-written. It only removes the
  obvious forgeries (missing summary, inconsistent counters, a green ancestor
  log posing as red proof). Merging still needs a human to confirm the logs.

  Exit code 0 when every check passes, 1 otherwise.

.EXAMPLE
  tools/ci/self-check.ps1 -Base 1741acf -ExpectCases 143 -ExpectAssertions 1957

.EXAMPLE
  tools/ci/self-check.ps1 -Base HEAD -ExpectCases 143 -ExpectAssertions 1957 `
      -TestLog _out/ci/test-20261212-120000.log -ProofLog _out/ci/red-20261212-110000.log
#>
[CmdletBinding()]
param(
    # Commit that was actually tested / fixed. Defaults to HEAD.
    [string]$Base = "",

    # REQUIRED. Minimum test case count for the targeted run.
    # Current baseline: 143 cases (for a full run, use the count from full-*.log).
    [int]$ExpectCases,

    # REQUIRED. Minimum assertion count for the targeted run.
    # Current baseline: 1,957 assertions.
    [int]$ExpectAssertions,

    # Repository to inspect. Defaults to the repo containing this script.
    [string]$RepoPath = "",

    # Directory holding step logs. Defaults to <RepoPath>/_out/ci.
    [string]$LogDir = "",

    # Explicit targeted test log. Defaults to the newest test-*.log in LogDir.
    [string]$TestLog = "",

    # Explicit red-proof log. Defaults to the first ancestor log that actually failed.
    [string]$ProofLog = "",

    # Test executable name expected in the log's `> ...` line. Defaults to any cata_test-tiles.
    [string]$TestExe = ""
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = "Stop"

if ($ExpectCases -le 0) {
    Write-Host "ERROR: -ExpectCases is required and must be > 0 (current targeted baseline: 143; full runs: use the count from full-*.log)." -ForegroundColor Red
    exit 2
}
if ($ExpectAssertions -le 0) {
    Write-Host "ERROR: -ExpectAssertions is required and must be > 0 (current targeted baseline: 1957)." -ForegroundColor Red
    exit 2
}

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

function Get-LogHeaderCommit {
    param([string]$Path)
    $first = Get-Content -LiteralPath $Path -TotalCount 1 -ErrorAction SilentlyContinue
    if (-not $first) { return "" }
    $first = $first.TrimStart([char]0xFEFF)
    $m = [regex]::Match($first, "^commit=([0-9a-fA-F]+)\b")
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

function Get-RedProofHeader {
    # Header shapes:
    #   commit=<40-char sha>
    #   commit=<40-char sha> preverify=reverted(<file>[,<file>...])
    # A header that carries `preverify=` in any other shape is an error and never
    # falls back to the strict-ancestor mode: a typo must not silently drop the
    # file-set check.
    param([string]$Path)

    $header = [pscustomobject]@{ Commit = ""; Preverify = $null; Error = "" }
    # Logs are UTF-8 without BOM (tools/ci/merge-pipeline.ps1 writes them that
    # way), so read the header as UTF-8: a non-ASCII path in preverify= must
    # decode the same way as the `git show` output it is compared with.
    $first = Get-Content -LiteralPath $Path -TotalCount 1 -Encoding UTF8 -ErrorAction SilentlyContinue
    if (-not $first) { return $header }
    $first = $first.TrimStart([char]0xFEFF).Trim()
    $commitMatch = [regex]::Match($first, "^commit=([0-9a-fA-F]+)\b")
    if (-not $commitMatch.Success) { return $header }
    $header.Commit = $commitMatch.Groups[1].Value.ToLowerInvariant()
    if ($first -notmatch "preverify=") { return $header }

    # `[^)]*` keeps paths with spaces intact; the lookahead stops the match right
    # after the closing paren so trailing header fields stay separate.
    $shaped = [regex]::Match($first, "preverify=(reverted\(([^)]*)\))(?=\s|$)")
    if (-not $shaped.Success) {
        $raw = [regex]::Match($first, "preverify=(\S*)").Groups[1].Value
        $header.Error = ("header preverify='{0}' is not the required 'preverify=reverted(<file>[,<file>...])'" -f $raw)
        return $header
    }
    $inner = $shaped.Groups[2].Value
    if (-not $inner.Trim()) {
        $header.Error = "preverify=reverted() lists no file; at least one repo-relative path is required"
        return $header
    }
    $files = New-Object System.Collections.Generic.List[string]
    foreach ($entry in ($inner -split ",")) {
        $file = $entry.Trim()
        if (-not $file) {
            $header.Error = "preverify=reverted(...) holds an empty file entry; list repo-relative paths only"
            return $header
        }
        if ($file.StartsWith("./")) { $file = $file.Substring(2) }
        $files.Add($file.Replace("\", "/")) | Out-Null
    }
    $header.Preverify = @($files)
    return $header
}

function Get-CommitChangedFiles {
    # The commit's changed-file set as git spells it: repo-relative, `/`-separated.
    # `--first-parent` is a no-op for an ordinary commit; for a merge commit it
    # diffs against the first parent instead of printing nothing at all.
    # `core.quotepath=false` keeps non-ASCII paths literal instead of C-escaped,
    # and decoding git's stdout as UTF-8 keeps them identical to the log header
    # instead of mojibake from the console code page (GBK/936 on this host).
    param([string]$Commit)

    $previousEncoding = $null
    try {
        $previousEncoding = [Console]::OutputEncoding
        [Console]::OutputEncoding = [System.Text.Encoding]::UTF8
    }
    catch {
        $previousEncoding = $null
    }
    try {
        $res = Invoke-Git -ArgList @("-c", "core.quotepath=false", "show", "--name-only", "--first-parent", "--pretty=format:", $Commit)
    }
    finally {
        if ($null -ne $previousEncoding) { [Console]::OutputEncoding = $previousEncoding }
    }
    if ($res.Code -ne 0) {
        return [pscustomobject]@{ Ok = $false; Files = @() }
    }
    $files = @($res.Output -split "`n" | ForEach-Object { $_.Trim() } | Where-Object { $_ })
    return [pscustomobject]@{ Ok = $true; Files = $files }
}

function Get-LogMarker {
    param([string]$Path, [string]$Name)
    if (-not $Path -or -not (Test-Path -LiteralPath $Path)) { return @() }
    $pattern = "(?m)^" + [regex]::Escape($Name) + "=(-?[0-9A-Za-z_.-]+)\s*$"
    return @([regex]::Matches((Get-Content -LiteralPath $Path -Raw), $pattern) | ForEach-Object { $_.Groups[1].Value })
}

function ConvertTo-CatchCount {
    param([string]$Text)
    $clean = $Text -replace ',', ''
    $value = 0
    if ([int]::TryParse($clean, [ref]$value)) { return $value }
    return -1
}

function Get-CatchSummary {
    # Parse every count source Catch2 may print and require them to agree.
    # A hand-edited log that mixes e.g. 143 cases in one line with 120 in the
    # table is rejected instead of silently trusting the first match.
    param([string]$Content)

    $empty = [pscustomobject]@{
        Kind = "none"; Cases = 0; Assertions = 0; Evidence = ""
        Consistent = $true; ConsistencyDetail = "no summary"; HasSummaryLine = $false; Sources = @()
    }
    if (-not $Content) { return $empty }

    $sources = New-Object System.Collections.Generic.List[object]

    foreach ($m in [regex]::Matches($Content, "All tests passed \((\d[\d,]*)\s+assertions?\s+in\s+(\d[\d,]*)\s+test cases?\)")) {
        $sources.Add([pscustomobject]@{
                Kind = "pass"; Cases = (ConvertTo-CatchCount $m.Groups[2].Value)
                Assertions = (ConvertTo-CatchCount $m.Groups[1].Value); AssertionsKnown = $true; CasesKnown = $true; SummaryLine = $true; Evidence = $m.Value
            }) | Out-Null
    }
    foreach ($m in [regex]::Matches($Content, "Passed all (\d[\d,]*)\s+test cases?\s+with\s+(\d[\d,]*)\s+assertions?")) {
        $sources.Add([pscustomobject]@{
                Kind = "pass"; Cases = (ConvertTo-CatchCount $m.Groups[1].Value)
                Assertions = (ConvertTo-CatchCount $m.Groups[2].Value); AssertionsKnown = $true; CasesKnown = $true; SummaryLine = $true; Evidence = $m.Value
            }) | Out-Null
    }
    foreach ($m in [regex]::Matches($Content, "Passed (\d[\d,]*)\s+test cases?\s+with\s+(\d[\d,]*)\s+assertions?")) {
        $sources.Add([pscustomobject]@{
                Kind = "pass"; Cases = (ConvertTo-CatchCount $m.Groups[1].Value)
                Assertions = (ConvertTo-CatchCount $m.Groups[2].Value); AssertionsKnown = $true; CasesKnown = $true; SummaryLine = $true; Evidence = $m.Value
            }) | Out-Null
    }
    foreach ($m in [regex]::Matches($Content, "Failed (\d[\d,]*)\s+test cases?\s+with\s+(\d[\d,]*)\s+assertions?")) {
        $sources.Add([pscustomobject]@{
                Kind = "fail"; Cases = (ConvertTo-CatchCount $m.Groups[1].Value)
                Assertions = (ConvertTo-CatchCount $m.Groups[2].Value); AssertionsKnown = $true; CasesKnown = $true; SummaryLine = $true; Evidence = $m.Value
            }) | Out-Null
    }
    foreach ($m in [regex]::Matches($Content, "Failed (\d[\d,]*)\s+test cases?,\s+failed\s+(\d[\d,]*)\s+assertions?")) {
        $sources.Add([pscustomobject]@{
                Kind = "fail"; Cases = (ConvertTo-CatchCount $m.Groups[1].Value)
                Assertions = (ConvertTo-CatchCount $m.Groups[2].Value); AssertionsKnown = $true; CasesKnown = $true; SummaryLine = $true; Evidence = $m.Value
            }) | Out-Null
    }
    foreach ($m in [regex]::Matches($Content, "(?m)^test cases:\s*([\d,]+)\s*\|\s*([\d,]+)\s+passed\s*\|\s*([\d,]+)\s+failed")) {
        $total = ConvertTo-CatchCount $m.Groups[1].Value
        $failed = ConvertTo-CatchCount $m.Groups[3].Value
        $sources.Add([pscustomobject]@{
                Kind = $(if ($failed -gt 0) { "fail" } else { "pass" })
                Cases = $(if ($failed -gt 0) { $failed } else { $total })
                Assertions = 0; AssertionsKnown = $false; CasesKnown = $true; SummaryLine = $false; Evidence = $m.Value
            }) | Out-Null
    }
    # Catch2 drops the "passed" column when nothing passed: `test cases: N | M failed`.
    foreach ($m in [regex]::Matches($Content, "(?m)^test cases:\s*([\d,]+)\s*\|\s*([\d,]+)\s+failed\s*$")) {
        $failed = ConvertTo-CatchCount $m.Groups[2].Value
        $sources.Add([pscustomobject]@{
                Kind = $(if ($failed -gt 0) { "fail" } else { "pass" })
                Cases = $(if ($failed -gt 0) { $failed } else { (ConvertTo-CatchCount $m.Groups[1].Value) })
                Assertions = 0; AssertionsKnown = $false; CasesKnown = $true; SummaryLine = $false; Evidence = $m.Value
            }) | Out-Null
    }
    foreach ($m in [regex]::Matches($Content, "(?m)^assertions:\s*([\d,]+)\s*\|\s*([\d,]+)\s+passed\s*\|\s*([\d,]+)\s+failed")) {
        $total = ConvertTo-CatchCount $m.Groups[1].Value
        $failed = ConvertTo-CatchCount $m.Groups[3].Value
        $sources.Add([pscustomobject]@{
                Kind = $(if ($failed -gt 0) { "fail" } else { "pass" })
                Cases = 0; Assertions = $(if ($failed -gt 0) { $failed } else { $total })
                AssertionsKnown = $true; CasesKnown = $false; SummaryLine = $false; Evidence = $m.Value
            }) | Out-Null
    }
    # Same two-column form for the assertion table.
    foreach ($m in [regex]::Matches($Content, "(?m)^assertions:\s*([\d,]+)\s*\|\s*([\d,]+)\s+failed\s*$")) {
        $failed = ConvertTo-CatchCount $m.Groups[2].Value
        $sources.Add([pscustomobject]@{
                Kind = $(if ($failed -gt 0) { "fail" } else { "pass" })
                Cases = 0; Assertions = $(if ($failed -gt 0) { $failed } else { (ConvertTo-CatchCount $m.Groups[1].Value) })
                AssertionsKnown = $true; CasesKnown = $false; SummaryLine = $false; Evidence = $m.Value
            }) | Out-Null
    }

    if ($sources.Count -eq 0) { return $empty }
    $hasSummaryLine = @($sources | Where-Object { $_.SummaryLine }).Count -gt 0

    $failSources = @($sources | Where-Object { $_.Kind -eq "fail" })
    if ($failSources.Count -gt 0) {
        $kind = "fail"
        $primary = @($failSources | Where-Object { $_.CasesKnown })[0]
        if (-not $primary) { $primary = $failSources[0] }
        $cases = $primary.Cases
        $assertions = 0
        $knownAssertions = @($failSources | Where-Object { $_.AssertionsKnown })
        if ($knownAssertions.Count -gt 0) { $assertions = $knownAssertions[0].Assertions }
        $mismatch = @()
        foreach ($source in $failSources) {
            if ($source.CasesKnown -and $source.Cases -ne $cases) { $mismatch += ("cases {0} vs {1} ('{2}')" -f $source.Cases, $cases, $source.Evidence) }
            if ($source.AssertionsKnown -and $assertions -ge 0 -and $source.Assertions -ne $assertions) {
                $mismatch += ("assertions {0} vs {1} ('{2}')" -f $source.Assertions, $assertions, $source.Evidence)
            }
        }
    }
    else {
        $kind = "pass"
        $primary = @($sources | Where-Object { $_.AssertionsKnown -and $_.CasesKnown })[0]
        if ($primary) {
            $cases = $primary.Cases
            $assertions = $primary.Assertions
            $mismatch = @()
            foreach ($source in $sources) {
                if ($source.CasesKnown -and $source.Cases -ne $cases) { $mismatch += ("cases {0} vs {1} ('{2}')" -f $source.Cases, $cases, $source.Evidence) }
                if ($source.AssertionsKnown -and $source.Assertions -ne $assertions) {
                    $mismatch += ("assertions {0} vs {1} ('{2}')" -f $source.Assertions, $assertions, $source.Evidence)
                }
            }
        }
        else {
            # No source carries both numbers (typically only the counts table):
            # take each number from its own source, there is nothing to compare.
            $casesSource = @($sources | Where-Object { $_.CasesKnown })[0]
            $assertionsSource = @($sources | Where-Object { $_.AssertionsKnown })[0]
            $primary = if ($casesSource) { $casesSource } else { $sources[0] }
            $cases = if ($casesSource) { $casesSource.Cases } else { 0 }
            $assertions = if ($assertionsSource) { $assertionsSource.Assertions } else { 0 }
            $mismatch = @()
        }
    }

    if ($mismatch.Count -gt 0) {
        return [pscustomobject]@{
            Kind = "inconsistent"; Cases = $cases; Assertions = $assertions
            Evidence = ("conflicting Catch2 counts: " + ($mismatch -join "; "))
            Consistent = $false; ConsistencyDetail = ($mismatch -join "; "); HasSummaryLine = $hasSummaryLine
            Sources = $sources.ToArray()
        }
    }
    return [pscustomobject]@{
        Kind = $kind; Cases = $cases; Assertions = $assertions; Evidence = $primary.Evidence
        Consistent = $true; ConsistencyDetail = ("{0} source(s) agree" -f $sources.Count); HasSummaryLine = $hasSummaryLine
        Sources = $sources.ToArray()
    }
}

function Test-LogInvocation {
    param([string]$Path)
    $text = Get-Content -LiteralPath $Path -Raw
    $needle = if ($TestExe) { [regex]::Escape((Split-Path -Leaf $TestExe)) } else { "cata_test-tiles(\.exe)?" }
    return [bool]([regex]::IsMatch($text, "(?m)^>\s+.*" + $needle + "\b"))
}

function Get-LogRngSeed {
    # The seed must appear on the `> <exe> <args>` invocation line. Scanning the
    # whole log would accept a seed echoed in output, not in the command.
    param([string]$Path)

    $needle = if ($TestExe) { [regex]::Escape((Split-Path -Leaf $TestExe)) } else { "cata_test-tiles(\.exe)?" }
    $lines = @([regex]::Matches((Get-Content -LiteralPath $Path -Raw), "(?m)^>\s+.*" + $needle + "\b.*$") |
        ForEach-Object { $_.Value })
    if ($lines.Count -eq 0) {
        return [pscustomobject]@{ Ok = $false; Value = ""; Detail = "no '> <exe> <args>' invocation line to read a seed from" }
    }

    $values = @()
    foreach ($line in $lines) {
        foreach ($m in [regex]::Matches($line, '--rng-seed(?:=|\s+)([^\s"]+)')) {
            $values += $m.Groups[1].Value
        }
    }
    # Keep this script ASCII-only: the \u escapes decode to the Chinese hint under PS 5.1.
    $hint = [regex]::Unescape('\u56FA\u5B9A seed\uFF0C\u624D\u80FD\u590D\u73B0')
    if ($values.Count -eq 0) {
        return [pscustomobject]@{ Ok = $false; Value = ""; Detail = "the invocation has no --rng-seed; fix the seed so runs are reproducible ($hint), e.g. --rng-seed 1234567" }
    }
    if ($values.Count -gt 1) {
        return [pscustomobject]@{ Ok = $false; Value = ($values -join ","); Detail = ("the invocation has {0} --rng-seed values: {1}" -f $values.Count, ($values -join ", ")) }
    }
    $seed = 0L
    if (-not [long]::TryParse($values[0], [ref]$seed)) {
        return [pscustomobject]@{ Ok = $false; Value = $values[0]; Detail = ("--rng-seed '{0}' is not an integer; pass a fixed non-zero seed" -f $values[0]) }
    }
    if ($seed -eq 0) {
        return [pscustomobject]@{ Ok = $false; Value = "0"; Detail = "--rng-seed 0 is ignored by tests/test_main.cpp, so the game RNG is never seeded; fix the seed so runs are reproducible ($hint), e.g. --rng-seed 1234567" }
    }
    return [pscustomobject]@{ Ok = $true; Value = $values[0]; Detail = ("--rng-seed {0}" -f $values[0]) }
}

function Test-FailingAssertion {
    # Catch2 prints failed assertions in two reporter formats, and both must count
    # as a real failing assertion:
    #   - console/header, two-line form:
    #       tests/aim_snapshot_test.cpp(3985): FAILED:
    #         CHECK( shown.ends_with( suffix ) )
    #     Accept it only when a REQUIRE/CHECK macro follows on the same line or one
    #     of the next three lines.
    #   - compact, single-line form (merge-pipeline's --reporter compact):
    #       tests/aim_snapshot_test.cpp(6099): failed: has_lighter for: false
    #     The lowercase `failed:` marker and the expression live on one line, so
    #     the expression after the marker is the assertion. Require the
    #     `path(line): failed:` shape so a `Failed N test cases` summary line
    #     cannot pose as an assertion.
    param([string]$Path)

    $lines = @(Get-Content -LiteralPath $Path -ErrorAction SilentlyContinue | ForEach-Object { [string]$_ })
    if ($lines.Count -eq 0) { return $false }

    $assertPattern = '^\s*(REQUIRE|CHECK)\w*\s*\('
    # Case-insensitive `failed:` marker, but the (line): prefix keeps it distinct
    # from the `Failed N test cases, failed M assertions.` summary.
    $compactPattern = '(?i)\(\d+\):\s+failed:\s*(\S.*)$'
    for ($i = 0; $i -lt $lines.Count; $i++) {
        $line = $lines[$i]

        # Compact single-line reporter: the evaluated expression follows `failed:`.
        if ([regex]::IsMatch($line, $compactPattern)) { return $true }

        # Case-sensitive: "Failed 1 test case ..." is a summary, not a marker.
        if ($line -cnotmatch 'FAILED') { continue }
        $marker = $null
        if ($line -cmatch 'FAILED:') { $marker = 'FAILED:' }
        elseif ($line -cmatch '(^|\s)FAILED\b') { $marker = 'FAILED' }
        if (-not $marker) { continue }

        $index = $line.IndexOf($marker, [System.StringComparison]::Ordinal)
        $rest = $line.Substring($index + $marker.Length)
        if ($rest -match $assertPattern) { return $true }

        $last = [Math]::Min($i + 3, $lines.Count - 1)
        for ($j = $i + 1; $j -le $last; $j++) {
            if ($lines[$j] -match $assertPattern) { return $true }
        }
    }
    return $false
}

function Get-ExitConsistency {
    param([string]$Path, [string]$Kind)

    $exits = @(Get-LogMarker -Path $Path -Name "TEST_EXIT")
    $summaries = @(Get-LogMarker -Path $Path -Name "TEST_SUMMARY")
    if ($exits.Count -ne 1) {
        return [pscustomobject]@{ Ok = $false; Detail = ("expected exactly one TEST_EXIT line, found {0}" -f $exits.Count) }
    }
    $code = 0
    if (-not [int]::TryParse($exits[0], [ref]$code)) {
        return [pscustomobject]@{ Ok = $false; Detail = ("TEST_EXIT is not an integer: {0}" -f $exits[0]) }
    }
    if ($summaries.Count -ne 1) {
        return [pscustomobject]@{ Ok = $false; Detail = ("expected exactly one TEST_SUMMARY line, found {0}" -f $summaries.Count) }
    }
    if ($summaries[0] -ne $Kind) {
        return [pscustomobject]@{ Ok = $false; Detail = ("TEST_SUMMARY={0} but the log summary is '{1}'" -f $summaries[0], $Kind) }
    }
    if ($code -eq 0) {
        if ($Kind -eq "pass") { return [pscustomobject]@{ Ok = $true; Detail = "exit 0 + pass summary" } }
        return [pscustomobject]@{ Ok = $false; Detail = ("exit 0 but summary is '{0}'" -f $Kind) }
    }
    if ($Kind -eq "fail") { return [pscustomobject]@{ Ok = $true; Detail = ("exit {0} + fail summary" -f $code) } }
    $accepted = [bool](Get-LogMarker -Path $Path -Name "accepted_nonzero_exit")
    $hint = if ($accepted) { "; accepted_nonzero_exit is advisory only" } else { "" }
    return [pscustomobject]@{ Ok = $false; Detail = ("exit {0} but pass summary; a green log requires TEST_EXIT=0{1}" -f $code, $hint) }
}

function Test-RedProofLog {
    # Two accepted shapes:
    #   old: `commit=<sha>` and the log shows a failure on a strict ancestor;
    #   new: `commit=<sha> preverify=reverted(<files>)`, where the commit is the
    #        fix commit (still a strict ancestor of Base) and its changed-file set
    #        equals the declared list exactly.
    param([string]$Path, [string]$BaseFull)

    $header = Get-RedProofHeader $Path
    if ($header.Error) {
        return [pscustomobject]@{ Ok = $false; Detail = $header.Error }
    }
    $sha = $header.Commit
    if ($sha.Length -ne 40) {
        return [pscustomobject]@{ Ok = $false; Detail = ("header commit '{0}' is not a full 40-char SHA" -f $sha) }
    }
    $full = Resolve-Commit $sha
    if (-not $full) {
        return [pscustomobject]@{ Ok = $false; Detail = ("header commit {0} does not resolve to a commit in this repo" -f $sha) }
    }
    if (-not $BaseFull) {
        return [pscustomobject]@{ Ok = $false; Detail = "no Base commit to compare against" }
    }
    if ($full -eq $BaseFull) {
        return [pscustomobject]@{ Ok = $false; Detail = ("commit {0} equals Base; a red proof must be a strict ancestor" -f $full) }
    }
    $ancestor = Invoke-Git -ArgList @("merge-base", "--is-ancestor", $full, $BaseFull)
    if ($ancestor.Code -ne 0) {
        return [pscustomobject]@{ Ok = $false; Detail = ("commit {0} is not an ancestor of Base {1}" -f $full, $BaseFull) }
    }

    $preverify = $header.Preverify
    if ($null -ne $preverify) {
        $changed = Get-CommitChangedFiles $full
        if (-not $changed.Ok) {
            return [pscustomobject]@{ Ok = $false; Detail = ("cannot read the changed files of commit {0} with git show" -f $full) }
        }
        if ($changed.Files.Count -eq 0) {
            return [pscustomobject]@{ Ok = $false; Detail = ("commit {0} changes no file, so preverify=reverted(...) cannot match it" -f $full) }
        }
        $duplicates = @($preverify | Group-Object | Where-Object { $_.Count -gt 1 } | ForEach-Object { $_.Name })
        if ($duplicates.Count -gt 0) {
            return [pscustomobject]@{ Ok = $false; Detail = ("preverify lists '{0}' more than once; every file must appear exactly once" -f ($duplicates -join "', '")) }
        }
        $notChanged = @($preverify | Where-Object { $changed.Files -notcontains $_ })
        if ($notChanged.Count -gt 0) {
            return [pscustomobject]@{ Ok = $false; Detail = ("preverify lists '{0}' but commit {1} does not change that file (changed: {2})" -f ($notChanged -join "', '"), $full, ($changed.Files -join ", ")) }
        }
        $notListed = @($changed.Files | Where-Object { $preverify -notcontains $_ })
        if ($notListed.Count -gt 0) {
            return [pscustomobject]@{ Ok = $false; Detail = ("commit {0} changes '{1}' but preverify does not list it (listed: {2})" -f $full, ($notListed -join "', '"), ($preverify -join ", ")) }
        }
    }

    $text = Get-Content -LiteralPath $Path -Raw
    $summary = Get-CatchSummary $text
    if ($summary.Kind -ne "fail") {
        return [pscustomobject]@{ Ok = $false; Detail = ("ancestor commit but the summary is '{0}', not a failure" -f $(if ($summary.Kind -eq "none") { "none" } else { $summary.Evidence })) }
    }
    if (-not (Test-FailingAssertion $Path)) {
        return [pscustomobject]@{ Ok = $false; Detail = "failed summary but no failing assertion line (neither 'path(line): FAILED:' plus REQUIRE/CHECK, nor compact 'path(line): failed: <expression>')" }
    }
    $exits = @(Get-LogMarker -Path $Path -Name "TEST_EXIT")
    if ($exits.Count -ne 1) {
        return [pscustomobject]@{ Ok = $false; Detail = ("expected exactly one TEST_EXIT line, found {0}" -f $exits.Count) }
    }
    $exitCode = 0
    if (-not [int]::TryParse($exits[0], [ref]$exitCode)) {
        return [pscustomobject]@{ Ok = $false; Detail = ("TEST_EXIT is not an integer: {0}" -f $exits[0]) }
    }
    if ($exitCode -eq 0) {
        return [pscustomobject]@{ Ok = $false; Detail = ("failed summary but TEST_EXIT parses to 0 (raw '{0}')" -f $exits[0]) }
    }
    # TEST_SUMMARY is written by merge-pipeline.ps1; a hand-run red proof may not
    # carry it, so only reject it when present and wrong.
    $summaries = @(Get-LogMarker -Path $Path -Name "TEST_SUMMARY")
    if ($summaries.Count -gt 1 -or ($summaries.Count -eq 1 -and $summaries[0] -ne "fail")) {
        return [pscustomobject]@{ Ok = $false; Detail = "TEST_SUMMARY is present but not exactly one 'fail' marker" }
    }
    $mode = ""
    if ($null -ne $preverify) {
        $mode = ("; preverify=reverted({0} files) matches commit {1}" -f $preverify.Count, $full)
    }
    return [pscustomobject]@{
        Ok = $true
        Detail = ("{0} (commit {1}{2}; {3}; TEST_EXIT={4})" -f (Split-Path -Leaf $Path), $sha, $mode, $summary.Evidence, $exits[0])
    }
}

Write-Host ("self-check: repo={0} logdir={1}" -f $RepoPath, $LogDir)
Write-Host "NOTE: this self-check only rules out simple log forgeries; it cannot prove a log was not hand-written."
Write-Host "      The merge gate still needs a human to confirm the logs."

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

# 2. resolve the expected commit (full SHA via git)
$baseFull = Resolve-Commit $(if ($Base) { $Base } else { "HEAD" })
if (-not $baseFull) {
    Add-Result "base-commit" $false ("cannot resolve Base '{0}' with git rev-parse" -f $Base)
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
    $candidates = @(Get-ChildItem -LiteralPath $LogDir -Filter "test-*.log" -File -ErrorAction SilentlyContinue |
        Sort-Object LastWriteTimeUtc -Descending)
    # Prefer a log produced for the commit under test; fall back to the newest one.
    $matching = @($candidates | Where-Object {
            $c = Get-LogHeaderCommit $_.FullName
            $c.Length -eq 40 -and $baseFull -and ((Resolve-Commit $c) -eq $baseFull)
        })
    $picked = if ($matching.Count -gt 0) { $matching[0] } elseif ($candidates.Count -gt 0) { $candidates[0] } else { $null }
    if ($picked) { $resolvedTestLog = $picked.FullName }
}

if (-not $resolvedTestLog) {
    Add-Result "test-log" $false ("no test-*.log under $LogDir; pass -TestLog")
}
else {
    Add-Result "test-log" $true $resolvedTestLog
}

# 4. test log commit is the tested commit (full SHA, resolved by git)
$testCommit = ""
if ($resolvedTestLog) {
    $testCommit = Get-LogHeaderCommit $resolvedTestLog
    if (-not $testCommit) {
        Add-Result "test-log-commit" $false "first line has no 'commit=<sha>' header"
    }
    elseif ($testCommit.Length -ne 40) {
        Add-Result "test-log-commit" $false ("header commit '{0}' is not a full 40-char SHA; pipeline logs always write the full SHA" -f $testCommit)
    }
    else {
        $testCommitFull = Resolve-Commit $testCommit
        if (-not $testCommitFull) {
            Add-Result "test-log-commit" $false ("header commit {0} does not resolve to a commit in this repo" -f $testCommit)
        }
        elseif (-not $baseFull) {
            Add-Result "test-log-commit" $false "no Base commit to compare against"
        }
        elseif ($testCommitFull -eq $baseFull) {
            Add-Result "test-log-commit" $true ("{0} == {1}" -f $testCommitFull, $baseFull)
        }
        else {
            Add-Result "test-log-commit" $false ("log commit {0} != tested commit {1}" -f $testCommitFull, $baseFull)
        }
    }
}

# 5. the log records a real test invocation
if (-not $resolvedTestLog) {
    Add-Result "test-log-command" $false "no test log to inspect"
}
elseif (Test-LogInvocation $resolvedTestLog) {
    Add-Result "test-log-command" $true "log holds a '> ...cata_test-tiles...' invocation"
}
else {
    Add-Result "test-log-command" $false "log holds no '> <exe> <args>' line; a summary alone is not evidence of a run"
}

# 6. parsed Catch2 summary: passed and had enough cases/assertions
$content = ""
if ($resolvedTestLog) { $content = Get-Content -LiteralPath $resolvedTestLog -Raw }
$summary = Get-CatchSummary $content

if (-not $resolvedTestLog) {
    Add-Result "test-passed" $false "no test log to inspect"
    Add-Result "test-counts" $false "no test log to inspect"
    Add-Result "test-case-count" $false "no test log to inspect"
    Add-Result "test-assertions" $false "no test log to inspect"
    Add-Result "test-exit" $false "no test log to inspect"
    Add-Result "test-rng-seed" $false "no test log to inspect"
}
else {
    if ($summary.Kind -eq "pass") {
        if ($summary.HasSummaryLine) {
            Add-Result "test-passed" $true ("parsed pass summary: {0}" -f $summary.Evidence)
        }
        else {
            Add-Result "test-passed" $false "counts table without a Catch2 summary line ('All tests passed (...)', 'Passed all ... test cases with ... assertions' or 'Passed N test cases with M assertions'); a summary line is required so a hand-typed table cannot pass"
        }
    }
    elseif ($summary.Kind -eq "fail") {
        Add-Result "test-passed" $false ("passed suite required, but the log reports a failure: {0}" -f $summary.Evidence)
    }
    elseif ($summary.Kind -eq "inconsistent") {
        Add-Result "test-passed" $false ("Catch2 count sources disagree: {0}" -f $summary.ConsistencyDetail)
    }
    else {
        Add-Result "test-passed" $false "no Catch2 summary (neither 'All tests passed (...)' nor 'Passed N test cases with M assertions')"
    }

    Add-Result "test-counts" ([bool]$summary.Consistent -and $summary.Kind -ne "inconsistent" -and $summary.Kind -ne "none") $summary.ConsistencyDetail

    if ($summary.Kind -eq "none" -or $summary.Kind -eq "inconsistent") {
        Add-Result "test-case-count" $false "no consistent Catch2 summary to read a case count from"
        Add-Result "test-assertions" $false "no consistent Catch2 summary to read an assertion count from"
    }
    else {
        Add-Result "test-case-count" ($summary.Cases -ge $ExpectCases) ("{0} cases (expected >= {1})" -f $summary.Cases, $ExpectCases)
        if ($summary.Assertions -le 0) {
            Add-Result "test-assertions" $false ("{0} assertions; a passing run must report at least one" -f $summary.Assertions)
        }
        elseif ($summary.Assertions -lt $ExpectAssertions) {
            Add-Result "test-assertions" $false ("{0} assertions (expected >= {1})" -f $summary.Assertions, $ExpectAssertions)
        }
        else {
            Add-Result "test-assertions" $true ("{0} assertions" -f $summary.Assertions)
        }
    }

    $exitCheck = Get-ExitConsistency -Path $resolvedTestLog -Kind $summary.Kind
    Add-Result "test-exit" $exitCheck.Ok $exitCheck.Detail

    # 7. the invocation pins a non-zero RNG seed, so a rerun reproduces the result
    $seedCheck = Get-LogRngSeed -Path $resolvedTestLog
    Add-Result "test-rng-seed" $seedCheck.Ok $seedCheck.Detail
}

# 8. red proof: a strict ancestor log that actually failed
$resolvedProof = ""
$proofRejected = @()
if ($ProofLog) {
    if (Test-Path -LiteralPath $ProofLog) {
        $resolvedProof = (Resolve-Path -LiteralPath $ProofLog).Path
        $explicit = Test-RedProofLog -Path $resolvedProof -BaseFull $baseFull
        if (-not $explicit.Ok) {
            Add-Result "red-proof" $false ("{0}: {1}" -f (Split-Path -Leaf $resolvedProof), $explicit.Detail)
            $resolvedProof = ""
        }
        else {
            Add-Result "red-proof" $true $explicit.Detail
        }
    }
    else {
        Add-Result "red-proof" $false ("proof log not found: {0}" -f $ProofLog)
    }
}
elseif ($baseFull -and (Test-Path -LiteralPath $LogDir)) {
    foreach ($file in (Get-ChildItem -LiteralPath $LogDir -Filter "*.log" -File -ErrorAction SilentlyContinue | Sort-Object LastWriteTimeUtc)) {
        if ($resolvedTestLog -and $file.FullName -eq $resolvedTestLog) { continue }
        $check = Test-RedProofLog -Path $file.FullName -BaseFull $baseFull
        if ($check.Ok) {
            $resolvedProof = $file.FullName
            Add-Result "red-proof" $true $check.Detail
            break
        }
        if ($check.Detail -notmatch "not an ancestor|does not resolve|equals Base|not a full 40-char") {
            $proofRejected += ("{0}: {1}" -f $file.Name, $check.Detail)
        }
    }
    if (-not $resolvedProof) {
        $detail = "no ancestor log with a failed suite, failing assertion and non-zero TEST_EXIT; pass -ProofLog if the red run lives elsewhere"
        if ($proofRejected.Count -gt 0) { $detail += " (rejected: " + ($proofRejected -join "; ") + ")" }
        Add-Result "red-proof" $false $detail
    }
}
else {
    Add-Result "red-proof" $false "no LogDir to search; pass -ProofLog or -LogDir"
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
