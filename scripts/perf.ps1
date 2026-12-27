#Requires -Version 7.6

# !!  AI CONTAMINATED SCRIPT but it works !!
<#
.SYNOPSIS
    Reads rview2 perf reports (include/dbg/metrics.hpp, schema 5 and up) and prints the numbers a step's
    "Done when" names: medians across the reports given, deltas against a base set, PASS/FAIL against budgets.
.EXAMPLE
    ./scripts/perf.ps1 <run>/perf/quit-Distribution-1795693670.json
    ./scripts/perf.ps1 (Get-ChildItem <run>/perf/quit-*.json | Sort-Object LastWriteTime | Select-Object -Last 3)
    ./scripts/perf.ps1 'perf/a3/*.json' -Base 'perf/s1/*.json'
    ./scripts/perf.ps1 'perf/g7/*.json' -Budget scripts/budgets/poc.json
.NOTES
    A budget file is JSON. Each key is a dotted path into the report, each value its maximum, or
    { "min": <n> } / { "max": <n> }: { "frames.steady.work_ms.p99": 6.5, "jobs.full": 0, "frames.steady.n": { "min": 1000 } }
    Every number shown is the median across the reports given. The report's percentiles are bucket upper
    edges, 32 buckets per power of two: up to about 3 % high, and a change under about 3 % is not a change.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory, Position = 0)]
    [string[]] $Path,

    [string[]] $Base,

    [string] $Budget,

    [string] $Phase = 'steady',

    [int] $Worst = 3
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

function Read-Reports([string[]] $Patterns) {
    $list = [System.Collections.Generic.List[object]]::new()
    foreach ($p in $Patterns) {
        foreach ($item in (Get-Item -Path $p)) {
            $json = Get-Content -Raw -LiteralPath $item.FullName | ConvertFrom-Json -AsHashtable
            if (-not $json.Contains('schema') -or [int]$json['schema'] -lt 5) {
                throw "$($item.FullName): not a perf report of schema 5 or later"
            }
            $list.Add(@{ Name = $item.Name; Data = $json })
        }
    }
    if ($list.Count -eq 0) { throw "no reports match: $($Patterns -join ', ')" }
    return , $list
}

function Get-Field($Data, [string] $Dotted) {
    $cur = $Data
    foreach ($key in $Dotted.Split('.')) {
        if ($cur -isnot [System.Collections.IDictionary] -or -not $cur.Contains($key)) { return $null }
        $cur = $cur[$key]
    }
    return $cur
}

function Get-Median($Reports, [string] $Dotted) {
    $vals = [System.Collections.Generic.List[double]]::new()
    foreach ($r in $Reports) {
        $v = Get-Field $r.Data $Dotted
        if ($null -ne $v -and $v -isnot [System.Collections.IDictionary] -and $v -isnot [array]) { $vals.Add([double]$v) }
    }
    if ($vals.Count -eq 0) { return $null }
    $vals.Sort()
    $mid = [int][Math]::Floor($vals.Count / 2)
    if ($vals.Count % 2 -eq 1) { return $vals[$mid] }
    return ($vals[$mid - 1] + $vals[$mid]) / 2.0
}

function Format-Num($v) {
    if ($null -eq $v) { return '-' }
    if ($v -eq [Math]::Floor($v) -and [Math]::Abs($v) -lt 1e12) { return ('{0:0}' -f $v) }
    return ('{0:0.0000}' -f $v)
}

function Format-Delta($new, $old) {
    if ($null -eq $new -or $null -eq $old) { return '' }
    if ($old -eq 0) { if ($new -eq 0) { return '0' } else { return 'new' } }
    return ('{0:+0.0;-0.0;0.0} %' -f (100.0 * ($new - $old) / $old))
}

# the run's identity: comparing a capped run with an uncapped one, or two configs, compares nothing
function Get-Identity($Report) {
    $d = $Report.Data
    return '{0} / bench {1} / nocap {2} / schema {3}' -f (Get-Field $d 'build.config'), (Get-Field $d 'bench.mode'), (Get-Field $d 'bench.nocap'), (Get-Field $d 'schema')
}

$runs = Read-Reports $Path
$bases = if ($null -ne $Base -and $Base.Count -gt 0) { Read-Reports $Base } else { $null }

$ids = @($runs | ForEach-Object { Get-Identity $_ } | Select-Object -Unique)
Write-Host ("{0} report(s): {1}; phase {2}" -f $runs.Count, ($ids -join ' | '), $Phase)
if ($ids.Count -gt 1) { Write-Host 'warning: the reports were not made the same way' -ForegroundColor Yellow }
if ($null -ne $bases) {
    $bids = @($bases | ForEach-Object { Get-Identity $_ } | Select-Object -Unique)
    Write-Host ("{0} base report(s): {1}" -f $bases.Count, ($bids -join ' | '))
    if (($bids -join '|') -ne ($ids -join '|')) { Write-Host 'warning: base and new were not made the same way' -ForegroundColor Yellow }
}

$rows = [System.Collections.Generic.List[object]]::new()
foreach ($r in @(
        @('frames', "frames.$Phase.n"),
        @('quiet %', "frames.$Phase.quiet_pct"),
        @('work p50 ms', "frames.$Phase.work_ms.p50"),
        @('work p99 ms', "frames.$Phase.work_ms.p99"),
        @('work p99.9 ms', "frames.$Phase.work_ms.p999"),
        @('work max ms', "frames.$Phase.work_ms.max"),
        @('interval p50 ms', "frames.$Phase.interval_ms.p50"),
        @('interval p99 ms', "frames.$Phase.interval_ms.p99"),
        @('interval max ms', "frames.$Phase.interval_ms.max"),
        @('intervals over 16.67 ms', "frames.$Phase.interval_ms.over_16_67"),
        @('intervals over 33.33 ms', "frames.$Phase.interval_ms.over_33_33"),
        @('gpu p50 ms', "gpu_ms.$Phase.p50"),
        @('gpu p99 ms', "gpu_ms.$Phase.p99"),
        @('jobs: queue full', 'jobs.full'),
        @('jobs: high queue depth p99', 'jobs.queue_depth.high.p99'),
        @('jobs: wake p99 ms', 'jobs.wake_ms.p99'),
        @('jobs: high run p99 ms', 'jobs.run_ms.high.p99'),
        @('sim: ticks', 'sim.ticks'),
        @('sim: dropped', 'sim.dropped'),
        @('sim: tick p50 ms', 'sim.tick_ms.p50'),
        @('sim: tick p99 ms', 'sim.tick_ms.p99'),
        @('sim: tick max ms', 'sim.tick_ms.max'),
        @('sim: late p99 ms', 'sim.late_ms.p99'),
        @('working set peak MB', 'memory.working_set_mb.peak'),
        @('vk used peak MB', 'memory.vk_used_mb.peak'))) {
    $rows.Add($r)
}

# the frame's stages, in mstage order as the first report lists them
$stageNames = @()
$st = Get-Field $runs[0].Data "frames.$Phase.stages_ms"
if ($st -is [System.Collections.IDictionary]) { $stageNames = @($st.Keys) }

$fmt = '{0,-30} {1,10} {2,10} {3,10}'
Write-Host ''
Write-Host ($fmt -f 'field', 'value', $(if ($bases) { 'base' } else { '' }), $(if ($bases) { 'delta' } else { '' }))
foreach ($r in $rows) {
    $v = Get-Median $runs $r[1]
    if ($null -eq $v) { continue } # a schema 5 report has no sim section
    $b = if ($bases) { Get-Median $bases $r[1] } else { $null }
    Write-Host ($fmt -f $r[0], (Format-Num $v), $(if ($bases) { Format-Num $b } else { '' }), $(if ($bases) { Format-Delta $v $b } else { '' }))
}

Write-Host ''
$sfmt = '{0,-12} {1,9} {2,9} {3,9} {4,10} {5,10}'
Write-Host ($sfmt -f 'stage', 'p50 ms', 'p99 ms', 'max ms', $(if ($bases) { 'base p99' } else { '' }), $(if ($bases) { 'delta' } else { '' }))
foreach ($s in $stageNames) {
    $p = "frames.$Phase.stages_ms.$s"
    $p99 = Get-Median $runs "$p.p99"
    $b99 = if ($bases) { Get-Median $bases "$p.p99" } else { $null }
    Write-Host ($sfmt -f $s, (Format-Num (Get-Median $runs "$p.p50")), (Format-Num $p99), (Format-Num (Get-Median $runs "$p.max")), $(if ($bases) { Format-Num $b99 } else { '' }), $(if ($bases) { Format-Delta $p99 $b99 } else { '' }))
}

# the worst frames of the first report, with the stages that made them
$worstList = Get-Field $runs[0].Data 'worst'
if ($Worst -gt 0 -and $null -ne $worstList -and @($worstList).Count -gt 0) {
    Write-Host ''
    Write-Host "worst frames in $($runs[0].Name):"
    foreach ($w in @($worstList | Select-Object -First $Worst)) {
        $top = @($w['stages_ms'].GetEnumerator() | Sort-Object { [double]$_.Value } -Descending | Select-Object -First 3 | ForEach-Object { '{0} {1}' -f $_.Key, (Format-Num ([double]$_.Value)) })
        Write-Host ('  frame {0} ({1}): work {2} ms, interval {3} ms; {4}' -f $w['frame'], $w['phase'], (Format-Num ([double]$w['work_ms'])), (Format-Num ([double]$w['interval_ms'])), ($top -join ', '))
    }
}

if (-not [string]::IsNullOrEmpty($Budget)) {
    $limits = Get-Content -Raw -LiteralPath $Budget | ConvertFrom-Json -AsHashtable
    $pass = 0
    $total = 0
    Write-Host ''
    foreach ($entry in $limits.GetEnumerator()) {
        $total++
        $v = Get-Median $runs $entry.Key
        $lim = $entry.Value
        $min = $null
        $max = $null
        if ($lim -is [System.Collections.IDictionary]) {
            if ($lim.Contains('min')) { $min = [double]$lim['min'] }
            if ($lim.Contains('max')) { $max = [double]$lim['max'] }
        }
        else {
            $max = [double]$lim
        }
        $ok = $null -ne $v -and ($null -eq $max -or $v -le $max) -and ($null -eq $min -or $v -ge $min)
        $bound = (@($(if ($null -ne $min) { ">= $(Format-Num $min)" }), $(if ($null -ne $max) { "<= $(Format-Num $max)" })) | Where-Object { $_ }) -join ', '
        if ($ok) { $pass++ }
        Write-Host ('{0} {1}: {2} ({3})' -f $(if ($ok) { 'PASS' } else { 'FAIL' }), $entry.Key, (Format-Num $v), $bound) -ForegroundColor $(if ($ok) { 'Green' } else { 'Red' })
    }
    Write-Host "$pass of $total budgets PASS"
    if ($pass -ne $total) { exit 1 }
}
