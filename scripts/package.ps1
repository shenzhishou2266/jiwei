# 本文件必须保存为「UTF-8 带 BOM」：内含中文 here-string（使用说明.txt），
# Windows PowerShell 5.1 对无 BOM 文件按 ANSI(936) 解析，会把 here-string 的结束符 "@ 吃掉并报
# "The string is missing the terminator"（README 里的 powershell -File 走的就是 5.1）。
# M9 打包：发布构建 → 干净暂存目录（windeployqt 现场部署）→ 自包含目录 + zip。
# 用法：powershell -File scripts/package.ps1
# 版本号唯一真源是 CMakeLists.txt 的 project(VERSION)（ADR-0143）；脚本从构建出的 exe 读回。
param()

$ErrorActionPreference = 'Stop'
$repoRoot = Split-Path -Parent $PSScriptRoot
$buildDir = Join-Path $repoRoot "build\win-release"
$exePath = Join-Path $buildDir "app\Release\jiwei.exe"   # 构建产物名（CMake 目标名）
$distDir = Join-Path $repoRoot "build\dist"
# 发布布局用中文产品名：主目录 `积微\`、程序 `积微.exe`、压缩包 `积微.zip`。
# 构建产物**不改名**——探针与 dev 工具都按 `jiwei.exe` 找它（README 的探针一节）。
$appName = "积微"
$exeName = "$appName.exe"
$packageDir = Join-Path $distDir $appName
$zipPath = Join-Path $distDir "$appName.zip"

# 1) 发布构建（首次运行或清理过 build 目录时先 configure）
Push-Location $repoRoot
try {
    if (-not (Test-Path (Join-Path $buildDir "CMakeCache.txt"))) {
        cmake --preset win-release
        if ($LASTEXITCODE -ne 0) { throw "configure failed (exit $LASTEXITCODE)" }
    }
    cmake --build --preset win-release
    if ($LASTEXITCODE -ne 0) { throw "build failed (exit $LASTEXITCODE)" }
} finally {
    Pop-Location
}
if (-not (Test-Path $exePath)) { throw "exe not found: $exePath" }

# 版本号从已构建的 exe 读回（唯一真源是 CMake 的 project(VERSION)，ADR-0143）。
$productVersion = (Get-Item $exePath).VersionInfo.ProductVersion
if ($productVersion -match '^(\d+)\.(\d+)\.(\d+)(\.\d+)?$') {
    $Version = "$($Matches[1]).$($Matches[2]).$($Matches[3])"
} else {
    throw "exe ProductVersion 不是三段版本号：'$productVersion'"
}

# 2) 定位 Qt：优先读 CMakeCache 的 Qt6_DIR（<qt>/lib/cmake/Qt6），再退回环境变量
$qtRoot = $null
$cmakeCache = Join-Path $buildDir "CMakeCache.txt"
if (Test-Path $cmakeCache) {
    $line = Select-String -Path $cmakeCache -Pattern '^Qt6_DIR:PATH=(.+)$' | Select-Object -First 1
    if ($line) {
        $qt6Dir = $line.Matches[0].Groups[1].Value.Trim()
        $qtRoot = Split-Path (Split-Path (Split-Path $qt6Dir -Parent) -Parent) -Parent
    }
}
if (-not $qtRoot -and $env:JIWEI_QT_PATH) { $qtRoot = $env:JIWEI_QT_PATH }
if (-not $qtRoot) { throw "无法定位 Qt：CMakeCache 无 Qt6_DIR 且未设 JIWEI_QT_PATH" }
$windeployqt = Join-Path $qtRoot "bin\windeployqt.exe"
if (-not (Test-Path $windeployqt)) { throw "windeployqt not found: $windeployqt" }

# 3) 干净暂存目录：只放 exe + 音频资源，Qt 运行时由 windeployqt 现场部署
#    （不直接复制 build 输出，避免旧构建残留的 DLL 混入发布包）
if (Test-Path $packageDir) { Remove-Item -Recurse -Force $packageDir }
New-Item -ItemType Directory -Path $packageDir | Out-Null
Copy-Item $exePath (Join-Path $packageDir $exeName) -Force
Copy-Item (Join-Path $repoRoot "app\resources\audio") (Join-Path $packageDir "Resources\audio") -Recurse -Force
Copy-Item (Join-Path $repoRoot "app\resources\audioCover") (Join-Path $packageDir "Resources\audioCover") -Recurse -Force

# 听写（离线 ASR）运行时：CMake 的 POST_BUILD 只把这三份复制进**构建输出目录**，发布包要自己
# 再拿一份。漏了 sherpa-onnx-c-api.dll / onnxruntime.dll，exe 一启动就是 0xC0000135（缺 DLL，
# 窗口都不出现）——`dumpbin /dependents` 能看到这条导入，windeployqt 不管非 Qt 的 DLL。
# 构建时没链上 sherpa（JIWEI_HAVE_SHERPA=OFF）则不需要它们，跳过即可。
$dictationDlls = @("sherpa-onnx-c-api.dll", "onnxruntime.dll",
                  "onnxruntime_providers_shared.dll")
$releaseDir = Split-Path $exePath -Parent
if (Test-Path (Join-Path $releaseDir "sherpa-onnx-c-api.dll")) {
    foreach ($dll in $dictationDlls) {
        $source = Join-Path $releaseDir $dll
        if (-not (Test-Path $source)) { throw "听写运行时缺少 $dll（构建输出目录里没有）" }
        Copy-Item $source $packageDir -Force
    }
} else {
    Write-Warning "构建未链接 sherpa-onnx（JIWEI_HAVE_SHERPA=OFF）：发布包不含语音听写运行时"
}

# 模型不随包（sense-voice-int8 约 228MB；qwen3-asr-0.6b 约 941MB）：首次使用在「设置 → 语音听写」里下载一次，
# 之后离线可用；模型默认落在 exe 旁 models\，目录不可写时落到 %LOCALAPPDATA%\jiwei\models。

& $windeployqt --no-compiler-runtime --no-translations --no-opengl-sw `
    --no-system-d3d-compiler --no-system-dxc-compiler (Join-Path $packageDir $exeName)
if ($LASTEXITCODE -ne 0) { throw "windeployqt failed (exit $LASTEXITCODE)" }
if (-not (Test-Path (Join-Path $packageDir "Qt6Core.dll"))) { throw "windeployqt 未能部署 Qt6Core.dll" }

# 4) 编译期运行时（/MD 需要 msvcp140/vcruntime140；目标机器缺装时兜底）
$vcRedistDir = Get-ChildItem "C:\Program Files*\Microsoft Visual Studio\2022\*\VC\Redist\MSVC\*\x64\Microsoft.VC143.CRT" -ErrorAction SilentlyContinue |
    Sort-Object Name -Descending |
    Select-Object -First 1
if ($vcDlls = $vcRedistDir) {
    # 只带程序实际导入的 VC 运行库。VC 目录里还有 concrt140 / vccorlib140 /
    # msvcp140_atomic_wait / msvcp140_codecvt_ids / vcruntime140_threads，
    # 但 exe、Qt、onnxruntime 与插件都不导入它们（dumpbin /dependents 核对过），
    # 带进绿色包只会多出约 0.8 MB。
    $vcRuntimeDlls = @(
        "msvcp140.dll",
        "msvcp140_1.dll",
        "msvcp140_2.dll",
        "vcruntime140.dll",
        "vcruntime140_1.dll"
    )
    foreach ($dll in $vcRuntimeDlls) {
        $source = Join-Path $vcDlls.FullName $dll
        if (-not (Test-Path $source)) { throw "VC runtime missing $dll（$($vcDlls.FullName)）" }
        Copy-Item $source $packageDir -Force
    }
    Write-Output "copied VC runtime from $($vcDlls.FullName)"
} else {
    Write-Warning "VC runtime DLLs not found; target machines need VC++ 2015-2022 redist"
}

# 5) 用户说明
$readmeText = @"
积微 $Version
=====================

运行：双击 积微.exe（无需安装；Windows 10/11 x64）。

数据：goals.json / sessions.json / settings.json 保存在 %APPDATA%\积微，
也可在「设置 → 通用 → 数据」中更改。

小组件：主窗口最小化时自动出现在桌面（可在「设置 → 通用 → 小组件」中关闭），
托盘图标右键可随时打开主窗口或小组件；「设置 → 通用 → 窗口与启动」可改关闭窗口行为。

语音听写：首次使用需在「设置 → 通用 → 语音听写」下载模型（SenseVoice 约 228 MB；Qwen3 约 941 MB。一次即可，之后离线可用）。
模型默认放在程序目录的 models\ 下；该目录不可写时放到 %LOCALAPPDATA%\jiwei\models。
"@
[System.IO.File]::WriteAllText((Join-Path $packageDir "使用说明.txt"), $readmeText,
    (New-Object System.Text.UTF8Encoding $true))

# 6) 压缩
if (Test-Path $zipPath) { Remove-Item -Force $zipPath }
Compress-Archive -Path $packageDir -DestinationPath $zipPath -CompressionLevel Optimal

# 发布资产名：ASCII + 版本化（ADR-0142 / ADR-0143）。zip 内仍是 积微/ + 积微.exe。
$releaseZipPath = Join-Path $distDir "jiwei-$Version-win64.zip"
if (Test-Path $releaseZipPath) { Remove-Item -Force $releaseZipPath }
Copy-Item $zipPath $releaseZipPath -Force

$size = "{0:N1} MB" -f ((Get-ChildItem $packageDir -Recurse | Measure-Object Length -Sum).Sum / 1MB)
$zipSize = "{0:N1} MB" -f ((Get-Item $zipPath).Length / 1MB)
Write-Output "packaged: $packageDir ($size)"
Write-Output "zip:      $zipPath ($zipSize)"
Write-Output "release:  $releaseZipPath"
