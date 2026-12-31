<#
.SYNOPSIS
    把 TCRepoBranch 的自定义列集合一次性写进 Total Commander 的 wincmd.ini。

.DESCRIPTION
    免去在 TC「配置自定义列」里一列一列点 [+] 的麻烦。默认写入两套：
      「仓库信息」      分支 / 类型 / Remote URL / 仓库根
      「仓库信息(完整)」 大小 / 修改日期 / 属性 + 上面四列（相当于 full 视图 + 仓库信息）
    其中 大小/修改日期/属性 用的是 TC 内置 tc 插件的字段，字段名取自 TC「选择插件字段」
    对话框里的实际列表（size / writedate / attributestr），不是猜的。

    安全保障：
    - 写入前自动备份 wincmd.ini（同目录 wincmd.ini.bak-yyyyMMdd-HHmmss）
    - 保留 ini 原编码（UTF-16LE / UTF-8 / 系统 ANSI 自动识别），写完回读校验
    - 幂等：同名集合已存在则原地更新，不重复追加
    - TC 正在运行时拒绝写入（TC 退出时会重写 ini），除非 -Force

.PARAMETER IniPath
    wincmd.ini 路径，默认 %APPDATA%\GHISLER\wincmd.ini

.PARAMETER Only
    只写某一套：简版 或 完整；不填则两套都写

.PARAMETER Force
    TC 正在运行也照样写入

.PARAMETER DryRun
    只打印将写入的内容，不改文件

.PARAMETER Restore
    从最近一次备份还原 wincmd.ini

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install-columns.ps1
#>
[CmdletBinding()]
param(
    [string]$IniPath = (Join-Path $env:APPDATA 'GHISLER\wincmd.ini'),
    [ValidateSet('', '简版', '完整')]
    [string]$Only = '',
    [switch]$Force,
    [switch]$DryRun,
    [switch]$Restore
)

$ErrorActionPreference = 'Stop'

# ---- 列定义 ----
# Plugin 写 'tc' 表示 TC 内置插件；Caption 是列标题，Width 是列宽。
# Widths 的前两个值固定对应 TC 自动加的「名称」「扩展名」两列。
$sets = @(
    @{
        Name    = '仓库信息'
        Base    = '90,20'
        Columns = @(
            @{ Plugin = 'tcrepobranch'; Field = 'Branch';    Caption = '分支';       Width = '110' }
            @{ Plugin = 'tcrepobranch'; Field = 'RepoType';  Caption = '类型';       Width = '60'  }
            @{ Plugin = 'tcrepobranch'; Field = 'RemoteUrl'; Caption = 'Remote URL'; Width = '220' }
            @{ Plugin = 'tcrepobranch'; Field = 'RepoRoot';  Caption = '仓库根';     Width = '200' }
        )
    },
    @{
        Name    = '仓库信息(完整)'
        Base    = '90,20'
        Columns = @(
            @{ Plugin = 'tc';           Field = 'size';         Caption = '大小';       Width = '80'  }
            @{ Plugin = 'tc';           Field = 'writedate';    Caption = '修改日期';   Width = '80'  }
            @{ Plugin = 'tc';           Field = 'attributestr'; Caption = '属性';       Width = '60'  }
            @{ Plugin = 'tcrepobranch'; Field = 'Branch';       Caption = '分支';       Width = '110' }
            @{ Plugin = 'tcrepobranch'; Field = 'RepoType';     Caption = '类型';       Width = '60'  }
            @{ Plugin = 'tcrepobranch'; Field = 'RemoteUrl';    Caption = 'Remote URL'; Width = '220' }
            @{ Plugin = 'tcrepobranch'; Field = 'RepoRoot';     Caption = '仓库根';     Width = '200' }
        )
    }
)
if ($Only -eq '简版') { $sets = @($sets | Where-Object { $_.Name -eq '仓库信息' }) }
if ($Only -eq '完整') { $sets = @($sets | Where-Object { $_.Name -eq '仓库信息(完整)' }) }

function Get-IniEncoding([string]$path) {
    $b = [IO.File]::ReadAllBytes($path)
    if ($b.Length -ge 2 -and $b[0] -eq 0xFF -and $b[1] -eq 0xFE) {
        return @{ Encoding = [Text.Encoding]::Unicode; Kind = 'UTF-16LE' }
    }
    if ($b.Length -ge 3 -and $b[0] -eq 0xEF -and $b[1] -eq 0xBB -and $b[2] -eq 0xBF) {
        return @{ Encoding = (New-Object Text.UTF8Encoding($true)); Kind = 'UTF-8 BOM' }
    }
    $cp = [Globalization.CultureInfo]::CurrentCulture.TextInfo.ANSICodePage
    return @{ Encoding = [Text.Encoding]::GetEncoding($cp); Kind = "ANSI (CP$cp)" }
}

function Test-TcRunning {
    return [bool](Get-Process -Name 'TOTALCMD', 'TOTALCMD64' -ErrorAction SilentlyContinue)
}

if ($Restore) {
    $bak = Get-ChildItem -LiteralPath (Split-Path -Parent $IniPath) -Filter ((Split-Path -Leaf $IniPath) + '.bak-*') |
           Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $bak) { throw "找不到 $IniPath 的备份文件。" }
    if ((Test-TcRunning) -and -not $Force) { throw "TC 正在运行，请先关闭再还原。" }
    Copy-Item -LiteralPath $bak.FullName -Destination $IniPath -Force
    Write-Host "已从 $($bak.Name) 还原。" -ForegroundColor Green
    return
}

if (-not (Test-Path -LiteralPath $IniPath)) { throw "找不到 ini：$IniPath" }

if ((Test-TcRunning) -and -not $Force -and -not $DryRun) {
    throw @"
TC 正在运行，写入会被覆盖。

TC 退出时会把内存里的配置整体写回 ini，所以请：
  1. 先关闭 Total Commander
  2. 再运行本脚本
"@
}

$encInfo = Get-IniEncoding $IniPath
$enc = $encInfo.Encoding
$text = [IO.File]::ReadAllText($IniPath, $enc)
$hadTrailingNewline = $text.EndsWith("`r`n") -or $text.EndsWith("`n")
$lines = [Collections.Generic.List[string]]::new()
$lines.AddRange([string[]]($text -split "`r?`n"))
while ($lines.Count -gt 0 -and $lines[$lines.Count - 1] -eq '') { $lines.RemoveAt($lines.Count - 1) }

$secStart = $lines.IndexOf('[CustomFields]')
if ($secStart -lt 0) {
    $lines.Add('[CustomFields]')
    $secStart = $lines.Count - 1
    Write-Host "ini 里没有 [CustomFields] 段，已在末尾新建。" -ForegroundColor Yellow
}

$written = @()
foreach ($set in $sets) {
    # 每轮都重新定位，因为上一轮插入过行
    $secEnd = $lines.Count - 1
    for ($i = $secStart + 1; $i -lt $lines.Count; $i++) {
        if ($lines[$i].StartsWith('[')) { $secEnd = $i - 1; break }
    }

    $titlesLine = -1
    $titles = @()
    for ($i = $secStart + 1; $i -le $secEnd; $i++) {
        if ($lines[$i] -match '^Titles=(.*)$') { $titlesLine = $i; $titles = $Matches[1] -split '\|'; break }
    }

    $idx = 0
    for ($k = 0; $k -lt $titles.Count; $k++) {
        if ($titles[$k].Trim() -eq $set.Name) { $idx = $k + 1; break }
    }
    if ($idx -eq 0) {
        $titles = @($titles + $set.Name)
        $idx = $titles.Count
    }

    $headers  = ($set.Columns | ForEach-Object { $_.Caption }) -join '\n'
    $contents = ($set.Columns | ForEach-Object { "[=$($_.Plugin).$($_.Field)]" }) -join '\n'
    $widths   = $set.Base + ',' + (($set.Columns | ForEach-Object { $_.Width }) -join ',')

    $newKeys = [ordered]@{
        "Headers$idx"  = $headers
        "Contents$idx" = $contents
        "Widths$idx"   = $widths
        "Options$idx"  = '-1|1'
    }

    foreach ($k in @($newKeys.Keys)) {
        for ($i = $secEnd; $i -gt $secStart; $i--) {
            if ($lines[$i] -match ('^' + [regex]::Escape($k) + '=')) { $lines.RemoveAt($i); $secEnd-- }
        }
    }

    # 删除行之后索引会前移，重新定位段尾与 Titles 行
    $secEnd = $lines.Count - 1
    for ($i = $secStart + 1; $i -lt $lines.Count; $i++) {
        if ($lines[$i].StartsWith('[')) { $secEnd = $i - 1; break }
    }
    $titlesLine = -1
    for ($i = $secStart + 1; $i -le $secEnd; $i++) {
        if ($lines[$i] -match '^Titles=') { $titlesLine = $i; break }
    }

    # 先改 Titles，再插入，否则插入会移动 Titles 行号
    if ($titlesLine -ge 0) { $lines[$titlesLine] = 'Titles=' + ($titles -join '|') }

    $insertAt = if ($titlesLine -ge 0) { $titlesLine } else { $secEnd + 1 }
    $i = $insertAt
    foreach ($k in $newKeys.Keys) { $lines.Insert($i, "$k=$($newKeys[$k])"); $i++ }
    if ($titlesLine -lt 0) { $lines.Insert($i, 'Titles=' + ($titles -join '|')) }

    $written += [pscustomobject]@{ Name = $set.Name; Index = $idx; Keys = $newKeys }

    Write-Host ""
    Write-Host "列集合「$($set.Name)」= 索引 $idx" -ForegroundColor Cyan
    "  Contents$idx=$contents"
    "  Widths$idx=$widths"
}

$autoLoadOk = $false
for ($j = $secStart + 1; $j -lt $lines.Count; $j++) {
    if ($lines[$j] -match '^AutoLoad=1$') { $autoLoadOk = $true; break }
}
if (-not $autoLoadOk) { $lines.Insert($secStart + 1, 'AutoLoad=1') }

Write-Host ""
if ($DryRun) {
    Write-Host "（-DryRun：未改动文件）" -ForegroundColor Yellow
    return
}

$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$bakPath = "$IniPath.bak-$stamp"
Copy-Item -LiteralPath $IniPath -Destination $bakPath -Force
Write-Host "已备份原文件：$bakPath" -ForegroundColor DarkGray

$newText = ($lines -join "`r`n")
if ($hadTrailingNewline) { $newText += "`r`n" }
[IO.File]::WriteAllText($IniPath, $newText, $enc)

$check = [IO.File]::ReadAllText($IniPath, $enc)
$fail = @()
foreach ($w in $written) {
    foreach ($k in $w.Keys.Keys) {
        if ($check -notmatch ('(?m)^' + [regex]::Escape($k) + '=' + [regex]::Escape($w.Keys[$k]) + '\r?$')) { $fail += $k }
    }
}
if ($fail.Count -gt 0) {
    Write-Host "回读到的实际内容：" -ForegroundColor Yellow
    foreach ($k in $fail) {
        $shown = ($check -split "`r?`n" | Where-Object { $_ -like "$k=*" } | Select-Object -First 1)
        "  [$k] 实际=[$shown]"
    }
    Copy-Item -LiteralPath $bakPath -Destination $IniPath -Force
    throw ("回读校验失败（$($fail -join ', ')，编码 $($encInfo.Kind)），已自动回滚到备份。")
}

Write-Host "写入成功，回读校验通过（编码 $($encInfo.Kind)）。" -ForegroundColor Green
Write-Host ""
Write-Host "下一步：启动 TC，在列头右键选对应集合，或命令框输入：" -ForegroundColor Cyan
foreach ($w in $written) { "  cm_SrcCustomView$($w.Index)   -> $($w.Name)" }
Write-Host ""
Write-Host "还原：powershell -ExecutionPolicy Bypass -File .\install-columns.ps1 -Restore"
