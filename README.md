# RenderLab

RenderLab 是面向引擎与渲染开发的 C++20 渲染引擎项目，目标包括 DX12/Vulkan 双后端、统一 Shader 编译、Shader 驱动材质、声明式 Render Graph、光栅与光追，以及可选 GPU Driven。后期编辑器采用 C#，渲染运行时保持独立。

当前提供 Windows 原生 Sandbox/Player、DX12/Vulkan 双后端、Shader/材质与场景资源、Render Graph、Forward/Deferred，以及 Ray Query 阴影和 TraceRays 混合反射。样例调节面板可切换已实现的管线；实际实施进度以阶段计划为准。

## 快速开始：运行编辑器

新设备需要 Windows x64 和支持所选图形后端的显卡及驱动，并安装：

- Visual Studio 的 C++ 桌面开发工具，包含 x64 MSVC 和 Windows SDK。
- CMake 3.28 或更新版本、Ninja、Git 和 PowerShell 7。
- .NET SDK 10.0.401，或同一 feature band 的更新补丁；版本由 `global.json` 指定。
- 能生成 DXIL 和 SPIR-V 的 DXC，以及配套的头文件和库。安装 Vulkan SDK 是准备 DXC 的一种方式。

首次配置需要访问 GitHub 和 NuGet，以获取固定版本的依赖。在 **x64 Developer PowerShell 7** 中进入克隆后的仓库根目录，运行：

```powershell
chcp 65001
cmake --preset windows-release
./tools/build-editor.ps1
./out/dotnet/RenderLab.Editor/bin/Release/net10.0/RenderLab.Editor.exe --backend dx12
```

也可将 `dx12` 改为 `vulkan`。如果 CMake 找不到 DXC，可在配置命令中指定 `-DRENDERLAB_DXC="C:/你的VulkanSDK/Bin/dxc.exe"`；DXC 的头文件和库也必须可用。

脚本会构建原生桥接、复制 Shader、恢复托管依赖并构建编辑器。之后可以打开根目录的 `RenderLab.slnx`，在 IDE 中启动 Editor。IDE 不会自动构建原生 CMake 目标；更新原生代码或 Shader 后，先重新运行 `./tools/build-editor.ps1`，再构建或启动编辑器。

工具链、其他运行方式和故障排查见[构建与运行](manual/build.md)。

## 项目入口

- [总体设计](design/architecture.md)：模块职责、数据契约和渲染架构。
- [阶段计划](design/phaseplan.md)：当前阶段、工作项、依赖和验收标准。
- [设计复查](design/design-review.md)：参考项目、设计风险与取舍。
- [工程约定](manual/conventions.md)：编码、换行、格式、命名和文件管理。
- [构建与运行](manual/build.md)：工具链、CMake 预设、测试和启动参数。
- [场景与样例](sample/Scenes/README.md)：PBR、阴影和管线切换场景。
- [Deferred](docs/deferred-pipeline.md)、[Ray Tracing](docs/raytracing.md)：GBuffer、加速结构、ShaderTable 与混合反射。
- [协作约定](AGENTS.md)：后续修改与阶段维护要求。

## 仓库配置

| 文件 | 用途 |
| --- | --- |
| `.editorconfig` | UTF-8 无 BOM、缩进、换行和保存规则 |
| `.gitattributes` | Git 文本规范化和二进制属性 |
| `.clang-format` | C++ 源文件格式 |
| `.gitignore` | 构建目录、本机设置、缓存和诊断产物 |

文本默认使用 LF，Windows 批处理脚本使用 CRLF。源码、项目资产、`.meta`、共享构建配置和依赖锁文件纳入版本管理；生成产物进入约定的输出目录。

## 目录职责

| 目录 | 内容 |
| --- | --- |
| `design` | 架构、设计决策和阶段计划 |
| `docs` | 已实现模块的接口与技术说明 |
| `manual` | 工程规范、构建与使用步骤 |
| `src` | 引擎、工具和应用源码 |
| `shaders` | 引擎内置 Shader |
| `sample` | 演示项目和源资产 |
| `tests` | 行为测试与小型参考数据 |
| `cmake` | 构建模块 |
| `external` | 已固定版本的第三方集成 |

目录随对应功能加入版本管理，不以占位代码或空构建目标表示功能已实现。原生 Sandbox 可在 x64 Developer PowerShell 中从仓库根目录构建和运行：

```powershell
chcp 65001
cmake --preset windows-debug
cmake --build --preset windows-debug --parallel 4
ctest --preset windows-debug
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --project sample/Scenes/RenderLab.rlproject --debug-panel
```

完整双后端 GPU 验证及环境要求见构建说明，后续工作由阶段计划维护。
