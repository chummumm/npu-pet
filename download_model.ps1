param(
    [ValidateSet("Qwen3-8B-int4-cw-ov", "Qwen3-4B-int4-ov")]
    [string]$Model = "Qwen3-8B-int4-cw-ov",
    [switch]$UseMirror
)

$ErrorActionPreference = "Stop"

$BaseHost = if ($UseMirror) { "https://hf-mirror.com" } else { "https://huggingface.co" }
$RepoId = "OpenVINO/$Model"
$ScriptDir = Split-Path -Parent $MyInvocation.MyCommand.Path
$TargetDir = Join-Path $ScriptDir "models\$Model"
New-Item -ItemType Directory -Force -Path $TargetDir | Out-Null

Write-Host "==> 正在获取模型文件列表: $RepoId ($BaseHost)" -ForegroundColor Cyan
$ApiUrl = "$BaseHost/api/models/$RepoId"
$Info = Invoke-RestMethod -Uri $ApiUrl -TimeoutSec 30

$Files = $Info.siblings | Where-Object { -not $_.rfilename.StartsWith(".") }
Write-Host "共 $($Files.Count) 个文件，目标目录: $TargetDir" -ForegroundColor Green

foreach ($f in $Files) {
    $name = $f.rfilename
    $dst = Join-Path $TargetDir $name
    $parent = Split-Path -Parent $dst
    if (-not (Test-Path $parent)) {
        New-Item -ItemType Directory -Force -Path $parent | Out-Null
    }
    $url = "$BaseHost/$RepoId/resolve/main/$name"
    Write-Host "  [下载] $name" -ForegroundColor Yellow
    & curl.exe -L -f -C - --progress-bar -o "$dst" "$url"
    if ($LASTEXITCODE -ne 0) {
        throw "下载失败: $name"
    }
}

Write-Host "`n全部模型文件下载完成！现在可以直接双击 硅宝.exe 运行。" -ForegroundColor Green
