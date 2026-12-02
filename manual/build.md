# 构建与运行

RenderLab 支持 Windows x64，使用 C++20、MSVC、Windows SDK、CMake 和 Ninja。Sandbox 在 DX12/Vulkan 上展示三角形与 Compute 噪声纹理，支持独立的设备报告和 RHI 读回验收。

路径追踪入口（要求支持 TraceRays 和 Ray Query 的设备）：

```powershell
./out/build/m5-release/renderlab_player.exe --backend dx12 --headless --validation on --project sample/Scenes/RenderLab.rlproject --scene RayTracing.scene --pipeline pathtracing --width 640 --height 360 --benchmark 64 --warmup-frames 8 --output out/path-tracing --profile out/path-tracing/report.json
```

可将 `--backend` 改为 `vulkan`。此版本只支持不透明、非 Masked 的内置 Lit/Unlit 材质，最多四段路径；不支持透明或通用面光源采样。默认启用有偏显示滤波，`--denoise off` 查看未滤波累积；实验开关 `--path-hdr-normalize on` 在空间降噪开启时使用 HDR 压缩域间接光滤波，编辑器中对应 Render Settings → Ray tracing → Path HDR filter（默认关闭），细节和验证范围见 [降噪记录](../docs/performance/m8-path-denoise.md) 与 [阶段计划](../design/phaseplan.md)。

安装包中包含 `project/RenderLab.rlproject` 和 26 实例的 PathTracingGallery 场景；从安装目录运行以下命令可打开窗口，详细操作和依赖见
安装目录 `PathTracing-README.txt`。

```powershell
./renderlab_player.exe --backend dx12 --project project/RenderLab.rlproject --scene PathTracingGallery.scene --pipeline pathtracing
```

## 工具链

固定功能状态与模板附件的独立 GPU 回归可运行 `ctest --preset windows-debug -R 'render_state|rendergraph.contracts' --output-on-failure`，需配置 `RENDERLAB_GPU_TESTS=ON`；状态与逐面访问接口见 [渲染状态](../docs/render-states.md)。

参数 ABI 生成回归为 `ctest --preset windows-debug -R 'parameters.contracts|shader.contracts' --output-on-failure`。Shader 工具新增 `--cpp OUTPUT.hpp`，为带 Schema 的 `.params` 输出 C++ 数据/打包代码；参数声明、类型头与 handle 见 [参数接口](../docs/shader-parameters.md)。

本轮验证环境如下，第三方源码按提交固定，构建时自动下载到各构建树的 `_deps`。

| 工具 | 实测版本 |
| --- | --- |
| Visual Studio | Community 2026 18.10.1 |
| MSVC | 19.51.36257.0，工具目录 14.51.36231 |
| Windows SDK | 10.0.26100.0 |
| CMake | 4.3.1-msvc1，项目最低要求 3.28 |
| Ninja | 1.13.2 |
| clang-format | 22.1.3 |
| DXC | 1.9.0.5512（01b62ad47），来自本机 Vulkan SDK 1.4.363.0 |

需要 Visual Studio 的 x64 C++ 工具、Windows SDK 和 CMake/Ninja 组件。源文件使用 `/utf-8`、`/std:c++20`、`/permissive-`、`/Zc:__cplusplus` 和 `/W4 /WX`，不把这些选项传给第三方 Target。当前不使用 C++ Modules，关闭自动模块扫描。

启动 x64 Developer PowerShell 后进入仓库根目录。若当前 PowerShell 尚未初始化开发环境，可使用安装器提供的 vswhere 查找，不把本机绝对路径写进共享预设：

```powershell
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vsPath = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
& "$vsPath/Common7/Tools/Launch-VsDevShell.ps1" -Arch amd64 -HostArch amd64 -SkipAutomaticLocation
chcp 65001
```

配置时由 cmake/MsvcIncludes.cmake 调用当前 MSVC，按 UTF-8 读取实际 /showIncludes 输出并设置 Ninja 的依赖前缀，不依赖旧缓存中的本地化编码。检测失败会中止配置，避免悄悄丢失头文件依赖。

旧构建目录可能已经混入不同头文件版本的目标文件。头文件中的 Command variant 等共享类型变化后，这会表现为 shared_ptr 析构访问冲突，即使增量构建报告成功。修正检测后必须完整重编译一次：

```powershell
cmake --preset windows-debug
cmake --build --preset windows-debug --clean-first
```

不要手工修改生成的 Ninja 文件，也不要仅重新链接 exe。以后配置仍需使用同一开发环境；更换编译器时用 --fresh 重新检测工具链，并完整重编译。

## 依赖

| 依赖 | 固定 Git 对象 | 用途 |
| --- | --- | --- |
| Vulkan-Headers | `2cd90f9d20df57eac214c148f3aed885372ddcfe` | Vulkan 头文件 |
| volk | `a8da8ef3368482b0ee9b0ec0c6079a16a89c6924` | 从系统 Vulkan Loader 加载函数 |
| WinPixEventRuntime | NuGet `1.0.240308001`，固定 SHA-256 见 `cmake/Dependencies.cmake` | DX12 GPU Marker |
| SPIRV-Reflect | `e55086b044225f9b511ae44dbf9b079d3625943f` | SPIR-V 绑定与常量反射 |
| nlohmann/json | `65ee68451d8eb2b5f3a30b410476ab83deb3289b`（v3.12.0） | 缓存、Schema 与材质序列化 |
| DirectXMath | `93e6399d6d15e1e57f80b5cea04d5a8eb892d693`（3.21 / June 2026） | 两后端共用的 CPU SIMD 数学实现 |
| ISPC（可选） | Windows x64 1.28.2；包与 exe SHA-256 见下文 | 默认关闭的环境卷积 SIMD 编译器 |
| D3D12MA（试验，可选） | `0fa62ed3a0a69b73230a8ec1faa752d4061c8dc8`（3.1.0） | B4.5b 试验开关开启时才获取/链接 |

Vulkan-Headers、volk 和 SPIRV-Reflect 对应 Vulkan SDK 1.4.321.0 源码版本，实际运行最低要求 Vulkan 1.3。首次配置需要 Git 和 GitHub 网络访问。依赖来源与授权说明位于各依赖源码的 LICENSE 文件，不在引擎源码中复制或修改它们。

构建需要能同时输出 DXIL 和 SPIR-V 的 DXC。CMake 从 PATH、`VULKAN_SDK/Bin` 或显式 `RENDERLAB_DXC` 路径查找，不在共享配置中保存本机 SDK 路径。M2 同时需要 `dxcapi.h`、`dxcompiler.lib` 和 `dxcompiler.dll`；默认在 DXC 相邻的 Include/dxc、Lib 和 Bin 中定位，也可分别指定 `RENDERLAB_DXC_INCLUDE`、`RENDERLAB_DXC_LIBRARY`。运行库 DLL 随工具复制到输出目录。完整 Vulkan SDK 不是构建必需，但提供 DXC 与验证层更方便。运行需要显卡驱动提供的 Vulkan Loader；DX12 使用系统运行库和 Windows SDK。严格验证额外需要 Windows Graphics Tools 的 D3D12 Debug Layer，以及 Khronos Vulkan Validation Layer（含 synchronization validation 设置）。

例如在本机安装 SDK 后，配置 `VULKAN_SDK`，或在配置命令后加 `-DRENDERLAB_DXC=C:/你的SDK/Bin/dxc.exe`。本机路径也可放入被忽略的 CMakeUserPresets.json。首次配置还会从 NuGet 下载带哈希校验的 PIX 包；构建会将其 DLL 复制到程序目录。不要仅复制 exe 后删掉同目录的 DLL 或 shaders。

## 配置与构建

```powershell
cmake --preset windows-debug
cmake --build --preset windows-debug --parallel 4
ctest --preset windows-debug

cmake --preset windows-release
cmake --build --preset windows-release --parallel 4
ctest --preset windows-release
```

输出分别在 `out/build/windows-debug` 和 `out/build/windows-release`。默认注册不需要创建设备的测试，包含实际 DXC 双目标编译的 `shader.contracts`、生成 C++ 契约的 `parameters.contracts`、流式计时数据的 `benchmark.contracts` 和 `cpu_benchmark.contracts`；实际清单以 `ctest --preset windows-debug -N` 为准。预设与依赖版本纳入 Git，本机设置使用被忽略的 `CMakeUserPresets.json`。

完整验收启用 GPU 测试；配置后的实际清单以 `ctest --preset windows-debug -N` 为准。GPU 测试要求验证层和桌面会话，会短暂打开原生窗口：

```powershell
cmake --preset windows-debug -DRENDERLAB_GPU_TESTS=ON
cmake --build --preset windows-debug --parallel 4
ctest --preset windows-debug

cmake --preset windows-release -DRENDERLAB_GPU_TESTS=ON
cmake --build --preset windows-release --parallel 4
ctest --preset windows-release
```

GPU 测试使用 `--validation on`，层不可用时失败，不静默降级。仅运行基础测试可使用 `ctest --preset windows-debug -LE gpu`，但这不能替代设备验收。

## CPU 与基础优化基线

构建正常目标后可运行独立 CPU 测量，不需要 GPU/桌面：

```powershell
./out/build/windows-release/renderlab_cpu_benchmark.exe out/benchmarks/cpu-baseline.json 5
ctest --preset windows-debug -R 'cpu_benchmark.contracts|content.contracts|pbr.contracts'
python tools/benchmark/run.py tools/benchmark/suites/foundation.json --output out/benchmarks/foundation
```

输出路径不得已存在。CPU 工具调用真实实现，结果含所有重复和二进制/源码身份；单线程 kernel、
环境重新生成与稳定帧不是同一种成本。指标、探针开关和误差边界见 [Benchmark](../docs/benchmark.md#场景准备分解与-cpu-kernel)。

环境预计算的独立原始算法对照为 `ctest --preset windows-release -R '^environment.contracts$'`，
Debug 同名测试也需运行。CPU 报告的 `warmupMs` 包含首次构建固定表/LUT，`samples` 是暖调用；
BRDF 暖调用返回独立副本而非重新积分，不能把该成本与旧版每次重新积分混为同一种 kernel。

### 可选环境 SIMD

默认 `RENDERLAB_ENVIRONMENT_SIMD=OFF`，不要求 ISPC。可选路径固定官方 Windows x64
ISPC 1.28.2；从 [官方发布](https://github.com/ispc/ispc/releases/tag/v1.28.2) 下载
`ispc-v1.28.2-windows.zip`，SHA-256 为
`25966868d97a6f9bc38501b864883558994189446476584e5e491476d540de17`。
解压到忽略的 `out/tools` 等本机目录，不将编译器提交到仓库。
CMake 再检查 `bin/ispc.exe` 的 SHA-256
`886c7b3c82164dbcce02479a5a9e5880cd7f91b543c551eff561c57007b1f28d`；
路径不匹配、内容不同或未安装会明确失败，不静默假装使用 SIMD。

```powershell
cmake --preset windows-release -DRENDERLAB_ENVIRONMENT_SIMD=ON -DRENDERLAB_ISPC="<解压目录>/bin/ispc.exe"
cmake --build --preset windows-release
ctest --preset windows-release -R '^environment.contracts$' --output-on-failure
./out/build/windows-release/renderlab_cpu_benchmark.exe out/benchmarks/cpu-simd.json 5
```

默认生成 SSE2/AVX2 的运行时分派，不全局启用 AVX。验证 SSE2 实现时追加
`-DRENDERLAB_ISPC_TARGETS=sse2-i32x4`；恢复分派时使用
`"-DRENDERLAB_ISPC_TARGETS=sse2-i32x4;avx2-i32x8"`。只接受这两种组合，不支持强制 AVX2-only
后悄悄在旧 CPU 上执行。Debug 同样可启用并运行测试；关闭时重新配置
`-DRENDERLAB_ENVIRONMENT_SIMD=OFF`，不删除普通 C++ 路径。

这是具有浮点误差的可选卷积实现，不是逐位等价替代；未滤波图块保持 C++。
无 task/Job System、fast-math、FMA 或独立 SIMD 运行库，使用系统数学函数。
ISPC 的 gather/scatter 性能提示保留；`cmake --install` 复制 ISPC 许可证和第三方声明。
误差、CPU/ISA 与收益限制见 [基础优化实测](../docs/performance/b4-foundation.md)。
本轮实际完整验证使用 NMake 构建树 `out/build/m5-{nmake,release}`；新 Ninja 构建目录的
编译器探针受沙箱影响未完成，不将上述预设示例本身当作 Ninja 验收证据。

## GPU 内存诊断

普通 C++ 构建即可验证计费；实际本轮构建树为 `out/build/m5-{nmake,release}`：

```powershell
ctest --test-dir out/build/m5-release -R 'memory.contracts|rendergraph.contracts' --output-on-failure
ctest --test-dir out/build/m5-release -R 'gpu\.(dx12|vulkan)\.(alias|rhi)$' --output-on-failure
./out/build/m5-release/renderlab_player.exe --backend dx12 --headless --validation on --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene --width 640 --height 360 --benchmark 8 --warmup-frames 8 --output out/memory-probe --profile out/memory-probe/report.json
```

另以 Debug 和 Vulkan 运行同一入口；GPU 用例要求 `RENDERLAB_GPU_TESTS=ON`。
报告 `memory` 中的 used/peak 是 tracked 分配范围，reserved/peak 是底层保留 backing；
各自另有数量。`--gpu-budget-mib` 约束 reserved，空闲块也不能隐藏为零。
`driverBudgets` 按 DXGI segment / Vulkan heap 返回驱动估计，未知为 null；process working set
和 private bytes 分别是进程工作集与 private commit，不与 GPU 数字相加。
导出时才显式查询驱动，逐帧 `GetMemoryStats()` 不查询 OS。

关闭日志应核对 allocated、reserved、allocations、blocks，而非仅检查第一个零值。
当前普通路径仍 committed/dedicated，二者通常相等；统计契约本身不是 D3D12MA/VMA 集成。
字段与生命周期、预算边界见 [GPU 内存计费](../docs/gpu-memory.md)，实际验收只见阶段计划。

### DX12 分配器试验入口

`RENDERLAB_DX12_MEMORY_ALLOCATOR=OFF` 为默认值。其它阶段保持 OFF，不需要 D3D12MA；
正常 DX12/Vulkan 分配仍分别是 committed/dedicated，原生 Alias 路径不变。
当前 ON 代码是未完成验收的检查点，不作为正式性能或稳定性结论；恢复清单在阶段计划。
先初始化本章的 MSVC 开发环境，建议在独立目录开启，不覆盖其它任务正在使用的默认构建：

```powershell
cmake -S . -B out/build/b4-allocator-release -G "NMake Makefiles" -DCMAKE_BUILD_TYPE=Release -DRENDERLAB_GPU_TESTS=ON -DRENDERLAB_DX12_MEMORY_ALLOCATOR=ON
cmake --build out/build/b4-allocator-release
ctest --test-dir out/build/b4-allocator-release -R 'memory.contracts|rendergraph.contracts|gpu.dx12.memory|gpu\.(dx12|vulkan)\.(alias|rhi)$' --output-on-failure
./out/build/b4-allocator-release/renderlab_gpu_memory_tests.exe dx12 out/b4/dx12ma/measure-new --measure
```

另建 Debug 目录复验；随后仍需完整 GPU、窗口、编辑器和实际安装检查。
可用本机忽略目录的源码缓存追加 `-DFETCHCONTENT_SOURCE_DIR_D3D12MA=<本机路径>`，
但必须核对其 Git HEAD 是上述固定提交且没有本地改动；该缓存不是共享构建的必需条件。

独立测量工具默认关闭验证层（`--measure`），区分每个新 Runtime 的初始化、首轮与五次暖
资源创建/释放，输出实际 exe/source hash、allocated/reserved 和块数。它没有记录渲染命令，
不是 GPU 执行时间、完整场景加载或 FPS。输出目录需使用新路径；没有成对运行前不宣称加速。
普通 OFF 构建也可以运行该工具的 `--measure` 作为 committed 对照，allocator 合约用例只在 ON 注册。
从历史源码 `36f6275` 构建同一测量文件时，只添加该测试目标并定义 `RENDERLAB_MEASURE_ONLY=1`；
不将这些忽略的测量快照当作当前引擎源码，也不在主 checkout 回退其它人的变更。

回到日常工作时在对应目录重新配置 `-DRENDERLAB_DX12_MEMORY_ALLOCATOR=OFF` 并重建。
库的 MIT 许可证与 NOTICES 安装规则仅在 ON 时加入，尚需下次实际验证。

## 运行 Sandbox

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan
./out/build/windows-debug/renderlab_sandbox.exe --help
```

无窗口初始化并导出报告：

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --headless --validation on --report out/reports/dx12.json
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --headless --validation on --report out/reports/vulkan.json
```

默认使用 `--validation auto`，验证层缺失会给出警告并在报告中标记禁用；`on` 要求可用，`off` 明确关闭。能力表表示硬件支持，不代表引擎已启用光追、Mesh Shader 或 GPU Driven。

`--adapter N` 使用当前后端报告中的索引，默认优先硬件高性能适配器，不自动选择软件适配器。两种 API 的枚举顺序可能不同。`--exit-after-ms N` 或 `--frames N` 自动关闭窗口。`--window-test` 在呈现中执行十次尺寸/暂停变化与两次最小化恢复，不要用过短的退出时间截断它。不提供 `--headless` 时才运行窗口循环；`--headless` 单独使用仍只输出设备报告。


验收并保存读回图像：

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --headless --validation on --rhi-test --output out/m1
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --headless --validation on --rhi-test --output out/m1
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on --window-test
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --frames 1
```

`out/m1/dx12` 和 `out/m1/vulkan` 各包含 `triangle-noise.bmp`、`noise.bmp` 与去除行 padding 的 `noise.rgba`。CTest 使用各构建目录的 `acceptance/后端` 输出图像与原始数据，`logs` 输出日志，`Testing/Temporary/LastTest.log` 保留测试结果。Compute 噪声为固定种子、257×131 的两次 Dispatch，CPU 参考检查全部像素；屏幕样例另测深度、绕序、线性混合、sRGB 和采样坐标。

Sandbox 从可执行文件同目录的 `shaders/dx12` 或 `shaders/vulkan` 读取 M1 构建产物，启动工作目录可以不同。修改 M1 HLSL 后运行正常构建即可重编译；该底层样例保留固定入口，独立于 M2 资产工具链。

日志默认写入当前工作目录的 `logs/renderlab.log`，可用 `--log PATH` 修改。JSON 报告通过 `--report PATH` 指定，父目录会自动创建。日志与报告均为 UTF-8 无 BOM、LF。返回码 0 表示成功，1 表示运行或验证错误，2 表示参数错误。

## Shader 与材质工具

间接提交专项启用 `RENDERLAB_GPU_TESTS=ON` 后构建 `renderlab_indirect_tests`，执行
`ctest --test-dir out/build/windows-debug -R 'gpu\.(dx12|vulkan)\.indirect' --output-on-failure`。
Release 替换构建目录；测试要求支持多条间接、Count 与非零 firstInstance 的设备，始终使用 Validation On。
公共 ABI、同步与覆盖范围见 [GPU Driven](../docs/gpu-driven.md)。

有界非一致纹理数组的独立入口是 `renderlab_descriptor_array_tests`，CTest 使用
`-R 'gpu\.(dx12|vulkan)\.descriptor_array'`；要求 64 个 sampled-texture 数组元素和对应非一致索引能力。

实际场景可添加 `--submission indexed-direct` 或 `--submission cpu-indirect`，与
`--pipeline forward|deferred|raytracing` 独立组合；默认 `--submission direct` 保留原始基线。
例如 `renderlab_sandbox.exe --backend vulkan --headless --validation on --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene --submission cpu-indirect --output out/indexed`。
场景专项为 `renderlab_indexed_scene_tests` / `gpu.dx12.indexed_scene` / `gpu.vulkan.indexed_scene`，
支持范围、容量与内存边界见 [GPU Driven](../docs/gpu-driven.md#场景索引基线)。

`--submission gpu-culled` 启用 Compute 视锥剔除与 GPU Count，保留上述 CPU 对照。

场景可独立添加 `--recording-threads 4` 启用 CPU 并行原生命令录制，范围 1..16，默认 1；与几何提交/管线选择独立。资源准备和 Graph 回调仍在 owner 线程，单 Graphics Queue 按原序提交。使用 `--cpu-profile` 和 Benchmark 的 `recordingThreads` 配对测量；`rhiNativeRecordMs` 包含任务调度/等待，已经包含在 NativeSubmit 中。`ctest --test-dir out/build/m5-release -R 'recording.contracts|indexed_scene' --output-on-failure` 检查线程持久性、异常与双后端串并行图像/时间戳；契约见 [并行录制](../docs/parallel-recording.md)。

场景 `--submission gpu-culled --async-compute` 可把清零/视锥剔除交给独立 Compute Queue，默认关闭；可与 `--recording-threads 1|4` 配对。DX12 使用 COMPUTE 队列，Vulkan 首版要求 Graphics family 的第二队列；不支持时明确报错。`ctest --test-dir out/build/m5-release -R 'rendergraph.contracts|indexed_scene' --output-on-failure` 验证依赖、失败保活、GPU 可见列表与连续帧 History。运行 `python tools/benchmark/run.py tools/benchmark/suites/async-compute.json --output out/benchmarks/async-compute` 前先由 indexed_scene 测试生成规模场景；状态与交接见 [异步 Compute](../docs/async-compute.md)。

`--memory-alias` 可选复用同 Graphics Queue 上不重叠的瞬态附件，默认关闭，可与上述队列/线程选项组合。`ctest --test-dir out/build/m5-release -R 'rendergraph.contracts|\.alias$|indexed_scene' --output-on-failure` 验证规划、原生共享分配、取消/连续帧和像素一致性；分配与限制见 [内存 Alias](../docs/memory-alias.md)。
规模性能套件先运行 `ctest --preset windows-release -R 'gpu.dx12.indexed_scene'` 生成固定场景，
再执行 `python tools/benchmark/run.py tools/benchmark/suites/gpu-driven.json --output out/benchmarks/gpu-driven`。
该配置为短测；完整条件与局限见 [测量记录](../docs/performance/m6-gpu-driven.md)。

```powershell
./out/build/windows-debug/renderlab_shaderc.exe shaders/m2/surface.shader --cache out/shader-cache --schema out/surface-schema.json
./out/build/windows-debug/renderlab_shaderc.exe shaders/m2/surface.shader --target spirv --schema out/spirv-schema.json

./out/build/windows-debug/renderlab_material_demo.exe dx12 shaders/m2/surface.shader out/m2/dx12
./out/build/windows-debug/renderlab_material_demo.exe vulkan shaders/m2/surface.shader out/m2/vulkan

ctest --preset windows-debug -R 'shader.contracts|material' --output-on-failure
```

shaderc 默认编译两个目标，支持 `--target dxil|spirv|both`，省略 `--schema` 时向终端输出完整参数表、元数据、偏移和变体。开启 `--cache` 后，相同输入的第二次编译输出 cacheHit=true；修改声明、工具 Include、宏或共享模块会失效。清除缓存可直接重建。

material_demo 是代码驱动的无窗口材质样例和 GPU 验收入口，始终启用严格验证。它创建材质、修改颜色/纹理/变体、保存与重载，渲染到 sRGB 目标并读回；还测试 Compute cbuffer/SRV/UAV 和后台重载。输出目录包含 `material-default.bmp`、`material-edited.bmp`、`material-reloaded.bmp`、`sample.material`、`material.log` 和可重建缓存。测试只修改输出目录中的 Shader 副本。源码语法与 API 见 [Shader 与材质](../docs/m2-shader-material.md)。

若已有 Sandbox 实例占用输出 exe，可使用另一个构建目录：

```powershell
cmake -S . -B out/build/windows-m2-debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DRENDERLAB_GPU_TESTS=ON
cmake --build out/build/windows-m2-debug --parallel 4
ctest --test-dir out/build/windows-m2-debug --output-on-failure
```

仍须在 Developer PowerShell 中配置 DXC 环境。M2 本轮使用上述隔离 Debug 目录及相同方式配置的 `windows-m2-release`，避免覆盖已运行的 Sandbox。

## Render Graph 与 Feature

默认 Sandbox 窗口使用 Custom Feature 注册 → Create → 每帧 Graph 构图，不注入 Forward 内置流程。`--rhi-test` 保留直接 RHI 验收，`--graph-test` 验证图路径与直接路径的图像一致性。

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on --graph-dump out/m3/frame.json
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --graph-no-update
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --graph-no-cull --frames 60

./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --headless --validation on --graph-test --output out/m3 --log out/m3/dx12.log
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --headless --validation on --graph-test --output out/m3 --log out/m3/vulkan.log
ctest --test-dir out/build/windows-debug -R 'rendergraph.contracts|gpu.*.graph' --output-on-failure
```

示例使用标准 windows-debug 预设，也可使用已有隔离构建目录或 windows-release。M3 完整测试为 19 项：7 项 CPU/CLI 和 12 项 GPU。`--graph-no-update` 省略噪声更新 Pass，画面显示未经过 XOR 更新的噪声；`--graph-no-cull` 让无消费者的测试 Feature 也执行。两者用于确认功能与图编译选择，不改变执行器。

`--graph-dump` 导出首个窗口帧的计划，包含 Pass 来源、存活/剔除原因、资源版本、依赖、屏障、生命周期和 CPU 编译/准备/录制耗时。GPU Capture 可以通过每个 Pass 的 Marker 定位工作；当前不提供每 Pass GPU Timestamp。

`--graph-test` 输出 `后端/triangle-noise.bmp`、`noise.bmp`、`noise.rgba`、六帧的 `plan-N.json` 、`buffer-plan.json` 和 `forward-plan.json`。正常更新时，全部颜色字节与直接 RHI 绘制比较；固定噪声保持既有 SHA-256。缓冲探针验证上传、复制、常量、结构化缓冲的两次 Compute 和读回。普通 Forward 另检查透明混合、只读深度与独立阶段快照。CPU 合约检查 Create 的乱序注册、依赖缺失/重名/环和已创建组合隔离。详细 API 与限制见 [Render Graph 与 Feature](../docs/m3-rendergraph.md)。

## M4 项目场景

构建 Sandbox 会同步内置库到 exe 附近 shaders/RenderLab；修改 HLSL 后重新构建即可更新，不需要修改 C++ 来触发链接。

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on --project sample/Scenes/RenderLab.rlproject --scene Main.scene
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --project sample/Scenes/RenderLab.rlproject --scene Main.scene
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --headless --validation on --project sample/Scenes/RenderLab.rlproject --scene Main.scene --output out/m4
ctest --test-dir out/build/windows-debug -R 'content.contracts|gpu.*.scene' --output-on-failure
```

项目窗口用 WASD 移动，Q/E 下降/上升；上下方向键绕相机自身右轴俯仰，左右方向键绕父空间上轴转向。失焦时清空按键。无 --project 仍是 Custom Graph Demo。--project --headless 输出一帧及 scene-plan.json；--scene-test 在参考场景上增加行为验收，普通项目无需开启。

### Deferred Pipeline

Deferred 与 Forward 可用同一 Scene 项目切换；窗口内启动 `--debug-panel` 后，在调节面板首项选择 Pipeline。Forward 是默认项。CLI 可在 `--pipeline forward|deferred` 中指定离线输出：

```powershell
cmake --build --preset windows-debug --target renderlab_sandbox
out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --headless --validation on `
  --pipeline deferred --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene --width 640 --height 360
out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --headless --validation on `
  --pipeline deferred --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene --width 640 --height 360
```

GBuffer 格式、深度重建、透明材质路径和限制见 [Deferred Pipeline](../docs/deferred-pipeline.md)。菜单只列出当前已实现的组合；Path Tracing 与 Forward+ 在各自阶段完成后再加入。

参考项目包含原创 Cube/Sphere glTF、棋盘纹理、项目 Copper Shader/材质、父子对象和两个方向光；只选 UUID 最小的启用光。远处立方体用于剔除验证。数据格式与范围见 [M4 场景](../docs/m4-scene.md)。

```powershell
./out/build/windows-debug/renderlab_shaderc.exe sample/Scenes/Assets/Copper.shader --include shaders --cache out/m4/shader-cache --schema out/m4/copper-schema.json
```

Assets 与 .meta 纳入版本管理，Library 可以清除重建。不要原地改写命令正在使用的 Upload 数据。资产首次上传可等待，普通帧仍使用现有完成点与帧管理。

### Ray Tracing 组合与 Ray Query

光追 progressive 历史最多缓存四个 View，并按最近使用顺序与 native 预算的 1/8 软字节目标淘汰非活动 View；高分辨率可能只保留一到两个。活动 View 不因软目标被拒绝，最终仍受 native 总限额约束。Headless 报告的 `resourceReuse.rayScene` 提供累计打包/上传次数、缓存 View 数、淘汰次数和 progressive 请求字节数。

场景宿主（Sandbox/Player）默认 tracked allocation 上限为 2048 MiB，Graph 资源缓存以其中 3/4 为上限，给资产、AS、历史和上传留出余量；需要时可用 `--gpu-budget-mib 4096` 显式调整。它统计 Buffer/Texture 的 native 分配，包括 Host 可见上传/读回，不是显卡实时可用显存，也不一次性预留这些内存。独立 RHI Demo 默认仍为 256 MiB。窗口分辨率、在途帧和保留的历史视图都会影响峰值；预算不足时日志给出 requested/used/limit。

窗口尺寸可能被桌面工作区限制，profile 的 width/height 来自 CLI 请求参数，不能单独证明实际客户区尺寸。高分辨率验证需检查实际资源规模（如 `--graph-dump` 的 CameraColor/DisplayColor 字节数），或使用明确尺寸的离屏目标；普通 `--window-test` 还会主动缩小窗口。

支持 AS/Ray Query/TraceRays 的设备可在 Pipeline 菜单选择 **Ray Tracing**，CLI 使用 `--pipeline raytracing`。当前组合以 Deferred 为主体，通过独立 Ray Query Pass 生成方向光阴影可见性，并用 TraceRays 生成一次反射、静止历史累积与独立合成；Shadow 纹理查看项显示此可见性图。方向光的 Shadows 开关控制阴影效果。反射仅支持内置 Lit/Unlit 不透明材质。当前仅支持不透明静态几何，Masked 材质会给出诊断，透明材质仍走 Forward。

```powershell
out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on `
  --project sample/Scenes/RenderLab.rlproject --scene RayTracing.scene --pipeline raytracing --debug-panel
out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --headless --validation on --as-test
ctest --test-dir out/build/windows-debug -R "acceleration_structure|ray_query_scene" --output-on-failure
```

`--as-test` 还运行原生 TraceRays 的三角形命中/未命中、索引 PBR 和 PSO/ShaderTable 代际重建检查；成功日志分别列出 Ray Query 与 TraceRays。

Texture 菜单可查看 Reflection (raw sample)、Reflection (history) 与 Reflection (denoised)。Final/HDR 默认开启反射降噪重建，面板 **RT denoise (Final / HDR)** 可随时切换；CLI 用 `--denoise on|off`，不重置累积。降噪查看用 `--view reflection-denoised`，始终显示滤波结果；Raw/History 始终未滤波。粗糙度 ≤0.05 的镜面旁路，2048 spp 后旁路，滤波不回写未滤波历史。

默认时间降噪使用独立单帧信号、材质去调制、稳定命中引导、接收表面/反射视差重投影及三尺度方差引导滤波。面板 **Temporal reprojection (requires denoise)** / CLI `--temporal-denoise on|off` 单独控制；关掉此项可回到原空间滤波基线，`--denoise off` 关闭两者。支持静态场景中的相机运动；场景/材质/光照变化、投影/尺寸变化或相机大幅跳转重置时间历史。反射跟踪是局部平面近似，没有对象运动矢量或通用曲面镜像跟踪，仍可能有高光偏差/拖影。面板 Temporal source 是 CPU 判定可供重投影的连续帧数，不是 GPU 接受像素数或 spp；未滤波 RT history 在移动时仍重置。[接口与限制](../docs/temporal-reflections.md)、[完整运动序列对照](../docs/performance/m5-reflection-stability.md)。

默认时间降噪根据与持续 1/N 累积匹配的局部误差，连续结合静止累积与时间先验；大尺度平滑先随置信度提高而减弱，小尺度仍能处理零星亮点。控制权重限制逐帧变化，替换原先 8–64 spp 的固定交接，减轻亮点先扩散再缩小。仍有反射细节模糊和置信度估计偏差，2048 spp 精确回到未滤波结果。无需新增开关，已运行的程序需重启加载 Shader。[自适应重建对照](../docs/performance/m5-adaptive-reflections.md)、[上一版静止收敛记录](../docs/performance/m5-stationary-reflections.md)。

CLI 对应 `--pipeline raytracing --view reflection-raw` / `reflection-history`；raw 固定单样本且不读旧历史，相机运动会重置累积。Final/history 静止时持续按 1/N 累积；面板的 RT history 显示实际 spp 与已观察到的重置次数，超过 64 后应继续增长。纯光栅对照用 `--pipeline forward` 或 `deferred`。自定义 Shader 缺少 GBuffer 或光追表面实现时，窗口菜单恢复原选项并显示原因；如原始 Copper 场景可继续用 Forward，三种模式对照请用下列 RayTracing 项目。

RayTracing 场景只保留不透明地面、球和立方体，适合在三种组合间对照。AS 接口、资源声明、scratch 与在途 TLAS 生命周期见 [光追基础](../docs/raytracing.md)。Path Tracing 按 M8 计划保留，Forward+ 按 M6 计划保留；实现后可加入现有类型化菜单选项表。

## M4.3 PBR 参考场景

Pbr 场景提供固定材质球。上排从左至右是粗糙度 0.08/0.3/0.65/1 的金属，下排是对应非金属；下排第三个含 Normal Map，第四个含 Metallic-Roughness 图，底部小球演示 Unlit HDR。Studio、Normal 与 MR 图是原创程序测试纹理。

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --headless --validation on --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene --output out/m4-pbr
ctest --preset windows-debug -R 'pbr|content.contracts|gpu.*.scene' --output-on-failure
```

场景文件可保存 exposure（stops）及 environment 的 image UUID、intensity、rotation（度）。空环境图使用 ambient 均匀 radiance；环境源为 sRGB lat-long 图，尚无 .hdr/.exr 导入。材质使用普通 .material，可指定 RenderLab/Lit 或 RenderLab/Unlit；项目 Copper Shader 继续保留。运行中改材质值会按文件时间重新读取；场景文件修改后需重启项目。WASD/QE/方向键控制不变。

新增 pbr.contracts、gpu.{dx12,vulkan}.pbr 与 gpu.{dx12,vulkan}.pbr_window；输出在各构建树 pbr/后端，包含材质球与单项参考 BMP、Graph JSON、日志和隔离测试资产。测试不会修改 sample。双后端图像对照需相同配置，物理模型与支持限制见 [Forward PBR 契约](../docs/m4-forward-pbr.md)。

## M4.4 阴影与透明场景

Shadow 场景包含实体、网格裁剪和透明薄片，地面用于观察阴影。内置 Lit/Unlit 使用 Surface/Blend/AlphaClip 属性：Opaque、Opaque+AlphaClip、Transparent+Alpha 分别对应不透明、alpha 裁剪和 straight alpha 混合；alpha_cutoff 默认 0.5。方向光组件保存 shadows、shadowResolution、shadowBias、shadowNormalBias；旧场景默认关闭阴影。材质为 v2 并引用 Shader UUID，旧资产迁移见 [Shader 资产](../docs/shader-assets.md)。

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on --project sample/Scenes/RenderLab.rlproject --scene Shadow.scene
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --project sample/Scenes/RenderLab.rlproject --scene Shadow.scene
ctest --preset windows-debug -R 'surface|content.contracts' --output-on-failure
```

专项参考图与 Graph JSON 在构建树 surface/后端；原始场景不会被测试修改。透明在 HDR 空间混合后统一显示变换，按物体中心从远到近排序，不支持相交面的正确排序。单张阴影、alpha 导入和硬件要求见 [契约](../docs/m4-shadows-alpha.md)。

## M4.5 演示与 Player

`--debug-panel` 打开原生调试面板，也可在场景窗口按 F1 显示/隐藏。面板可切换最终画面/HDR/阴影图/环境图集/BRDF LUT、阴影质量、主光阴影、曝光、冻结/重置相机；改动只作用于当前运行。WASD/QE 和方向键使用有焦点的渲染窗口。

```powershell
./out/build/windows-debug/renderlab_sandbox.exe --backend dx12 --validation on --project sample/Scenes/RenderLab.rlproject --scene Shadow.scene --debug-panel --quality medium --width 1280 --height 720
./out/build/windows-debug/renderlab_sandbox.exe --backend vulkan --validation on --project sample/Scenes/RenderLab.rlproject --scene Shadow.scene --view shadow --fixed-camera
ctest --preset windows-debug -R 'tools_window|player|surface|rendergraph.contracts|core.contracts' --output-on-failure
```

固定基线用 Release、关闭验证层并保留 profiling。`--benchmark 120` 先预热 5 帧再记录 120 帧，最后额外截图，输出 scene.bmp 和 scene-plan.json；JSON 包含 CPU、逐 Pass GPU、RHI 分配和进程内存。相同命令将 backend 改为 vulkan 可对照。

```powershell
./out/build/windows-release/renderlab_player.exe --backend dx12 --validation off --headless --project sample/Scenes/RenderLab.rlproject --scene Shadow.scene --quality medium --width 1280 --height 720 --benchmark 120 --profile out/m4-baseline/shadow-dx12.json --output out/m4-baseline/shadow
```

Player 必须指定 --project，不运行 Sandbox 的 RHI/Graph 验收示例。安装为独立目录后，进入该目录运行同样的项目格式；无需 C# 或源码树，机器仍需当前 MSVC x64 运行库和图形驱动。

带 `rendering` 的项目使用清单中的默认管线；`--pipeline forward|deferred|raytracing|pathtracing` 显式覆盖为内置管线。项目模块需先与宿主同构建并放在清单指定的项目内路径，部署项目时一并携带；模块格式与限制见 [项目模块](../docs/project-modules.md)。原生调试面板只提供内置管线选择。

```powershell
cmake --install out/build/windows-release --prefix out/player
cd out/player
./renderlab_player.exe --backend dx12 --validation on --project project/RenderLab.rlproject --scene Shadow.scene --debug-panel
```

安装包含 Player、DXC/PIX DLL、shaders/RenderLab 和示例项目 Assets/.meta/清单；不复制 Library，首次启动会重建。基线与边界见 [性能记录](../docs/performance/m4-rtx5060.md)，接口与计时范围见 [工具契约](../docs/m4-tools.md)。

## Benchmark 与双后端分析

先构建 windows-release。单次按时长运行（预热至少 5 帧且至少 2 秒，再测至少 10 秒）：

```powershell
./out/build/windows-release/renderlab_player.exe --headless --backend dx12 --validation off --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene --width 1280 --height 720 --quality medium --benchmark-seconds 10 --warmup-seconds 2 --profile out/benchmarks/single/report.json --samples out/benchmarks/single/frames.jsonl --output out/benchmarks/single/capture
```

报告为 v2 JSON，逐帧原始数据为 JSONL；不指定 profile/samples 时自动放到 OUTPUT/BACKEND。旧 `--benchmark N` 继续支持并使用同一数据导出链路。计时与 FPS 含义见 [Benchmark 契约](../docs/benchmark.md)。

批量样例按 DX12/Vulkan 交替顺序分别执行 PBR，默认各 3 次，每次预热 2 秒、测量 10 秒。工具默认自动创建 out/benchmarks/UTC时间戳；指定 `--output DIR` 时要求目录尚不存在。核心运行/分析只需 Python 3.10+，可选图表使用已验证的 Python 3.12 依赖环境：

```powershell
python -m venv out/benchmark-env
./out/benchmark-env/Scripts/python.exe -m pip install -r tools/benchmark/requirements.txt
./out/benchmark-env/Scripts/python.exe tools/benchmark/run.py tools/benchmark/suites/pbr.json --plots
```

可用 `--seconds`、`--warmup-seconds`、`--repeats`、`--backends`、`--validation on|off` 或 `--exe PATH` 覆盖样例；新增场景在配置 cases 中登记，相对项目路径以配置文件目录为基准。完整参数可运行 `run.py --help`。

扩大样本或定位 CPU/驱动差距：

```powershell
python tools/benchmark/run.py tools/benchmark/suites/pbr.json --seconds 20 --warmup-seconds 5 --repeats 8
python tools/benchmark/run.py tools/benchmark/suites/pbr-diagnostics.json
```

诊断配置开启 `cpuProfiling`，也可用 CLI `--cpu-profile`/`--no-cpu-profile` 覆盖；直接 Player 对应 `--cpu-profile`。这组数据额外包含 RHI 创建、提交、Fence 与回收区间/调用计数，计时定义见 Benchmark 文档。

每组输出 manifest.json，各运行目录含原始样本、report/device JSON、日志与测量外截图；analysis 目录含逐指标 CSV、分析 JSON、Markdown 报告及可选 PNG/SVG 图表。报告给出每次 P50/P95/P99、各后端重复均值与重复间标准差。示例独立分析已有数据（替换路径为实际组目录）：

```powershell
./out/benchmark-env/Scripts/python.exe tools/benchmark/analyze.py out/benchmarks/RUN/manifest.json --output out/benchmarks/RUN/reanalysis --plots
python -m unittest discover -s tools/benchmark -p "test_*.py"
```

分析可接受多个完成 manifest 或单次 v2 report，支持独立重画图/新增统计。比较器拒绝截断、失败或配置/设备不匹配的结果；它不会把 Debug/Validation 测试标为正式性能基线。当前为逐帧 GPU 完成点等待的 headless 测量，不代表窗口 Present 的流水吞吐。样例源码按 src/samples/common、rhi、graph、material、scene 分类；一次性迁移脚本已清理，tools/benchmark 为正式维护工具。

## Avalonia 嵌入原型

IDE 打开根目录 `RenderLab.slnx`，以 `RenderLab.Editor` 为启动项目。Visual Studio 普通构建会通过 CMake 配置并增量构建原生 Bridge，再复制 DLL 和 Shader；设计时构建不会启动 CMake。Debug 和 Release 默认分别使用 `out/build/editor-debug` 和 `out/build/editor-release`，可用 MSBuild 属性或环境变量 `NativeBuildDir` 指定已有构建树，单配置构建树的配置必须匹配。首次配置需要可用的依赖来源；离线环境可先按本手册配置原生构建树和依赖，再指定该目录。IDE 的快速最新检查已关闭，以便原生源码变更触发构建。编辑器每个原生视口 Runtime 的应用内存预算为 4096 MiB，含上传和读回资源；它不是驱动可用显存，也不预先分配该容量。大视口和复杂管线仍可能超过预算或实际可用内存。

项目原生模块由对应项目构建，须与 Editor 使用同源码、编译器及 Debug/Release 配置。
VS 只构建 Editor；项目清单显式启用 `reload.buildOnOpen` 后，Editor 打开该项目时会先
自动构建候选模块，验证首帧后启用。直接使用 `dotnet build` 时仍须先构建 Bridge，或使用
下方脚本；根目录 `global.json` 锁定 SDK，`Directory.Build.props` 将托管产物放到
`out/dotnet/<项目名>/{bin,obj}`，Editor 的 Debug/Release 恢复中间文件各自隔离。

额外需要 .NET SDK 10.0.401（根目录 global.json 允许同 feature band 的更新补丁）和 PowerShell 7。Avalonia/Fonts.Inter 固定 12.0.5，AutoSettingUI.Avalonia12 固定 2.0.0，CommunityToolkit.Mvvm 8.4.1、Microsoft.Extensions.DependencyInjection 10.0.0；Debug 开发工具使用模板的 AvaloniaUI.DiagnosticsSupport 2.2.3。包图由 `src/editor/managed/RenderLab.Editor/packages.lock.json` 锁定。AutoSettingUI 依赖及主题已接入，项目自定义配置界面仍在开发。宿主作为后续 Editor 的 MVVM/DI 骨架复用，目前只支持 Windows x64，属于 M7.1 的提前集成试验；模块职责、生命周期和未验证边界见 [宿主契约](../docs/editor-host.md)。

当前工程已从官方 12.0.5 MVVM 模板的 CommunityToolkit 分支整理，不需要重新生成。要在独立目录重现参考模板，可执行以下命令；不要向现有宿主目录使用 `--force` 覆盖 Bridge、manifest 或生命周期实现。

```powershell
dotnet new install Avalonia.Templates::12.0.5
dotnet new avalonia.mvvm -n EditorReference -o out/editor-reference -f net10.0 `
    -m CommunityToolkit -av 12.0.5 --remove-view-locator --no-restore
```

在 x64 Developer PowerShell 中配置原生 Release 构建，然后运行脚本。脚本构建 Bridge、按锁文件恢复托管依赖，并将 DLL、运行依赖和 Shader 复制到托管输出目录。使用已有 Ninja/NMake 构建树时通过 `-NativeBuildDir` 指定目录，Configuration 应与原生构建树匹配。

```powershell
cmake --preset windows-release
./tools/build-editor.ps1
./out/dotnet/RenderLab.Editor/bin/Release/net10.0/RenderLab.Editor.exe --backend dx12
./out/dotnet/RenderLab.Editor/bin/Release/net10.0/RenderLab.Editor.exe --backend vulkan
```

默认目标帧率为 60，`--target-fps 1..240` 设置上限并保留 VSync；`--target-fps 0` 取消限速与强制 VSync。驱动/合成器和实际 CPU/GPU 吞吐仍可能限制帧率，静态光栅仍按需重绘。光栅视口静止后显示 Idle，输入、曝光、管线或尺寸变化后重绘；光追在达到 Renderer 的样本计数上限前继续刷新。`--validation on|off` 和 `--profile on|off` 控制设备验证与 GPU Pass 查询，Release 默认关闭验证，Debug/默认 smoke 开启验证。

固定相机窗口基准显式使用连续刷新；先预热，再采集原生渲染线程的逐帧完成间隔，输出 `performance.json` 和 `frames.json`，不在每帧写文件：

```powershell
./out/dotnet/RenderLab.Editor/bin/Release/net10.0/RenderLab.Editor.exe `
    --backend dx12 --pipeline deferred --validation off --profile on `
    --target-fps 60 --warmup-seconds 2 --benchmark-seconds 5 `
    --output out/m7/benchmark-dx12
```

比较后端/验证模式时保持项目、管线、像素尺寸、缩放、目标帧率与预热一致。检查报告的 `DroppedSamples` 和关闭报告；有丢样的结果不能作为完整分布，GPU Pass 时间也不代表扫描输出延迟。[调度测量](../docs/performance/editor-scheduling.md) 保留本轮基线和解释边界。

有完整 NuGet 缓存的离线机器可以增加 `-OfflinePackageCache C:/你的目录/.nuget/packages`；恢复仍使用 locked mode。直接运行 dotnet 时在仓库根目录使用 `RenderLab.slnx` 作为构建入口；需要自定义原生路径时使用 `-p:NativeBuildDir=绝对路径`。构建脚本跳过本原型没有使用的 Avalonia 商业产品构建遥测，不修改用户全局设置。

默认加载源码仓库的 `sample/Scenes/RenderLab.rlproject`，初始为 Deferred。File / New Project 可在选定目录创建 `.rlproject`、`Assets/Scenes/Main.scene` 和对应资源元数据；目录中已有 `Assets` 或 `Library` 时不会覆盖。Scene / New Scene 默认从 `Assets/Scenes` 选择保存位置，也可选择当前项目 Assets 内其他目录；新场景带相机并在创建后打开。新项目使用内置管线，不自动生成项目 C++ 或 C# 代码。运行中可通过 File / Open Project 选择 `.rlproject`，或从 File / Recent Projects 切换最近成功打开的项目；Scene / Open Scene 可选择项目 Assets 下已有场景；首次打开使用项目启动场景，普通运行恢复上次成功打开的场景。切换会重建视口，失败时尝试重开旧项目或场景。`--project` 可以指定其他项目，`--shaders` 可指定引擎 Shader 根目录；默认使用 exe 同目录的 shaders。点击原生视口后使用 WASD/QE、方向键或右键拖动。此宿主未打包示例项目，移出仓库运行时必须显式提供项目路径。

Cornell Box 风格 GI 场景可打开 `sample/Scenes/RenderLab.rlproject`，通过 Scene / Open Scene 选择 CornellBox，并将管线切为 Path Tracing；场景与限制见 [示例说明](../sample/Scenes/README.md#cornell-box)。

工作台的管线选择支持 Path Tracing，也可通过 `--pipeline pathtracing` 启动；当前场景需要
受支持的设备以及不透明、非 Masked 的内置材质。切换时提交方式归为 Direct，视图归为
Final/HDR；不支持的组合会拒绝并保留已生效配置。静止时按目标帧率持续累积。

M7.2a 接入 Dock.Avalonia 12.0.0.2 与 Serilog：首次启动只显示 Scene 与 Render Settings，Window 菜单打开 Log、Profiler 与 Render Graph；Profiler 现提供实际计数与完成帧诊断。Layout 提供 Default、Diagnostics 与恢复保存布局；普通运行将布局写到项目旁的 UserSettings/Editor/<项目 ID>/layout.json，自检/基准使用各自输出目录，不覆盖日常布局。Scene 浮动/停回会安全重建原生视口并保留相机与管线/曝光。Log 支持筛选、搜索、复制、清空显示和打开日志目录；关闭面板仍写输出目录 logs 下的滚动 JSONL，原生日志保留独立文件。相关包与测试依赖均进入锁文件。

M7.2b 的 Render Settings 已接入提交方式、录制线程/异步/Alias、已有调试视图、光照/环境、阴影、反射、导航速度、帧率/连续刷新和 GPU profiling。项目模块注册的管线也出现在原有管线下拉框中；见 [项目模块](../docs/project-modules.md)。面板显示 Pending/Applied/Rejected 及配置 ID；暂停后可继续改参数，但须恢复或点击 Single frame 才确认生效。Defaults 恢复本次载入默认值，Save/Load preset 使用 UserSettings/Editor/<项目 ID>/render-preset.json，不改 Scene/Material。上次成功应用的管线、帧率和成功打开的场景自动保存在同目录的 session.json，显式命令行参数优先；旧布局和预设读取规则见 [工作台](../docs/editor-workbench.md#默认布局与交互)。Scene 浮动/重建保留整份运行配置。M7.2c 支持在同一面板选择 API/Validation 并点击 Apply API / Retry，等待退休/创建/首帧确认；失败会尝试一次原后端，双重失败可显式 Retry。布局、相机和覆盖保留，GPU 历史重建。

配置验收沿用下方 --smoke：扩展覆盖受支持的三管线/四提交、能力拒绝、快速请求合并、暂停/单帧、预设/宿主重建保留、目标帧率 0↔60，以及曝光保留/照明失效历史。检查实际挂载的 Settings/Log，并通过菜单恢复保存布局，确认 Scene、设置控件和运行配置仍有效。报告保存参与检查的源文件 hash，GPU 专项 gpu.dx12.indexed_scene / gpu.vulkan.indexed_scene 还验证运行覆盖改变真实像素、移除覆盖恢复原图。

M7.2d 的 Render Graph 默认显示实际 Pass × Resource 矩阵。点击单元格查看版本/用途/范围、队列/录制块、依赖和 Alias；下方有生命周期条，可搜索、缩放、滚动与显示被剔除 Pass。Freeze 保留当前观察帧，Refresh 请求一次新帧，Export JSON 写到输出目录 snapshots；默认不读回 RT 像素。Live 最快 500 ms 请求，暂停时需恢复或 Single frame 才得到新图。

M7.2e 的 Profiler 提供完成帧曲线/P50/P95/P99、CPU/GPU 分段、真实调用/批次/实例、内存和观测完成延迟。Freeze 后可从下拉框选择记录帧，Inspect graph 打开同帧图；Export JSON 保存配对数据。GPU visible readback 显式增加 Copy，GPU 模式默认可见数未知；关闭 timing 后 N/A，不沿用旧值。

工作台排版修订后，暂停/恢复、单帧与重置相机位于顶部图标工具栏，悬停查看操作名称；API/Validation 在 Settings 的 Graphics device 分组。设置按属性行对齐、底部提供 Defaults 和预设操作。Profiler 的完整区间与导出路径在 Frame details，Graph 详情栏可拖动分隔线，日志选中后展开完整事件。已有保存布局会继续恢复；可用 Layout → Default/Diagnostics 查看新的默认分栏比例。

观察成本可用 `--benchmark-seconds 8 --warmup-seconds 2 --target-fps 0 --observation basic|timing|graph|readback` 分别运行。四档均使用 GPU Culled 与同一默认视口尺寸，依次为基础计数、附加 RHI/GPU timing、附加 500 ms 图元数据投影、附加 GPU 可见数 Copy/500 ms Profiler 投影。诊断投影在后台执行，不打开 Dock 改变分辨率，因此不包括面板 Canvas 绘制成本；四档输出目录必须不同，比较 performance.json 中 options/源帧/分辨率/丢样。它是一次窗口短测，不代表稳定吞吐或显示器延迟。

`--isolated --output 独立目录` 从默认两面板布局启动，将布局/预设保存在该目录，适合界面复验。普通运行恢复用户上次保存的布局，因此以后启动可能包含诊断面板。

M7.2f 持续验收使用 `--backend dx12 --validation on --soak-seconds 1800 --output out/m72f/soak-dx12`，Vulkan 使用另一输出目录。该模式自动隔离用户布局/预设，以 30 FPS 连续渲染并按时间切换三管线、timing/可见数读回/Alias/线程数和诊断页，定期重建布局；同时在实际连接屏幕间移动，检查当前 DPI 下的原生像素尺寸。`soak-samples.jsonl` 流式保存内存/帧数/丢样/历史预算，`soak-progress.json` 为最新进度；运行到指定墙钟时间后产生 `soak.json`，包含源文件 hash、各 Session 关闭报告和实测屏幕信息。失败写 `soak-failure.txt` 并非零退出。30 分钟需实际等待，不以短测或合成 DPI 代替；UI 手工输入与画面质量另行复验。

双后端自检应分别运行。WinExe 在终端的启动/等待语义可能不同，需要可靠退出码时使用 `Start-Process -Wait -PassThru`；下面的隐藏启动用于无人值守自检，手动检查界面直接运行上面的命令。

```powershell
foreach ($backend in @('dx12', 'vulkan'))
{
    $hostTest = Start-Process ./out/dotnet/RenderLab.Editor/bin/Release/net10.0/RenderLab.Editor.exe `
        -ArgumentList "--backend $backend --smoke --output out/m7/smoke/$backend" `
        -WindowStyle Hidden -Wait -PassThru
    if ($hostTest.ExitCode -ne 0) { throw "Editor host smoke failed: $backend" }
}
```

成功输出 `smoke.json` 和 `close-reports.json`，失败输出 `smoke-failure.txt` 或 `managed-error.txt`。日志/测试报告默认写入仓库的 `out/m7/<backend>`；可用 `--output` 设置独立目录，避免旧报告混淆。本次实测使用 `out/build/m5-release` 原生构建树，原始报告在 `out/m7/嵌入验证/dx12-manifest` 与 `out/m7/嵌入验证/vulkan`。

MVVM/DI 修订后的双后端回归还验证实际编译绑定、按钮命令、错误回滚和重建后的配置保留，最终报告使用 `out/m7/mvvm-final/<backend>`。相机方向有独立 CPU 回归：

```powershell
cmake --build --preset windows-release --target renderlab_editor_input_tests
ctest --preset windows-release -R '^editor.input$' --output-on-failure
```

## 验证结果与边界

M0 的设备初始化历史见 [M0 基础模块](../docs/m0-foundation.md)。M1 的 API、生命周期、分配预算和支持范围见 [最小 RHI](../docs/m1-rhi.md)，各阶段的实际验收配置与结论统一见 [阶段计划](../design/phaseplan.md)。

M1 首期资源为单 mip/layer 的 2D 纹理、显式单流顶点布局和单 Graphics Queue；Vulkan 的 Host 内存要求 coherent，Timestamp 要求 64 位有效计数。资源分配采用显式预算下的 dedicated/committed 分配，尚未采用子分配、Bindless 或 GPU 剔除。验证开启时的 Timestamp 只验证读回链路，不是性能基准。


### 面光源短测

构建 `renderlab_sandbox` 后可对 Cornell Box 的单灯场景测量，调整后端和管线分别运行；下面使用隔离 Release 构建，路径按实际配置替换：

```powershell
./out/build/area-light-release/renderlab_sandbox.exe --backend dx12 --headless --validation off --benchmark 30 --warmup-frames 10 --width 512 --height 512 --pipeline forward --project sample/Scenes/RenderLab.rlproject --scene CornellBox.scene --output out/area-light-benchmark/forward --profile out/area-light-benchmark/forward-profile.json
```

将 `--pipeline` 改为 `raytracing`、`--backend` 改为 `vulkan` 可对照其他路径；为每次运行指定不同输出。GPU pass 名称与数据的解释见 [面光源](../docs/area-lights.md#有限性能测量)。

### 多物体光照压测

`sample/Scenes/RenderLab.rlproject` 可在 Editor 通过 File / Open Project 打开，再通过 Scene / Open Scene 选择 LightStress。命令行示例（构建路径按实际配置调整）：

```powershell
./out/build/area-light-release/renderlab_sandbox.exe --backend dx12 --headless --validation on --benchmark 8 --warmup-frames 2 --width 960 --height 540 --pipeline forward --project sample/Scenes/RenderLab.rlproject --scene LightStress.scene --output out/light-stress/forward --profile out/light-stress/forward.json --log out/light-stress/forward.log
```

可将 `--pipeline` 改为 `deferred`、`raytracing` 或 `pathtracing`，`--backend` 改为 `vulkan`。RTX 5060 Release 的八点灯场景中，Vulkan 四条管线的 headless 短测完成且 validation errors 为零；Release Editor 的 Vulkan Forward、Deferred、Ray Tracing 固定相机短测也完成。旧版本存在描述符块预算耗尽问题；当前仍有有界描述符页预算，更多灯或物体不保证可运行。其他设备、窗口交互和长期性能未验证。更多数据见 [CPU 性能记录](../docs/performance/light-stress-cpu.md) 和 [示例说明](../sample/Scenes/README.md#多物体光照压测)。

## 项目渲染模块示例

在 x64 Developer PowerShell 中，将示例项目的 CMake 源目录加入同一个 Release 构建，再编译并部署其 DLL：

```powershell
cmake --preset windows-release "-DRENDERLAB_PROJECT_SOURCE_DIR=$((Resolve-Path sample/Experiment/ExperimentSource).Path)"
cmake --build --preset windows-release --target example_project_all renderlab_player renderlab_editor_bridge
dotnet run --project sample/Experiment/ExperimentSource/managed/ExperimentPipelines.csproj -c Release -- sample/Experiment/Library/experiment-pipelines.json
./tools/build-editor.ps1
./out/dotnet/RenderLab.Editor/bin/Release/net10.0/RenderLab.Editor.exe --project sample/Experiment/Experiment.rlproject
```

启动 Editor 后，示例项目保存 `ExperimentSource` 中的 C/C++ 或 CMake 文件会自动构建并重载；也可在 File / Build and Reload Project 手动触发，不需关闭 Editor。构建和结果显示在状态栏，失败详情见 Log。示例依赖上面已配置的 `out/build/windows-release`、Visual Studio C++ 工具和内置 CMake；构建脚本先初始化开发者环境，将 DLL 写入临时候选目录。构建错误保留当前会话，加载或首帧失败时尝试恢复旧模块；详情和项目声明格式见 [项目模块](../docs/project-modules.md)。该操作会重建场景、清空 C++ 状态与历史，不构建 C# 设置程序集。构建命令来自项目清单，应只打开和构建可信项目。

`example_project_all` 需要 .NET SDK 和 NuGet 锁定依赖；它构建原生模块和 C# DTO，将
`experiment.dll` 与 `ExperimentSettings.dll` 分别放入项目的 `Library/Modules` 和 `Library/Managed`。
Player 只需原生模块和导出的管线描述；Editor 还需要设置程序集。Library 不纳入
版本管理，重新构建及导出会补回产物。示例节点清空 HDR CameraColor 为蓝色，便于确认管线生效；在 Render Settings 可切到内置管线查看原场景。

该模块还注册 `example.empty`：在 Render Settings 的管线列表选择它，可验证不注入
Forward 渲染阶段的 C++ 构图回调。它将清空后的 `CameraColor` 指定为最终输出；构图和
输出契约见 [项目模块](../docs/project-modules.md)。`example.history` 展示项目纹理历史；
首次及后续帧的颜色不同，缩放视口会按新尺寸重置历史。`example.compute` 使用 Deferred 基底，
加载项目内 `ExperimentSource/shaders/experiment.hlsl`，读取 GBuffer 和项目参数，使用纹理历史
产生可见的时序红色信号。示例的 revision 覆盖参数、视图矩阵和实例身份/变换；原地修改材质
或几何资产时需要自行失效历史。首次使用同步编译，后续修改该 Compute Shader 或其 include 会在后台编译；Editor 将候选在成功提交的帧中应用，失败时保留旧版本并记录日志。`example.rayquery` 使用 Ray Tracing 基底和项目内
`ray_query.hlsl`，红色表示场景遮挡、绿色表示未遮挡，背景为黑色。需要设备支持当前光追基底。
升级到 Graph ABI 20 后须重新构建项目模块。

从示例创建独立课题时，可以把 `Assets`、`ProjectSettings`、`ExperimentSource` 和
`Experiment.rlproject` 复制到新的项目根目录，修改清单 `id` 为新的 32 位小写 UUID，按需
修改项目内的 C++、HLSL 和 C# DTO。然后在引擎仓库目录中，将新项目源码目录指定给构建：

```powershell
cmake --preset windows-release "-DRENDERLAB_PROJECT_SOURCE_DIR=$((Resolve-Path <项目根目录>/ExperimentSource).Path)"
cmake --build --preset windows-release --target example_project_all
dotnet build <项目根目录>/ExperimentSource/managed/ExperimentPipelines.csproj -c Release "-p:RenderLabRoot=$((Get-Location).Path)/"
dotnet run --project <项目根目录>/ExperimentSource/managed/ExperimentPipelines.csproj -c Release --no-build -- <项目根目录>/Library/experiment-pipelines.json
```

CMake 为不同项目源码目录分配不同构建子目录，避免切换时复用另一项目的对象文件；一次
配置只加入一个项目。联合目标向项目 `Library` 写入产物，项目 C# 引用由构建传入引擎根目录。
构建原生 DLL 前需关闭使用它的会话；Editor 的 File/Open Project 可打开已构建项目，当前没有
自动创建项目、自动编译或模块热重载。该路径仍依赖本机引擎构建，不是独立分发包。

```powershell
./out/build/windows-release/renderlab_player.exe --backend dx12 --project sample/Experiment/Experiment.rlproject
```

项目的 `CMakeLists.txt` 可引用 `renderlab_options` 和 `renderlab_rendergraph`，并负责把生成模块放到清单指定位置；入口只接受一个可信源码目录。DLL 与宿主必须同源、同工具链及构建配置。重编译前关闭正在使用该 DLL 的会话；构建树不再需要该项目时重新配置 `-DRENDERLAB_PROJECT_SOURCE_DIR=`。项目切换不会自动构建或重新加载 DLL，Player 打包也不会自动收集它。

同一节点由 C# 注册到默认管线：示例入口位于 `sample/Experiment/ExperimentSource/managed/Program.cs`。
上面的命令将描述导出到被忽略的 Library 目录，须先导出才能打开项目；运行中的项目不监视
它的变化，重新导出后须重新打开。原生注册的 `example.blue` 管线仍可在 Editor 中选择。

`sample/Experiment/ProjectSettings/experiment.json` 定义蓝色分量的项目默认值；改变后需重新打开项目。
Editor 的 Project settings 区支持编辑和 Apply；确认生效后保存个人值。Player 使用文件中的
项目默认值。该示例的 `example.empty` 管线额外注册 Near/Far 两组相同类型的节点参数；
修改后选择 Apply，Player 的对应默认值位于 `ProjectSettings/experiment.json`。程序集热重载
及剩余错误恢复仍在验收。

### ReSTIR GI 项目基线

打开 `sample/Scenes/ReSTIRGI.rlproject`，默认场景是 Cornell Box，默认管线为 Deferred 加 GI。Editor 的 Render Settings 管线列表和 Player 的 `--pipeline` 可选择下列模式。 在 VS 以 `RenderLab.Editor` 启动后打开该项目，Editor 会先在独立的对应配置构建树中构建项目 DLL；首次构建可能较慢。运行时保存项目 C++、头文件或 CMake 代码会自动构建并热重载，失败保留原会话。当前 HLSL 不会触发此热重载；重开项目可加载修改后的 Shader。项目构建会执行项目清单中的命令，只应打开可信项目。

| 整图组合 | Player 参数 | 不透明主表面 |
| --- | --- | --- |
| Deferred | `deferred` | 原有方向光、点灯、LTC 矩形灯、IBL 和自发光 |
| DI | `restirgi.di` | 对最多八盏点灯和两盏矩形灯做 ReSTIR DI，保留其他 Deferred 项 |
| Deferred + GI | `restirgi.baseline` | 在 Deferred 上叠加一次漫反射间接光 |
| DI + GI | `restirgi.di-gi` | 组合上述 DI 与 GI，最后绘制透明层 |
| DI + GI + Reflections | `restirgi.di-gi-reflections` | DI 与 GI 加既有单次镜面光追反射，最后绘制透明层 |

新管线在 Editor 的 Pipeline 列表按 `restirgi.di-gi-reflections` 选择；Render Settings 的 Reflections 可关闭镜面阶段，关闭时退回相同条件的 DI + GI 输出。它需要加速结构、Ray Query 和 Ray Tracing Pipeline；不满足设备能力时明确拒绝。镜面阶段替换已有环境镜面项，粗糙表面保留部分 IBL；透明物体仍在合成后用 Forward 绘制。原默认 `restirgi.baseline` 不变。

`restirgi.direct` 单独显示 DI 估计的局部直接光，便于与逐灯参考对照。整图 DI 默认开启时域复用，空间复用默认关闭。GI 默认复用静止视图历史，每像素每帧生成四个候选。间接光的次级求值覆盖方向光、最多两盏矩形灯和命中表面的发光。环境未命中、间接点光、镜面和多次漫反射仍有整图误差。

整图 DI 与 GI 默认分别对线性 HDR 做逐帧渐进平均；相机、灯光、场景、材质或尺寸改变时重置，运动时不复用显示累积。Editor 在这些管线中持续绘制，静止时也占用 GPU；`restirgi.progressive` 可通过项目设置关闭累积，但管线仍会持续绘制。诊断模式、固定种子和候选平均对照不使用显示累积。该平均不消除 ReSTIR 估计器自身的偏差；动态物体和运动时降噪尚未验收。DI 和 GI 的累积各需两张 RGBA32F 历史纹理（每路 32 B/像素，不含输出和其他历史）；单独 DI 也需准备场景表面以检测材质变化，因而受当前光追表面输入的材质支持限制。

通过 `SceneRenderOptions::projectSettings` 传入布尔键 `restirgi.di-temporal`、`restirgi.di-spatial`、`restirgi.temporal-reuse`、`restirgi.motion-preview`、`restirgi.spatial-preview` 可独立对照复用策略。DI/GI 的时域双缓冲分别为 160 和 288 B/像素。详细测量与边界见[专项阶段计划](../design/restir-phaseplan.md)。

在已初始化的 x64 开发环境中，使用独立构建目录配置本项目（依赖和 DXC 位置按本手册
前文设置），构建后运行：

```powershell
cmake -S . -B out/build/restir-gi -G Ninja -DCMAKE_BUILD_TYPE=Release "-DRENDERLAB_PROJECT_SOURCE_DIR=$((Resolve-Path sample/Scenes/ReSTIRGISource).Path)"
cmake --build out/build/restir-gi --target restirgi_project renderlab_player
./out/build/restir-gi/renderlab_player.exe --backend dx12 --project sample/Scenes/ReSTIRGI.rlproject
```

`restirgi_project` 会将模块写到共享项目根目录的 `Library/Modules/restirgi.dll`；
重建前关闭使用它的项目会话。Vulkan 可将 `--backend` 改为 `vulkan`。
配置时启用 `-DRENDERLAB_GPU_TESTS=ON` 后，可运行双后端历史、重采样与整图参考对照。

```powershell
cmake --build out/build/restir-gi --target restirgi_reservoir_tests restirgi_history_tests restirgi_reference_tests
ctest --test-dir out/build/restir-gi -R '^gpu\.(dx12|vulkan)\.restir' --output-on-failure
```
