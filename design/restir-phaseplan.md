# RenderLab ReSTIR DI/GI 专项阶段计划

## 目标与当前状态

在现有 ReSTIR 项目中分别估计不透明表面的直接光和一次漫反射间接光。DI 重采样主表面到光源的连接，GI 重采样主表面到次级表面的路径。首版覆盖静态场景和相机运动，沿用项目现有灯数上限。动态物体历史复用、多次间接反弹、间接镜面、透明光传输和更大灯光规模留作后续课题。

- **GI 原型已运行。** 每像素四条一次漫反射候选，静止时复用同像素历史。相机运动和空间重连各有默认关闭的预览。双后端 reservoir 与历史专项曾通过，真实场景的能量、运动画质和性能仍待验收。[现有运行与验证入口](../manual/build.md#restir-gi-项目基线)
- **DI 待实现。** 主表面直接光当前由 Deferred 提供。沿用独立项目模块、GBuffer、场景 Ray Query 和 Render Graph 历史能力，按实际输入缺口补底层。[项目模块契约](../docs/project-modules.md)

已完成 P1–P3。下一项是 **P4 DI 时空复用**，随后在 P5 合成并验收。

## P1 建立参考与验证 GI 基线

**已完成，2026 年 11 月 30 日。** 增加独立间接光 HDR 和同候选对照。修复可见矩形灯面与 Unlit 被误当成 GI 接收面的问题。Cornell 顶灯辐射翻倍时，同种子的间接贡献线性翻倍，灯置零时间接光归零。加入遮挡板后，间接均值降至未遮挡时的约 0.06%。

- RTX 5060 Release DX12/Vulkan，Cornell Box 与 LightStress 均为 64×64。匹配参考是同一 GBuffer、光源和一次漫反射模型的 4096 候选直接均值，参考种子 10001–10004。比较四批独立试验，每批 64 候选，帧内 reservoir 和直接均值使用相同的路径。两种估计的平均亮度距参考分别约 +0.26% 和 +0.19%（两场景）。直接均值与 reservoir 的逐种子平均 RGB MSE 在 Cornell 为 8.56e-5、1.13e-4，在 LightStress 为 2.12e-5、2.33e-5。两半独立参考的 MSE 为 5.24e-6 和 1.28e-6。
- 完整 PathTracing 参考使用两个种子（1001、1002）各 4096 spp，关闭显示滤波。Deferred 加高样本 GI 的整图 RGB MSE 分别约 0.0638 和 0.1558。对照包含光栅与抖动主射线的边缘差异、直接光实现以及积分范围差异。匹配参考复用同一候选求值，能够隔离重采样误差，候选求值另有照明与遮挡检查。[PathTracing 积分与 HDR 读回](../docs/path-tracing.md#积分与材质)
- 复现时构建 `restirgi_reference_tests`、`restirgi_history_tests`、`restirgi_reservoir_tests`，执行 `ctest --test-dir out/build/restir-gi -R '^gpu\.(dx12|vulkan)\.restirgi_(reference|reservoir|history)$' -V`。双后端 6/6，参考测试 validation errors 为零，既有 clear value 和顶点属性警告仍出现。PFM 位于 `out/build/restir-gi/restirgi-reference-{dx12,vulkan}`。[构建入口](../manual/build.md#restir-gi-项目基线) · [HDR 比较工具](../tools/compare_path_hdr.py)
- 后续先沿用受支持光照分量的全图平均亮度误差 8% 上限。运动复用拟默认开启时，遮挡解除区域的 RGB RMSE 相比同预算无复用基线最多增加 10%，另报告最长残留帧数。性能对照使用相同硬件、预热和分辨率，计入重连射线与额外 Pass，差异须超过重复测量的波动。运动及生产分辨率性能留给 P2。

## P2 验收 GI 时空复用

**已完成，2026 年 11 月 30 日。** 静止时域继续默认启用。运动重投影和空间重连的对照未达到默认启用标准，仍作为显式实验模式。

- Cornell Box、LightStress 的 DX12/Vulkan 64×64 对照，各 32 帧，覆盖静止、平移加转动、跳切后的停留和遮挡解除。使用逐视图 4096 候选匹配参考。按实际 Ray Query 数，用 4/8 候选直接均值的混合估计匹配额外重连预算。静止时域在同射线数下降低 RGB MSE 约 46% 和 78%，间接平均亮度误差均低于 2%。运动时域与时空组合在 Cornell 平移段的 MSE 高于匹配预算约 38% 和 138%，刚露出的像素也超过 10% RMSE 容差。跳切后持续超差的最长帧数按模式记录，区间包含采样噪声。该对照覆盖固定轨迹。
- RTX 5060 Release 640×360，validation off，两轮反序、各预热 16 帧和计时 48 帧。Cornell 静止时域的间接 Pass 约 0.21–0.22 ms，4 候选直接均值约 0.20 ms；空间 Pass 在两场景约 0.09–0.13 ms。统计包含逐 Pass GPU 时间和跟踪分配峰值。PFM 与计时位于 `out/build/restir-gi/restirgi-{reuse,perf}-{dx12,vulkan}`。跟踪峰值包括整个运行时，双缓冲 reservoir 的逻辑载荷仍为 288 B/像素。
- 现有历史测试补充运动期间刻意构图失败后恢复到上一成功视图，验证各像素保留已提交历史。双后端 `restirgi_(reference|reservoir|history|reuse)` 8/8 通过。性能可运行 `restirgi_reference_tests.exe <backend> <project> <shaders> <output> performance` 复现。动态物体复用和其他设备待覆盖。

## P3 实现 DI 帧内重采样

**已完成，2026 年 11 月 30 日。** 项目新增 `restirgi.direct`，独立输出点灯和矩形面灯对主表面的线性 HDR。每像素均匀选灯生成四个候选，矩形灯 PDF 转换到立体角，按未遮挡贡献重采样后对选中样本做一次有限距离遮挡。主方向光和其他 Deferred 项在 P5 合成。项目默认仍使用原 GI 组合。

- RTX 5060 Release DX12/Vulkan，Cornell Box 与 LightStress 64×64，各四组 64 帧。参考逐盏求值点灯并对矩形灯每盏取两组各 256 个分层样本。DI 均值较参考在 Cornell 约低 0.6%，LightStress 约低 2.1%，均在 P1 容差内。四组平均后的 RGB MSE 约 7.03e-4 和 2.20e-2，多灯场景仍有较高方差。
- 双后端验证零灯、单点灯与逐灯和一致、两倍光强、范围外归零和遮挡。构建 `restirgi_reference_tests` 并运行 `ctest --test-dir out/build/restir-gi -R '^gpu\.(dx12|vulkan)\.restirdi_initial$' -V`，2/2 通过，validation errors 为零。图像位于 `out/build/restir-gi/restirdi-initial-{dx12,vulkan}`。

## P4 实现并验收 DI 时空复用

**待开始。** 依赖 P3。

- 时域先接同像素历史，再接相机重投影。按主表面一致性和灯光版本筛选，重新计算新接收点的权重与可见性。空间复用从有界邻域取样，重点检查阴影边界、薄遮挡和接收材质变化。灯光移动、增删和失败帧覆盖历史失效测试。
- 在 LightStress 中对照逐灯参考、同射线预算的无复用 DI 和时空 DI，分别测阴影射线数、GPU 时间、峰值显存、静止噪声与运动拖影。
- **退出条件。** 双后端通过可见性和历史检查。在目标多灯场景中，DI 能在相同 GPU 时间下降低误差，或以更少 GPU 时间达到相近误差，运动误差满足 P1 容差。

## P5 合成与最终验收

**待开始。** 依赖 P2、P4。

- 在项目中对照四种组合：Deferred 基线、DI 替换受支持的直接光项、Deferred 加 GI、DI 与 GI 同时启用。GI 独立叠加间接贡献，DI 和 GI 可分别退回基线。验证方向光、解析灯可见面、自发光及保留的原有光照项在合成中各计一次，开关或切换场景后历史保持有效或按规则重置。
- 在 DX12/Vulkan 的 Cornell Box 与 LightStress 中跑静止和固定相机轨迹。比较**同 GPU 时间**的低样本 PathTracing，以及**高样本未滤波 PathTracing**。前者评价实时效率，后者量化整图差距。分别记录线性 HDR、显示结果、GPU 帧时间及峰值显存，并标明间接镜面、环境和更多反弹等积分范围差异。
- **退出条件。** Editor/Player 均能运行项目和对照模式，双后端正确性、画质和性能达到各阶段约定。依据测量决定各模式默认状态并记录适用场景、限制与复现入口。整图达到高样本 PathTracing 不作为本版验收目标。

## 执行记录

本文件从现有原型状态起记录专项后续工作。每完成一阶段，记录实际构建、设备、后端、场景、结果和未覆盖范围，并按项目约定提交通过验收的实现阶段。使用方式与长期接口沿用手册和接口文档。
