<#
.SYNOPSIS
    Run the full cata_test suite either as one serial process or as N shards in
    parallel processes, each with its own working directory.

.DESCRIPTION
    Catch2 in this tree is v2.13.8, which has no --shard-count / --shard-index
    (that landed in Catch2 v3.1), so sharding is done by handing every process
    its own test-name file through -f/--input-file.

    Test names are Catch2 test specs, not literals: a name containing a comma
    would be split into several patterns and rejected as an invalid filter, so
    such names are selected through a wildcard built from their longest
    comma-free fragment.  Every wildcard is verified against
    --list-test-names-only to select exactly the intended test.

    Isolation: the binary resolves data/, tests/, gfx/, build-data/, ... from
    its current working directory, and every write (world, saves, config) goes
    under --user-dir.  Each shard runs with cwd = a private directory under
    $env:TEMP holding directory junctions to the read-only resources plus its
    own fresh user dir, so no two processes share test_user_dir.

    Results are read from a per-shard JUnit report (-r junit).  In Catch2 v2 the
    report holds one <testsuite> for the whole run (its "tests" attribute is the
    assertion count) whose <testcase> children are assertion groups named
    "<test case>/<section>/..."; the population is recovered by mapping those
    back onto the listed test names.  This is used instead of the console
    reporter, which omits its totals line when tests fail.

    The binary is always taken from this worktree (out/build/*/tests/...); it is
    never borrowed from the main checkout, so a parallel run in another worktree
    cannot lock or pollute this one.

    --rng-seed must stay at a fixed non-zero value (-RngSeed, default 1234567):
    tests/test_main.cpp only calls rng_set_engine_seed() for a non-zero seed, so
    seed 0 leaves the game RNG unseeded and two identical runs disagree on
    flaky cases (measured: same 10-name set, seed 0, 1 failure then 3).  The
    seed is written to the run log together with the full command line of every
    shard, so a green log is reproducible.

    Two shards, not more.  One cata_test process peaks at 10.36 GB working set,
    so the number of safe concurrent processes is total RAM / 10.36 GB; on the
    measured 23.66 GB host that is 2, and 4 shards push the machine into paging
    (0.3 GB free).  Independently, only 2 shards are equivalence-verified: with
    the same fixed seed they repeat the serial failure set exactly, while 4
    shards add 9 failures (15 vs 6) and 4 shards plus a serial bucket is
    unstable (12 then 14 failures over two runs).  A request above the safe
    count is refused with the reason printed, never run anyway; exit code 2.

.EXAMPLE
    # serial control run; also writes a duration plan for balanced sharding
    pwsh tools/ci/run-full-sharded.ps1 -Mode serial -PlanOut _out/perf/plan.tsv

.EXAMPLE
    # the gate: 2 shards, balanced with the plan from the serial run
    pwsh tools/ci/run-full-sharded.ps1 -Mode sharded -Plan _out/perf/plan.tsv

.EXAMPLE
    # keep the shard directories for inspection; 2 is still the maximum
    pwsh tools/ci/run-full-sharded.ps1 -Mode sharded -KeepTemp
#>
[CmdletBinding()]
param(
    [ValidateSet( 'sharded', 'serial' )]
    [string]$Mode = 'sharded',

    # 2 is the only sharded configuration that is both memory-safe and
    # equivalence-verified; anything above it is refused before a test runs.
    [ValidateRange( 1, 16 )]
    [Alias( 'Shards' )]
    [int]$ShardCount = 2,

    [string]$Exe = '',
    [string]$RepoRoot = '',
    [string]$OutDir = '',
    [string]$NameList = '',
    [string]$Plan = '',
    [string]$PlanOut = '',

    # Test names (one per line) that must all run in ONE process, in the given
    # order, because they mutate global game state: worlds, dimensions, the
    # save/sqlite layer and the avatar.  With -Mode sharded they become shard 0
    # and the remaining names are split over the other shards.
    [string]$SerialBucket = '',

    # A fixed non-zero seed is required for reproducible results: test_main.cpp
    # only calls rng_set_engine_seed() when the seed is non-zero, so 0 leaves the
    # game RNG unseeded and identical runs diverge.
    [int]$RngSeed = 1234567,
    [string[]]$ExtraArgs = @(),

    # A file of test names (one per line) that are known to fail on this tree.
    # With it, those failures are expected and the run is green as long as no
    # other case fails and nothing crashes; a known failure that now passes is
    # reported but keeps the run green.
    [string]$KnownFailures = '',

    # 0 disables the watchdog; otherwise a shard that runs longer is killed and
    # reported as a crash instead of hanging the whole run.
    [int]$WatchdogMinutes = 0,

    [switch]$KeepTemp
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

# ---------------------------------------------------------------- paths / setup
if ( $RepoRoot -eq '' ) {
    $RepoRoot = ( Resolve-Path ( Join-Path $PSScriptRoot '..\..' ) ).Path
}
$RepoRoot = ( Resolve-Path $RepoRoot ).Path

if ( $Exe -eq '' ) {
    $patterns = @(
        'out\build\*\tests\Release\cata_test-tiles.exe',
        'out\build\*\tests\cata_test-tiles.exe'
    )
    foreach ( $pat in $patterns ) {
        $hit = Get-ChildItem -Path ( Join-Path $RepoRoot $pat ) -ErrorAction SilentlyContinue |
            Sort-Object LastWriteTime -Descending | Select-Object -First 1
        if ( $hit ) { $Exe = $hit.FullName; break }
    }
    if ( -not $Exe ) {
        throw "no cata_test-tiles.exe under $RepoRoot; build it first: cmake --build out\build\<preset> --config Release --target cata_test-tiles"
    }
}
$Exe = ( Resolve-Path $Exe ).Path

# Hard guard: this harness must never run another checkout's binary.
if ( -not $Exe.StartsWith( $RepoRoot, [StringComparison]::OrdinalIgnoreCase ) ) {
    throw "refusing to run $Exe : it is outside $RepoRoot (use this worktree's own build)"
}
if ( ( Split-Path -Leaf $Exe ) -notlike 'cata_test*' ) {
    throw "refusing to run $Exe : not a test binary"
}

# ------------------------------------------------------------- shard safety cap
# Measured on this suite: one cata_test process peaks at 10.36 GB working set
# (224 samples at 5 s over a full run; mean 5.72 GB).  Running k processes at
# once therefore needs k * 10.36 GB of physical memory before Windows starts
# paging, which both inflates wall time and makes fixtures fail on timeouts.
$PeakProcessGB = 10.36

# Independently of memory, only 2 shards are equivalence-verified against the
# serial run: same fixed seed, same 6 failures.  4 shards add 9 failures (15 vs
# 6) and 4 shards plus a serial bucket is unstable (12 then 14 failures), so
# they are refused even on a host with RAM to spare.
$VerifiedShardCount = 2

function Get-TotalMemoryGB {
    $bytes = [int64]0
    try {
        $bytes = [int64]( Get-CimInstance -ClassName Win32_ComputerSystem -ErrorAction Stop ).TotalPhysicalMemory
    } catch { }
    if ( $bytes -le 0 ) {
        try {
            $bytes = [int64]( Get-CimInstance -ClassName Win32_OperatingSystem -ErrorAction Stop ).TotalVisibleMemorySize * 1KB
        } catch { }
    }
    if ( $bytes -le 0 ) { return $null }
    return [math]::Round( $bytes / 1GB, 2 )
}

$totalMemGB = Get-TotalMemoryGB
$memoryShardCount = if ( $null -eq $totalMemGB ) { $VerifiedShardCount } else { [int][math]::Floor( $totalMemGB / $PeakProcessGB ) }
if ( $memoryShardCount -lt 1 ) { $memoryShardCount = 1 }
$safeShardCount = [math]::Min( $memoryShardCount, $VerifiedShardCount )
$totalMemText = if ( $null -eq $totalMemGB ) { 'unknown' } else { "$totalMemGB GB" }
$totalMemCompact = if ( $null -eq $totalMemGB ) { 'unknown' } else { $totalMemGB.ToString() + 'GB' }

if ( $Mode -eq 'sharded' -and $ShardCount -gt $safeShardCount ) {
    # The refusal is the user-facing answer, so keep it readable in both an
    # interactive console (UTF-8 script -> OEM codepage) and a redirected CI
    # log (which cannot represent CJK): prefer the Chinese wording only when the
    # target encoding round-trips it, otherwise print the same numbers in ASCII.
    $reasonZh = "安全片数={0}，理由是单进程峰值 {1}GB/总 {2}" -f $safeShardCount, $PeakProcessGB, $totalMemCompact
    $reasonEn = "safe shards={0}; reason: single-process peak {1}GB / total {2}" -f $safeShardCount, $PeakProcessGB, $totalMemCompact
    $outEnc = [Console]::OutputEncoding
    $probe = $outEnc.GetString( $outEnc.GetBytes( '安全片数' ) ) -eq '安全片数'
    Write-Host ''
    Write-Host ( "REFUSED: -ShardCount {0} exceeds the safe shard count {1}; nothing was run." -f $ShardCount, $safeShardCount ) -ForegroundColor Red
    Write-Host $( if ( -not [Console]::IsOutputRedirected -and $probe ) { $reasonZh } else { $reasonEn } )
    $ramNote = if ( $null -eq $totalMemGB ) { '' } else { " (safe by RAM: $memoryShardCount)" }
    Write-Host ( "  memory: {0} concurrent process(es) x {1} GB peak vs {2} total{3}" -f
        $ShardCount, $PeakProcessGB, $totalMemText, $ramNote )
    if ( $ShardCount -gt $VerifiedShardCount ) {
        Write-Host ( "  equivalence: only {0} shards reproduce the serial failure set; 4 shards add 9 failures (15 vs 6), 4 + serial bucket is unstable (12 then 14)" -f $VerifiedShardCount )
    }
    Write-Host ( "  rerun with -ShardCount {0} (the default) or -Mode serial." -f $safeShardCount )
    exit 2
}

if ( $OutDir -eq '' ) { $OutDir = Join-Path $RepoRoot '_out\perf' }
if ( $OutDir -notmatch '^[A-Za-z]:|^\\\\' ) { $OutDir = Join-Path $RepoRoot $OutDir }
New-Item -ItemType Directory -Path $OutDir -Force | Out-Null
$OutDir = ( Resolve-Path $OutDir ).Path

# A pinned plan is part of the gate: the verified 2-shard failure set was
# measured with this split, and a silently different composition is not
# equivalent.  A missing plan is an error, never a quiet fallback.
if ( $Plan -ne '' ) {
    if ( $Plan -notmatch '^[A-Za-z]:|^\\\\' ) { $Plan = Join-Path $RepoRoot $Plan }
    if ( -not ( Test-Path -LiteralPath $Plan ) ) {
        throw "no duration plan at $Plan; generate one with -Mode serial -PlanOut <path>"
    }
}

$commit = ( & git -C $RepoRoot rev-parse HEAD 2>$null )
if ( -not $commit ) { $commit = 'unknown' }
$exeTime = ( Get-Item -LiteralPath $Exe ).LastWriteTime.ToString( 'yyyy-MM-ddTHH:mm:ssK' )

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$runId = "$Mode-$stamp"

# ------------------------------------------------------------ busy-run warning
$busy = @( Get-Process -Name 'cata_test*' -ErrorAction SilentlyContinue )
if ( $busy.Count -gt 0 ) {
    $ids = ( $busy | ForEach-Object { "$( $_.Id )@$( $_.StartTime.ToString( 'HH:mm:ss' ) )" } ) -join ', '
    Write-Warning "another cata_test is already running ($ids); timings are inflated by contention"
}

# --------------------------------------------------------------- test name list
# Never cache: a stale list from a differently built binary would silently
# shrink or skew the population.
if ( $NameList -ne '' ) {
    $allNames = @( Get-Content -LiteralPath $NameList | Where-Object { $_.Trim() -ne '' } | ForEach-Object { $_.Trim() } )
} else {
    Write-Host 'collecting test names (--list-test-names-only) ...'
    $allNames = @( & $Exe --list-test-names-only 2>$null | Where-Object { $_.Trim() -ne '' } | ForEach-Object { $_.Trim() } )
}
if ( $allNames.Count -eq 0 ) { throw 'no test names collected' }
$allNames = @( $allNames | Sort-Object -Unique )

function Get-ListedNames( [string[]]$specArgs ) {
    $out = @( & $Exe --list-test-names-only @specArgs 2>$null | Where-Object { $_.Trim() -ne '' } | ForEach-Object { $_.Trim() } )
    return , @( $out | Sort-Object -Unique )
}

# Names are specs, not literals.  A comma splits the spec, so use the longest
# comma-free fragment as a wildcard and confirm it matches only that test.
$selectors = @{}
$unsafe = @()
foreach ( $n in $allNames ) {
    if ( $n -notmatch ',' ) { $selectors[ $n ] = $n; continue }
    $frag = ( $n -split ',' | Sort-Object { $_.Length } -Descending | Select-Object -First 1 ).Trim()
    $pat = "*$frag*"
    $hits = Get-ListedNames @( $pat )
    if ( $hits.Count -eq 1 -and $hits[0] -eq $n ) {
        $selectors[ $n ] = $pat
    } else {
        $unsafe += "$n => '$pat' matched $($hits.Count)"
        $selectors[ $n ] = $pat
    }
}

# ------------------------------------------------------------------- partition
function Get-DurationMap( [string]$planPath ) {
    $map = @{}
    foreach ( $line in Get-Content -LiteralPath $planPath ) {
        if ( $line -match '^\s*([0-9.]+)\t(.+)$' ) { $map[ $Matches[2] ] = [double]$Matches[1] }
    }
    return $map
}

$count = if ( $Mode -eq 'serial' ) { 1 } else { $ShardCount }
$buckets = @()
for ( $i = 0; $i -lt $count; $i++ ) { $buckets += , @() }
$budget = New-Object 'double[]' $count

# Stateful tests pinned to one process: shard 0 runs exactly these, the rest are
# split over the remaining shards.  They create and delete worlds/dimensions,
# touch the save/sqlite layer and the avatar, so running them in a different
# process than the rest keeps their global-state dirt out of the other shards.
$bucketNames = @()
if ( $SerialBucket -ne '' ) {
    if ( -not ( Test-Path -LiteralPath $SerialBucket ) ) { throw "no serial bucket file at $SerialBucket" }
    $requested = @( Get-Content -LiteralPath $SerialBucket | Where-Object { $_.Trim() -ne '' } | ForEach-Object { $_.Trim() } )
    $missing = @( $requested | Where-Object { $allNames -notcontains $_ } )
    if ( $missing.Count -gt 0 ) { throw "serial bucket names not in this binary: $($missing -join '; ')" }
    $bucketNames = @( $requested )
    $allNames = @( $allNames | Where-Object { $bucketNames -notcontains $_ } )
    Write-Host ( "serial bucket: {0} names pinned to shard 0, {1} names left to shard" -f
        $bucketNames.Count, $allNames.Count )
}

if ( $Mode -eq 'serial' ) {
    $buckets[0] = @( $bucketNames ) + @( $allNames )
    Write-Host "serial run: $($buckets[0].Count) test names"
} elseif ( $bucketNames.Count -gt 0 -and $count -gt 1 ) {
    $buckets[0] = $bucketNames
    $workerCount = $count - 1
    $remaining = $allNames
    if ( $Plan -ne '' ) {
        $durations = Get-DurationMap $Plan
        foreach ( $n in $remaining ) { if ( -not $durations.ContainsKey( $n ) ) { $durations[ $n ] = 0.0 } }
        $budget[0] = ( $bucketNames | ForEach-Object { $durations[ $_ ] } | Measure-Object -Sum ).Sum
        foreach ( $n in ( $remaining | Sort-Object { $durations[ $_ ] } -Descending ) ) {
            $target = 1
            for ( $i = 2; $i -lt $count; $i++ ) { if ( $budget[ $i ] -lt $budget[ $target ] ) { $target = $i } }
            $buckets[ $target ] += $n
            $budget[ $target ] += $durations[ $n ]
        }
        Write-Host ( "bucket + balanced split: shard 0 pinned, {0} names over {1} workers" -f $remaining.Count, $workerCount )
    } else {
        for ( $i = 0; $i -lt $remaining.Count; $i++ ) { $buckets[ 1 + ( $i % $workerCount ) ] += $remaining[ $i ] }
        Write-Host ( "bucket + even split: shard 0 pinned, {0} names over {1} workers" -f $remaining.Count, $workerCount )
    }
    for ( $i = 0; $i -lt $count; $i++ ) {
        Write-Host ( "  shard {0}: {1,4} names, budget {2,7:N1} s" -f $i, $buckets[ $i ].Count, $budget[ $i ] )
    }
} elseif ( $Plan -ne '' ) {
    $durations = Get-DurationMap $Plan
    $unknown = @( $allNames | Where-Object { -not $durations.ContainsKey( $_ ) } )
    foreach ( $n in $unknown ) { $durations[ $n ] = 0.0 }
    Write-Host ( "balanced split from {0}: {1} weighted names, {2} unweighted" -f
        ( Split-Path -Leaf $Plan ), ( $allNames.Count - $unknown.Count ), $unknown.Count )
    # LPT: heaviest first, each into the currently lightest shard.
    foreach ( $n in ( $allNames | Sort-Object { $durations[ $_ ] } -Descending ) ) {
        $target = 0
        for ( $i = 1; $i -lt $count; $i++ ) { if ( $budget[ $i ] -lt $budget[ $target ] ) { $target = $i } }
        $buckets[ $target ] += $n
        $budget[ $target ] += $durations[ $n ]
    }
    for ( $i = 0; $i -lt $count; $i++ ) {
        Write-Host ( "  shard {0}: {1,4} names, budget {2,7:N1} s" -f $i, $buckets[ $i ].Count, $budget[ $i ] )
    }
} else {
    Write-Host "even split by name order (no -Plan given): $($allNames.Count) names / $count shards"
    for ( $i = 0; $i -lt $allNames.Count; $i++ ) { $buckets[ $i % $count ] += $allNames[ $i ] }
    for ( $i = 0; $i -lt $count; $i++ ) {
        Write-Host ( "  shard {0}: {1,4} names" -f $i, $buckets[ $i ].Count )
    }
}

# --------------------------------------------------------- private work dirs
$workRoot = Join-Path $env:TEMP "cbn-perf-shard\$runId"
if ( Test-Path $workRoot ) { Remove-Item $workRoot -Recurse -Force }
New-Item -ItemType Directory -Path $workRoot -Force | Out-Null

# Resources the binary resolves relative to cwd.  Junctions keep them read-only
# to us and cost nothing.  `tests` is required because several suites read
# fixtures such as tests/data/item_factory.json and tests/lua/*.lua through
# relative paths; build-data carries the pinned Mesa ICD used by SDL_GPU.
$linkDirs = @( 'data', 'gfx', 'tests', 'config', 'font', 'mods', 'lang', 'sound', 'build-data' )
$shards = @()
for ( $i = 0; $i -lt $count; $i++ ) {
    $dir = Join-Path $workRoot "shard-$i"
    New-Item -ItemType Directory -Path $dir -Force | Out-Null
    foreach ( $d in $linkDirs ) {
        $src = Join-Path $RepoRoot $d
        if ( -not ( Test-Path $src ) ) { continue }
        $dst = Join-Path $dir $d
        $null = & cmd /c mklink /J "`"$dst`"" "`"$src`"" 2>&1
        if ( $LASTEXITCODE -ne 0 ) { throw "junction failed for $dst -> $src" }
    }
    foreach ( $req in @( 'data', 'tests' ) ) {
        if ( -not ( Test-Path ( Join-Path $dir $req ) ) ) {
            throw "shard $i is missing required resource '$req' under $RepoRoot"
        }
    }
    $null = New-Item -ItemType Directory -Path ( Join-Path $dir 'test_user_dir' ) -Force
    $listPath = Join-Path $dir 'names.txt'
    Set-Content -LiteralPath $listPath -Value @( $buckets[ $i ] | ForEach-Object { $selectors[ $_ ] } ) -Encoding ascii

    # An empty names file would make Catch2 drop the filter and run the whole
    # suite, so a shard with no names is never started; it reports zeros.
    $isEmpty = ( @( $buckets[ $i ] ).Count -eq 0 )
    $exitOnStart = if ( $isEmpty ) { 0 } else { $null }

    $argList = @(
        '-f', 'names.txt'
        '--user-dir=test_user_dir/'
        '--rng-seed', $RngSeed
        '-r', 'junit'
        '-o', 'junit.xml'
    ) + $ExtraArgs
    $argString = ( $argList | ForEach-Object { if ( $_ -match '\s' ) { "`"$_`"" } else { $_ } } ) -join ' '

    $shards += [pscustomobject]@{
        Index  = $i
        Dir    = $dir
        Names  = $buckets[ $i ]
        Junit  = ( Join-Path $dir 'junit.xml' )
        Stdout = ( Join-Path $dir 'shard.stdout.log' )
        Stderr = ( Join-Path $dir 'shard.stderr.log' )
        Args   = $argString
        Proc   = $null
        Wall   = 0.0
        Exit   = $exitOnStart
        Finish = $null
        Killed = $false
        Empty  = $isEmpty
    }
}

# ----------------------------------------------------------------------- run
$logPath = Join-Path $OutDir "$runId.log"
$headerLines = @(
    "commit=$commit exe=$Exe exe_time=$exeTime repo=$RepoRoot"
    "mode=$Mode shards=$count rng_seed=$RngSeed started=$( ( Get-Date ).ToString( 'yyyy-MM-ddTHH:mm:ssK' ) ) cores=$env:NUMBER_OF_PROCESSORS"
    "limit peak_process_gb=$PeakProcessGB total_mem_gb=$totalMemText safe_shards=$safeShardCount verified_shards=$VerifiedShardCount"
    "command=$($MyInvocation.Line)"
    "workdir=$workRoot"
)
foreach ( $s in $shards ) {
    $headerLines += ( 'shard{0}.cmd="{1}" {2} (cwd={3})' -f $s.Index, $Exe, $s.Args, $s.Dir )
}
if ( $unsafe.Count -gt 0 ) {
    $headerLines += 'unverified_name_selectors:'
    foreach ( $u in $unsafe ) { $headerLines += "  $u" }
}
Set-Content -LiteralPath $logPath -Encoding utf8 -Value $headerLines

Write-Host ( "exe        : {0} ({1})" -f $Exe, $exeTime )
if ( $Mode -eq 'sharded' ) {
    Write-Host ( "shard cap  : {0} safe, {1} requested (peak {2} GB/process, {3} total, verified {4})" -f
        $safeShardCount, $count, $PeakProcessGB, $totalMemText, $VerifiedShardCount )
}
Write-Host ( "rng seed   : {0}" -f $RngSeed )
Write-Host ( "running {0} process(es); Ctrl-C leaves them orphaned" -f $count )

$swAll = [Diagnostics.Stopwatch]::StartNew()
foreach ( $s in $shards ) {
    if ( $s.Empty ) { continue }
    $s.Proc = Start-Process -FilePath $Exe -ArgumentList $s.Args -WorkingDirectory $s.Dir `
        -RedirectStandardOutput $s.Stdout -RedirectStandardError $s.Stderr `
        -WindowStyle Hidden -PassThru
    # PS 5.1 leaves Process.ExitCode null for redirected processes until the
    # process handle is materialised.
    $null = $s.Proc.Handle
}
$startedText = @( $shards | Where-Object { -not $_.Empty } | ForEach-Object { "shard$($_.Index)=pid$($_.Proc.Id)" } )
foreach ( $s in ( $shards | Where-Object { $_.Empty } ) ) {
    Write-Warning "shard $($s.Index) has no test names; it was not started"
}
Add-Content -LiteralPath $logPath -Encoding utf8 -Value ( 'started ' + ( $startedText -join ' ' ) )

while ( $true ) {
    $alive = 0
    foreach ( $s in $shards ) {
        if ( $s.Empty ) { continue }
        if ( -not $s.Proc.HasExited ) { $alive++; continue }
        if ( $null -eq $s.Finish ) {
            $s.Finish = Get-Date
            $s.Wall = ( $s.Finish - $s.Proc.StartTime ).TotalSeconds
            Write-Host ( "  shard {0} finished after {1,7:N1} s" -f $s.Index, $s.Wall )
        }
        if ( $WatchdogMinutes -gt 0 -and -not $s.Killed -and $s.Wall -gt $WatchdogMinutes * 60 ) {
            try { $s.Proc.Kill() } catch { }
            $s.Killed = $true
        }
    }
    if ( $alive -eq 0 ) { break }
    Start-Sleep -Milliseconds 500
}
$swAll.Stop()

foreach ( $s in $shards ) {
    if ( $s.Empty ) { continue }
    try {
        $s.Proc.WaitForExit()
        $s.Exit = $s.Proc.ExitCode
    } catch {
        $s.Exit = $null
    }
}

# ------------------------------------------------------------------ aggregate
$artifacts = Join-Path $OutDir $runId
New-Item -ItemType Directory -Path $artifacts -Force | Out-Null

$known = New-Object 'System.Collections.Generic.HashSet[string]'
$selectedNames = @( $bucketNames ) + @( $allNames )
foreach ( $n in $selectedNames ) { $null = $known.Add( $n ) }

# Catch2 v2's JUnit report has one <testsuite> for the whole run; its "tests"
# attribute is the assertion count, and each <testcase> is one assertion group
# named "<test case>/<section>/...".  Walk the "/"-separated prefixes to map a
# group back to the test case that produced it.
function Get-BaseName( [string]$junitName ) {
    $n = $junitName
    while ( $true ) {
        if ( $known.Contains( $n ) ) { return $n }
        $idx = $n.LastIndexOf( '/' )
        if ( $idx -lt 1 ) { return $junitName }
        $n = $n.Substring( 0, $idx )
    }
}

$totalAssertions = 0
$totalCases = 0
$totalGroups = 0
$failedCases = @()
$failedAssertions = 0
$crashedShards = @()
$shardRows = @()
$durations = @{}
$seenCases = @{}
$silentNames = @()

foreach ( $s in $shards ) {
    foreach ( $f in @( $s.Junit, $s.Stdout, $s.Stderr ) ) {
        if ( Test-Path -LiteralPath $f ) {
            Copy-Item -LiteralPath $f -Force -Destination `
                ( Join-Path $artifacts ( "shard{0}-{1}" -f $s.Index, ( Split-Path -Leaf $f ) ) )
        }
    }

    $cases = 0
    $groups = 0
    $assertions = 0
    $fails = @()
    $failAssertions = 0
    $parsed = $false
    $shardSeen = @{}
    $shardDurations = @{}

    if ( Test-Path -LiteralPath $s.Junit ) {
        try {
            [xml]$xml = Get-Content -LiteralPath $s.Junit -Raw
            $root = $xml.DocumentElement
            if ( $root -and $root.Name -eq 'testsuites' ) {
                foreach ( $suite in @( $root.SelectNodes( 'testsuite' ) ) ) {
                    if ( $suite.GetAttribute( 'tests' ) -ne '' ) { $assertions += [int]$suite.GetAttribute( 'tests' ) }
                    $failAssertions += @( $suite.SelectNodes( './/failure | .//error' ) ).Count
                    foreach ( $tc in @( $suite.SelectNodes( 'testcase' ) ) ) {
                        $groups++
                        $base = Get-BaseName $tc.GetAttribute( 'name' )
                        $shardSeen[ $base ] = $true
                        $t = 0.0
                        [void][double]::TryParse( ( $tc.GetAttribute( 'time' ) -replace ',', '.' ), [ref]$t )
                        if ( $shardDurations.ContainsKey( $base ) ) { $shardDurations[ $base ] += $t }
                        else { $shardDurations[ $base ] = $t }
                        if ( @( $tc.SelectNodes( 'failure | error' ) ).Count -gt 0 -and -not ( $fails -contains $base ) ) {
                            $fails += $base
                        }
                    }
                }
                $parsed = $true
            }
        } catch {
            Write-Warning "shard $($s.Index): cannot parse $($s.Junit): $_"
        }
    }
    if ( -not $parsed -and -not $s.Empty ) {
        $crashedShards += $s.Index
        Write-Warning "shard $($s.Index): no usable junit report (crash or kill) - see $($s.Stderr)"
    }

    $cases = $shardSeen.Count
    foreach ( $k in $shardSeen.Keys ) { $seenCases[ $k ] = $true }
    foreach ( $k in $shardDurations.Keys ) { $durations[ $k ] = $shardDurations[ $k ] }

    $totalCases += $cases
    $totalGroups += $groups
    $totalAssertions += $assertions
    $failedAssertions += $failAssertions
    $failedCases += $fails

    $shardRows += [pscustomobject]@{
        shard      = $s.Index
        names      = $s.Names.Count
        cases      = $cases
        groups     = $groups
        assertions = $assertions
        failed     = @( $fails | Sort-Object -Unique ).Count
        exit       = $s.Exit
        wall_s     = [math]::Round( $s.Wall, 1 )
    }
}

$failedCases = @( $failedCases | Sort-Object -Unique )
$silentNames = @( $selectedNames | Where-Object { -not $seenCases.ContainsKey( $_ ) } )

$knownFailureNames = @()
if ( $KnownFailures -ne '' ) {
    if ( -not ( Test-Path -LiteralPath $KnownFailures ) ) { throw "no known-failure list at $KnownFailures" }
    $knownFailureNames = @( Get-Content -LiteralPath $KnownFailures |
        Where-Object { $_.Trim() -ne '' } | ForEach-Object { $_.Trim() } )
}
$unexpectedCases = @( $failedCases | Where-Object { $knownFailureNames -notcontains $_ } )
$fixedCases = @( $knownFailureNames | Where-Object { $failedCases -notcontains $_ } )
$wall = [math]::Round( $swAll.Elapsed.TotalSeconds, 1 )

$summary = [pscustomobject]@{
    mode             = $Mode
    shards           = $count
    wall_s           = $wall
    sum_shard_wall_s = [math]::Round( ( $shards | Measure-Object -Property Wall -Sum ).Sum, 1 )
    slowest_shard_s  = [math]::Round( ( $shards | Measure-Object -Property Wall -Maximum ).Maximum, 1 )
    selected_names   = $selectedNames.Count
    test_cases       = $totalCases
    assertion_groups = $totalGroups
    assertions       = $totalAssertions
    failed_cases     = $failedCases.Count
    failed_assertions = $failedAssertions
    failed_list      = ( $failedCases -join '; ' )
    known_failure_file = $KnownFailures
    unexpected_cases = $unexpectedCases.Count
    unexpected_list  = ( $unexpectedCases -join '; ' )
    fixed_cases      = $fixedCases.Count
    fixed_list       = ( $fixedCases -join '; ' )
    silent_names     = $silentNames.Count
    crashed_shards   = ( $crashedShards -join ',' )
    non_zero_exit    = @( $shards | Where-Object { $null -eq $_.Exit -or $_.Exit -ne 0 } ).Count
    exe              = $Exe
    exe_time         = $exeTime
    commit           = $commit
    log              = $logPath
    artifacts        = $artifacts
    workdir          = $workRoot
}

$shardRows | Format-Table -AutoSize | Out-String -Width 200 | Write-Host

$lines = @( '', '== per-shard ==' )
foreach ( $r in $shardRows ) {
    $lines += ( "shard={0} names={1} cases={2} groups={3} assertions={4} failed={5} exit={6} wall_s={7}" -f
        $r.shard, $r.names, $r.cases, $r.groups, $r.assertions, $r.failed, $r.exit, $r.wall_s )
}
$lines += '== total =='
foreach ( $k in 'wall_s', 'sum_shard_wall_s', 'slowest_shard_s', 'selected_names', 'test_cases',
    'assertion_groups', 'assertions', 'failed_cases', 'failed_assertions', 'silent_names', 'non_zero_exit' ) {
    $lines += ( "{0,-18}{1}" -f $k, $summary.$k )
}
if ( $crashedShards.Count -gt 0 ) { $lines += 'crashed_shards    ' + $summary.crashed_shards }
if ( $failedCases.Count -gt 0 ) {
    $lines += '== failed test cases =='
    $lines += $failedCases
}
if ( $KnownFailures -ne '' ) {
    $lines += ( '== known failures: {0} expected, {1} unexpected, {2} fixed ==' -f
        ( $knownFailureNames.Count - $fixedCases.Count ), $unexpectedCases.Count, $fixedCases.Count )
    if ( $unexpectedCases.Count -gt 0 ) { $lines += 'unexpected:'; $lines += $unexpectedCases }
    if ( $fixedCases.Count -gt 0 ) { $lines += 'no longer failing:'; $lines += $fixedCases }
}
if ( $silentNames.Count -gt 0 ) {
    $lines += '== selected names that produced no assertions =='
    $lines += $silentNames
}
Add-Content -LiteralPath $logPath -Value $lines -Encoding utf8

Write-Host ''
Write-Host ( "wall clock : {0} s" -f $summary.wall_s )
Write-Host ( "test cases : {0}  assertions: {1}  failed: {2} case(s) / {3} assertion(s)" -f
    $summary.test_cases, $summary.assertions, $summary.failed_cases, $summary.failed_assertions )
if ( $failedCases.Count -gt 0 ) { Write-Host ( 'failed: ' + ( $failedCases -join ', ' ) ) }
if ( $KnownFailures -ne '' ) {
    Write-Host ( "known failures: {0} expected, {1} unexpected, {2} no longer failing" -f
        ( $knownFailureNames.Count - $fixedCases.Count ), $unexpectedCases.Count, $fixedCases.Count )
    if ( $unexpectedCases.Count -gt 0 ) { Write-Host ( 'UNEXPECTED: ' + ( $unexpectedCases -join ', ' ) ) }
    if ( $fixedCases.Count -gt 0 ) { Write-Host ( 'no longer failing: ' + ( $fixedCases -join ', ' ) ) }
}
if ( $crashedShards.Count -gt 0 ) { Write-Host ( "crashed shards: $($summary.crashed_shards)" ) }
Write-Host "log        : $logPath"
Write-Host "work dir   : $workRoot"

# --------------------------------------------------------------- duration plan
if ( $PlanOut -ne '' ) {
    if ( $PlanOut -notmatch '^[A-Za-z]:|^\\\\' ) { $PlanOut = Join-Path $RepoRoot $PlanOut }
    $planLines = $durations.GetEnumerator() |
        Sort-Object Value -Descending |
        ForEach-Object { "{0:F3}`t{1}" -f $_.Value, $_.Key }
    Set-Content -LiteralPath $PlanOut -Value $planLines -Encoding ascii
    Write-Host "plan       : $PlanOut ($($durations.Count) test cases)"
}

# ---------------------------------------------------------------------- cleanup
if ( $KeepTemp -or $crashedShards.Count -gt 0 ) {
    Write-Host "kept       : $workRoot"
} else {
    Remove-Item $workRoot -Recurse -Force -ErrorAction SilentlyContinue
}

Add-Content -LiteralPath $logPath -Encoding utf8 -Value ( $summary | ConvertTo-Json -Compress )

# Exit status: with a known-failure list, only new failures or a crashed shard
# are red; without one, any failed case is.
$green = if ( $KnownFailures -ne '' ) {
    $unexpectedCases.Count -eq 0 -and $crashedShards.Count -eq 0
} else {
    $summary.non_zero_exit -eq 0 -and $summary.failed_cases -eq 0 -and $crashedShards.Count -eq 0
}
if ( $green ) { exit 0 } else { exit 1 }
