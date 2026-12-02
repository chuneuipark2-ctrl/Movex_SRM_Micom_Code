$path = 'D:\01. SW 개발건\01. MX_SRM_App_Ver_4.4_260507 (Auto_teaching 반영)\Core\Src\Efficient_Drive_Function.c'
$raw = Get-Content -LiteralPath $path -Encoding UTF8
$inBlock = $false
$stack = New-Object System.Collections.ArrayList
$lineNo = 0
foreach ($line in $raw) {
    $lineNo++
    $i = 0
    $chars = $line.ToCharArray()
    while ($i -lt $chars.Length) {
        if (-not $inBlock -and $i -lt ($chars.Length - 1) -and $chars[$i] -eq '/' -and $chars[$i+1] -eq '/') {
            break
        }
        if (-not $inBlock -and $i -lt ($chars.Length - 1) -and $chars[$i] -eq '/' -and $chars[$i+1] -eq '*') {
            $inBlock = $true
            $i += 2
            continue
        }
        if ($inBlock -and $i -lt ($chars.Length - 1) -and $chars[$i] -eq '*' -and $chars[$i+1] -eq '/') {
            $inBlock = $false
            $i += 2
            continue
        }
        if ($inBlock) { $i++; continue }
        if ($chars[$i] -eq '{') {
            [void]$stack.Add("$lineNo|$($line.Trim())")
        }
        elseif ($chars[$i] -eq '}') {
            if ($stack.Count -eq 0) {
                Write-Output "EXTRA_CLOSE line $lineNo : $($line.Trim())"
            } else {
                $stack.RemoveAt($stack.Count - 1)
            }
        }
        $i++
    }
}
Write-Output "UNCLOSED_COUNT=$($stack.Count)"
foreach ($s in $stack) { Write-Output "UNCLOSED $s" }
