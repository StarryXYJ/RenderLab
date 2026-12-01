# RenderLab ReSTIR DI/GI 专项阶段计划

## 目标与当前状态

在现有 ReSTIR 项目中分别估计不透明表面的直接光和一次漫反射间接光。DI 重采样主表面到光源的连接，GI 重采样主表面到次级表面的路径。首版覆盖静态场景和相机运动，沿用项目现有灯数上限。动态物体历史复用、多次间接反弹、间接镜面、透明光传输和更大灯光规模留作后续课题。

**P1–P5 已完成。** 项目提供 Deferred、DI、Deferred + GI、DI + GI 和后续新增的 DI + GI + Reflections 整图组合，默认使用 Deferred + GI。DI 时域在静止多灯场景中降低了误差和阴影射线开销。以 4096 spp PathTracing 为参考，两场景的 DI + GI 整图误差仍高于相近 GPU 时间的低样本 PathTracing。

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

**已完成，2026 年 11 月 30 日。** DI 支持时域、空间及两者组合。每次合并在当前接收面重评选中灯，最终着色重新检查可见性。历史最多保留 32 个候选，本帧加入 4 个。灯内容、TLAS、尺寸或空间模式变化重置历史，跳切、间断提交及不匹配的接收面拒绝复用。空间结果只用于着色。

- RTX 5060 Release，DX12/Vulkan 各跑 Cornell Box、LightStress 的 32 帧静止、平移转动、跳切轨迹。64×64 LightStress 静止段相对四次独立初始估计，时域 RGB MSE 为 0.0813 对 0.1285，平均阴影射线为 1345 对 4512 条/帧。关闭 validation 的两轮 DI Pass 合计，DX12 为 0.0112 对 0.0180 ms，Vulkan 为 0.0130–0.0135 对 0.0206–0.0207 ms。此结果限于该分辨率、场景和静止段。
- 两场景平移时，时域在新显露区域的 RMSE 与单次初始估计相同，跳切后连续超出同射线预算容差为 0 帧。空间复用在 LightStress 64×64 的邻居筛选很少通过，保留为显式选项。DI 历史逻辑载荷为 160 B/像素，整套两场景测试的运行时跟踪峰值约 69–71 MiB。
- 双后端 `restirdi_(initial|reuse)` 4/4，包括受遮挡的单点光像素、灯移动和增删、离开管线返回及失败帧恢复。用 P2 的测试程序将末参数设为 `di-performance` 可复测时序，图像写入调用者给定目录。P5 的整图 DI 选用时域，空间默认关闭。

## P5 合成与最终验收

**已完成，2026 年 11 月 30 日。** Editor 和 Player 可选择 Deferred、DI、Deferred + GI、DI + GI。点灯和矩形灯的直接光在 Deferred 的同一位置替换，主方向光、IBL、自发光和可见灯面继续由原管线绘制。GI 先叠加到不透明层，随后绘制透明物体。固定种子逐像素检查覆盖局部光与保留项相加、GI 增量一致和玻璃对 GI 的衰减。切换管线后的历史冷启动另有检查。

- 整图参考采用 RTX 5060 Release、64×64，每个视图独立累积未滤波 PathTracing 4096 spp。时序对照采用每个视图 64 spp PathTracing 的实测 GPU Pass 总时间，选择时间最接近的完整渲染帧数，对固定视点的线性 HDR 求平均。每个模式先预热八帧，比较时排除诊断读回 Pass。另跑连续 32 帧相机轨迹，逐帧呈现，在第 15、16、17、24 帧保存正常显示和线性 HDR。
- 关闭 validation 后，四种组合在两后端、两场景、各四个视点的累计 GPU 时间与 64 spp PathTracing 最多相差 4.8%。下表为起始视点的整图线性 RGB MSE，越低越接近 4096 spp 参考。DI + GI 在 Cornell 用 16 帧，在 LightStress 用 21–23 帧匹配预算。连续运动另有单帧结果，Cornell 第 17 帧 DI + GI 的 MSE 达 0.564，运动中的噪声明显。

| 起始视点（DX12/Vulkan） | Deferred + GI | DI + GI | 64 spp PathTracing |
| --- | ---: | ---: | ---: |
| Cornell Box | 0.0649 | 0.0875–0.0876 | 0.00962 |
| LightStress | 0.1578 | 0.0994–0.1075 | 0.00360 |

- Editor 的 1017×773 隔离短测覆盖两后端四组合，实际应用的管线、首帧和退出状态均已核对。DI + GI 的跟踪分配峰值为 449–451 MiB。Player 在 320×180 通过显式管线 ID 验证相同八种组合。Editor/Player 验证错误及关闭残留均为零。专项 14/14，项目模块和原有渲染相关回归 5/5，另通过 Player CLI 所在的 `core.contracts`。
- 项目默认使用 Deferred + GI。整图 DI 模式启用 DI 时域，空间复用、GI 运动重投影及空间重连沿用显式开关。间接镜面、环境未命中、次级点灯及更多反弹仍构成与完整 PathTracing 的差距，光栅主可见性在轮廓处也与抖动路径采样不同。
- 复现方式见[运行手册](../manual/build.md#restir-gi-项目基线)。使用 `restirgi_reference_tests.exe <backend> <project> <shaders> <output> compose-performance` 可关闭 validation 重测 GPU 时间，生成逐视图 PFM、实际显示 BMP 和等预算 HDR 图对。

## 执行记录

计划和 P1–P5 分轮提交。参考图与指标位于构建目录下的 `restir-composition-{dx12,vulkan}` 和 `restir-final-perf-{dx12,vulkan}`，关闭 validation 的计时及误差记录在 `p5-perf-{dx12,vulkan}.log`。Player 和 Editor 的运行报告分别位于 `p5-player`、`p5-editor`。更大灯数、动态物体和其他设备仍待覆盖。
