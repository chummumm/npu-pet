#!/usr/bin/env bash
set -euo pipefail

SRC_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SRC_DIR/.." && pwd)"
OUT="$ROOT/dist/硅宝"
OV_SDK="${OV_SDK_DIR:-$ROOT/.sdk/openvino_genai_windows_2026.5.1.0_x86_64/runtime}"
OV_BIN="$OV_SDK/bin/intel64/Release"
TBB_BIN="$OV_SDK/3rdparty/tbb/bin"
VC_BIN="${VC_REDIST_DIR:-$ROOT/.sdk/vc_redist_x64}"

rm -rf "$OUT"
mkdir -p "$OUT/runtime" "$OUT/models" "$OUT/npu_cache"

echo "==> Copying 64-bit native executable..."
cp "$SRC_DIR/build-x64/硅宝.exe" "$OUT/硅宝.exe"
cp "$ROOT/download_model.ps1" "$OUT/download_model.ps1"

echo "==> Copying minimal 64-bit OpenVINO GenAI + NPU/GPU/CPU runtime DLLs..."
OV_FILES=(
  openvino.dll
  openvino_c.dll
  openvino_genai.dll
  openvino_genai_c.dll
  openvino_tokenizers.dll
  openvino_ir_frontend.dll
  openvino_gguf_frontend.dll
  openvino_intel_npu_plugin.dll
  openvino_intel_npu_compiler.dll
  openvino_intel_npu_compiler_loader.dll
  openvino_intel_npu_vm_runtime.dll
  openvino_intel_gpu_plugin.dll
  openvino_intel_cpu_plugin.dll
  openvino_auto_plugin.dll
  openvino_auto_batch_plugin.dll
  openvino_hetero_plugin.dll
  cache.json
)
for f in "${OV_FILES[@]}"; do
  cp "$OV_BIN/$f" "$OUT/runtime/$f"
done

echo "==> Copying 64-bit TBB runtime DLLs..."
for f in tbb12.dll tbbbind_2_5.dll tbbmalloc.dll tbbmalloc_proxy.dll; do
  cp "$TBB_BIN/$f" "$OUT/runtime/$f"
done

echo "==> Copying 64-bit VC++ runtime DLLs (so zero installer/redistributable needed)..."
for f in VCRUNTIME140.dll VCRUNTIME140_1.dll MSVCP140.dll MSVCP140_1.dll MSVCP140_2.dll MSVCP140_CODECVT_IDS.dll; do
  cp "$VC_BIN/$f" "$OUT/runtime/$f"
done

if [ -d "$ROOT/models/Qwen3-8B-int4-cw-ov" ]; then
  echo "==> Linking Qwen3-8B-int4-cw-ov model (Intel NPU optimized)..."
  cp -al "$ROOT/models/Qwen3-8B-int4-cw-ov" "$OUT/models/Qwen3-8B-int4-cw-ov"
fi

cat << 'EOF' > "$OUT/使用说明.txt"
硅宝 · Intel AI Boost NPU 原生 64 位免安装版
================================================

【首次准备（若下载的是不含模型的 Release 包）】
在 PowerShell 中运行（默认走国内镜像 hf-mirror.com）：
  .\download_model.ps1
也支持轻量版模型：
  .\download_model.ps1 -Model Qwen3-4B-int4-ov
（如需走 HuggingFace 官方源可加 -Official）

【直接运行】
双击 硅宝.exe 即可运行，无需安装 Python，无需安装运行库。
首次加载 Qwen3-8B 模型到 Intel NPU 时会编译缓存到 npu_cache/（约 30~60 秒），之后再次启动只需数秒。

【基础交互】
- 双击史莱姆 / 双击右下角托盘图标：打开/关闭聊天窗口
- 左键单击右下角托盘图标：显示并召回硅宝到桌面右下角
- 右键右下角托盘图标：极简 4 项菜单（打开聊天 / 仪表盘与设置 / 显示或隐藏 / 退出）
- 轻点史莱姆：戳一戳；在头顶左右轻蹭：摸头；拖动甩出：物理弹跳
- Ctrl+C 复制报错、英文或文字：系统自动通知硅宝，自动识别类型并弹出快捷气泡（可在仪表盘切换为“免点击自动分析”或关闭）

【切换更强/更轻模型】
把任意 OpenVINO IR 格式模型目录放进 models/ 文件夹（目录内包含 openvino_model.xml），
在「仪表盘与设置」顶部点击「切换模型」即可热切换，无需重装。
EOF

echo "==> Portable bundle ready at: $OUT"
du -sh "$OUT" "$OUT/硅宝.exe" "$OUT/runtime"
