<#
.SYNOPSIS
    把 TCRepoBranch 的自定义列集合一次性写进 Total Commander 的 wincmd.ini。

.DESCRIPTION
    免去在 TC「配置 - 自定义列」里一列一列点 [+] 的麻烦。
    - 写入前自动备份 wincmd.ini（同目录 wincmd.ini.bak-yyyyMMdd-HHmmss）
    - 保留 ini 原编码（UTF-16LE / UTF-8 / 系统 ANSI 自动识别），写完回读校验
    - 幂等：同名集合已存在则原地更新，不重复追加
    - TC 正在运行时拒绝写入（TC 退出时会重写 ini，会把改动覆盖掉），除非 -Force

.PARAMETER IniPath
    wincmd.ini 路径，默认 %APPDATA%\GHISLER\wincmd.ini

.PARAMETER SetName
    列集合名称，默认「仓库信息」

.PARAMETER Force
    TC 正在运行也照样写入（仅在你自己确认会重启 TC 时使用）

.PARAMETER DryRun
    只打印将写入的内容，不改文件

.PARAMETER Restore
    从最近一次备份还原 wincmd.ini

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install-columns.ps1

.EXAMPLE
    powershell -ExecutionPolicy Bypass -File .\install-columns.ps1 -DryRun
#>
[CmdletBinding()]
param(
    [string]$IniPath = (Join-Path $env:APPDATA 'GHISLER\wincmd.ini'),
    [string]$SetName = '仓库信息',
    [switch]$Force,
    [switch]$DryRun,
    [switch]$Restore
)

$ErrorActionPreference = 'Stop'

# ---- 列定义：插件字段名 -> (列标题, 宽度) ----
# 只用本插件自己的字段，全部经过探针实测；TC 会自动在最前面加「名称」「扩展名」两列，
# 所以 Widths 前两个数值对应这两列，后面才是下面这些列。
$columns = @(
    @{ Field = 'Branch';    Header = '分支';      Width = '110' }
    @{ Field = 'RepoType';  Header = '类型';      Width = '60'  }
    @{ Field = 'RemoteUrl'; Header = 'Remote URL'; Width = '220' }
    @{ Field = 'RepoRoot';  Header = '仓库根';    Width = '200' }
)
$pluginName = 'tcrepobranch'
$defaultWidths = '90,20'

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

# ---------- 还原 ----------
if ($Restore) {
    $bak = Get-ChildItem -LiteralPath (Split-Path -Parent $IniPath) -Filter ((Split-Path -Leaf $IniPath) + '.bak-*') |
           Sort-Object LastWriteTime -Descending | Select-Object -First 1
    if (-not $bak) { throw "找不到 $IniPath 的备份文件。" }
    if ((Test-TcRunning) -and -not $Force) { throw "TC 正在运行，请先关闭再还原（或加 -Force 自行承担）。" }
    Copy-Item -LiteralPath $bak.FullName -Destination $IniPath -Force
    Write-Host "已从 $($bak.Name) 还原。" -ForegroundColor Green
    return
}

if (-not (Test-Path -LiteralPath $IniPath)) { throw "找不到 ini：$IniPath" }

# ---------- 安全门禁 ----------
$tcRunning = Test-TcRunning
if ($tcRunning -and -not $Force -and -not $DryRun) {
    throw @"
TC 正在运行，写入会被覆盖。

TC 退出时会把内存里的配置整体写回 ini，所以请：
  1. 先关闭 Total Commander（或直接在 TC 菜单里退出）
  2. 再运行本脚本
  （若你已确认会立刻重启 TC，可加 -Force 强行写入；风险是 TC 退出时可能覆盖）
"@
}

# ---------- 读 ini ----------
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
$secEnd = $lines.Count - 1
for ($i = $secStart + 1; $i -lt $lines.Count; $i++) {
    if ($lines[$i].StartsWith('[')) { $secEnd = $i - 1; break }
}

# ---------- 定位集合编号 ----------
$titlesLine = -1
$titles = @()
for ($i = $secStart + 1; $i -le $secEnd; $i++) {
    if ($lines[$i] -match '^Titles=(.*)$') { $titlesLine = $i; $titles = $Matches[1] -split '\|'; break }
}

$idx = 0
for ($k = 0; $k -lt $titles.Count; $k++) {
    if ($titles[$k].Trim() -eq $SetName) { $idx = $k + 1; break }
}
if ($idx -eq 0) {
    $titles = @($titles + $SetName)
    $idx = $titles.Count
}

# ---------- 组装 key 值 ----------
$headers  = ($columns | ForEach-Object { $_.Header }) -join '\n'
$contents = ($columns | ForEach-Object { "[=$pluginName.$($_.Field)]" }) -join '\n'
$widths   = $defaultWidths + ',' + (($columns | ForEach-Object { $_.Width }) -join ',')
$options  = '-1|1'

$newKeys = [ordered]@{
    "Headers$idx"  = $headers
    "Contents$idx" = $contents
    "Widths$idx"   = $widths
    "Options$idx"  = $options
}

# 移除该编号已有的同名 key（做到幂等）
foreach ($k in @($newKeys.Keys)) {
    for ($i = $secEnd; $i -gt $secStart; $i--) {
        if ($lines[$i] -match ('^' + [regex]::Escape($k) + '=')) { $lines.RemoveAt($i); $secEnd-- }
    }
}

# 删除行之后所有索引都会前移，重新定位段尾与 Titles 行，避免写错位置
$secEnd = $lines.Count - 1
for ($i = $secStart + 1; $i -lt $lines.Count; $i++) {
    if ($lines[$i].StartsWith('[')) { $secEnd = $i - 1; break }
}
$titlesLine = -1
for ($i = $secStart + 1; $i -le $secEnd; $i++) {
    if ($lines[$i] -match '^Titles=') { $titlesLine = $i; break }
}

# 先更新 Titles（原有集合名全部保留），再插入新行——顺序不能反，否则插入会移动 Titles 行号
if ($titlesLine -ge 0) {
    $lines[$titlesLine] = 'Titles=' + ($titles -join '|')
}

# 插入位置：有 Titles 行就插在它前面（保持 TC 的习惯顺序），否则插在段末
$insertAt = if ($titlesLine -ge 0) { $titlesLine } else { $secEnd + 1 }
$i = $insertAt
foreach ($k in $newKeys.Keys) { $lines.Insert($i, "$k=$($newKeys[$k])"); $i++ }

if ($titlesLine -lt 0) {
    $lines.Insert($i, 'Titles=' + ($titles -join '|'))
}

# AutoLoad=1 保证启动就加载
$autoLoadOk = $false
for ($j = $secStart + 1; $j -lt $lines.Count; $j++) {
    if ($lines[$j] -match '^AutoLoad=1$') { $autoLoadOk = $true; break }
}
if (-not $autoLoadOk) { $lines.Insert($secStart + 1, 'AutoLoad=1') }

Write-Host ""
Write-Host "列集合「$SetName」= 索引 $idx，将写入以下内容：" -ForegroundColor Cyan
"  Headers$idx=$headers"
"  Contents$idx=$contents"
"  Widths$idx=$widths"
"  Options$idx=$options"
"  Titles=$($titles -join '|')"
Write-Host ""

if ($DryRun) {
    Write-Host "（-DryRun：未改动文件）" -ForegroundColor Yellow
    return
}

# ---------- 备份 + 写回 ----------
$stamp = Get-Date -Format 'yyyyMMdd-HHmmss'
$bakPath = "$IniPath.bak-$stamp"
Copy-Item -LiteralPath $IniPath -Destination $bakPath -Force
Write-Host "已备份原文件：$bakPath" -ForegroundColor DarkGray

$newText = ($lines -join "`r`n")
if ($hadTrailingNewline) { $newText += "`r`n" }
[IO.File]::WriteAllText($IniPath, $newText, $enc)

# ---------- 回读校验 ----------
$check = [IO.File]::ReadAllText($IniPath, $enc)
$fail = @()
foreach ($k in $newKeys.Keys) {
    if ($check -notmatch ('(?m)^' + [regex]::Escape($k) + '=' + [regex]::Escape($newKeys[$k]) + '\r?$')) { $fail += $k }
}
if ($check -notmatch ('(?m)^Titles=' + [regex]::Escape($titles -join '|') + '\r?$')) { $fail += 'Titles' }
if ($fail.Count -gt 0) {
    Write-Host "回读到的实际内容：" -ForegroundColor Yellow
    foreach ($k in $fail) {
        $shown = ($check -split "`r?`n" | Where-Object { $_ -like "$k=*" } | Select-Object -First 1)
        "  [$k] 期望长度=$($newKeys[$k].Length) 实际=[$shown]"
    }
    Copy-Item -LiteralPath $bakPath -Destination $IniPath -Force
    throw ("回读校验失败（$($fail -join ', ')，编码 $($encInfo.Kind)），已自动回滚到备份。")
}

Write-Host "写入成功，回读校验通过（编码 $($encInfo.Kind)）。" -ForegroundColor Green
Write-Host ""
Write-Host "下一步：" -ForegroundColor Cyan
Write-Host "  1. 启动 Total Commander"
Write-Host "  2. 在任意面板按右键 -> 视图/自定义列，选「$SetName」"
Write-Host "     或直接在命令框输入：cm_SrcCustomView$idx"
Write-Host "  3. 进到 SVN / Git 工作副本目录，四列会自动填上"
Write-Host ""
Write-Host "想还原：powershell -ExecutionPolicy Bypass -File .\install-columns.ps1 -Restore"
