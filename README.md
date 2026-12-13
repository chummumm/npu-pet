# 硅宝 (NPU-Pet)

一只运行在 **Intel® AI Boost NPU** 上的**原生 64 位 Windows（x86-64）免安装发光流体史莱姆桌宠**。  
纯 C++20 + Win32 + Direct2D / DirectWrite + OpenVINO™ GenAI C API 构建，**零 Python、零 Electron/WebView、零安装、零注册表写入**。

---

## 核心特性

- **极轻原生 64 位便携版**：主程序 `硅宝.exe` 仅 ~785 KB，仅依赖系统自带 Win32/Direct2D DLL；OpenVINO GenAI 与 VC++ 运行库均收敛于 `runtime/` 子目录，解压即用，删目录即彻底卸载。
- **本地 NPU 强模型直连**：默认集成 **Qwen3-8B-int4-cw-ov**（Intel NPU 专用 channel-wise INT4 优化模型），内置 Qwen3 极速直出模式与 `NPU → GPU → CPU` 自动回退；自动发现 `models/` 下所有 OpenVINO 模型并支持在仪表盘一键热切换。
- **系统事件驱动剪贴板感知（零轮询）**：基于 Windows 原生 `AddClipboardFormatListener` + `WM_CLIPBOARDUPDATE` 监听系统通知：
  - 复制代码/报错、英文或普通文本后自动识别类别，弹出带一键快捷按钮的浮动气泡（`排错解释 / 地道翻译 / 吐槽一下`）。
  - 自动过滤 API Key / Private Key / Token 等高熵敏感内容。
  - 可在仪表盘一键开启「免点击全自动分析/翻译」。
- **60fps Direct2D 流体史莱姆**：Per-Pixel Alpha 透明分层渲染、16 顶点二次贝塞尔流体形变、弹簧阻尼果冻物理、重力/失重弹跳、眼珠全局鼠标跟踪、自动眨眼、摸头互动、粒子特效与 NPU 推理旋转光环。
- **实时 NPU 算力仪表盘 & 原生中文 IME 聊天室**：实时显示 `tok/s` 吞吐波形、首字延迟（TTFT）、累计产出 tokens 与养宠状态；聊天输入采用原生 Win32 `EDIT` 控件并正确处理中文输入法组合态。
- **极简右下角托盘菜单**：仅保留 4 项高频入口（打开聊天 / 仪表盘与设置 / 显示或隐藏 / 退出），左键单击召回、双击直接聊天。

---

## 快速使用（真·开箱即用）

1. 前往 [Releases](https://github.com/chummumm/npu-pet/releases) 下载 `guibao-win64-portable.zip` 并解压（例如 `D:\硅宝\`）。
2. **直接双击 `硅宝.exe`**：
   - 无需命令行、无需脚本：若 `models/` 下未检测到本地模型，程序内置的 WinHTTP 下载器会**自动通过国内镜像（`hf-mirror.com`，失败自动切回官方源）断点续传下载** `OpenVINO/Qwen3-8B-int4-cw-ov`（约 4.5 GB），并在桌宠气泡上实时展示进度与网速；下载中途退出下次打开自动从断点继续。
   - 下载完成后自动加载到 Intel AI Boost NPU（首次编译缓存到 `npu_cache/` 约 30~60 秒，之后启动秒开）。
   - 已有旧版（v1.1.0+）的用户无需再下整包，直接在仪表盘点击右上角 **「检查更新」** 即可一键增量升级！

---

## 绿色便携说明

程序运行期间**只向所在目录写入两个位置**：
- `guibao.db`：内置 SQLite3 数据库（保存桌宠状态、设置、聊天历史与累计 NPU 统计，首次启动会自动迁移旧版 `pet_state.json`）
- `npu_cache/`：OpenVINO NPU 编译缓存

不写注册表、不写 `%APPDATA%` / `%LOCALAPPDATA%` / `%TEMP%`。

## 一键增量更新

后续版本更新无需重新下载整个便携包或大模型：
- 打开「仪表盘与设置」，点击右上角 **「🔄 检查更新」**（有新版时会自动高亮显示 **「⬆ 更新 vX.Y.Z」**）。
- 仅增量下载约 **1 MB** 的 `guibao-x64.exe`（自动优先走国内镜像加速并校验 64 位 PE 签名），替换后自动重启，本地模型、运行库和 `guibao.db` 数据完全保留。

---

## 从源码构建

### 方式一：Windows 原生 MSVC + CMake（x64）

1. 下载 [OpenVINO GenAI Windows 2026.5.1+ Archive](https://storage.openvinotoolkit.org/repositories/openvino_genai/packages/) 并解压。
2. 构建 64 位可执行文件：
   ```powershell
   cmake -S native-win -B native-win/build -A x64 `
     -DOPENVINO_GENAI_INCLUDE_DIR="C:\path\to\openvino_genai\runtime\include"
   cmake --build native-win/build --config Release
   ```
3. 将 `openvino_genai/runtime/bin/intel64/Release/*.dll`（及 `cache.json`）和 `3rdparty/tbb/bin/tbb*.dll` 放到与 `硅宝.exe` 同级的 `runtime/` 目录即可运行。

### 方式二：Linux 交叉编译（`clang-cl` + `lld-link` + `xwin`）

```bash
export XWIN_DIR=/path/to/xwin
export OV_SDK_DIR=/path/to/openvino_genai_windows/runtime
bash native-win/build.sh
bash native-win/package_portable.sh
```

---

## 项目结构

```text
├── guibao.ico                 # 应用图标
├── native-win/
│   ├── CMakeLists.txt         # Windows MSVC 构建配置
│   ├── build.sh               # Linux clang-cl x64 交叉编译脚本
│   ├── package_portable.sh    # 64 位便携包组装脚本
│   ├── app.manifest           # Per-Monitor V2 DPI + UTF-8 清单
│   ├── app.rc                 # 图标与清单资源
│   ├── third_party/sqlite/    # 内嵌 SQLite3 源码
│   └── src/
│       ├── main.cpp           # Win32 控制器、系统托盘与事件调度
│       ├── npu_brain.*        # 动态加载 OpenVINO GenAI C API 引擎与遥测
│       ├── model_downloader.* # 内置 WinHTTP 断点续传自动下载模型（默认国内镜像）
│       ├── updater.*          # 原生 WinHTTP 一键增量热更新
│       ├── storage.*          # SQLite3 持久化（状态、设置、聊天历史、算力统计）
│       ├── slime_window.*     # 60fps Direct2D 流体史莱姆与物理引擎
│       ├── speech_bubble.*    # 透明玻璃气泡与剪贴板一键动作胶囊
│       ├── chat_panel.*       # Direct2D 聊天室 + 原生中文 IME 输入
│       ├── dashboard_panel.*  # NPU 算力波形仪表盘与养宠/设置面板
│       ├── clipboard_watcher.*# 剪贴板变化去重、分类与敏感信息过滤
│       ├── window_watcher.*   # 前台/Z-Order 窗口观察（Win32 + DWMWA_CLOAKED）
│       ├── tray_icon.*        # 极简 4 项系统托盘
│       ├── pet_state.*        # 状态机与兼容迁移
│       └── d2d_utils.*        # Direct2D/DirectWrite 与 LayeredWindow 封装
└── LICENSE                    # MIT License
```

---

## License

[MIT](LICENSE)
