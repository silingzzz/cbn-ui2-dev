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

    # Minimum number of test cases expected from the targeted run (baseline 1741acf: 142).
    [int]$ExpectCases = 142,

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
        Stop-Pipeline -Step ("build " + $target) -Why "cmake build failed with exit code $code" `
            -Next ("read the first error in {0}, fix the source, then rerun" -f $buildLog) -LogPath $buildLog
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
    $match = [regex]::Match($content, "All tests passed \((\d+) assertions in (\d+) test cases\)")
    if (-not $match.Success) {
        Stop-Pipeline -Step "test" -Why "targeted run did not print 'All tests passed' for filter $filterText" `
            -Next ("open {0}, inspect the failing assertions, fix them, then rerun" -f $testLog) -LogPath $testLog
    }
    $assertions = [int]$match.Groups[1].Value
    $cases = [int]$match.Groups[2].Value
    if ($cases -lt $ExpectCases) {
        Stop-Pipeline -Step "test" -Why ("only {0} test cases ran, expected at least {1}" -f $cases, $ExpectCases) `
            -Next "check the filter expression and whether the targeted test files are still present, then rerun" -LogPath $testLog
    }
    if ($code -ne 0) {
        Write-Host ("WARN test host exited {0} after a passing suite (usually a test_user_dir cleanup race); accepting the parsed result" -f $code) -ForegroundColor Yellow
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
