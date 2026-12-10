#Requires -Version 7.6
<#
.SYNOPSIS
    Atomic, whitespace-tolerant SEARCH/REPLACE and NEW FILE applier for LLM edits.
.EXAMPLE
    Get-Clipboard | ./scripts/apply.ps1 -Check
    Get-Clipboard | ./scripts/apply.ps1
    ./scripts/apply.ps1 reply.txt -Allow include/dbg/metrics.hpp, include/vkwind.hpp
    ./scripts/apply.ps1 -Check -Hot -Allow src/core/vkrenderer.cpp
.NOTES
    -Hot refuses every line a block adds to a C++ or Slang file that breaks the header's hot-path rules
    ($hotRules below; $hotExt lists the extensions). A line that only moves, inside a block or from one
    block to another in the same run, is not new. A line that has to stay passes when it ends with
    // hot-ok: <reason>. Review each one.
#>
[CmdletBinding()]
param(
    [Parameter(Position = 0)]
    [string] $Path,

    [Parameter(ValueFromPipeline)]
    [AllowEmptyString()]
    [string] $InputLine,

    [string[]] $Allow,

    [switch] $Check,

    [switch] $NoDiff,

    [switch] $Hot
)

begin {
    Set-StrictMode -Version Latest
    $ErrorActionPreference = 'Stop'
    $piped = [System.Collections.Generic.List[string]]::new()

    function Normalize-RelPath([string] $P) {
        return (($P.Trim() -replace '\\', '/') -replace '^\./', '')
    }

    function Read-FileState([string] $FullPath) {
        $bytes = [System.IO.File]::ReadAllBytes($FullPath)
        $hasBom = ($bytes.Length -ge 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF)
        $offset = if ($hasBom) { 3 } else { 0 }
        $raw = [System.Text.Encoding]::UTF8.GetString($bytes, $offset, $bytes.Length - $offset)

        $eol = if ($raw.Contains("`r`n")) { "`r`n" } else { "`n" }
        $norm = $raw.Replace("`r`n", "`n")
        $trailingNl = $norm.EndsWith("`n")

        $lines = [System.Collections.Generic.List[string]]::new()
        if ($norm.Length -gt 0) {
            $body = if ($trailingNl) { $norm.Substring(0, $norm.Length - 1) } else { $norm }
            foreach ($l in ($body -split "`n")) {
                $lines.Add($l)
            }
        }

        return @{
            FullPath   = $FullPath
            Lines      = $lines
            Eol        = $eol
            HasBom     = $hasBom
            TrailingNl = $trailingNl
            IsNew      = $false
        }
    }

    function Write-FileState([hashtable] $State) {
        $dir = [System.IO.Path]::GetDirectoryName($State.FullPath)
        if (-not [string]::IsNullOrEmpty($dir)) {
            $null = [System.IO.Directory]::CreateDirectory($dir)
        }
        $content = ($State.Lines -join $State.Eol)
        if ($State.TrailingNl -and $State.Lines.Count -gt 0) {
            $content += $State.Eol
        }
        [System.IO.File]::WriteAllText(
            $State.FullPath,
            $content,
            [System.Text.UTF8Encoding]::new($State.HasBom)
        )
    }

    function Find-BlockMatches(
        [System.Collections.Generic.List[string]] $FileLines,
        [System.Collections.Generic.List[string]] $SearchLines
    ) {
        $n = $SearchLines.Count
        if ($n -eq 0) {
            throw 'Empty SEARCH block. Use NEW FILE with <<<<<<< NEW to create a file.'
        }

        $maxStart = $FileLines.Count - $n

        # Tier 1: exact line-by-line ordinal match
        $hits = [System.Collections.Generic.List[int[]]]::new()
        for ($i = 0; $i -le $maxStart; $i++) {
            $ok = $true
            for ($k = 0; $k -lt $n; $k++) {
                if (-not [string]::Equals($FileLines[$i + $k], $SearchLines[$k], [System.StringComparison]::Ordinal)) {
                    $ok = $false; break
                }
            }
            if ($ok) { $hits.Add([int[]]@($i, ($i + $n - 1))) }
        }
        if ($hits.Count -gt 0) { return @{ Mode = 'exact'; Matches = $hits } }

        # Tier 2: ignore trailing whitespace (handles spaces on blank lines)
        for ($i = 0; $i -le $maxStart; $i++) {
            $ok = $true
            for ($k = 0; $k -lt $n; $k++) {
                if (-not [string]::Equals($FileLines[$i + $k].TrimEnd(), $SearchLines[$k].TrimEnd(), [System.StringComparison]::Ordinal)) {
                    $ok = $false; break
                }
            }
            if ($ok) { $hits.Add([int[]]@($i, ($i + $n - 1))) }
        }
        if ($hits.Count -gt 0) { return @{ Mode = 'trim-end'; Matches = $hits } }

        # Tier 3: indentation-agnostic line-by-line match
        for ($i = 0; $i -le $maxStart; $i++) {
            $ok = $true
            for ($k = 0; $k -lt $n; $k++) {
                if (-not [string]::Equals($FileLines[$i + $k].Trim(), $SearchLines[$k].Trim(), [System.StringComparison]::Ordinal)) {
                    $ok = $false; break
                }
            }
            if ($ok) { $hits.Add([int[]]@($i, ($i + $n - 1))) }
        }
        if ($hits.Count -gt 0) { return @{ Mode = 'indent-adapted'; Matches = $hits } }

        # Tier 4: ignore blank/whitespace-only lines (requires at least 2 non-blank anchors)
        $nbSearch = [System.Collections.Generic.List[string]]::new()
        foreach ($s in $SearchLines) {
            $t = $s.Trim()
            if ($t.Length -gt 0) { $nbSearch.Add($t) }
        }
        if ($nbSearch.Count -ge 2) {
            for ($i = 0; $i -lt $FileLines.Count; $i++) {
                if (-not [string]::Equals($FileLines[$i].Trim(), $nbSearch[0], [System.StringComparison]::Ordinal)) {
                    continue
                }
                $pos = $i
                $matched = 1
                while ($matched -lt $nbSearch.Count -and ($pos + 1) -lt $FileLines.Count) {
                    $pos++
                    $t = $FileLines[$pos].Trim()
                    if ($t.Length -eq 0) { continue }
                    if ([string]::Equals($t, $nbSearch[$matched], [System.StringComparison]::Ordinal)) {
                        $matched++
                    }
                    else {
                        break
                    }
                }
                if ($matched -eq $nbSearch.Count) {
                    $hits.Add([int[]]@($i, $pos))
                }
            }
            if ($hits.Count -gt 0) { return @{ Mode = 'blank-lines-ignored'; Matches = $hits } }
        }

        return @{ Mode = 'none'; Matches = $hits }
    }

    function Adapt-Indentation(
        [System.Collections.Generic.List[string]] $FileLines,
        [int] $StartIdx,
        [int] $EndIdx,
        [System.Collections.Generic.List[string]] $SearchLines,
        [System.Collections.Generic.List[string]] $ReplaceLines
    ) {
        $sFirst = $null
        foreach ($s in $SearchLines) { if ($s.Trim().Length -gt 0) { $sFirst = $s; break } }
        $fFirst = $null
        for ($i = $StartIdx; $i -le $EndIdx; $i++) {
            if ($FileLines[$i].Trim().Length -gt 0) { $fFirst = $FileLines[$i]; break }
        }
        if ($null -eq $sFirst -or $null -eq $fFirst) { return ,$ReplaceLines }

        $sLead = if ($sFirst -match '^([ \t]*)') { $Matches[1] } else { '' }
        $fLead = if ($fFirst -match '^([ \t]*)') { $Matches[1] } else { '' }
        if ($sLead -ceq $fLead) { return ,$ReplaceLines }

        $adapted = [System.Collections.Generic.List[string]]::new($ReplaceLines.Count)

        if ($fLead -match '^\t+$' -and $sLead -match '^ +$') {
            # Model converted tabs to spaces; convert leading spaces back to tabs
            $tabWidth = [Math]::Max(1, [int][Math]::Round($sLead.Length / $fLead.Length))
            foreach ($r in $ReplaceLines) {
                if ($r.Trim().Length -eq 0) { $adapted.Add(''); continue }
                if ($r -match '^( +)(.*)$') {
                    $tabs = [int][Math]::Floor($Matches[1].Length / $tabWidth)
                    $rem  = $Matches[1].Length % $tabWidth
                    $adapted.Add(("`t" * $tabs) + (' ' * $rem) + $Matches[2])
                }
                else {
                    $adapted.Add($r)
                }
            }
            return ,$adapted
        }

        if ($fLead.StartsWith($sLead, [System.StringComparison]::Ordinal)) {
            $delta = $fLead.Substring($sLead.Length)
            foreach ($r in $ReplaceLines) {
                $adapted.Add($(if ($r.Trim().Length -eq 0) { '' } else { $delta + $r }))
            }
            return ,$adapted
        }

        if ($sLead.StartsWith($fLead, [System.StringComparison]::Ordinal)) {
            $delta = $sLead.Substring($fLead.Length)
            foreach ($r in $ReplaceLines) {
                if ($r.StartsWith($delta, [System.StringComparison]::Ordinal)) {
                    $adapted.Add($r.Substring($delta.Length))
                }
                else {
                    $adapted.Add($r)
                }
            }
            return ,$adapted
        }

        return ,$ReplaceLines
    }

    # -Hot: the header's hot-path rules as patterns. they run on code with its string literals emptied and
    # its // comment cut off, case-sensitive on purpose (NEW FILE is not heap new)
    $hotRules = [ordered]@{
        'std::function'       = '\bstd::(move_only_)?function\b'
        'shared ownership'    = '\bstd::(shared_ptr|weak_ptr|make_shared)\b'
        'virtual'             = '\bvirtual\b'
        'RTTI'                = '\b(dynamic_cast|typeid)\b'
        'std::string'         = '\bstd::w?string\b'
        'node container'      = '\bstd::(unordered_map|unordered_set|unordered_multimap|map|set|multimap|multiset|list|forward_list|deque)\b'
        'heap new'            = '\bnew\b(?!\s*\()'
        'heap delete'         = '(?<!=\s*)\bdelete\b'
        'malloc family'       = '(?<![\w.>])(std::)?(malloc|calloc|realloc|free)\s*\('
        'vector growth'       = '\.(push_back|emplace_back|resize|reserve|insert|assign)\s*\('
        'exception'           = '\b(throw|try|catch)\b'
        'lock'                = '\bstd::(mutex|recursive_mutex|timed_mutex|shared_mutex|lock_guard|unique_lock|scoped_lock|shared_lock|condition_variable(_any)?|counting_semaphore|binary_semaphore)\b|(\.|->)lock\s*\('
        'sleep'               = '\b(SDL_Delay|SDL_DelayNS|sleep_for|sleep_until|Sleep)\s*\('
        'console or file I/O' = '\bstd::(cout|cerr|clog|endl|ofstream|ifstream|fstream)\b|\b(printf|fprintf|puts|fopen)\s*\(|#\s*include\s*<(iostream|fstream)>'
    }

    # the rules read C++ and Slang. in a .ps1, CMake or JSON line they mean something else ($new is not heap new)
    $hotExt = [System.Collections.Generic.HashSet[string]]::new(
        [string[]] @('.c', '.cc', '.cpp', '.cxx', '.cppm', '.ixx', '.h', '.hh', '.hpp', '.hxx', '.inl', '.ipp', '.slang'),
        [System.StringComparer]::OrdinalIgnoreCase)

    # the lines a block adds: replacement lines left once the SEARCH lines are matched off by trimmed text,
    # each SEARCH line used once. code that only moves or re-indents is not new
    function Get-AddedLines(
        [System.Collections.Generic.List[string]] $SearchLines,
        [System.Collections.Generic.List[string]] $ReplaceLines
    ) {
        $pool = [System.Collections.Generic.Dictionary[string, int]]::new([System.StringComparer]::Ordinal)
        if ($null -ne $SearchLines) {
            foreach ($s in $SearchLines) {
                $t = $s.Trim()
                if ($pool.ContainsKey($t)) { $pool[$t]++ } else { $pool[$t] = 1 }
            }
        }
        $added = [System.Collections.Generic.List[string]]::new()
        foreach ($r in $ReplaceLines) {
            $t = $r.Trim()
            if ($t.Length -eq 0) { continue }
            if ($pool.ContainsKey($t) -and $pool[$t] -gt 0) { $pool[$t]--; continue }
            $added.Add($r)
        }
        return ,$added
    }

    function Test-HotLines([string] $Rel, [int] $Block, [System.Collections.Generic.List[string]] $Lines) {
        $found = [System.Collections.Generic.List[string]]::new()
        foreach ($line in $Lines) {
            if ($line.Contains('// hot-ok:', [System.StringComparison]::Ordinal)) { continue }
            $code = [regex]::Replace($line, '"(\\.|[^"\\])*"', '""')
            $code = [regex]::Replace($code, '//.*$', '')
            foreach ($rule in $hotRules.GetEnumerator()) {
                if ([regex]::IsMatch($code, $rule.Value)) {
                    $found.Add("  Block #$Block $Rel [$($rule.Key)]: $($line.Trim())")
                }
            }
        }
        return ,$found
    }
}

process {
    if ($PSBoundParameters.ContainsKey('InputLine')) {
        $piped.Add($InputLine)
    }
}

end {
    $psPath = $ExecutionContext.SessionState.Path

    if (-not [string]::IsNullOrEmpty($Path)) {
        $resolvedIn = $psPath.GetUnresolvedProviderPathFromPSPath($Path)
        $rawInput = [System.IO.File]::ReadAllText($resolvedIn)
    }
    elseif ($piped.Count -gt 0) {
        $rawInput = $piped -join "`n"
    }
    else {
        $rawInput = Get-Clipboard -Raw
        if ([string]::IsNullOrWhiteSpace($rawInput)) {
            throw 'No input provided. Pass a file path, pipe stdin, or copy edits to the clipboard.'
        }
    }

    $inLines = $rawInput.Replace("`r`n", "`n").Replace("`r", "`n") -split "`n"

    $ops = [System.Collections.Generic.List[hashtable]]::new()
    $state = 'Idle'
    $currentFile = $null
    $fenceLen = 0
    $divPattern = ''
    $endPattern = ''
    $blockLine = 0
    $searchBuf = $null
    $replaceBuf = $null

    for ($i = 0; $i -lt $inLines.Length; $i++) {
        $line = $inLines[$i]

        switch ($state) {
            'Idle' {
                if ($line -match '^\s*(?:\*{2})?(NEW\s+FILE|FILE)(?:\*{2})?\s*:\s*`?([^`\r\n]+?)`?\s*$') {
                    $currentFile = Normalize-RelPath $Matches[2]
                }
                elseif ($line -match '^(<{7,})\s+(SEARCH|NEW)\s*$') {
                    if ([string]::IsNullOrEmpty($currentFile)) {
                        throw "Input line $($i + 1): Found '$($line.Trim())' without a preceding FILE: or NEW FILE: header."
                    }
                    $fenceLen = $Matches[1].Length
                    $blockLine = $i + 1
                    $replaceBuf = [System.Collections.Generic.List[string]]::new()
                    if ($Matches[2] -eq 'NEW') {
                        $state = 'New'
                        $endPattern = '^' + ('>' * $fenceLen) + '\s+END\s*$'
                    }
                    else {
                        $state = 'Search'
                        $searchBuf = [System.Collections.Generic.List[string]]::new()
                        $divPattern = '^' + ('=' * $fenceLen) + '\s*$'
                        $endPattern = '^' + ('>' * $fenceLen) + '\s+REPLACE\s*$'
                    }
                }
            }
            'Search' {
                if ($line -match $divPattern) {
                    $state = 'Replace'
                }
                else {
                    $searchBuf.Add($line)
                }
            }
            'Replace' {
                if ($line -match $endPattern) {
                    $ops.Add(@{
                        Kind      = 'Replace'
                        File      = $currentFile
                        Search    = $searchBuf
                        Replace   = $replaceBuf
                        InputLine = $blockLine
                    })
                    $state = 'Idle'
                }
                else {
                    $replaceBuf.Add($line)
                }
            }
            'New' {
                if ($line -match $endPattern) {
                    $ops.Add(@{
                        Kind      = 'New'
                        File      = $currentFile
                        Replace   = $replaceBuf
                        InputLine = $blockLine
                    })
                    $state = 'Idle'
                }
                else {
                    $replaceBuf.Add($line)
                }
            }
        }
    }

    if ($state -ne 'Idle') {
        throw "Unterminated $state block starting at input line $blockLine (expected closing marker of length $fenceLen)."
    }
    if ($ops.Count -eq 0) {
        throw 'No SEARCH/REPLACE or NEW FILE blocks found in input.'
    }

    $allowSet = $null
    if ($null -ne $Allow -and $Allow.Count -gt 0) {
        $allowSet = [System.Collections.Generic.HashSet[string]]::new([System.StringComparer]::Ordinal)
        foreach ($a in $Allow) { [void] $allowSet.Add((Normalize-RelPath $a)) }
    }

    # Validate and stage every operation in memory before touching disk
    $staged = [ordered]@{}
    $report = [System.Collections.Generic.List[string]]::new()
    $hotFound = [System.Collections.Generic.List[string]]::new()
    $hotChecked = 0
    $hotBlocks = [System.Collections.Generic.List[hashtable]]::new()

    for ($idx = 0; $idx -lt $ops.Count; $idx++) {
        $op = $ops[$idx]
        $rel = $op.File

        if ($rel.StartsWith('pack/', [System.StringComparison]::OrdinalIgnoreCase)) {
            throw "Block #$($idx + 1): Refusing to edit cut-out '$rel'. Target the real source file."
        }
        if ($null -ne $allowSet -and -not $allowSet.Contains($rel)) {
            throw "Block #$($idx + 1): '$rel' is outside -Allow ($($Allow -join ', '))."
        }

        $full = $psPath.GetUnresolvedProviderPathFromPSPath($rel)

        if ($op.Kind -eq 'New') {
            if ([System.IO.File]::Exists($full) -and -not $staged.Contains($rel)) {
                throw "Block #$($idx + 1): NEW FILE target '$rel' already exists."
            }
            $staged[$rel] = @{
                FullPath   = $full
                Lines      = $op.Replace
                Eol        = "`n"
                HasBom     = $false
                TrailingNl = $true
                IsNew      = $true
            }
            if ($Hot -and $hotExt.Contains([System.IO.Path]::GetExtension($rel))) {
                $hotBlocks.Add(@{ Rel = $rel; Block = $idx + 1; Added = (Get-AddedLines $null $op.Replace); Removed = $null })
            }
            $report.Add("  [NEW] $rel ($($op.Replace.Count) lines)")
            continue
        }

        if (-not $staged.Contains($rel)) {
            if (-not [System.IO.File]::Exists($full)) {
                throw "Block #$($idx + 1): File not found: '$rel'."
            }
            $staged[$rel] = Read-FileState $full
        }

        $fileState = $staged[$rel]
        $res = Find-BlockMatches $fileState.Lines $op.Search

        if ($res.Matches.Count -eq 0) {
            $longest = ($op.Search | Sort-Object { $_.Trim().Length } -Descending | Select-Object -First 1).Trim()
            $hint = ''
            if ($longest.Length -ge 8) {
                for ($li = 0; $li -lt $fileState.Lines.Count; $li++) {
                    if ($fileState.Lines[$li].Contains($longest, [System.StringComparison]::Ordinal)) {
                        $hint = "`n  Nearest line in $rel is line $($li + 1): $($fileState.Lines[$li].Trim())"
                        break
                    }
                }
            }
            throw "Block #$($idx + 1) (input line $($op.InputLine)) failed to match in '$rel'.$hint"
        }

        if ($res.Matches.Count -gt 1) {
            $locs = ($res.Matches | ForEach-Object { $_[0] + 1 }) -join ', '
            throw "Block #$($idx + 1) (input line $($op.InputLine)) is ambiguous in '$rel': matched $($res.Matches.Count) places (lines $locs). Add more context lines."
        }

        $startIdx = $res.Matches[0][0]
        $endIdx   = $res.Matches[0][1]
        $finalReplace = $op.Replace
        if ($res.Mode -in 'indent-adapted', 'blank-lines-ignored') {
            $finalReplace = Adapt-Indentation $fileState.Lines $startIdx $endIdx $op.Search $op.Replace
        }
        if ($Hot -and $hotExt.Contains([System.IO.Path]::GetExtension($rel))) {
            $hotBlocks.Add(@{ Rel = $rel; Block = $idx + 1; Added = (Get-AddedLines $op.Search $finalReplace); Removed = (Get-AddedLines $finalReplace $op.Search) })
        }

        $fileState.Lines.RemoveRange($startIdx, $endIdx - $startIdx + 1)
        if ($finalReplace.Count -gt 0) {
            $fileState.Lines.InsertRange($startIdx, $finalReplace)
        }

        $tag = if ($res.Mode -eq 'exact') { 'ok' } else { $res.Mode }
        $report.Add("  [$tag] $rel`:$($startIdx + 1)-$($endIdx + 1) (-$($endIdx - $startIdx + 1) +$($finalReplace.Count))")
    }

    # nothing is written when the gate refuses: this runs before -Check reports and before any write
    if ($Hot) {
        # a line one block removes and another adds is moved code, not new (a function moved to its own file)
        $moved = [System.Collections.Generic.Dictionary[string, int]]::new([System.StringComparer]::Ordinal)
        foreach ($hb in $hotBlocks) {
            if ($null -eq $hb.Removed) { continue }
            foreach ($r in $hb.Removed) {
                $t = $r.Trim()
                if ($moved.ContainsKey($t)) { $moved[$t]++ } else { $moved[$t] = 1 }
            }
        }
        foreach ($hb in $hotBlocks) {
            $fresh = [System.Collections.Generic.List[string]]::new()
            foreach ($a in $hb.Added) {
                $t = $a.Trim()
                if ($moved.ContainsKey($t) -and $moved[$t] -gt 0) { $moved[$t]--; continue }
                $fresh.Add($a)
            }
            $hotChecked += $fresh.Count
            foreach ($m in (Test-HotLines $hb.Rel $hb.Block $fresh)) { $hotFound.Add($m) }
        }
        if ($hotFound.Count -gt 0) {
            throw "-Hot refused $($hotFound.Count) added line(s):`n$($hotFound -join "`n")`nFix them, or end a line that has to stay with // hot-ok: <reason>."
        }
        $report.Add("  [hot] $hotChecked added C++ or Slang line(s) checked, none refused")
    }

    if ($Check) {
        Write-Host "Dry-run OK ($($ops.Count) block(s) across $($staged.Count) file(s)):" -ForegroundColor Cyan
        $report | ForEach-Object { Write-Host $_ }
        return
    }

    $modifiedRel = [System.Collections.Generic.List[string]]::new()
    $createdRel  = [System.Collections.Generic.List[string]]::new()

    foreach ($entry in $staged.GetEnumerator()) {
        Write-FileState $entry.Value
        if ($entry.Value.IsNew) { $createdRel.Add($entry.Key) } else { $modifiedRel.Add($entry.Key) }
    }

    Write-Host "Applied $($ops.Count) block(s) to $($staged.Count) file(s):" -ForegroundColor Green
    $report | ForEach-Object { Write-Host $_ }

    if (-not $NoDiff -and $modifiedRel.Count -gt 0 -and (Get-Command git -ErrorAction Ignore)) {
        git diff --stat -- @modifiedRel
    }
    if ($createdRel.Count -gt 0) {
        Write-Host "Created: $($createdRel -join ', ')" -ForegroundColor Yellow
    }
}