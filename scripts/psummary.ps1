function pack-summary {
    $files = @(
        Get-ChildItem -LiteralPath 'pack' -File -Force |
            Where-Object { -not $_.Name.StartsWith('.') } |
            Sort-Object -Property Name
    )

    foreach ($file in $files) {
        $name = "pack/$($file.Name)"

        & gawk -v BINMODE=3 -v "name=$name" '
            {
                if (RT == "\n") ++lf
                if (FNR == 2) second = $0
                last = $0
            }
            END {
                printf "%s: %d lines | %s ... %s\n", name, lf, second, last
            }
        ' -- $file.FullName
    }
}