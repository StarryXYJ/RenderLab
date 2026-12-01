# 多物体光照场景 CPU 排查

2026 年 11 月 12 日，Windows Release，RTX 5060，DX12，960×540，`LightStress.rlproject`，固定相机，validation off、CPU profiling on、5 帧预热和 30 帧测量。Forward 直接提交在阴影复用前/后，串行帧均值 29.42/25.32 ms，场景准备均值 20.25/16.22 ms，Graph 命令录制均值 7.42/7.48 ms；两次 BMP 的 SHA-256 都为 `ffc431963978340f652c2d65f22997928144bd0fbca90cd392df53e08b588841`。这是单次短测，不能推断窗口 FPS 或其他硬件性能，CPU profiling 会引入额外成本。

同样条件下未优化版使用 `--submission indexed-direct` 的串行帧为 21.01 ms，场景准备为 14.59 ms；这只是实验选项，不代表所有场景可用。DX12 的 Deferred 优化后图像与旧版本相同，混合管线因累积帧数不同未做像素等价结论。两后端的 `gpu.*.raster_area_light` 和 `gpu.*.area_light_reflection` 共 4 项通过。测试命令参照 [构建手册](../../manual/build.md#多物体光照压测)，添加 `--cpu-profile --validation off --benchmark 30 --warmup-frames 5`；验证时启用 GPU 测试并运行对应 CTest。

当前仍有大量单对象准备和绘制记录开销，不能认定卡顿已经解决。Vulkan 大场景描述符块预算耗尽、窗口交互、长时性能、其他硬件和并行点光源改动组合均未验证。

## CPU 细分探针（2026 年 11 月 12 日）

针对提交 `0be24f3` 的隔离构建，RTX 5060、DX12 Release、960×540、固定相机，关闭图形 API validation，启用 CPU profiling，预热 30 帧、测量 120 帧。测量使用临时源码计时点及逐帧日志，结束后已移除并重建；探针与日志增加了时间，数字不作为无探针性能基准。该提交包含逐实例多灯阴影准备复用，尚未包含并行点光源工作。结果和日志在 `out/cpu-detail/`，原生常规 benchmark 命令见上文。

| 管线 | CPU render | 场景准备 | Graph 构建中管线部分 | Graph 录制 | GPU pass 合计 |
| --- | ---: | ---: | ---: | ---: | ---: |
| Forward | 26.75 ms | 17.52 ms | 10.47 ms | 8.21 ms | 0.51 ms |
| Deferred | 25.11 ms | 16.64 ms | 9.28 ms | 7.43 ms | 0.62 ms |
| 混合 Ray Tracing | 26.80 ms | 17.63 ms | 9.67 ms | 7.75 ms | 2.06 ms |

管线构建是场景准备的子集。Forward 中每帧 145 个方向光阴影、290 个面光源阴影和 145 个主画面绘制；逐对象准备约 5.38 ms，其中 290 次材质 Prepare 约 3.94 ms。进程累计 151 帧（含预热和捕获帧）中，材质 Prepare 共 602 ms，内含 Migrate 451 ms，约每帧 2.99 ms；进程累计可能包含初始化，非逐帧采样。

Forward 的 Graph 构建按 Feature 分解，面光源阴影约 4.33 ms、方向光阴影约 2.19 ms、主画面约 3.34 ms（另一次含更细函数探针的运行）。进程约 151 帧累计声明 138 万次资源访问，其中 136.7 万次命中同一 pass 已声明资源；用途校验累计约 640 ms，约 4.24 ms/帧。Graph 录制中资源解析累计约 372 ms（约 2.46 ms/帧），绑定校验累计约 177 ms（约 1.17 ms/帧）；RHI 绑定组创建约 1.78 ms/帧，原生命令录制约 0.22 ms/帧。这些子计时相互嵌套或来自不同次运行，不能相加当作完整分解；大量高频计时也会改变结果。

代码检查显示用途校验在成功路径上仍拼接诊断字符串，材质 Prepare 每次执行 Migrate；这是值得单独做受控改动和前后对照的候选，不是已验证的优化。验证行为和错误诊断必须保留。窗口交互、探针关闭的长时间测试、其他硬件及合入点光源后的性能均未测；Vulkan 大场景描述符预算限制仍在。

## Graph 热路径首轮优化（2026 年 11 月 12 日）

资源用途、冲突、名称和录制时句柄解析仍执行原有检查，仅在失败时构造详细诊断。RTX 5060 DX12 Release、960×540、validation 和 CPU profiling 关闭，每次预热 30 帧、测量 120 帧，两次按不同顺序执行。串行帧均值（ms）：Forward 32.87/29.29 → 16.72/17.17，Deferred 24.99/24.80 → 16.23/16.65，混合光追 26.93/27.14 → 19.19/19.32。Forward 首次基线波动较大；短测不代表窗口帧率。三管线前后截图 SHA-256 各自相同。Release Graph 契约及重链接后的 DX12/Vulkan 面灯光栅、反射回归 5/5；错误信息专项检查保留 pass 和资源名称。数据 `out/cpu-opt/{before,after,repeat-before,repeat-after}-*.json`。窗口、其他设备和并行点灯代码尚未验证。

## 帧内材质快照复用（2026 年 11 月 12 日）

在 Graph 热路径优化上，使用每帧、每种材质的不可变验证快照复用 `Migrate`；Shader 包与值绑定到快照，下一帧重新读取。与上轮相同 DX12 短测条件，Forward 串行帧均值 16.72/17.17 → 14.13/14.85 ms、Deferred 16.23/16.65 → 13.40/13.87 ms、混合光追 19.19/19.32 → 14.69/15.56 ms。前后非交替成对测量、仅两次短测，不能保证收益或代表窗口帧率；三管线首轮图片前后哈希一致。Release 双后端材质读取/编辑/Shader 热重载及快照隔离、面灯光栅与反射共 6/6；索引场景双后端 2/2 使用短输出路径直接运行通过。CTest 在工作树原路径执行索引测试时写入临时文件失败，短路径复验通过；原因未进一步确认。更多设备、长时交互和点灯组合未测，接口见 [资源复用](../resource-reuse.md)。

## Graph 固定诊断与绑定检查（2026 年 11 月 12 日）

在前两轮基础上为 Graph 字面量诊断增加无分配成功路径，绑定/缓冲范围检查仅在失败时拼接动态消息，保留检查与错误内容。Release Graph 契约及重链接后的 DX12/Vulkan 面灯光栅和反射 5/5。RTX 5060 DX12 Release、960×540、validation 和 CPU profiling 关闭，两次 30 帧预热/120 帧测量并反向执行顺序：Forward 帧均值 14.68/14.77 → 9.55/9.78 ms，Deferred 14.36/14.43 → 9.47/8.98 ms，混合光追 15.57/15.14 → 10.73/10.93 ms。各管线第一组前后截图哈希一致；Graph 录制 Forward 约 5.7 → 2.7 ms。日志 `out/cpu-opt/graph2-*`。这是短时 headless 串行对照；窗口、其他设备和并行点灯组合未验证。

后续试验：`BindBuffer` 已解析句柄后跳过范围检查内部的第二次解析，Release Graph 契约和双后端面灯回归通过。RTX 5060 DX12 Forward 两次交替短测，原版串行帧 9.015/9.078 ms，候选 9.019/9.080 ms，Graph 录制 2.645/2.659 → 2.632/2.624 ms；差异很小且不能证明整体收益，因此撤回候选，保留原有统一校验接口。

## 点光源整合与 Editor 验证（2026 年 11 月 12 日）

将 CPU 优化与 `172b1d0` 的点光源及路径诊断合并后，Release 原生目标及 Editor 构建通过；Graph 契约、DX12/Vulkan 材质与面光源 GPU 回归共 9/9。RTX 5060 DX12、validation on、960×540、10 帧预热/30 帧测量，八点灯场景 Forward、Deferred、混合和 Path Tracing 均运行完成，validation errors 为零；串行帧均值分别为 19.20、15.15、15.94、4.73 ms。验证开销、点灯和以前的测量条件不同，不能将数字直接比较。

实际 Release Editor DX12 Forward 打开八点灯场景，1017×464，validation off、profiling on、target-fps 0，预热 2 秒、测量 5 秒；555 个样本、无丢样，Native P95 10.55 ms、Render P95 10.03 ms、Scene Prepare P95 6.12 ms，报告的完成帧吞吐约 110.9 FPS，关闭报告的资源残留及 worker_failed 均为零。日志位于隔离工作区 `out/merge-validation/` 与 `out/merge-editor-forward/`。这不是用户现有 Debug Editor 的数据；动态交互、其他管线的 Editor 窗口、其他 GPU 与 Vulkan 大场景仍未验证。

## Editor 三管线与 Vulkan 描述符页（2026 年 11 月 12 日）

原 `dev` 的托管 Debug/原生 Release Editor，RTX 5060 DX12、1017×773、validation off、profiling on、固定相机、target-fps 0，预热 2 秒/测量 5 秒：Deferred 与混合光追的 Native P95 分别 8.60 和 8.73 ms，636/620 样本、无丢样，关闭资源残留与 worker_failed 为零。仅固定相机短测；窗口交互仍待验收。日志 `D:/Personal/RenderLab/out/four-step-editor-{deferred,raytracing}`。

Vulkan 使用按 BindingLayout 复用多组 set 的有界描述符页后，RTX 5060 Release、validation on、960×540、10 帧预热/30 帧测量，八点灯 Forward、Deferred、混合与 Path Tracing 均运行，validation errors 和关闭时跟踪内存为零；Forward、Deferred、混合分别创建 21、22、33 个原生池页。Graph 契约、双后端 RHI、描述符数组、面灯光栅与反射回归 9/9，另增加 300 个同时存活组、释放复用与预算耗尽契约，双后端 RHI 2/2。该页预算仍有上限。

隔离 Release Editor 的 Vulkan validation on、profiling on、1017×773、固定相机、target-fps 0、预热 2 秒/测量 5 秒，Forward、Deferred、混合 Native P95 分别 38.21、35.79、37.53 ms，153/161/161 样本、无丢样，退出账本零泄漏、零 validation errors、零 worker_failed。validation on 与上面 DX12 validation off 不可直接比较；Vulkan 性能仍待分解。其他 GPU、窗口交互、超过该场景的规模及长期运行未验收。证据分别为本工作树 `out/vulkan-pages/` 和 `D:/Personal/RenderLab/out/vulkan-page-editor-{forward,deferred,raytracing}`。

## 顺序保持的索引实例绘制（2026 年 11 月 12 日）

新版 Release、RTX 5060、960×540、validation off、CPU profiling on 的 Forward 细分中，DX12 串行帧/场景准备/Graph 录制/绑定组创建分别 9.99/5.84/2.75/1.69 ms；Vulkan 6.59/4.35/1.18/0.38 ms。validation on 时 Vulkan 分别为 21.75/4.83/9.94/8.97 ms；指标嵌套，不能相加。

IndexedDirect 与 CpuIndirect 合并同批次原顺序中相邻的相同几何，保留实例顺序、每实例材质和变换；未全局排序，避免改变重合几何的深度次序。固定压测中 IndexedDirect 的主画面索引 Draw 145→86，另一 64 对象夹具可见 43 个，Draw 43→1；两后端各自前后 BMP 哈希一致。DX12/Vulkan 索引场景 GPU 回归均通过，覆盖 64 同网格夹具的直接/间接实例合并、比较与 GPU 剔除图像。

两种夹具各一次 20 帧预热/90 帧无验证短测：压测 DX12 帧 7.10→7.23 ms、Vulkan 4.92→4.87 ms；同网格夹具 DX12 0.50→0.53 ms、Vulkan 0.44→0.45 ms。Draw 数减少但没有测得稳定的总帧时间收益；仍默认 Direct，阴影 pass 与 GpuCulled 路径没有合批，不能据此声称默认 Editor 提速。日志 `out/instancing/`，索引回归日志 `D:/Personal/RenderLab/out/four-step-instanced-final-{dx12,vulkan}`。透明、特殊重叠/动态情况、其他设备和长时运行未完整验收。

## Vulkan 绑定组批量写入（2026 年 11 月 12 日）

在有界描述符页上，将同一个 BindingGroup 内的 descriptor 更新合并为一次 Vulkan 调用；保留逐项校验、独立描述符组以及加速结构扩展数据的生命周期。Release 双后端 RHI、描述符数组、材质、面灯光栅、路径和反射回归 12/12，八点灯 Forward 前后 BMP 哈希相同。

RTX 5060 Vulkan Release、960×540、CPU profiling on、30 帧预热/200 帧测量，按前后后前顺序各两次：validation on 的串行帧均值 27.69/26.68 → 25.07/25.29 ms，绑定组创建 10.93/10.56 → 8.82/8.87 ms；validation off 的帧均值 7.06/7.39 → 7.40/7.33 ms，绑定组创建 0.41/0.43 → 0.48/0.47 ms。关闭 validation 时小幅额外 CPU 开销没有稳定的总帧收益，开启时此设备的短测有收益；不能推断其他设备或 Editor 帧率。日志 `out/descriptor-batch/`。

## 合并后验收（2026 年 11 月 12 日）

整合 `cd2d48a` 的 Release 原生目标构建通过，Graph 契约及 DX12/Vulkan RHI、描述符数组、材质、面灯光栅、路径和反射回归 13/13。主工作区托管 Debug/原生 Release Editor 已重建，桥接 DLL 与原生 Release 输出的 SHA-256 一致。RTX 5060、Vulkan Forward、八点灯、validation on、profiling on、target-fps 0，预热 2 秒/测量 5 秒，215 个样本、无丢样，Native P95 25.04 ms、Render P95 23.96 ms；正常退出、validation errors、资源残留和 worker_failed 为零。日志 `D:/Personal/RenderLab/out/vulkan-merged-editor/`。该有限窗口短测不覆盖真实交互、其他设备及长期运行；其他并行工作未纳入本次验收。

## Gallery 与 ReSTIR 上传（2026 年 12 月 1 日）

RTX 5060、DX12 Release、Gallery、960×540、固定相机，validation off、CPU profiling on，预热 30 帧、测量 120 帧。Deferred + GI 将参数与视图历史数据合并进一次上传；四次按新、旧、旧、新顺序运行，旧/新 `rhiBufferCreateMs` 均值为 0.462/0.444 → 0.322/0.303 ms，CPU Render 为 1.527/1.532 → 1.408/1.314 ms，每帧 Buffer 创建从 3 降到 2 次。GPU Pass 均值为 0.494–0.504 ms。对照只改变项目模块，日志与报告在 `out/cpu-opt-gallery/paired-*`。串行等待、探针开销和单设备短测不能换算为 Editor 窗口 FPS；没有测相机运动或其他设备。

同条件单次补充观察，Forward / Deferred / Deferred + GI 的 RHI BindingGroup 创建分别为 53 / 54 / 55 次每帧；Buffer 创建分别为 0 / 1 / 2 次每帧。计数不能直接证明它们是最主要瓶颈，也不能将不同管线的总耗时差直接归因于这些操作。材质调用的进一步分解、跨帧缓存失效规则和关闭探针的窗口实测仍需另行验证。

## Gallery 方向光阴影合批（2026 年 12 月 1 日）

RTX 5060 Release、Gallery、960×540、Indexed Direct、固定视角、validation off、CPU 细分关闭，预热 48 帧/测量 180 帧，按新、旧、旧、新顺序运行。Deferred 的 MainLight.Shadow 从 26 次绘制/26 批降为 3 次/1 批，实例仍为 26；两后端 Deferred 与 Deferred + GI 的前后截图逐字节一致。GPU 索引场景、面灯及项目渲染双后端 6/6，包含遮罩材质、镜像和视锥裁剪回归。

| 后端 / 管线 | 旧 CPU Render 均值 ms | 新 CPU Render 均值 ms |
| --- | --- | --- |
| DX12 Deferred | 0.953 / 0.914 | 0.636 / 0.627 |
| DX12 Deferred + GI | 1.208 / 1.303 | 0.927 / 0.935 |
| Vulkan Deferred | 0.739 / 0.740 | 0.550 / 0.559 |
| Vulkan Deferred + GI | 0.854 / 0.847 | 0.666 / 0.596 |

CPU Render 含提交但不含后续等待；GPU timing 开启，串行等待、固定场景和单设备短测不能换算为窗口 FPS。数据在 `out/cpu-analysis/shadow-*`。Indexed Direct 的 Lit/Unlit 方向阴影参与合批；面灯、其他提交方式、非内置材质和候选超容量仍走原路径。其他 GPU、长期交互及复杂动态场景未验证。

### 材质与绑定候选排查

同一 Gallery、DX12、Indexed Direct、Deferred，使用临时高频 owner-thread 探针统计进程约 305 帧（含预热、截图及初始化）。两次分别调用 Validate 1220 次和 Prepare 1830 次；常量处理区间累计 76.1/69.1 ms，包含块选择、打包、查找和缓冲绑定，并非单独 Pack 时间。探针额外读取时钟，初始化也在统计内，不代表稳态每帧分布。代码候选在每个不可变 ValidatedMaterial 中按块缓存打包字节；关闭 CPU 细分的 DX12 交错短测，Direct 旧 CPU Render 1.158/1.200、新 1.229/1.115 ms，Indexed Direct 旧 0.663/0.710、新 0.709/0.671 ms，没有稳定收益，候选已撤回。探针日志在 `out/cpu-analysis-material-*`，对照报告在 `out/cpu-analysis/material-cache-*`；没有把测量扩展到其他设备。

阴影合批后该场景 Deferred / Deferred + GI 的 BindingGroup 创建由 29 / 30 降为 4 / 5 次每帧（DX12/Vulkan 探针短测）。每组含当帧资源及偏移，通用跨帧描述符复用需要额外的失效与在途寿命机制；当前没有证据证明其收益能覆盖复杂度，本轮未实现。
