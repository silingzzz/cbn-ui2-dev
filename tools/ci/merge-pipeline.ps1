#requires -Version 5.1
<#
.SYNOPSIS
  Merge a feature branch into the main worktree, build the test target, run the
  targeted test set, and optionally push the result. Every step stops on the
  first failure and prints why it stopped and what to do next.

.DESCRIPTION
  Run from any worktree. The main worktree is auto-detected with
  `git worktree list` (override with -MainRepo or $env:CBN_MAIN_REPO).

  Logs: <LogRoot>/<step>-<timestamp>.log, first line `commit=<HEAD> built=<time>`.
  LogRoot defaults to <script repo>/_out/ci.

  -DryRun performs the read-only preconditions, then prints every merge, build,
  test and push command without executing any of them. A missing build dir or
  test executable is reported as a warning instead of stopping the preview.
  The preflight still STOPS in dry-run when cata_test-tiles/cataclysm-bn-tiles
  is running or its .exe cannot be opened exclusively (a real run would hit
  LNK1104).

  The test log ends with `TEST_EXIT=<code>` and `TEST_SUMMARY=pass|fail` so
  tools/ci/self-check.ps1 can cross-check the exit code against the Catch2
  summary. A green log requires an integer `TEST_EXIT=0`; a non-zero host exit
  after a passing suite is a STOP (rerun until the host exits cleanly).

  Every test run is invoked with `--rng-seed <RngSeed>` (default 1234567) so a
  rerun reproduces the same assertions. tests/test_main.cpp applies the seed
  only when it is non-zero, so `--rng-seed 0` is rejected here and by
  self-check. Override the default with -RngSeed.

  After merge + build + tests, the pipeline runs tools/ci/self-check.ps1 with
  the same -Base/-ExpectCases/-ExpectAssertions. A non-zero self-check exits the
  pipeline non-zero and no push is attempted or suggested. Pass -ProofLog to
  forward a real ancestor red log; without it self-check normally FAILS
  red-proof and the NEXT line explains what to pass.

  -ExpectCases and -ExpectAssertions are REQUIRED, with no defaults.
  Current targeted baseline: 143 test cases and 1,957 assertions. For a full
  run, read the exact case count from the current `full-*.log` and pass it
  explicitly (the baseline is at least 142 cases).

.EXAMPLE
  tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -SkipFull `
      -ExpectCases 143 -ExpectAssertions 1957

.EXAMPLE
  tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -Push `
      -ExpectCases 143 -ExpectAssertions 1957

.EXAMPLE
  # Check preconditions and print the merge/build/test/push commands without
  # running merge, build, tests or push.
  tools/ci/merge-pipeline.ps1 -Branch feat/x -Message test -SkipFull -DryRun `
      -ExpectCases 143 -ExpectAssertions 1957
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$Branch,

    [Parameter(Mandatory = $true)]
    [string]$Message,

    # Build only cata_test-tiles (skip the game app target).
    [switch]$SkipFull,

    # Push the main worktree branch after a successful merge + test run.
    [switch]$Push,

    # Check preconditions and print the commands; run no merge, build, tests or push.
    [switch]$DryRun,

    # Allow the main worktree HEAD to differ from origin/<branch>.
    [switch]$AllowDiverged,

    # Main worktree path. Defaults to the first `git worktree list` entry.
    [string]$MainRepo = "",

    # CMake build directory. Defaults to <MainRepo>/out/build/windows-tiles-sounds-x64-msvc.
    [string]$BuildDir = "",

    [string]$Config = "Release",

    # Catch2 RNG seed for every test run. Fixed so a rerun reproduces the same
    # assertions. Must be non-zero: tests/test_main.cpp skips --rng-seed 0.
    [uint32]$RngSeed = 1234567,

    # Test executable. Defaults to <BuildDir>/tests/<Config>/cata_test-tiles.exe.
    [string]$TestExe = "",

    # REQUIRED. Minimum number of test cases expected from the targeted run.
    # Current baseline: 143 cases (for a full run, use the count from full-*.log).
    [int]$ExpectCases,

    # REQUIRED. Minimum number of assertions expected from the targeted run.
    # Current baseline: 1,957 assertions.
    [int]$ExpectAssertions,

    # Directory for step logs. Defaults to <script repo>/_out/ci.
    [string]$LogRoot = "",

    # Red-proof log (a failed run on an ancestor commit) forwarded to
    # self-check.ps1. When omitted self-check searches LogRoot and normally
    # FAILS red-proof; pass the log to make the gate pass.
    [string]$ProofLog = "",

    [string[]]$Filters = @("[aim]", "[snapshot]", "[ui]", "[pickup]", "[character]")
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
if ($RngSeed -eq 0) {
    Write-Host "ERROR: -RngSeed must be non-zero: tests/test_main.cpp only applies the seed when it is non-zero, so --rng-seed 0 leaves the game RNG unseeded and runs are not reproducible." -ForegroundColor Red
    exit 2
}

# ---------------------------------------------------------------------------
# helpers
# ---------------------------------------------------------------------------

$script:StopReason = ""

function Get-UtcStamp {
    return (Get-Date).ToUniversalTime().ToString("yyyyMMdd-HHmmss")
}

function Add-LogText {
    param([string]$Path, [string]$Text)
    [System.IO.File]::AppendAllText($Path, $Text + "`r`n", (New-Object System.Text.UTF8Encoding($false)))
}

function Add-LogBytes {
    param([string]$Path, [string]$Source)
    if (-not (Test-Path -LiteralPath $Source)) { return }
    $bytes = [System.IO.File]::ReadAllBytes($Source)
    if ($bytes.Length -eq 0) { return }
    $stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Append, [System.IO.FileAccess]::Write, [System.IO.FileShare]::ReadWrite)
    try {
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.WriteByte(10)
    }
    finally {
        $stream.Dispose()
    }
}

function New-StepLog {
    param([string]$Step, [string]$Commit)

    if (-not (Test-Path -LiteralPath $LogRoot)) {
        New-Item -ItemType Directory -Force -Path $LogRoot | Out-Null
    }
    $path = Join-Path $LogRoot ("{0}-{1}.log" -f $Step, (Get-UtcStamp))
    $header = "commit={0} built={1}" -f $Commit, (Get-Date).ToUniversalTime().ToString("o")
    [System.IO.File]::WriteAllText($path, $header + "`r`n", (New-Object System.Text.UTF8Encoding($false)))
    Write-Host ("  log: {0}" -f $path)
    return $path
}

function Invoke-Git {
    param([string]$Repo, [string[]]$ArgList)
    # Expected failures (missing refs) print to stderr; do not let EAP=Stop turn
    # that into a terminating NativeCommandError.
    $previous = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try {
        $output = & git -C $Repo @ArgList 2>&1
    }
    finally {
        $ErrorActionPreference = $previous
    }
    return [pscustomobject]@{
        Code   = $LASTEXITCODE
        Output = (($output | ForEach-Object { "$_" }) -join "`n")
    }
}

function Invoke-NativeLogged {
    param(
        [string]$Exe,
        [string[]]$ArgList,
        [string]$WorkingDir,
        [string]$LogPath
    )

    $argText = ($ArgList | ForEach-Object {
        if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
    }) -join " "

    $tmpOut = [System.IO.Path]::GetTempFileName()
    $tmpErr = [System.IO.Path]::GetTempFileName()
    $outStream = $null
    $errStream = $null
    try {
        Add-LogText $LogPath ("> $Exe $argText")

        # Use the .NET process API instead of Start-Process -Wait: MSBuild leaves
        # node-reuse children behind, and -Wait can block on that process tree.
        $psi = New-Object System.Diagnostics.ProcessStartInfo
        $psi.FileName = $Exe
        $psi.Arguments = $argText
        $psi.WorkingDirectory = $WorkingDir
        $psi.UseShellExecute = $false
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $psi.CreateNoWindow = $true

        $outStream = [System.IO.File]::Create($tmpOut)
        $errStream = [System.IO.File]::Create($tmpErr)

        $proc = New-Object System.Diagnostics.Process
        $proc.StartInfo = $psi
        $null = $proc.Start()

        $outTask = $proc.StandardOutput.BaseStream.CopyToAsync($outStream)
        $errTask = $proc.StandardError.BaseStream.CopyToAsync($errStream)
        $proc.WaitForExit()
        $null = $outTask.Wait(30000)
        $null = $errTask.Wait(30000)

        $outStream.Dispose()
        $outStream = $null
        $errStream.Dispose()
        $errStream = $null

        Add-LogBytes $LogPath $tmpOut
        Add-LogBytes $LogPath $tmpErr
        Add-LogText $LogPath ("exit_code={0}" -f $proc.ExitCode)
        return $proc.ExitCode
    }
    finally {
        if ($outStream) { $outStream.Dispose() }
        if ($errStream) { $errStream.Dispose() }
        Remove-Item -LiteralPath $tmpOut, $tmpErr -Force -ErrorAction SilentlyContinue
    }
}

function Stop-Pipeline {
    param(
        [string]$Step,
        [string]$Why,
        [string]$Next,
        [string]$LogPath = ""
    )

    $text = @"

STOPPED at step: $Step
WHY: $Why
NEXT: $Next
"@
    if ($LogPath) {
        $text += "`nLOG: $LogPath"
    }
    Write-Host $text -ForegroundColor Red
    if ($LogPath -and (Test-Path -LiteralPath $LogPath)) {
        Add-LogText $LogPath "STOPPED at step: $Step`r`nWHY: $Why`r`nNEXT: $Next"
    }
    exit 1
}

function Get-DirtyEntries {
    param([string]$Repo)

    $res = Invoke-Git -Repo $Repo -ArgList @("status", "--porcelain=v1")
    if ($res.Code -ne 0) {
        return @{ Error = $res.Output; Entries = @() }
    }
    $allowedUntracked = @("_out/", "out/", ".mimosa/")
    $dirty = @()
    foreach ($line in ($res.Output -split "`n")) {
        if (-not $line.Trim()) { continue }
        $pathText = $line.Substring(3).Trim().Trim('"')
        if ($line.StartsWith("??") -and ($allowedUntracked | Where-Object { $pathText.StartsWith($_) })) {
            continue
        }
        $dirty += $line
    }
    return @{ Error = ""; Entries = $dirty }
}

function Get-BuildProcessInventory {
    # A same-named process from another worktree must never block this build.
    # Match only executables under <RepoRoot>\out\build\...\<Config>\.
    param(
        [string]$RepoRoot,
        [string]$Config = "Release"
    )

    $names = @("cata_test-tiles", "cataclysm-bn-tiles")
    $scope = [System.IO.Path]::GetFullPath((Join-Path $RepoRoot "out\build")).TrimEnd('\') + '\'
    $processes = @()
    $unknown = @()

    try {
        $raw = @(Get-CimInstance -ClassName Win32_Process -ErrorAction Stop |
                Where-Object { $names -contains ([System.IO.Path]::GetFileNameWithoutExtension([string]$_.Name)) })
    }
    catch {
        # Access denied (or any query failure) means we cannot tell which
        # worktree owns a same-named process; a human must confirm.
        $unknown += [pscustomobject]@{ Id = 0; ProcessName = "process-query"; Detail = $_.Exception.Message }
        return [pscustomobject]@{ Processes = @(); Unknown = $unknown }
    }

    foreach ($proc in $raw) {
        $exePath = ""
        try {
            $exePath = [string]$proc.ExecutablePath
        }
        catch {
            $unknown += [pscustomobject]@{ Id = $proc.ProcessId; ProcessName = $proc.Name; Detail = $_.Exception.Message }
            continue
        }
        if (-not $exePath -and $proc.CommandLine) {
            if ($proc.CommandLine -match '^\s*"([^"]+)"') { $exePath = $Matches[1] }
            elseif ($proc.CommandLine -match '^\s*(\S+)') { $exePath = $Matches[1] }
        }
        if (-not $exePath) {
            $unknown += [pscustomobject]@{ Id = $proc.ProcessId; ProcessName = $proc.Name; Detail = "ExecutablePath/CommandLine is unreadable" }
            continue
        }
        try {
            $fullPath = [System.IO.Path]::GetFullPath($exePath)
        }
        catch {
            $unknown += [pscustomobject]@{ Id = $proc.ProcessId; ProcessName = $proc.Name; Detail = ("cannot normalize path: {0}" -f $exePath) }
            continue
        }
        if (-not $fullPath.StartsWith($scope, [System.StringComparison]::OrdinalIgnoreCase)) { continue }
        if ($fullPath -notmatch ('(?i)\\' + [regex]::Escape($Config) + '\\[^\\]+\.exe$')) { continue }
        if ($names -notcontains [System.IO.Path]::GetFileNameWithoutExtension($fullPath)) { continue }
        $processes += [pscustomobject]@{ Id = $proc.ProcessId; ProcessName = $proc.Name; ExecutablePath = $fullPath }
    }
    return [pscustomobject]@{ Processes = @($processes); Unknown = @($unknown) }
}

function Test-ExeLocked {
    # A running image (or a scanner holding it) makes the .exe unopenable for write.
    param([string]$Path)

    if (-not (Test-Path -LiteralPath $Path)) { return $false }
    foreach ($attempt in 1..3) {
        try {
            $stream = [System.IO.File]::Open($Path, [System.IO.FileMode]::Open, [System.IO.FileAccess]::ReadWrite, [System.IO.FileShare]::None)
            $stream.Dispose()
            return $false
        }
        catch {
            if ($attempt -eq 3) { return $true }
            Start-Sleep -Milliseconds 200
        }
    }
    return $false
}

function Get-LockedBuildPaths {
    param([string]$BuildRoot, [string]$TestPath, [string]$Config)

    $candidates = @(
        $TestPath,
        (Join-Path $BuildRoot ("cataclysm-bn-tiles\{0}\cataclysm-bn-tiles.exe" -f $Config)),
        (Join-Path $BuildRoot ("tests\{0}\cata_test-tiles.exe" -f $Config))
    )
    return @($candidates | Select-Object -Unique | Where-Object { Test-ExeLocked $_ })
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
    foreach ($m in [regex]::Matches($Content, "(?m)^assertions:\s*([\d,]+)\s*\|\s*([\d,]+)\s+passed\s*\|\s*([\d,]+)\s+failed")) {
        $total = ConvertTo-CatchCount $m.Groups[1].Value
        $failed = ConvertTo-CatchCount $m.Groups[3].Value
        $sources.Add([pscustomobject]@{
                Kind = $(if ($failed -gt 0) { "fail" } else { "pass" })
                Cases = 0; Assertions = $(if ($failed -gt 0) { $failed } else { $total })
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

function Write-TestMarkers {
    param([string]$LogPath, [int]$ExitCode, [string]$Summary)

    Add-LogText $LogPath ("TEST_EXIT={0}" -f $ExitCode)
    Add-LogText $LogPath ("TEST_SUMMARY={0}" -f $Summary)
}

function Get-BuildFailureAdvice {
    # Point NEXT at the real cause instead of always saying "fix the source".
    param([string]$LogPath)

    $text = ""
    if (Test-Path -LiteralPath $LogPath) { $text = Get-Content -LiteralPath $LogPath -Raw }

    $lockPattern = "LNK1104|cannot open file|linking file.*(denied|locked)|being used by another process|MSB3021|MSB3027|Access is denied|Permission denied"
    if ($text -match $lockPattern) {
        $evidence = ([regex]::Matches($text, "(?m)^.*(" + $lockPattern + ").*$") | Select-Object -First 1).Value.Trim()
        return @{
            Why  = ("`n  cause: a file is locked by a running process or scanner`n  evidence: {0}" -f $evidence)
            Next = ("close cata_test-tiles/cataclysm-bn-tiles (and any scanner or editor holding the .exe/.pdb), then rerun; this is a file lock, not a source error: {0}" -f $LogPath)
        }
    }
    if ($text -match "error [A-Z]+\d{3,5}") {
        $evidence = ([regex]::Matches($text, "(?m)^.*error [A-Z]+\d{3,5}.*$") | Select-Object -First 1).Value.Trim()
        return @{
            Why  = ("`n  cause: compiler/linker error`n  evidence: {0}" -f $evidence)
            Next = ("fix the first error above in the source, then rerun; full log: {0}" -f $LogPath)
        }
    }
    return @{
        Why  = "`n  cause: unknown (no lock or compiler error pattern found)"
        Next = ("read the tail of {0}; if it names an MSVC tool, rerun the build once, then inspect the source" -f $LogPath)
    }
}

function Invoke-SelfCheck {
    # Run tools/ci/self-check.ps1 with the pipeline's own inputs and return its
    # exit code plus output. Kept as a function so the selftest can exercise the
    # wiring without a build.
    param(
        [string]$SelfCheckPath,
        [string]$Base,
        [int]$ExpectCases,
        [int]$ExpectAssertions,
        [string]$RepoPath,
        [string]$LogDir,
        [string]$TestLog,
        [string]$ProofLog,
        [string]$LogPath
    )

    $argList = @(
        "-Base", $Base,
        "-ExpectCases", "$ExpectCases",
        "-ExpectAssertions", "$ExpectAssertions",
        "-RepoPath", $RepoPath,
        "-LogDir", $LogDir
    )
    if ($TestLog) { $argList += @("-TestLog", $TestLog) }
    if ($ProofLog) { $argList += @("-ProofLog", $ProofLog) }

    $output = @(& powershell -NoProfile -ExecutionPolicy Bypass -File $SelfCheckPath @argList 2>&1 |
        ForEach-Object { "$_" })
    $code = $LASTEXITCODE

    if ($LogPath) {
        Add-LogText $LogPath ("> powershell -NoProfile -ExecutionPolicy Bypass -File $SelfCheckPath $($argList -join ' ')")
        if ($output.Count -gt 0) { Add-LogText $LogPath ($output -join "`r`n") }
        Add-LogText $LogPath ("exit_code={0}" -f $code)
    }

    $summary = @($output | Where-Object { $_ -match '^RESULT:' } | Select-Object -Last 1)
    return [pscustomobject]@{
        Code    = $code
        Output  = $output
        Summary = $(if ($summary.Count -gt 0) { $summary[0] } else { "self-check printed no RESULT line" })
    }
}

# ---------------------------------------------------------------------------
# resolve layout
# ---------------------------------------------------------------------------

$scriptRepo = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
if (-not $LogRoot) { $LogRoot = Join-Path $scriptRepo "_out\ci" }

if (-not $MainRepo) {
    if ($env:CBN_MAIN_REPO) {
        $MainRepo = $env:CBN_MAIN_REPO
    }
    else {
        $list = Invoke-Git -Repo $scriptRepo -ArgList @("worktree", "list", "--porcelain")
        if ($list.Code -ne 0) {
            Stop-Pipeline -Step "locate-main-worktree" -Why "git worktree list failed: $($list.Output)" -Next "run this script from inside a git worktree"
        }
        $first = ($list.Output -split "`n" | Where-Object { $_ -like "worktree *" } | Select-Object -First 1)
        if (-not $first) {
            Stop-Pipeline -Step "locate-main-worktree" -Why "no worktree entry found" -Next "pass -MainRepo explicitly"
        }
        $MainRepo = $first.Substring(9).Trim()
    }
}
$MainRepo = (Resolve-Path -LiteralPath $MainRepo).Path
if (-not $BuildDir) { $BuildDir = Join-Path $MainRepo "out\build\windows-tiles-sounds-x64-msvc" }
if (-not $TestExe) { $TestExe = Join-Path $BuildDir ("tests\{0}\cata_test-tiles.exe" -f $Config) }

Write-Host "merge-pipeline"
Write-Host ("  script repo : {0}" -f $scriptRepo)
Write-Host ("  main repo   : {0}" -f $MainRepo)
Write-Host ("  build dir   : {0}" -f $BuildDir)
Write-Host ("  log root    : {0}" -f $LogRoot)
Write-Host ("  dry run     : {0}" -f [bool]$DryRun)

# ---------------------------------------------------------------------------
# 1. preconditions
# ---------------------------------------------------------------------------

$res = Invoke-Git -Repo $MainRepo -ArgList @("rev-parse", "--abbrev-ref", "HEAD")
if ($res.Code -ne 0) {
    Stop-Pipeline -Step "preflight" -Why "cannot read current branch in $MainRepo" -Next "check that MainRepo is a git worktree"
}
$currentBranch = $res.Output.Trim()

$res = Invoke-Git -Repo $MainRepo -ArgList @("rev-parse", "HEAD")
if ($res.Code -ne 0) {
    Stop-Pipeline -Step "preflight" -Why "cannot read HEAD in $MainRepo" -Next "check that MainRepo is a usable git worktree"
}
$head = $res.Output.Trim()

$preLog = New-StepLog -Step "preflight" -Commit $head
Add-LogText $preLog ("main_repo={0}`ncurrent_branch={1}" -f $MainRepo, $currentBranch)

# 1a. no test/game process may hold the build outputs: cmake would fail with LNK1104.
$inventory = Get-BuildProcessInventory -RepoRoot $MainRepo -Config $Config
if ($inventory.Unknown.Count -gt 0) {
    $unknownText = @($inventory.Unknown | ForEach-Object {
            "  pid {0} {1}: {2}" -f $_.Id, $_.ProcessName, $_.Detail
        }) -join "`n"
    Add-LogText $preLog ("cannot-confirm-processes:`n" + $unknownText)
    Stop-Pipeline -Step "preflight" -Why ("cannot confirm whether a build-output process is running:`n" + $unknownText) `
        -Next ("confirm by hand (Task Manager or Get-CimInstance Win32_Process) that no cata_test-tiles/cataclysm-bn-tiles is running from {0}\out\build\...\Release, then rerun; this is not a confirmed file lock" -f $MainRepo) -LogPath $preLog
}
$occupying = @($inventory.Processes)
$lockedPaths = @(Get-LockedBuildPaths -BuildRoot $BuildDir -TestPath $TestExe -Config $Config)
if ($occupying.Count -gt 0 -or $lockedPaths.Count -gt 0) {
    $processText = @($occupying | ForEach-Object { "  pid {0} {1} ({2})" -f $_.Id, $_.ProcessName, $_.ExecutablePath }) -join "`n"
    $lockText = @($lockedPaths | ForEach-Object { "  locked: {0}" -f $_ }) -join "`n"
    $details = @($processText, $lockText) | Where-Object { $_ }
    Add-LogText $preLog ("occupied:`n" + ($details -join "`n"))
    Stop-Pipeline -Step "preflight" -Why ("build outputs are in use:`n" + ($details -join "`n")) `
        -Next "close cata_test-tiles/cataclysm-bn-tiles that run from this main repo first (end those processes, then rerun); a running or locked .exe makes the linker fail with LNK1104" -LogPath $preLog
}
Write-Host "PASS preflight-process (no cata_test-tiles/cataclysm-bn-tiles process under MainRepo\out\build\...\Release, no locked .exe)"

$res = Invoke-Git -Repo $MainRepo -ArgList @("rev-parse", "--verify", "refs/heads/$Branch")
if ($res.Code -ne 0) {
    Stop-Pipeline -Step "preflight" -Why "branch '$Branch' does not exist in $MainRepo" -Next "check the branch name with: git branch --list '*$Branch*'" -LogPath $preLog
}
$branchSha = $res.Output.Trim()
Add-LogText $preLog ("source_branch={0} source_commit={1}" -f $Branch, $branchSha)

Add-LogText $preLog ("head={0}" -f $head)

$dirty = Get-DirtyEntries -Repo $MainRepo
if ($dirty.Error) {
    Stop-Pipeline -Step "preflight" -Why "git status failed in main repo: $($dirty.Error)" -Next "repair the worktree, then rerun" -LogPath $preLog
}
if ($dirty.Entries.Count -gt 0) {
    Add-LogText $preLog ("dirty_entries:`n" + ($dirty.Entries -join "`n"))
    Stop-Pipeline -Step "preflight" -Why ("main repo has uncommitted changes:`n  " + ($dirty.Entries -join "`n  ")) `
        -Next "commit or stash those changes, then rerun; this script never stashes for you" -LogPath $preLog
}

$res = Invoke-Git -Repo $MainRepo -ArgList @("rev-parse", "--verify", "refs/remotes/origin/$currentBranch")
if ($res.Code -ne 0) {
    if (-not $AllowDiverged) {
        Stop-Pipeline -Step "preflight" -Why "no origin/$currentBranch tracking ref to compare against" -Next "fetch the branch or rerun with -AllowDiverged" -LogPath $preLog
    }
    Add-LogText $preLog "origin_ref=missing (allowed by -AllowDiverged)"
}
else {
    $originSha = $res.Output.Trim()
    Add-LogText $preLog ("origin_{0}={1}" -f $currentBranch, $originSha)
    if ($head -ne $originSha -and -not $AllowDiverged) {
        Stop-Pipeline -Step "preflight" -Why ("main repo HEAD $head is not origin/$currentBranch $originSha") `
            -Next "push/pull the main repo branch first, or rerun with -AllowDiverged if this is expected" -LogPath $preLog
    }
}

Write-Host "PASS preflight (main repo clean; divergence policy satisfied)"

# ---------------------------------------------------------------------------
# 2. merge (skipped in dry-run)
# ---------------------------------------------------------------------------

$mergeLog = New-StepLog -Step "merge" -Commit $head
if ($DryRun) {
    Add-LogText $mergeLog ("dry_run=1`nwould_run=git merge --no-ff {0} -m `"{1}`"" -f $Branch, $Message)
    Write-Host ("DRY-RUN merge: would run git merge --no-ff {0} -m `"{1}`"" -f $Branch, $Message)
}
else {
    $res = Invoke-Git -Repo $MainRepo -ArgList @("merge", "--no-ff", $Branch, "-m", $Message)
    Add-LogText $mergeLog $res.Output
    Add-LogText $mergeLog ("exit_code={0}" -f $res.Code)
    if ($res.Code -ne 0) {
        Stop-Pipeline -Step "merge" -Why ("git merge --no-ff $Branch failed (conflict or lock):`n" + $res.Output) `
            -Next "resolve the conflict by hand, commit the merge, or run 'git merge --abort'; do not rerun this script until the tree is clean" -LogPath $mergeLog
    }
    if ($res.Output -match "Already up to date") {
        Write-Host "merge: already up to date"
    }
    else {
        Write-Host "PASS merge"
    }
}

$res = Invoke-Git -Repo $MainRepo -ArgList @("rev-parse", "HEAD")
$head = $res.Output.Trim()
Add-LogText $mergeLog ("result_head={0}" -f $head)

# ---------------------------------------------------------------------------
# 3. build
# ---------------------------------------------------------------------------

if (-not $DryRun -and -not (Test-Path -LiteralPath $BuildDir)) {
    Stop-Pipeline -Step "build" -Why "build directory missing: $BuildDir" `
        -Next "configure it once, e.g. cmake --preset windows-tiles-sounds-x64-msvc, or pass -BuildDir" -LogPath $mergeLog
}

$targets = @("cata_test-tiles")
if (-not $SkipFull) { $targets += "cataclysm-bn-tiles" }

$dryRunWarnings = 0
foreach ($target in $targets) {
    $buildLog = New-StepLog -Step ("build-" + $target) -Commit $head
    $buildArgs = @("--build", $BuildDir, "--config", $Config, "--target", $target, "--parallel")
    if ($DryRun) {
        if (-not (Test-Path -LiteralPath $BuildDir)) {
            $dryRunWarnings++
            Write-Host ("DRY-RUN build {0}: WARN build directory missing ({1}); a real run would stop here" -f $target, $BuildDir) -ForegroundColor Yellow
            Add-LogText $buildLog ("dry_run=1`nwarn=build directory missing`nwould_run=cmake {0}" -f ($buildArgs -join " "))
            continue
        }
        Add-LogText $buildLog ("dry_run=1`nwould_run=cmake {0}" -f ($buildArgs -join " "))
        Write-Host ("DRY-RUN build {0}: would run cmake {1}" -f $target, ($buildArgs -join " "))
        continue
    }
    $code = Invoke-NativeLogged -Exe "cmake" -ArgList $buildArgs -WorkingDir $MainRepo -LogPath $buildLog
    if ($code -ne 0) {
        $advice = Get-BuildFailureAdvice -LogPath $buildLog
        Stop-Pipeline -Step ("build " + $target) -Why ("cmake build failed with exit code {0}{1}" -f $code, $advice.Why) `
            -Next $advice.Next -LogPath $buildLog
    }
    Write-Host ("PASS build {0}" -f $target)
}

# ---------------------------------------------------------------------------
# 4. targeted tests
# ---------------------------------------------------------------------------

if (-not $DryRun -and -not (Test-Path -LiteralPath $TestExe)) {
    Stop-Pipeline -Step "test" -Why "test executable missing: $TestExe" `
        -Next "build the cata_test-tiles target first or pass -TestExe" -LogPath $mergeLog
}

$testLog = New-StepLog -Step "test" -Commit $head
$filterText = ($Filters -join ",")
$testArgs = @("--rng-seed", "$RngSeed", $filterText)
$testArgText = ($testArgs | ForEach-Object {
    if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ }
}) -join " "
$cases = -1
$assertions = -1
if ($DryRun) {
    if (-not (Test-Path -LiteralPath $TestExe)) {
        $dryRunWarnings++
        Write-Host ("DRY-RUN test: WARN test executable missing ({0}); a real run would stop here" -f $TestExe) -ForegroundColor Yellow
        Add-LogText $testLog ("dry_run=1`nwarn=test executable missing`nwould_run={0} {1}`nworking_dir={2}" -f $TestExe, $testArgText, $MainRepo)
        Write-Host ("DRY-RUN test: would run `"{0}`" {1} in {2}" -f $TestExe, $testArgText, $MainRepo)
    }
    else {
        Add-LogText $testLog ("dry_run=1`nwould_run={0} {1}`nworking_dir={2}" -f $TestExe, $testArgText, $MainRepo)
        Write-Host ("DRY-RUN test: would run `"{0}`" {1} in {2}" -f $TestExe, $testArgText, $MainRepo)
    }
}
else {
    $code = Invoke-NativeLogged -Exe $TestExe -ArgList $testArgs -WorkingDir $MainRepo -LogPath $testLog

    $content = Get-Content -LiteralPath $testLog -Raw
    $summary = Get-CatchSummary $content
    if ($summary.Kind -eq "none") {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "none"
        Stop-Pipeline -Step "test" -Why ("targeted run printed no Catch2 summary for filter {0} (exit code {1})" -f $filterText, $code) `
            -Next ("open {0}; check the filter expression, a crash before the summary, and that cata_test-tiles is the right binary" -f $testLog) -LogPath $testLog
    }
    if ($summary.Kind -eq "inconsistent") {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "none"
        Stop-Pipeline -Step "test" -Why ("targeted log has conflicting Catch2 counts: {0}" -f $summary.Evidence) `
            -Next ("do not trust this log; rerun the targeted suite and keep the full stdout/stderr in {0}" -f $testLog) -LogPath $testLog
    }
    if ($summary.Kind -eq "pass" -and -not $summary.HasSummaryLine) {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "none"
        Stop-Pipeline -Step "test" -Why "targeted log has counts tables but no Catch2 summary line ('All tests passed (...)', 'Passed all N test cases with M assertions' or 'Passed N test cases with M assertions')" `
            -Next ("do not trust this log; rerun and keep the binary's own summary line in {0}" -f $testLog) -LogPath $testLog
    }
    if ($summary.Kind -eq "fail") {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "fail"
        Stop-Pipeline -Step "test" -Why ("targeted run reported failures: {0}" -f $summary.Evidence) `
            -Next ("open {0}, fix the failing assertions, then rerun" -f $testLog) -LogPath $testLog
    }

    $cases = $summary.Cases
    $assertions = $summary.Assertions
    if ($code -ne 0) {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "pass"
        Stop-Pipeline -Step "test" -Why ("targeted suite passed but the test host exited {0}; a green log requires TEST_EXIT=0" -f $code) `
            -Next ("rerun; if the host exit is a test_user_dir cleanup race, rerun until it exits 0 (self-check rejects a non-zero green exit): {0}" -f $testLog) -LogPath $testLog
    }
    Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "pass"
    if ($cases -lt $ExpectCases) {
        Stop-Pipeline -Step "test" -Why ("only {0} test cases ran, expected at least {1} ({2})" -f $cases, $ExpectCases, $summary.Evidence) `
            -Next "check the filter expression and whether the targeted test files are still present, then rerun" -LogPath $testLog
    }
    if ($assertions -lt $ExpectAssertions) {
        Stop-Pipeline -Step "test" -Why ("only {0} assertions ran, expected at least {1}" -f $assertions, $ExpectAssertions) `
            -Next "check the filter expression and whether the targeted test files are still present, then rerun" -LogPath $testLog
    }
    Write-Host ("PASS test ({0} cases, {1} assertions)" -f $cases, $assertions)
}

# ---------------------------------------------------------------------------
# 4b. self-check gate (same inputs as this run; a failure must stop the pipeline)
# ---------------------------------------------------------------------------

$selfCheck = Join-Path $PSScriptRoot "self-check.ps1"
if ($DryRun) {
    Write-Host ("DRY-RUN self-check: would run {0} -Base {1} -ExpectCases {2} -ExpectAssertions {3} -RepoPath {4} -LogDir {5}{6}" -f
        $selfCheck, $head, $ExpectCases, $ExpectAssertions, $MainRepo, $LogRoot,
        $(if ($ProofLog) { " -ProofLog $ProofLog" } else { " (no -ProofLog: red-proof would FAIL)" }))
}
else {
    if (-not (Test-Path -LiteralPath $selfCheck)) {
        Stop-Pipeline -Step "self-check" -Why ("self-check script missing: {0}" -f $selfCheck) `
            -Next "restore tools/ci/self-check.ps1 in the script worktree, then rerun"
    }
    $selfCheckLog = New-StepLog -Step "self-check" -Commit $head
    $check = Invoke-SelfCheck -SelfCheckPath $selfCheck -Base $head -ExpectCases $ExpectCases `
        -ExpectAssertions $ExpectAssertions -RepoPath $MainRepo -LogDir $LogRoot `
        -TestLog $testLog -ProofLog $ProofLog -LogPath $selfCheckLog
    foreach ($line in $check.Output) { Write-Host $line }
    if ($check.Code -ne 0) {
        $proofHint = if ($ProofLog) { "the supplied -ProofLog was rejected; replace it with a real ancestor red log" }
        else { "no -ProofLog was supplied; pass -ProofLog <path to an ancestor red-*.log>" }
        Stop-Pipeline -Step "self-check" -Why ("self-check failed ({0})" -f $check.Summary) `
            -Next ("fix every FAIL row above; this pipeline never suggests a push after a failed gate. $proofHint, then rerun: tools/ci/merge-pipeline.ps1 ... -ProofLog <file>. Manual gate: tools/ci/self-check.ps1 -Base {0} -ExpectCases {1} -ExpectAssertions {2} -LogDir {3} -ProofLog <file>" -f
            $head, $ExpectCases, $ExpectAssertions, $LogRoot) -LogPath $selfCheckLog
    }
    Write-Host ("PASS self-check ({0})" -f $check.Summary)
}

# ---------------------------------------------------------------------------
# 5. push (opt-in)
# ---------------------------------------------------------------------------

if ($Push -and -not $DryRun) {
    $pushLog = New-StepLog -Step "push" -Commit $head
    $res = Invoke-Git -Repo $MainRepo -ArgList @("push", "origin", $currentBranch)
    Add-LogText $pushLog $res.Output
    Add-LogText $pushLog ("exit_code={0}" -f $res.Code)
    if ($res.Code -ne 0) {
        Stop-Pipeline -Step "push" -Why "git push origin $currentBranch failed" `
            -Next "check the remote output in the log; this script never force-pushes" -LogPath $pushLog
    }

    $res = Invoke-Git -Repo $MainRepo -ArgList @("ls-remote", "origin", "refs/heads/$currentBranch")
    Add-LogText $pushLog ("ls_remote:`n" + $res.Output)
    if ($res.Code -ne 0) {
        Stop-Pipeline -Step "push-readback" -Why "git ls-remote failed after push" `
            -Next "verify the remote by hand: git ls-remote origin refs/heads/$currentBranch" -LogPath $pushLog
    }
    $remoteSha = ""
    foreach ($line in ($res.Output -split "`n")) {
        if ($line -match "^([0-9a-f]{40})\s+refs/heads/") { $remoteSha = $Matches[1]; break }
    }
    if ($remoteSha -ne $head) {
        Stop-Pipeline -Step "push-readback" -Why ("remote has {0}, local HEAD is {1}" -f $remoteSha, $head) `
            -Next "push again and compare; if the remote moved, rebase or merge instead of forcing" -LogPath $pushLog
    }
    Write-Host "PASS push (remote readback matches HEAD)"
}
elseif ($DryRun) {
    Write-Host "DRY-RUN push: skipped"
}
else {
    Write-Host "push: skipped (no -Push)"
}

# ---------------------------------------------------------------------------
# summary
# ---------------------------------------------------------------------------

Write-Host ""
Write-Host "DONE"
Write-Host ("  branch      : {0}" -f $currentBranch)
Write-Host ("  commit      : {0}" -f $head)
if ($DryRun) {
    Write-Host "  test cases  : not run (dry-run)"
    if ($dryRunWarnings -gt 0) {
        Write-Host ("  warnings    : {0} precondition(s) would stop a real run (see logs)" -f $dryRunWarnings) -ForegroundColor Yellow
    }
}
else {
    Write-Host ("  test cases  : {0} (>= {1})" -f $cases, $ExpectCases)
    Write-Host ("  assertions  : {0} (>= {1})" -f $assertions, $ExpectAssertions)
    Write-Host ("  self-check  : {0}" -f $check.Summary)
}
Write-Host ("  logs        : {0}" -f $LogRoot)
if (-not $Push -and -not $DryRun) {
    Write-Host ("  NEXT        : rerun with -Push when the merge is ready, or push by hand: git -C `"{0}`" push origin {1}" -f $MainRepo, $currentBranch)
}
exit 0
