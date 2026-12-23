param(
    [string]$TargetExe = "",
    [string]$WorkingDir = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

# ---------------------------------------------------------------------------
# Paths & Build Resolution (BreadDevelopment preferred -> Development fallback)
# ---------------------------------------------------------------------------
$toolsDir = if (![string]::IsNullOrWhiteSpace($PSScriptRoot)) { $PSScriptRoot } else { (Get-Location).Path }
$repoRoot = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($toolsDir, ".."))

$breadDir = Join-Path $repoRoot "x64\BreadDevelopment"
$devDir   = Join-Path $repoRoot "x64\Development"
$breadGui = Join-Path $breadDir "qTinecmaTool.exe"
$devGui   = Join-Path $devDir "qTinecmaTool.exe"

if (Test-Path -LiteralPath $breadGui -PathType Leaf) {
    $activeBuildName = "BreadDevelopment"
    $activeBinDir    = $breadDir
    $toolGui         = $breadGui
} elseif (Test-Path -LiteralPath $devGui -PathType Leaf) {
    $activeBuildName = "Development"
    $activeBinDir    = $devDir
    $toolGui         = $devGui
} else {
    $activeBuildName = "未构建"
    $activeBinDir    = $breadDir
    $toolGui         = $breadGui
}

$toolCmd = Join-Path $activeBinDir "TinecmaToolcmd.exe"
$toolCmdX86 = Join-Path $activeBinDir "x86\TinecmaToolcmd.exe"
if (!(Test-Path -LiteralPath $toolCmdX86 -PathType Leaf)) {
    $toolCmdX86 = Join-Path $repoRoot "Win32\Development\TinecmaToolcmd.exe"
}
$breadMcpExe = Join-Path $activeBinDir "replaylab\BreadMCP.exe"
$uiScript    = Join-Path $toolsDir "launch_df_ui.py"
$docGuide    = Join-Path $repoRoot "docs\Bread_DF_工具使用说明书.md"
$desktopDir  = [System.IO.Path]::Combine($env:USERPROFILE, "Desktop")

$configDir   = Join-Path $env:LOCALAPPDATA "TinecmaTool"
$configFile  = Join-Path $configDir "df_launcher_config.json"
$runtimeCfg  = Join-Path $env:TEMP "tinecma_launch_cfg.json"

# ---------------------------------------------------------------------------
# Helpers: Admin check, WeGame detection, Config persistence, RDC discovery
# ---------------------------------------------------------------------------
function Test-IsAdministrator {
    try {
        $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
        $principal = New-Object Security.Principal.WindowsPrincipal($identity)
        return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
    } catch {
        return $false
    }
}

function Find-WeGameExecutable {
    $candidates = @(
        "F:\WeGame\wegame.exe",
        "D:\WeGame\wegame.exe",
        "E:\WeGame\wegame.exe",
        "C:\WeGame\wegame.exe",
        "C:\Program Files (x86)\WeGame\wegame.exe",
        "C:\Program Files\WeGame\wegame.exe"
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c -PathType Leaf) { return $c }
    }
    try {
        $regPaths = @(
            "HKLM:\SOFTWARE\WOW6432Node\Tencent\WeGame",
            "HKLM:\SOFTWARE\Tencent\WeGame",
            "HKCU:\Software\Tencent\WeGame"
        )
        foreach ($rp in $regPaths) {
            $item = Get-ItemProperty -Path $rp -ErrorAction SilentlyContinue
            if ($item) {
                foreach ($prop in @("InstallPath", "Path", "ClientPath")) {
                    if ($item.PSObject.Properties.Name -contains $prop) {
                        $val = [string]$item.$prop
                        if (![string]::IsNullOrWhiteSpace($val)) {
                            $exe = if ($val.EndsWith(".exe", [System.StringComparison]::OrdinalIgnoreCase)) { $val } else { Join-Path $val "wegame.exe" }
                            if (Test-Path -LiteralPath $exe -PathType Leaf) { return $exe }
                        }
                    }
                }
            }
        }
    } catch {}
    return "F:\WeGame\wegame.exe"
}

function Load-UserConfig {
    $defaults = [ordered]@{
        mode            = "DF_WEGAME"
        wegameExe       = (Find-WeGameExecutable)
        wegameWorkDir   = ""
        customExe       = ""
        customWorkDir   = ""
        commandLine     = ""
        hookChildren    = $true
        autoTrigger     = $true
        disableVulkan   = $true
        keepOpen        = $true
        lastRdcDir      = $desktopDir
    }
    if (Test-Path -LiteralPath $configFile -PathType Leaf) {
        try {
            $raw = [System.IO.File]::ReadAllText($configFile, [System.Text.Encoding]::UTF8)
            $loaded = $raw | ConvertFrom-Json
            foreach ($k in @($defaults.Keys)) {
                if ($loaded.PSObject.Properties.Name -contains $k) {
                    $defaults[$k] = $loaded.$k
                }
            }
        } catch {}
    }
    if ([string]::IsNullOrWhiteSpace($defaults.wegameWorkDir) -and ![string]::IsNullOrWhiteSpace($defaults.wegameExe)) {
        $defaults.wegameWorkDir = [System.IO.Path]::GetDirectoryName($defaults.wegameExe)
    }
    return $defaults
}

function Save-UserConfig {
    param($cfg)
    try {
        if (!(Test-Path -LiteralPath $configDir)) {
            New-Item -ItemType Directory -Path $configDir -Force | Out-Null
        }
        $json = $cfg | ConvertTo-Json -Depth 4
        [System.IO.File]::WriteAllText($configFile, $json, (New-Object System.Text.UTF8Encoding($false)))
    } catch {}
}

function Get-ActiveBreadInstanceCount {
    $count = 0
    $instRoot = Join-Path $env:LOCALAPPDATA "ReplayLab\ipc-v2\instances"
    if (Test-Path -LiteralPath $instRoot) {
        $files = Get-ChildItem -Path $instRoot -Filter "instance.json" -Recurse -ErrorAction SilentlyContinue
        foreach ($f in $files) {
            try {
                $obj = (Get-Content -LiteralPath $f.FullName -Raw -ErrorAction SilentlyContinue) | ConvertFrom-Json
                if ($obj -and ($obj.stopped -eq $false)) {
                    $count++
                }
            } catch {}
        }
    }
    return $count
}

function Get-DefaultCaptureDir {
    $uiConfig = Join-Path $env:APPDATA "qTinecmaTool\UI.config"
    if (Test-Path -LiteralPath $uiConfig -PathType Leaf) {
        try {
            $raw = [System.IO.File]::ReadAllText($uiConfig, [System.Text.Encoding]::UTF8)
            foreach ($key in @("TemporaryCaptureDirectory", "DefaultCaptureSaveDirectory")) {
                if ($raw -match ('"' + $key + '"\s*:\s*"([^"]+)"')) {
                    $val = $matches[1].Replace('\\', '\').Trim()
                    if (![string]::IsNullOrWhiteSpace($val)) {
                        return $val
                    }
                }
            }
        } catch {}
    }
    return (Join-Path $env:TEMP "RenderDoc")
}

function Find-LatestRdc {
    param([string]$ExtraDir = "")
    $searchDirs = New-Object System.Collections.Generic.List[string]
    foreach ($d in @($ExtraDir, $desktopDir, (Join-Path $env:TEMP "TinecmaTool"), (Join-Path $env:TEMP "RenderDoc"), $repoRoot)) {
        if (![string]::IsNullOrWhiteSpace($d) -and (Test-Path -LiteralPath $d) -and !$searchDirs.Contains($d)) {
            $searchDirs.Add($d)
        }
    }
    $found = @()
    foreach ($dir in $searchDirs) {
        $items = Get-ChildItem -LiteralPath $dir -Filter "*.rdc" -File -ErrorAction SilentlyContinue
        if ($items) { $found += $items }
    }
    if ($found.Count -gt 0) {
        return ($found | Sort-Object LastWriteTime -Descending | Select-Object -First 1).FullName
    }
    return $null
}

$script:cfg = Load-UserConfig
if (![string]::IsNullOrWhiteSpace($TargetExe)) {
    $script:cfg.mode = "CUSTOM"
    $script:cfg.customExe = $TargetExe
    $script:cfg.customWorkDir = if (![string]::IsNullOrWhiteSpace($WorkingDir)) { $WorkingDir } else { [System.IO.Path]::GetDirectoryName($TargetExe) }
}

# ---------------------------------------------------------------------------
# Color Palette (Matching Steam-Cod Dark Control Center)
# ---------------------------------------------------------------------------
$cBgForm   = [System.Drawing.Color]::FromArgb(32, 33, 36)
$cBgGroup  = [System.Drawing.Color]::FromArgb(40, 42, 48)
$cBgInput  = [System.Drawing.Color]::FromArgb(24, 25, 28)
$cAccent   = [System.Drawing.Color]::FromArgb(0, 215, 160)
$cGreen    = [System.Drawing.Color]::FromArgb(100, 220, 160)
$cCyan     = [System.Drawing.Color]::FromArgb(100, 215, 255)
$cYellow   = [System.Drawing.Color]::FromArgb(255, 205, 90)
$cOrange   = [System.Drawing.Color]::FromArgb(255, 140, 100)
$cRed      = [System.Drawing.Color]::FromArgb(255, 100, 100)
$cMuted    = [System.Drawing.Color]::FromArgb(185, 185, 190)
$cBtnGray  = [System.Drawing.Color]::FromArgb(60, 64, 75)

# ---------------------------------------------------------------------------
# Form Setup
# ---------------------------------------------------------------------------
$form = New-Object System.Windows.Forms.Form
$form.Text = "TinecmaTool (DF + Bread) - 图形抓帧启动控制中心"
$form.Size = New-Object System.Drawing.Size(748, 782)
$form.StartPosition = "CenterScreen"
$form.FormBorderStyle = "FixedDialog"
$form.MaximizeBox = $false
$form.MinimizeBox = $true
$form.BackColor = $cBgForm
$form.ForeColor = [System.Drawing.Color]::White
$form.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5)

# 1. Title Banner
$lblTitle = New-Object System.Windows.Forms.Label
$lblTitle.Location = New-Object System.Drawing.Point(24, 14)
$lblTitle.Size = New-Object System.Drawing.Size(690, 28)
$lblTitle.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 13, [System.Drawing.FontStyle]::Bold)
$lblTitle.ForeColor = $cAccent
$lblTitle.Text = "TinecmaTool (DF + Bread) - 图形抓帧启动控制中心"
$form.Controls.Add($lblTitle)

$lblSub = New-Object System.Windows.Forms.Label
$lblSub.Location = New-Object System.Drawing.Point(26, 43)
$lblSub.Size = New-Object System.Drawing.Size(690, 20)
$lblSub.ForeColor = $cMuted
$lblSub.Text = "支持《三角洲行动》(WeGame 子进程捕获) 与自定义 D3D12 目标程序启动、环境体检及 .rdc 快捷回放"
$form.Controls.Add($lblSub)

# 2. GroupBox: 目标模式与启动路径 (Target Mode & Path)
$grpTarget = New-Object System.Windows.Forms.GroupBox
$grpTarget.Location = New-Object System.Drawing.Point(24, 70)
$grpTarget.Size = New-Object System.Drawing.Size(684, 188)
$grpTarget.Text = " 选项 1：目标模式与路径配置 (Target & Launch Path) "
$grpTarget.ForeColor = [System.Drawing.Color]::FromArgb(210, 210, 210)
$grpTarget.BackColor = $cBgGroup

$rbModeWeGame = New-Object System.Windows.Forms.RadioButton
$rbModeWeGame.Location = New-Object System.Drawing.Point(16, 22)
$rbModeWeGame.Size = New-Object System.Drawing.Size(330, 24)
$rbModeWeGame.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5, [System.Drawing.FontStyle]::Bold)
$rbModeWeGame.ForeColor = $cCyan
$rbModeWeGame.Text = "DF / WeGame 模式 (推荐 · 自动捕获子进程)"
$grpTarget.Controls.Add($rbModeWeGame)

$rbModeCustom = New-Object System.Windows.Forms.RadioButton
$rbModeCustom.Location = New-Object System.Drawing.Point(360, 22)
$rbModeCustom.Size = New-Object System.Drawing.Size(280, 24)
$rbModeCustom.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5, [System.Drawing.FontStyle]::Bold)
$rbModeCustom.ForeColor = $cYellow
$rbModeCustom.Text = "自定义目标程序 (通用 EXE)"
$grpTarget.Controls.Add($rbModeCustom)

$lblExe = New-Object System.Windows.Forms.Label
$lblExe.Location = New-Object System.Drawing.Point(16, 54)
$lblExe.Size = New-Object System.Drawing.Size(82, 22)
$lblExe.Text = "目标程序:"
$grpTarget.Controls.Add($lblExe)

$txtExe = New-Object System.Windows.Forms.TextBox
$txtExe.Location = New-Object System.Drawing.Point(102, 52)
$txtExe.Size = New-Object System.Drawing.Size(478, 24)
$txtExe.BackColor = $cBgInput
$txtExe.ForeColor = [System.Drawing.Color]::White
$grpTarget.Controls.Add($txtExe)

$btnBrowseExe = New-Object System.Windows.Forms.Button
$btnBrowseExe.Location = New-Object System.Drawing.Point(588, 50)
$btnBrowseExe.Size = New-Object System.Drawing.Size(80, 27)
$btnBrowseExe.Text = "浏览..."
$btnBrowseExe.BackColor = $cBtnGray
$btnBrowseExe.ForeColor = [System.Drawing.Color]::White
$btnBrowseExe.FlatStyle = "Flat"
$btnBrowseExe.FlatAppearance.BorderSize = 0
$btnBrowseExe.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTarget.Controls.Add($btnBrowseExe)

$lblWorkDir = New-Object System.Windows.Forms.Label
$lblWorkDir.Location = New-Object System.Drawing.Point(16, 86)
$lblWorkDir.Size = New-Object System.Drawing.Size(82, 22)
$lblWorkDir.Text = "工作目录:"
$grpTarget.Controls.Add($lblWorkDir)

$txtWorkDir = New-Object System.Windows.Forms.TextBox
$txtWorkDir.Location = New-Object System.Drawing.Point(102, 84)
$txtWorkDir.Size = New-Object System.Drawing.Size(478, 24)
$txtWorkDir.BackColor = $cBgInput
$txtWorkDir.ForeColor = [System.Drawing.Color]::White
$grpTarget.Controls.Add($txtWorkDir)

$btnBrowseDir = New-Object System.Windows.Forms.Button
$btnBrowseDir.Location = New-Object System.Drawing.Point(588, 82)
$btnBrowseDir.Size = New-Object System.Drawing.Size(80, 27)
$btnBrowseDir.Text = "浏览..."
$btnBrowseDir.BackColor = $cBtnGray
$btnBrowseDir.ForeColor = [System.Drawing.Color]::White
$btnBrowseDir.FlatStyle = "Flat"
$btnBrowseDir.FlatAppearance.BorderSize = 0
$btnBrowseDir.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTarget.Controls.Add($btnBrowseDir)

$lblArgs = New-Object System.Windows.Forms.Label
$lblArgs.Location = New-Object System.Drawing.Point(16, 118)
$lblArgs.Size = New-Object System.Drawing.Size(82, 22)
$lblArgs.Text = "启动参数:"
$grpTarget.Controls.Add($lblArgs)

$txtArgs = New-Object System.Windows.Forms.TextBox
$txtArgs.Location = New-Object System.Drawing.Point(102, 116)
$txtArgs.Size = New-Object System.Drawing.Size(566, 24)
$txtArgs.BackColor = $cBgInput
$txtArgs.ForeColor = [System.Drawing.Color]::White
$grpTarget.Controls.Add($txtArgs)

$lblTargetTip = New-Object System.Windows.Forms.Label
$lblTargetTip.Location = New-Object System.Drawing.Point(16, 146)
$lblTargetTip.Size = New-Object System.Drawing.Size(652, 36)
$lblTargetTip.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 8.8)
$lblTargetTip.ForeColor = $cGreen
$grpTarget.Controls.Add($lblTargetTip)

$form.Controls.Add($grpTarget)

# 3. GroupBox: 捕获选项 (Capture Options)
$grpOpts = New-Object System.Windows.Forms.GroupBox
$grpOpts.Location = New-Object System.Drawing.Point(24, 264)
$grpOpts.Size = New-Object System.Drawing.Size(684, 96)
$grpOpts.Text = " 选项 2：捕获与注入参数 (Capture Options) "
$grpOpts.ForeColor = [System.Drawing.Color]::FromArgb(210, 210, 210)
$grpOpts.BackColor = $cBgGroup

$chkHookChildren = New-Object System.Windows.Forms.CheckBox
$chkHookChildren.Location = New-Object System.Drawing.Point(16, 24)
$chkHookChildren.Size = New-Object System.Drawing.Size(340, 24)
$chkHookChildren.ForeColor = [System.Drawing.Color]::FromArgb(230, 235, 240)
$chkHookChildren.Text = "捕获子进程 (Capture Child Processes)"
$grpOpts.Controls.Add($chkHookChildren)

$chkAutoTrigger = New-Object System.Windows.Forms.CheckBox
$chkAutoTrigger.Location = New-Object System.Drawing.Point(366, 24)
$chkAutoTrigger.Size = New-Object System.Drawing.Size(305, 24)
$chkAutoTrigger.ForeColor = [System.Drawing.Color]::FromArgb(230, 235, 240)
$chkAutoTrigger.Text = "打开后自动触发 Launch 启动目标"
$grpOpts.Controls.Add($chkAutoTrigger)

$chkDisableVulkan = New-Object System.Windows.Forms.CheckBox
$chkDisableVulkan.Location = New-Object System.Drawing.Point(16, 56)
$chkDisableVulkan.Size = New-Object System.Drawing.Size(650, 24)
$chkDisableVulkan.ForeColor = $cMuted
$chkDisableVulkan.Text = "禁用 Vulkan 1.44 捕获层 (DISABLE_VULKAN_TINECMATOOL_CAPTURE_1_44=1，DF 推荐开启)"
$grpOpts.Controls.Add($chkDisableVulkan)

$form.Controls.Add($grpOpts)

# 4. GroupBox: 环境体检与快捷工具箱 (Pre-flight Check & Quick Tools)
$grpTools = New-Object System.Windows.Forms.GroupBox
$grpTools.Location = New-Object System.Drawing.Point(24, 366)
$grpTools.Size = New-Object System.Drawing.Size(684, 214)
$grpTools.Text = " 环境体检与快捷工具箱 (Pre-flight Check & Quick Tools) "
$grpTools.ForeColor = [System.Drawing.Color]::FromArgb(210, 210, 210)
$grpTools.BackColor = $cBgGroup

$lblPreflight = New-Object System.Windows.Forms.Label
$lblPreflight.Location = New-Object System.Drawing.Point(16, 22)
$lblPreflight.Size = New-Object System.Drawing.Size(652, 22)
$lblPreflight.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 8.8, [System.Drawing.FontStyle]::Bold)
$lblPreflight.ForeColor = $cCyan
$grpTools.Controls.Add($lblPreflight)

# Row 1
$btnOpenRdc = New-Object System.Windows.Forms.Button
$btnOpenRdc.Location = New-Object System.Drawing.Point(16, 50)
$btnOpenRdc.Size = New-Object System.Drawing.Size(208, 36)
$btnOpenRdc.Text = "[打开 RDC] 选择截帧回放"
$btnOpenRdc.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5, [System.Drawing.FontStyle]::Bold)
$btnOpenRdc.BackColor = [System.Drawing.Color]::FromArgb(0, 130, 85)
$btnOpenRdc.ForeColor = [System.Drawing.Color]::White
$btnOpenRdc.FlatStyle = "Flat"
$btnOpenRdc.FlatAppearance.BorderSize = 0
$btnOpenRdc.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnOpenRdc)

$btnLatestRdc = New-Object System.Windows.Forms.Button
$btnLatestRdc.Location = New-Object System.Drawing.Point(238, 50)
$btnLatestRdc.Size = New-Object System.Drawing.Size(208, 36)
$btnLatestRdc.Text = "[最新截帧] 打开最近 .rdc"
$btnLatestRdc.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5)
$btnLatestRdc.BackColor = [System.Drawing.Color]::FromArgb(45, 95, 145)
$btnLatestRdc.ForeColor = [System.Drawing.Color]::White
$btnLatestRdc.FlatStyle = "Flat"
$btnLatestRdc.FlatAppearance.BorderSize = 0
$btnLatestRdc.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnLatestRdc)

$btnOpenGuiOnly = New-Object System.Windows.Forms.Button
$btnOpenGuiOnly.Location = New-Object System.Drawing.Point(460, 50)
$btnOpenGuiOnly.Size = New-Object System.Drawing.Size(208, 36)
$btnOpenGuiOnly.Text = "[仅开 GUI] 启动 qTinecmaTool"
$btnOpenGuiOnly.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5)
$btnOpenGuiOnly.BackColor = [System.Drawing.Color]::FromArgb(105, 65, 145)
$btnOpenGuiOnly.ForeColor = [System.Drawing.Color]::White
$btnOpenGuiOnly.FlatStyle = "Flat"
$btnOpenGuiOnly.FlatAppearance.BorderSize = 0
$btnOpenGuiOnly.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnOpenGuiOnly)

# Row 2
$btnThumb = New-Object System.Windows.Forms.Button
$btnThumb.Location = New-Object System.Drawing.Point(16, 94)
$btnThumb.Size = New-Object System.Drawing.Size(208, 34)
$btnThumb.Text = "[缩略图] 预览最新 .rdc"
$btnThumb.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9)
$btnThumb.BackColor = $cBtnGray
$btnThumb.ForeColor = [System.Drawing.Color]::White
$btnThumb.FlatStyle = "Flat"
$btnThumb.FlatAppearance.BorderSize = 0
$btnThumb.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnThumb)

$btnRefresh = New-Object System.Windows.Forms.Button
$btnRefresh.Location = New-Object System.Drawing.Point(238, 94)
$btnRefresh.Size = New-Object System.Drawing.Size(208, 34)
$btnRefresh.Text = "[刷新体检] 重新检测环境/进程"
$btnRefresh.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9)
$btnRefresh.BackColor = $cBtnGray
$btnRefresh.ForeColor = [System.Drawing.Color]::White
$btnRefresh.FlatStyle = "Flat"
$btnRefresh.FlatAppearance.BorderSize = 0
$btnRefresh.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnRefresh)

$btnDocOrAdmin = New-Object System.Windows.Forms.Button
$btnDocOrAdmin.Location = New-Object System.Drawing.Point(460, 94)
$btnDocOrAdmin.Size = New-Object System.Drawing.Size(208, 34)
$btnDocOrAdmin.Text = "[使用说明] 打开 Bread 文档"
$btnDocOrAdmin.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9)
$btnDocOrAdmin.BackColor = $cBtnGray
$btnDocOrAdmin.ForeColor = [System.Drawing.Color]::White
$btnDocOrAdmin.FlatStyle = "Flat"
$btnDocOrAdmin.FlatAppearance.BorderSize = 0
$btnDocOrAdmin.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnDocOrAdmin)

# Row 3: Open default capture directory
$btnOpenCapDir = New-Object System.Windows.Forms.Button
$btnOpenCapDir.Location = New-Object System.Drawing.Point(16, 134)
$btnOpenCapDir.Size = New-Object System.Drawing.Size(652, 34)
$btnOpenCapDir.Text = "[默认截帧目录] 打开存储文件夹: " + (Get-DefaultCaptureDir)
$btnOpenCapDir.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9, [System.Drawing.FontStyle]::Bold)
$btnOpenCapDir.BackColor = [System.Drawing.Color]::FromArgb(48, 78, 92)
$btnOpenCapDir.ForeColor = [System.Drawing.Color]::White
$btnOpenCapDir.FlatStyle = "Flat"
$btnOpenCapDir.FlatAppearance.BorderSize = 0
$btnOpenCapDir.Cursor = [System.Windows.Forms.Cursors]::Hand
$grpTools.Controls.Add($btnOpenCapDir)

$lblToolStatus = New-Object System.Windows.Forms.Label
$lblToolStatus.Location = New-Object System.Drawing.Point(16, 176)
$lblToolStatus.Size = New-Object System.Drawing.Size(652, 30)
$lblToolStatus.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 8.8, [System.Drawing.FontStyle]::Bold)
$lblToolStatus.ForeColor = $cGreen
$lblToolStatus.Text = "[就绪] 控制中心已准备完毕。确认配置后点击下方主按钮启动抓帧流程。"
$grpTools.Controls.Add($lblToolStatus)

$form.Controls.Add($grpTools)

# 5. GroupBox: 抓帧流程与验收要点
$grpTips = New-Object System.Windows.Forms.GroupBox
$grpTips.Location = New-Object System.Drawing.Point(24, 586)
$grpTips.Size = New-Object System.Drawing.Size(684, 76)
$grpTips.Text = " 使用说明与验收要点 "
$grpTips.ForeColor = [System.Drawing.Color]::FromArgb(210, 210, 210)
$grpTips.BackColor = $cBgGroup

$lblTip1 = New-Object System.Windows.Forms.Label
$lblTip1.Location = New-Object System.Drawing.Point(16, 22)
$lblTip1.Size = New-Object System.Drawing.Size(652, 20)
$lblTip1.ForeColor = [System.Drawing.Color]::FromArgb(230, 230, 230)
$lblTip1.Text = "[抓帧流程] 启动前请先完全退出 WeGame；拉起后在 WeGame 登录并启动 DF，确认子进程挂上后按 F12 抓帧。"
$grpTips.Controls.Add($lblTip1)

$lblTip2 = New-Object System.Windows.Forms.Label
$lblTip2.Location = New-Object System.Drawing.Point(16, 46)
$lblTip2.Size = New-Object System.Drawing.Size(652, 22)
$lblTip2.ForeColor = $cCyan
$lblTip2.Text = "[验收标准] 启动器连接不代表游戏已挂上；须在 qTinecmaTool 中打开生成的 .rdc，确认 API、DrawCall 与画面。"
$grpTips.Controls.Add($lblTip2)

$form.Controls.Add($grpTips)

# 6. Action Banner & Buttons
$lblEnterNotice = New-Object System.Windows.Forms.Label
$lblEnterNotice.Location = New-Object System.Drawing.Point(24, 670)
$lblEnterNotice.Size = New-Object System.Drawing.Size(390, 22)
$lblEnterNotice.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9.5, [System.Drawing.FontStyle]::Bold)
$lblEnterNotice.ForeColor = [System.Drawing.Color]::FromArgb(255, 215, 80)
$lblEnterNotice.Text = "确认配置后，按 Enter 键一键启动抓帧工具"
$form.Controls.Add($lblEnterNotice)

$chkKeepOpen = New-Object System.Windows.Forms.CheckBox
$chkKeepOpen.Location = New-Object System.Drawing.Point(430, 668)
$chkKeepOpen.Size = New-Object System.Drawing.Size(278, 24)
$chkKeepOpen.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 9)
$chkKeepOpen.ForeColor = [System.Drawing.Color]::FromArgb(200, 220, 255)
$chkKeepOpen.Text = "启动后保持控制面板开启 (推荐)"
$form.Controls.Add($chkKeepOpen)

$btnLaunch = New-Object System.Windows.Forms.Button
$btnLaunch.Location = New-Object System.Drawing.Point(24, 696)
$btnLaunch.Size = New-Object System.Drawing.Size(390, 44)
$btnLaunch.Text = "▶ 启动 TinecmaTool 并拉起目标 (Enter)"
$btnLaunch.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 11, [System.Drawing.FontStyle]::Bold)
$btnLaunch.BackColor = [System.Drawing.Color]::FromArgb(0, 150, 100)
$btnLaunch.ForeColor = [System.Drawing.Color]::White
$btnLaunch.FlatStyle = "Flat"
$btnLaunch.FlatAppearance.BorderSize = 0
$btnLaunch.Cursor = [System.Windows.Forms.Cursors]::Hand

$btnExit = New-Object System.Windows.Forms.Button
$btnExit.Location = New-Object System.Drawing.Point(430, 696)
$btnExit.Size = New-Object System.Drawing.Size(278, 44)
$btnExit.Text = "✕ 退出面板 (Esc)"
$btnExit.Font = New-Object System.Drawing.Font("Microsoft YaHei UI", 10.5)
$btnExit.BackColor = [System.Drawing.Color]::FromArgb(70, 72, 80)
$btnExit.ForeColor = [System.Drawing.Color]::White
$btnExit.FlatStyle = "Flat"
$btnExit.FlatAppearance.BorderSize = 0
$btnExit.Cursor = [System.Windows.Forms.Cursors]::Hand

$form.Controls.Add($btnLaunch)
$form.Controls.Add($btnExit)

# ---------------------------------------------------------------------------
# UI State Sync & Pre-flight Refresh
# ---------------------------------------------------------------------------
$script:isUpdatingUI = $false

$refreshPreflight = {
    $isAdmin = Test-IsAdministrator
    $wegameRunning = $null -ne (Get-Process -Name "wegame" -ErrorAction SilentlyContinue)
    $hasGui = Test-Path -LiteralPath $toolGui -PathType Leaf
    $hasX86 = Test-Path -LiteralPath $toolCmdX86 -PathType Leaf
    $hasMcp = Test-Path -LiteralPath $breadMcpExe -PathType Leaf
    $activeInstances = Get-ActiveBreadInstanceCount

    $adminText = if ($isAdmin) { "管理员" } else { "普通权限(建议提权)" }
    $wgText    = if ($wegameRunning) { "WeGame运行中(冲突)" } else { "WeGame未运行" }
    $binText   = if ($hasGui) { "$activeBuildName" + ($(if ($hasX86) { "+x86" } else { "(缺x86)" })) + ($(if ($hasMcp) { "+Bread" } else { "" })) } else { "缺少 qTinecmaTool.exe" }

    $lblPreflight.Text = "体检: 权限[$adminText] | 进程[$wgText] | 工具[$binText] | 活跃实例[$activeInstances]"
    if (!$hasGui -or ($rbModeWeGame.Checked -and $wegameRunning)) {
        $lblPreflight.ForeColor = $cRed
    } elseif (!$isAdmin -or !$hasX86) {
        $lblPreflight.ForeColor = $cYellow
    } else {
        $lblPreflight.ForeColor = $cGreen
    }

    if (!$isAdmin) {
        $btnDocOrAdmin.Text = "[提权] 以管理员身份重启"
        $btnDocOrAdmin.BackColor = [System.Drawing.Color]::FromArgb(165, 95, 35)
    } else {
        $btnDocOrAdmin.Text = "[使用说明] 打开 Bread 文档"
        $btnDocOrAdmin.BackColor = $cBtnGray
    }

    $exePath = $txtExe.Text.Trim()
    $exeExists = (![string]::IsNullOrWhiteSpace($exePath)) -and (Test-Path -LiteralPath $exePath -PathType Leaf)
    if ($rbModeWeGame.Checked) {
        if ($wegameRunning) {
            $lblTargetTip.ForeColor = $cRed
            $lblTargetTip.Text = "冲突提示：检测到 wegame.exe 正在运行！请先完全退出 WeGame（含托盘图标），再点击启动（本工具不会强制强杀进程）。"
        } elseif ($exeExists) {
            $lblTargetTip.ForeColor = $cGreen
            $lblTargetTip.Text = "状态：已检测到 WeGame 主程序，且无进程冲突。点击下方按钮将自动配置 Launch 页面并开启子进程捕获。"
        } else {
            $lblTargetTip.ForeColor = $cOrange
            $lblTargetTip.Text = "提示：未找到 wegame.exe，请点击 [浏览...] 选择本地 WeGame 可执行文件路径。"
        }
    } else {
        if ($exeExists) {
            $lblTargetTip.ForeColor = $cGreen
            $lblTargetTip.Text = "状态：已定位目标程序 $([System.IO.Path]::GetFileName($exePath))。将通过 TinecmaTool Launch 页面启动并附加捕获。"
        } else {
            $lblTargetTip.ForeColor = $cOrange
            $lblTargetTip.Text = "提示：自定义模式。请点击 [浏览...] 选择需要抓帧的目标 .exe 程序。"
        }
    }
}

$syncCurrentFieldsToConfig = {
    if ($rbModeWeGame.Checked) {
        $script:cfg.mode = "DF_WEGAME"
        $script:cfg.wegameExe = $txtExe.Text.Trim()
        $script:cfg.wegameWorkDir = $txtWorkDir.Text.Trim()
    } else {
        $script:cfg.mode = "CUSTOM"
        $script:cfg.customExe = $txtExe.Text.Trim()
        $script:cfg.customWorkDir = $txtWorkDir.Text.Trim()
    }
    $script:cfg.commandLine = $txtArgs.Text
    $script:cfg.hookChildren = [bool]$chkHookChildren.Checked
    $script:cfg.autoTrigger = [bool]$chkAutoTrigger.Checked
    $script:cfg.disableVulkan = [bool]$chkDisableVulkan.Checked
    $script:cfg.keepOpen = [bool]$chkKeepOpen.Checked
}

$applyModeToUI = {
    if ($script:isUpdatingUI) { return }
    $script:isUpdatingUI = $true
    try {
        if ($rbModeWeGame.Checked) {
            $txtExe.Text = [string]$script:cfg.wegameExe
            $txtWorkDir.Text = if (![string]::IsNullOrWhiteSpace($script:cfg.wegameWorkDir)) {
                [string]$script:cfg.wegameWorkDir
            } elseif (![string]::IsNullOrWhiteSpace($script:cfg.wegameExe)) {
                [System.IO.Path]::GetDirectoryName($script:cfg.wegameExe)
            } else { "" }
            $chkHookChildren.Checked = $true
            $btnLaunch.Text = "▶ 启动 TinecmaTool 并拉起 WeGame (Enter)"
        } else {
            $txtExe.Text = [string]$script:cfg.customExe
            $txtWorkDir.Text = [string]$script:cfg.customWorkDir
            $btnLaunch.Text = "▶ 启动 TinecmaTool 并拉起目标 (Enter)"
        }
    } finally {
        $script:isUpdatingUI = $false
    }
    & $refreshPreflight
}

# ---------------------------------------------------------------------------
# Event Handlers
# ---------------------------------------------------------------------------
$rbModeWeGame.Add_CheckedChanged({
    if ($rbModeWeGame.Checked) {
        if (!$script:isUpdatingUI) {
            $script:cfg.customExe = $txtExe.Text.Trim()
            $script:cfg.customWorkDir = $txtWorkDir.Text.Trim()
        }
        & $applyModeToUI
    }
})

$rbModeCustom.Add_CheckedChanged({
    if ($rbModeCustom.Checked) {
        if (!$script:isUpdatingUI) {
            $script:cfg.wegameExe = $txtExe.Text.Trim()
            $script:cfg.wegameWorkDir = $txtWorkDir.Text.Trim()
        }
        & $applyModeToUI
    }
})

$txtExe.Add_TextChanged({
    if (!$script:isUpdatingUI) { & $refreshPreflight }
})

$btnBrowseExe.Add_Click({
    $dlg = New-Object System.Windows.Forms.OpenFileDialog
    $dlg.Title = "选择目标可执行程序 (.exe)"
    $dlg.Filter = "可执行文件 (*.exe)|*.exe|所有文件 (*.*)|*.*"
    if (![string]::IsNullOrWhiteSpace($txtExe.Text)) {
        $parentDir = [System.IO.Path]::GetDirectoryName($txtExe.Text)
        if (![string]::IsNullOrWhiteSpace($parentDir) -and (Test-Path -LiteralPath $parentDir)) {
            $dlg.InitialDirectory = $parentDir
        }
    }
    if ($dlg.ShowDialog() -eq "OK") {
        $txtExe.Text = $dlg.FileName
        $txtWorkDir.Text = [System.IO.Path]::GetDirectoryName($dlg.FileName)
        & $syncCurrentFieldsToConfig
        Save-UserConfig $script:cfg
        & $refreshPreflight
    }
})

$btnBrowseDir.Add_Click({
    $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
    $dlg.Description = "选择目标程序工作目录"
    if (![string]::IsNullOrWhiteSpace($txtWorkDir.Text) -and (Test-Path -LiteralPath $txtWorkDir.Text)) {
        $dlg.SelectedPath = $txtWorkDir.Text
    }
    if ($dlg.ShowDialog() -eq "OK") {
        $txtWorkDir.Text = $dlg.SelectedPath
        & $syncCurrentFieldsToConfig
        Save-UserConfig $script:cfg
    }
})

# Tool 1: Open chosen RDC
$btnOpenRdc.Add_Click({
    if (!(Test-Path -LiteralPath $toolGui -PathType Leaf)) {
        $lblToolStatus.ForeColor = $cRed
        $lblToolStatus.Text = "[错误] 未找到 qTinecmaTool.exe，请先运行根目录 build_bread.ps1 构建。"
        return
    }
    $dlg = New-Object System.Windows.Forms.OpenFileDialog
    $dlg.Title = "选择要回放的截帧文件 (.rdc)"
    $dlg.Filter = "RenderDoc 截帧文件 (*.rdc)|*.rdc|所有文件 (*.*)|*.*"
    if (![string]::IsNullOrWhiteSpace($script:cfg.lastRdcDir) -and (Test-Path -LiteralPath $script:cfg.lastRdcDir)) {
        $dlg.InitialDirectory = $script:cfg.lastRdcDir
    }
    if ($dlg.ShowDialog() -eq "OK") {
        $script:cfg.lastRdcDir = [System.IO.Path]::GetDirectoryName($dlg.FileName)
        Save-UserConfig $script:cfg
        Start-Process -FilePath $toolGui -WorkingDirectory $activeBinDir -ArgumentList ('"' + $dlg.FileName + '"') | Out-Null
        $lblToolStatus.ForeColor = $cGreen
        $lblToolStatus.Text = "[已调起] 正在 $activeBuildName 中打开: " + [System.IO.Path]::GetFileName($dlg.FileName)
    }
})

# Tool 2: Open latest RDC
$btnLatestRdc.Add_Click({
    if (!(Test-Path -LiteralPath $toolGui -PathType Leaf)) {
        $lblToolStatus.ForeColor = $cRed
        $lblToolStatus.Text = "[错误] 未找到 qTinecmaTool.exe，请先运行根目录 build_bread.ps1 构建。"
        return
    }
    $latest = Find-LatestRdc -ExtraDir ([string]$script:cfg.lastRdcDir)
    if ($latest) {
        Start-Process -FilePath $toolGui -WorkingDirectory $activeBinDir -ArgumentList ('"' + $latest + '"') | Out-Null
        $lblToolStatus.ForeColor = $cGreen
        $lblToolStatus.Text = "[已调起] 正在加载最新截帧: " + [System.IO.Path]::GetFileName($latest)
    } else {
        $lblToolStatus.ForeColor = $cOrange
        $lblToolStatus.Text = "[提示] 常见目录未发现 .rdc 文件，请点击左侧【选择截帧回放】手动定位。"
    }
})

# Tool 3: Open GUI only
$btnOpenGuiOnly.Add_Click({
    if (!(Test-Path -LiteralPath $toolGui -PathType Leaf)) {
        $lblToolStatus.ForeColor = $cRed
        $lblToolStatus.Text = "[错误] 未找到 qTinecmaTool.exe，请先运行根目录 build_bread.ps1 构建。"
        return
    }
    Start-Process -FilePath $toolGui -WorkingDirectory $activeBinDir | Out-Null
    $lblToolStatus.ForeColor = $cGreen
    $lblToolStatus.Text = "[已启动] 已独立拉起 $activeBuildName\qTinecmaTool.exe。"
})

# Tool 4: Extract thumbnail from latest RDC
$btnThumb.Add_Click({
    try {
        if (!(Test-Path -LiteralPath $toolCmd -PathType Leaf)) {
            $lblToolStatus.ForeColor = $cRed
            $lblToolStatus.Text = "[错误] 未找到 TinecmaToolcmd.exe，无法提取缩略图。"
            return
        }
        $latest = Find-LatestRdc -ExtraDir ([string]$script:cfg.lastRdcDir)
        if (!$latest) {
            $lblToolStatus.ForeColor = $cOrange
            $lblToolStatus.Text = "[提示] 未发现可预览的 .rdc 文件，请先完成抓帧或通过【选择截帧回放】指定目录。"
            return
        }
        $lblToolStatus.ForeColor = $cYellow
        $lblToolStatus.Text = "[提取中] 正在提取缩略图: " + [System.IO.Path]::GetFileName($latest)
        $form.Refresh()

        $thumbJpg = Join-Path $env:TEMP "tinecma_latest_thumb.jpg"
        if (Test-Path -LiteralPath $thumbJpg) { Remove-Item -LiteralPath $thumbJpg -Force -ErrorAction SilentlyContinue }
        Start-Process -FilePath $toolCmd -WorkingDirectory $activeBinDir -ArgumentList @("thumb", "--out=`"$thumbJpg`"", "--format=jpg", "`"$latest`"") -Wait -NoNewWindow
        if (Test-Path -LiteralPath $thumbJpg -PathType Leaf) {
            Start-Process -FilePath $thumbJpg
            $lblToolStatus.ForeColor = $cGreen
            $lblToolStatus.Text = "[缩略图就绪] 已打开最新截帧预览: " + [System.IO.Path]::GetFileName($latest)
        } else {
            $lblToolStatus.ForeColor = $cOrange
            $lblToolStatus.Text = "[提示] 缩略图提取未产出图片，建议直接点击【最新截帧】在 GUI 中打开。"
        }
    } catch {
        $lblToolStatus.ForeColor = $cRed
        $lblToolStatus.Text = "[错误] 提取缩略图失败: " + $_.Exception.Message
    }
})

# Tool 5: Refresh pre-flight
$btnRefresh.Add_Click({
    & $refreshPreflight
    $lblToolStatus.ForeColor = $cCyan
    $lblToolStatus.Text = "[已刷新] 环境权限、WeGame 进程状态、工具完备性与活跃 Bread 实例数已更新。"
})

# Tool 6: Elevate or Open Documentation
$btnDocOrAdmin.Add_Click({
    if (!(Test-IsAdministrator)) {
        try {
            & $syncCurrentFieldsToConfig
            Save-UserConfig $script:cfg
            $selfScript = Join-Path $toolsDir "df_launcher_gui.ps1"
            Start-Process -FilePath "powershell.exe" -ArgumentList @("-NoProfile", "-ExecutionPolicy", "Bypass", "-WindowStyle", "Hidden", "-File", ('"' + $selfScript + '"')) -WorkingDirectory $toolsDir -Verb RunAs
            $form.Close()
        } catch {
            $lblToolStatus.ForeColor = $cRed
            $lblToolStatus.Text = "[提权取消] 未获取管理员权限: " + $_.Exception.Message
        }
    } else {
        if (Test-Path -LiteralPath $docGuide -PathType Leaf) {
            Start-Process -FilePath $docGuide
            $lblToolStatus.ForeColor = $cGreen
            $lblToolStatus.Text = "[文档已打开] docs\Bread_DF_工具使用说明书.md"
        } else {
            $readmePath = Join-Path $toolsDir "README.md"
            if (Test-Path -LiteralPath $readmePath -PathType Leaf) {
                Start-Process -FilePath $readmePath
            }
            $lblToolStatus.ForeColor = $cGreen
            $lblToolStatus.Text = "[文档已打开] tools\README.md"
        }
    }
})

# Tool 7: Open Default Capture Storage Folder
$btnOpenCapDir.Add_Click({
    try {
        $capDir = Get-DefaultCaptureDir
        if (!(Test-Path -LiteralPath $capDir -PathType Container)) {
            New-Item -ItemType Directory -Path $capDir -Force | Out-Null
        }
        $btnOpenCapDir.Text = "[默认截帧目录] 打开存储文件夹: " + $capDir
        Start-Process -FilePath "explorer.exe" -ArgumentList ('"' + $capDir + '"') | Out-Null
        $lblToolStatus.ForeColor = $cGreen
        $lblToolStatus.Text = "[已打开目录] " + $capDir
    } catch {
        $lblToolStatus.ForeColor = $cRed
        $lblToolStatus.Text = "[打开目录失败] " + $_.Exception.Message
    }
})

# Main Launch Handler
$btnLaunch.Add_Click({
    try {
        & $syncCurrentFieldsToConfig
        Save-UserConfig $script:cfg

        if (!(Test-Path -LiteralPath $toolGui -PathType Leaf)) {
            throw "未找到 qTinecmaTool.exe ($toolGui)，请先运行根目录 build_bread.ps1 构建。"
        }
        if (!(Test-Path -LiteralPath $uiScript -PathType Leaf)) {
            throw "未找到启动桥接脚本: $uiScript"
        }

        $exePath = $txtExe.Text.Trim()
        if ([string]::IsNullOrWhiteSpace($exePath) -or !(Test-Path -LiteralPath $exePath -PathType Leaf)) {
            throw "目标可执行文件不存在: $exePath"
        }
        $workDirPath = $txtWorkDir.Text.Trim()
        if ([string]::IsNullOrWhiteSpace($workDirPath) -or !(Test-Path -LiteralPath $workDirPath -PathType Container)) {
            $workDirPath = [System.IO.Path]::GetDirectoryName($exePath)
            $txtWorkDir.Text = $workDirPath
        }

        $isWeGameTarget = $rbModeWeGame.Checked -or ([System.IO.Path]::GetFileName($exePath) -ieq "wegame.exe")
        if ($isWeGameTarget -and (Get-Process -Name "wegame" -ErrorAction SilentlyContinue)) {
            & $refreshPreflight
            [System.Windows.Forms.MessageBox]::Show(
                "检测到 WeGame (wegame.exe) 正在运行。`n`n请先从系统托盘完全退出 WeGame，然后再点击启动。`n(为避免异常状态，本工具不会强制结束 WeGame 进程。)",
                "进程冲突提示",
                [System.Windows.Forms.MessageBoxButtons]::OK,
                [System.Windows.Forms.MessageBoxIcon]::Warning
            ) | Out-Null
            $lblToolStatus.ForeColor = $cRed
            $lblToolStatus.Text = "[已阻止] WeGame 正在运行，请先完全退出后再试。"
            return
        }

        # Write dynamic UTF-8 launch config for launch_df_ui.py
        $launchPayload = [ordered]@{
            executable       = $exePath
            workingDir       = $workDirPath
            commandLine      = $txtArgs.Text
            hookIntoChildren = [bool]$chkHookChildren.Checked
            autoTrigger      = [bool]$chkAutoTrigger.Checked
        }
        $payloadJson = $launchPayload | ConvertTo-Json -Depth 3
        [System.IO.File]::WriteAllText($runtimeCfg, $payloadJson, (New-Object System.Text.UTF8Encoding($false)))

        $env:TINECMA_LAUNCH_CONFIG = $runtimeCfg
        if ($chkDisableVulkan.Checked) {
            $env:DISABLE_VULKAN_TINECMATOOL_CAPTURE_1_44 = "1"
        } else {
            Remove-Item Env:DISABLE_VULKAN_TINECMATOOL_CAPTURE_1_44 -ErrorAction SilentlyContinue
        }

        $lblToolStatus.ForeColor = $cYellow
        $lblToolStatus.Text = "[启动中] 正在拉起 $activeBuildName\qTinecmaTool.exe..."
        $form.Refresh()

        Start-Process -FilePath $toolGui -WorkingDirectory $activeBinDir -ArgumentList @("--ui-script", ('"' + $uiScript + '"')) | Out-Null

        $actionDesc = if ($chkAutoTrigger.Checked) { "并自动触发 Launch 启动" } else { "并已预填 Launch 页面（等待手动启动）" }
        $lblToolStatus.ForeColor = $cGreen
        $lblToolStatus.Text = "[已启动] TinecmaTool 已拉起，$actionDesc $([System.IO.Path]::GetFileName($exePath))。"

        if (!$chkKeepOpen.Checked) {
            $form.Close()
        }
    } catch {
        $lblToolStatus.ForeColor = $cRed
        $lblToolStatus.Text = "[启动失败] " + $_.Exception.Message
    }
})

$btnExit.Add_Click({
    & $syncCurrentFieldsToConfig
    Save-UserConfig $script:cfg
    $form.Close()
})

# ---------------------------------------------------------------------------
# Initial Populate & Show
# ---------------------------------------------------------------------------
$script:isUpdatingUI = $true
$chkHookChildren.Checked  = [bool]$script:cfg.hookChildren
$chkAutoTrigger.Checked   = [bool]$script:cfg.autoTrigger
$chkDisableVulkan.Checked = [bool]$script:cfg.disableVulkan
$chkKeepOpen.Checked      = [bool]$script:cfg.keepOpen
$txtArgs.Text             = [string]$script:cfg.commandLine
if ($script:cfg.mode -eq "CUSTOM") {
    $rbModeCustom.Checked = $true
} else {
    $rbModeWeGame.Checked = $true
}
$script:isUpdatingUI = $false
& $applyModeToUI

$form.AcceptButton = $btnLaunch
$form.CancelButton = $btnExit
$form.Add_Shown({
    $form.Activate()
    $form.BringToFront()
    $btnLaunch.Focus()
})

[void]$form.ShowDialog()
exit 0
