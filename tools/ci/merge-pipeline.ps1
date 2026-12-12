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
  summary. When the host exits non-zero after a passing suite (known test_user_dir
  cleanup race) the log also gets `accepted_nonzero_exit=1`.

.EXAMPLE
  tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -SkipFull

.EXAMPLE
  tools/ci/merge-pipeline.ps1 -Branch feat/x -Message "merge(ui2): x" -Push

.EXAMPLE
  # Check preconditions and print the merge/build/test/push commands without
  # running merge, build, tests or push.
  tools/ci/merge-pipeline.ps1 -Branch feat/x -Message test -SkipFull -DryRun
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

    # Test executable. Defaults to <BuildDir>/tests/<Config>/cata_test-tiles.exe.
    [string]$TestExe = "",

    # Minimum number of test cases expected from the targeted run (real log
    # test-20261212-000755 with the default filters: 47).
    [int]$ExpectCases = 47,

    # Minimum number of assertions expected from the targeted run. 0 skips the check.
    [int]$ExpectAssertions = 0,

    # Directory for step logs. Defaults to <script repo>/_out/ci.
    [string]$LogRoot = "",

    [string[]]$Filters = @("[aim]", "[snapshot]", "[ui]", "[pickup]", "[character]")
)

Set-StrictMode -Version 2.0
$ErrorActionPreference = "Stop"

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

function Get-OccupyingProcesses {
    # The MSVC linker fails with LNK1104 when these binaries are still running.
    $names = @("cata_test-tiles", "cataclysm-bn-tiles")
    return @(Get-Process -ErrorAction SilentlyContinue |
        Where-Object { $names -contains $_.ProcessName } |
        ForEach-Object { [pscustomobject]@{ Id = $_.Id; ProcessName = $_.ProcessName } })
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

function Get-CatchSummary {
    # Parse the Catch2 result block so the exit code can be cross-checked.
    param([string]$Content)

    if (-not $Content) { return [pscustomobject]@{ Kind = "none"; Cases = 0; Assertions = 0; Evidence = "" } }

    $failLine = [regex]::Match($Content, "Failed (\d+) test cases? with (\d+) assertions?")
    if ($failLine.Success) {
        return [pscustomobject]@{
            Kind = "fail"; Cases = [int]$failLine.Groups[1].Value; Assertions = [int]$failLine.Groups[2].Value
            Evidence = $failLine.Value
        }
    }
    $failBlock = [regex]::Match($Content, "(?m)^test cases:\s*(\d+)\s*\|\s*(\d+)\s+passed\s*\|\s*(\d+)\s+failed")
    if ($failBlock.Success -and [int]$failBlock.Groups[3].Value -gt 0) {
        return [pscustomobject]@{
            Kind = "fail"; Cases = [int]$failBlock.Groups[3].Value; Assertions = 0
            Evidence = $failBlock.Value
        }
    }
    $passLine = [regex]::Match($Content, "All tests passed \((\d+) assertions in (\d+) test cases\)")
    if ($passLine.Success) {
        return [pscustomobject]@{
            Kind = "pass"; Cases = [int]$passLine.Groups[2].Value; Assertions = [int]$passLine.Groups[1].Value
            Evidence = $passLine.Value
        }
    }
    $passAlt = [regex]::Match($Content, "Passed (\d+) test cases? with (\d+) assertions?")
    if ($passAlt.Success) {
        return [pscustomobject]@{
            Kind = "pass"; Cases = [int]$passAlt.Groups[1].Value; Assertions = [int]$passAlt.Groups[2].Value
            Evidence = $passAlt.Value
        }
    }
    return [pscustomobject]@{ Kind = "none"; Cases = 0; Assertions = 0; Evidence = "" }
}

function Write-TestMarkers {
    param([string]$LogPath, [int]$ExitCode, [string]$Summary, [bool]$AcceptedNonZeroExit)

    Add-LogText $LogPath ("TEST_EXIT={0}" -f $ExitCode)
    Add-LogText $LogPath ("TEST_SUMMARY={0}" -f $Summary)
    if ($AcceptedNonZeroExit) { Add-LogText $LogPath "accepted_nonzero_exit=1" }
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
$occupying = Get-OccupyingProcesses
$lockedPaths = Get-LockedBuildPaths -BuildRoot $BuildDir -TestPath $TestExe -Config $Config
if ($occupying.Count -gt 0 -or $lockedPaths.Count -gt 0) {
    $processText = @($occupying | ForEach-Object { "  pid {0} {1}" -f $_.Id, $_.ProcessName }) -join "`n"
    $lockText = @($lockedPaths | ForEach-Object { "  locked: {0}" -f $_ }) -join "`n"
    $details = @($processText, $lockText) | Where-Object { $_ }
    Add-LogText $preLog ("occupied:`n" + ($details -join "`n"))
    Stop-Pipeline -Step "preflight" -Why ("build outputs are in use:`n" + ($details -join "`n")) `
        -Next "close cata_test-tiles/cataclysm-bn-tiles first (end those processes, then rerun); a running or locked .exe makes the linker fail with LNK1104" -LogPath $preLog
}
Write-Host "PASS preflight-process (no cata_test-tiles/cataclysm-bn-tiles process, no locked .exe)"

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
$cases = -1
$assertions = -1
if ($DryRun) {
    if (-not (Test-Path -LiteralPath $TestExe)) {
        $dryRunWarnings++
        Write-Host ("DRY-RUN test: WARN test executable missing ({0}); a real run would stop here" -f $TestExe) -ForegroundColor Yellow
        Add-LogText $testLog ("dry_run=1`nwarn=test executable missing`nwould_run={0} `"{1}`"`nworking_dir={2}" -f $TestExe, $filterText, $MainRepo)
        Write-Host ("DRY-RUN test: would run `"{0}`" `"{1}`" in {2}" -f $TestExe, $filterText, $MainRepo)
    }
    else {
        Add-LogText $testLog ("dry_run=1`nwould_run={0} `"{1}`"`nworking_dir={2}" -f $TestExe, $filterText, $MainRepo)
        Write-Host ("DRY-RUN test: would run `"{0}`" `"{1}`" in {2}" -f $TestExe, $filterText, $MainRepo)
    }
}
else {
    $code = Invoke-NativeLogged -Exe $TestExe -ArgList @($filterText) -WorkingDir $MainRepo -LogPath $testLog

    $content = Get-Content -LiteralPath $testLog -Raw
    $summary = Get-CatchSummary $content
    if ($summary.Kind -eq "none") {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "none" -AcceptedNonZeroExit $false
        Stop-Pipeline -Step "test" -Why ("targeted run printed no Catch2 summary for filter {0} (exit code {1})" -f $filterText, $code) `
            -Next ("open {0}; check the filter expression, a crash before the summary, and that cata_test-tiles is the right binary" -f $testLog) -LogPath $testLog
    }
    if ($summary.Kind -eq "fail") {
        Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "fail" -AcceptedNonZeroExit $false
        Stop-Pipeline -Step "test" -Why ("targeted run reported failures: {0}" -f $summary.Evidence) `
            -Next ("open {0}, fix the failing assertions, then rerun" -f $testLog) -LogPath $testLog
    }

    $cases = $summary.Cases
    $assertions = $summary.Assertions
    $acceptedNonZero = ($code -ne 0)
    Write-TestMarkers -LogPath $testLog -ExitCode $code -Summary "pass" -AcceptedNonZeroExit $acceptedNonZero
    if ($cases -lt $ExpectCases) {
        Stop-Pipeline -Step "test" -Why ("only {0} test cases ran, expected at least {1} ({2})" -f $cases, $ExpectCases, $summary.Evidence) `
            -Next "check the filter expression and whether the targeted test files are still present, then rerun" -LogPath $testLog
    }
    if ($ExpectAssertions -gt 0 -and $assertions -lt $ExpectAssertions) {
        Stop-Pipeline -Step "test" -Why ("only {0} assertions ran, expected at least {1}" -f $assertions, $ExpectAssertions) `
            -Next "check the filter expression and whether the targeted test files are still present, then rerun" -LogPath $testLog
    }
    if ($code -ne 0) {
        Write-Host ("WARN test host exited {0} after a passing suite (usually a test_user_dir cleanup race); parsed result accepted and marked accepted_nonzero_exit=1" -f $code) -ForegroundColor Yellow
        Add-LogText $testLog ("WARN exit_code={0} but suite passed; parsed result accepted" -f $code)
    }
    Write-Host ("PASS test ({0} cases, {1} assertions)" -f $cases, $assertions)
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
}
Write-Host ("  logs        : {0}" -f $LogRoot)
if (-not $Push -and -not $DryRun) {
    Write-Host ("  NEXT        : rerun with -Push when the merge is ready, or push by hand: git -C `"{0}`" push origin {1}" -f $MainRepo, $currentBranch)
}
exit 0
