# RenderLab 阶段实施计划

本文件是实施状态的唯一记录入口。[architecture.md](architecture.md) 定义长期架构，[design-review.md](design-review.md) 解释本轮复查的取舍。阶段按可运行结果验收，只有设计或代码存在都不足以认定完成。

## 当前状态

- 编辑器 GPU 预算调整 DONE（2026 年 12 月 2 日）：原生视口 Runtime 应用预算从 2 GiB 提高至 4 GiB，使用范围见[手册](../manual/build.md#avalonia-嵌入原型)。Release 原生桥接与托管构建通过（零警告、零错误），DX12 Editor 自检通过，输出 `out/m7/budget-4096/dx12`。未重现用户原场景及分辨率、未做 Vulkan 或长期内存增长验证；预算提升不保证实际驱动分配成功，也会提高按预算计算的缓存目标。

- ReSTIR 静止渐进累积 DONE（2026 年 12 月 1 日）：整图 DI/GI 分别平均线性 HDR，视图变化、光照/材质/场景版本及设置变化后重置，历史仅成功提交后发布；Editor 对声明持续帧的项目管线保持绘制。RTX 5060 Release DX12/Vulkan 定向历史检查 2/2，通过 DI、Baseline、DI+GI 的 32 帧平均值、相机/灯光/材质变化及失败恢复读回；静止帧 26–31 相对帧 2–7 的帧间变化平方和比例分别约 0.0025、0.0170、0.0026，仅表示单轨迹输出变化减少。GI/DI 复用与镜面组合定向检查 6/6 通过；日志 `out/progressive-final-tests.log`。未做 Editor 实际交互验收、独立 GPU 性能与更广泛场景/硬件验证；持续绘制和额外历史占用资源，单独 DI 新增表面准备限制。运动时不累积显示，ReSTIR 自身偏差及动态物体未解决；见[手册](../manual/build.md#restir-gi-项目基线)。

- GI 运动重连权重调整 DONE（2026 年 12 月 1 日）：运动和空间重连的候选数上限由 64 调至 16，同接收点静止历史仍为 64。DX12 64² 固定轨迹、三个随机种子的 Cornell 时空运动 MSE 分别从 0.002395/0.000844/0.000899 降至 0.001477/0.000781/0.000805，跳切整体 MSE 也下降；LightStress 运动变化很小，Cornell 种子 97 的新显露 RMSE 有小幅退化。RTX 5060 Release DX12/Vulkan 历史及复用定向测试 4/4 通过，日志 `out/reuse-cap{16,64}-seed*.log` 及 `out/reuse-spatial-fallback-{0,97}.log`。这是有限场景与轨迹下的有偏权重折衷，并非普遍最优；seed 0 运动 MSE 仍高于同射线预算基线 0.001012。未做全量测试、实际编辑器交互验收、广泛种子/场景或本次参数变化的独立性能测量；G2c/G2d 保持进行中，预览默认关闭。

- GI 运动与空间回退修复 DONE（2026 年 12 月 1 日）：空间重连失败时保留间接光 pass 的运动回退结果，避免用单 reservoir 覆盖四候选均值；成功重连与诊断输出保持原路径。RTX 5060 Release DX12/Vulkan 历史及复用定向测试 4/4 通过。DX12 64² 固定轨迹、两种子下 Cornell 运动时空复用新显露 RMSE 分别为 0.05210→0.04434、0.04429→0.04354，跳切整体 MSE 基本不变；seed 0 运动整体 MSE 仍为 0.002395，高于同预算基线 0.001012。640×360 DX12 短测空间 pass：Cornell 运动约 0.198→0.203 ms、LightStress 约 0.206→0.213 ms（每轮 12 帧、两轮，波动较大），不构成稳定性能结论。证据 `out/reuse-spatial-fallback-{0,97}.log` 和 `out/reuse-spatial-performance-{baseline,final}.log`。实际编辑器交互画质、其他轨迹及设备未验收；G2c/G2d 仍进行中，运动及空间预览默认关闭，动态物体不在本次范围。

- 快速画质与 GI 运动复用定向检查（2026 年 12 月 1 日）：Gallery 和 Cornell 的 DX12 640×360 静止图可见新增镜面反射，Cornell 间接光噪声明显；Gallery 单视图 64²、4096 spp 参考下组合管线 MSE 为 0.01233→0.01129，仅供有限对照。运动预览在未接受历史时显示本帧四候选均值，仍保存 reservoir 供后续复用；原有默认路径不变。RTX 5060 Release DX12/Vulkan 历史与复用定向测试 4/4 通过；64² 固定运动轨迹、基线种子 Cornell 新显露区域 RMSE 0.05377→0.04138，LightStress 0.03505→0.03379，但 Cornell 运动整体 MSE 0.001642→0.001623 仍高于同预算均值基线 0.001192。空间混合试验改善部分运动结果，却使 Cornell 跳切整体误差上升，未采纳；候选权重上限为 4 的试验在另一种子退化，也未采纳。证据见 `out/restir-quick-quality/`、`out/restir-quick-reuse-*.log`；未做全量测试、实际交互画质验收或独立 GPU 性能对照。运动和空间预览仍默认关闭，G2c/G2d 保持进行中，动态物体未覆盖。

- Dock 拖放修复 DONE（2026 年 12 月 1 日）：拖放时仅隐藏原生子窗口并保留停靠区域，避免释放 Dock 的鼠标捕获，新宿主继承拖放状态。Debug 托管测试 75/75；Debug 托管配 Release 原生桥接的 DX12/Vulkan 自检通过；隔离 DX12 窗口实测设置面板合并 Scene 标签、拆分到左侧及 Scene 恢复画面。旧 Debug 原生桥接的双后端自检在 Profiling 配置处报 Invalid execution flags or target FPS；浮窗拖放、取消、重启恢复、混合 DPI 和 Vulkan 真实拖动未实测，M7.2f 的既有限制保留。

- 光栅 CPU 优化 DONE（2026 年 12 月 1 日）：
  - 方向光阴影 DONE：Indexed Direct 内置 Lit/Unlit 阴影按实例和绘制状态合批，保留离屏投射及原有回退。双后端项目渲染、索引场景和面灯回归 6/6，材质/索引/ReSTIR 历史复验 6/6；Release Editor 双后端自检通过。Gallery 26→3 次绘制、短测与边界见 [性能记录](../docs/performance/light-stress-cpu.md#gallery-方向光阴影合批2026-年-12-月-1-日)。
  - 材质及 BindingGroup 排查 DONE：Gallery DX12 临时探针分解材质，帧内打包缓存候选无稳定性能收益已撤回；方向光合批已减少大部分逐对象 BindingGroup 创建，暂不引入跨帧缓存。测量及局限见 [性能记录](../docs/performance/light-stress-cpu.md#材质与绑定候选排查)。

- CPU 性能与 ReSTIR 历史 DONE（2026 年 12 月 1 日）：
  - 历史 Buffer 子项 DONE：同描述版本变化时复用非当前槽并保留旧成功帧和完成点。Release RTX 5060 的 DX12/Vulkan project_render 与 restirgi_history 各 2/2；新增检查覆盖分配次数、失败/尺寸变更回滚、连续 16 帧版本变化及在途数据。运动窗口帧率及多设备尚未实测，契约见 [项目模块](../docs/project-modules.md)。
  - GI 上传子项 DONE：参数与视图合并上传；RTX 5060 Release DX12/Vulkan history/reference/reuse/composition 8/8。Gallery DX12 固定视角交错短测每帧 Buffer 创建从 3 次减至 2 次；时序、光栅共同开销与限制见 [CPU 性能记录](../docs/performance/light-stress-cpu.md#gallery-与-restir-上传2026-年-12-月-1-日)。材质调用、逐 Feature 建图、运动窗口性能与其他设备仍待进一步分解；未修改光照算法。

- CPU Profiler DONE（2026 年 12 月 1 日）：Profiler 的 GPU Pass、CPU、Frame details 共用外层滚动；独立开关采集场景准备、管线建图及材质调用墙钟分段，显示选中帧和有界快照均值。Release 原生/托管构建、editor.input、托管测试 75/75（后续 CPU 解析专项 4/4）及 DX12/Vulkan Editor 自检通过，覆盖开关和帧归属。尚未人工验证各面板尺寸下的视觉布局、性能开销及逐 Feature 建图；并非函数级采样。操作与区间见 [工作台](../docs/editor-workbench.md#profiler-dock)。

- VS 一键启动及项目构建 DONE（2026 年 12 月 1 日）：VS 统一脚本构建 Editor，修复 Debug/Release 恢复配置冲突、Ninja 缺失规则及空头文件依赖；项目通过清单独立声明打开时构建和 C++ 热更新，ReSTIR GI 在对应配置生成候选 DLL，首帧失败恢复，关闭时取消构建。Debug/Release 托管测试各 74/74，MSBuild 模拟 VS 两配置构建及切换通过；RTX 5060 Debug DX12/Vulkan 和 Release DX12 隔离 Editor 加载 ReSTIR GI，验证错误及关闭资源残留为零。共享头文件修改使宿主和项目重编，运行中 C++ 修改触发重载并正常关闭，关闭期间构建进程退出。隐藏窗口计时短测有两次未产生帧而超时，另多次通过，原因未定位；真实 VS F5 和 File/Open 人工交互未操作。ReSTIR HLSL 热更新及共享引擎 SDK 未实现。

- VS Editor Release 构建修复 DONE（2026 年 12 月 1 日）。Ninja 配置成功后若缺少 `CMakeFiles/rules.ninja`，脚本使用原缓存再生成一次。已在隔离构建中验证恢复、增量编译和持续缺失时的诊断。VS 设计时跳过原生产物检查，常规 Release 构建通过，输出中的 65 个 Shader 和 3 个原生 DLL 哈希核对一致。DX12 Deferred 短测渲染 123 帧，验证错误和关闭后资源残留均为零。原始规则文件缺失的触发原因未能重现。

- VS Editor 原生构建同步 DONE（2026 年 11 月 30 日）：VS 构建按 Debug/Release 选择原生目录，自动配置及增量构建 Bridge，拒绝不匹配的单配置构建树；设计时构建不触发原生编译。MSBuild Debug 全量与增量、Release 指定构建树、配置不匹配诊断和 Release 托管构建通过；RTX 5060 DX12 隔离 Editor 打开 ReSTIR GI 短测 validation errors=0、资源残留为零。首次配置使用既有依赖源码，未验证联网下载及真实 VS F5；项目模块仍需按项目和对应配置单独构建。使用见 [手册](../manual/build.md#avalonia-嵌入原型)。

- ReSTIR GI 课题与通用底层 IN_PROGRESS（2026 年 11 月 30 日）：G1a、G1b1、G1b2a 及 G1b2b 已通过有限验证；按 G1d 推进四条管线从空基底组合，再推进 G2 独立项目。既有 ABI 诊断工作保持独立，不能混入本课题提交。

- 新建项目与场景 DONE（2026 年 11 月 30 日）：File/New Project 生成空项目与带相机的启动场景，Scene/New Scene 默认 `Assets/Scenes`，可选 Assets 内其他目录；拒绝覆盖已有场景、元数据或项目 Assets/Library。Release 托管测试 67/67，覆盖创建及原生场景目录；RTX 5060 Release 新项目默认场景 DX12 Forward、子目录场景 Vulkan Deferred 各一帧，关闭账本及验证错误为零。真实文件选择器操作与场景切换未实机验证；项目不自动生成 C++/C# 课题代码。

- 示例目录清理 DONE（2026 年 11 月 30 日）：sample 仅保留 Scenes 与 Experiment；基准配置迁至 tools/benchmark/suites 并更新引用，七套配置的相对目标核对一致，脚本测试 16/16、DX12 PBR 基准短测通过。旧 m4 本机缓存与个人设置完整保留在 out/sample-m4-archive-20261130。

- 示例目录收敛 DONE（2026 年 11 月 30 日）：`sample/Scenes` 和 `sample/Experiment` 各保留一个独立项目；默认项目集中七个场景，Player/Sandbox 支持场景路径或 UUID，旧固定场景清单仅作为构建目录中的测试夹具。Release CPU 契约 4/4、托管相关测试 22/22、基准脚本 16/16、双后端 Player/PBR/Surface 回归 6/6；PBR、Shadow、CornellBox、LightStress 的 DX12/Vulkan 单帧及实验项目 DX12 单帧均无验证错误，DX12 有清屏值性能警告。真实 Editor 场景切换、实验项目 Vulkan 和长期运行未验证；操作见 [示例](../sample/Scenes/README.md) 与 [手册](../manual/build.md#项目渲染模块示例)。

- 编辑器切换流程与菜单调整 DONE（2026 年 11 月 30 日）：合并项目/场景切换的窗口事务流程，将项目文件校验移到服务；移除菜单栏左侧标识。Release 托管测试 56/56，覆盖项目校验与事务失败、回退和取消；真实窗口菜单外观及交互切换未验证。

- 项目模块 ABI 诊断修复 IN_PROGRESS（2026 年 11 月 30 日）：用户打开项目时遇到
  ABI/构建配置不匹配；核对实际模块版本与当前宿主，区分旧模块、编译器及 CRT 配置，
  补充可定位的诊断并验证项目加载和旧模块拒绝。既有临时项目和运行中的 Editor 不覆盖。

- 自定义参数外框调整 DONE（2026 年 11 月 30 日）：保留项目及节点参数编辑，移除 AutoSettingUI 生成的分组外框；Release 托管测试 55/55，通过面板重建及编辑绑定检查。依赖 AutoSettingUI 2.0.1 的表单结构；尚未进行真实窗口视觉验收。

- 实验平台 E3 IN_PROGRESS（2026 年 11 月 24 日）：E1 项目设置与多场景、E2 项目渲染模块和宿主接入已验收；正在验证 AutoSettingUI 与现有工作台的兼容性。各阶段的交付和验证见下方“实验平台”，未验收内容不视为已支持。

- 逐样本 HDR 压缩实验 DONE（2026 年 11 月 12 日）：采样变体和压缩域累积已接入，切换重置不兼容历史；RTX 5060 Release DX12/Vulkan 场景、加速结构和编辑器自检通过，默认关闭的 12 张原始 HDR 图与修改前逐字节一致。Gallery 白点 1024 spp 由 0.416 降至 0.056，但 4096 spp 三种子全图平均 MSE 由 0.0000713 上升至 0.004830，存在明显偏暗；具体数据、限制及验证入口见 [实验记录](../docs/performance/m8-path-tracing.md#逐样本-hdr-压缩实验2026-年-11-月-12-日)。

- 四步压测和 CPU 优化 IN_PROGRESS（2026 年 11 月 12 日）：DX12 Editor Deferred/混合及 Vulkan Editor 三管线固定相机短测已完成；Vulkan 改为有界多组描述符页，八点灯四管线可运行，双后端相关回归通过。新版 profile 已补测；IndexedDirect/CpuIndirect 保序合并相邻同网格实例，双后端索引场景回归通过、压测主画面 Draw 145→86，但短测帧时间未稳定改善，默认 Direct 与阴影 pass 未改变。Vulkan 单组 descriptor 更新合并，双后端指定回归 12/12，validation on 短测改善、off 绑定组有小幅额外开销；继续测量阴影重复工作。真实交互、其他设备及长期运行未验证。证据见 [性能记录](../docs/performance/light-stress-cpu.md#editor-三管线与-vulkan-描述符页2026-年-11-月-12-日)。

- CPU 重复计算优化 IN_PROGRESS（2026 年 11 月 12 日）：Graph 成功路径避免构造未使用的诊断，Release 双后端指定回归 5/5、三管线画面一致且 DX12 短测 CPU 时间下降；详见 [性能记录](../docs/performance/light-stress-cpu.md#graph-热路径首轮优化2026-年-11-月-12-日)。帧内按材质复用不可变迁移快照，双后端材质及热重载回归通过；Graph 字面量检查和绑定校验也移除成功路径诊断分配，双后端指定回归 5/5；继续评估批量绘制及阴影的重复工作。并行点灯整合后 Release 双后端指定回归 9/9、DX12 四管线八灯短测和 Forward Editor 窗口短测完成；更多窗口管线、交互和其他设备未验证。

- 多物体场景 CPU 卡顿排查 IN_PROGRESS（2026 年 11 月 12 日）：同一实例的多灯阴影绘制在单帧内复用准备结果；RTX 5060 Release DX12 小样本 Forward 场景准备均值约 20.25 → 16.22 ms，画面逐字节一致；DX12/Vulkan 面灯阴影及反射回归 4/4。该轮总帧时间约 25 ms，后续优化见上一项；细分探针定位到 Graph 中大量重复资源访问声明与校验、录制时资源解析及材质 Migrate；具体数据和探针影响见 [性能记录](../docs/performance/light-stress-cpu.md)。优化对照、窗口实测及与并行点光源修改的整合仍待处理。

- 点光源 IN_PROGRESS（2026 年 11 月 12 日）：场景组件、序列化、层级提取及 Release CPU 契约测试已完成；线性色彩、坎德拉强度、世界空间范围，缩放不改变范围。Forward、Deferred 和混合主表面支持最多八盏点光源；双后端小场景开关对照和 DX12 八灯场景短测完成，DX12 Indexed Direct、CPU Indirect 与 GPU Culled 的八灯画面和 Direct 哈希一致；Vulkan Indexed 未验证。Path Tracing 显式连接点源并进行三角形及矩形灯有限遮挡：RTX 5060 Release 双后端八灯短测、单灯开关画面对照及灯变化历史测试通过；面灯回归双后端通过。混合主表面及反射命中已增加逐灯遮挡；Release 双后端单灯被遮挡时 Path 直接光均值由 0.383 降至 0.0054，混合由 0.365 降至 0.0051，第八盏灯遮挡位、路径直接光强度翻倍和范围外归零通过对照；Release Editor 原生桥接及托管构建通过。混合反射画质及性能未验收。光栅点光源遮挡尚未实现；接口见 [点光源](../docs/point-lights.md)，继续实现并验收。

- 多物体光照压测场景 DONE（2026 年 11 月 12 日）：145 个可见网格、两盏矩形面灯和一盏主方向光，RTX 5060 Release 短测 DX12 四管线及 Vulkan Path Tracing 完成且 validation errors 为零；早期 Vulkan Forward、Deferred、混合光追因描述符块预算耗尽不能加载，后续有界描述符页修复后已完成短测；DX12 有 clear value 警告。验证入口和限制见 [手册](../manual/build.md#多物体光照压测)。后续已加入八盏点光源，见上述工作项；更大场景仍受有界 Vulkan 描述符页预算约束。

- 面光源非路径追踪阴影平滑修复 DONE（2026 年 11 月 12 日）：光栅阴影的深度比较及遮挡物搜索改为双线性加权，并按接收点灯面投影限制搜索，减少阶梯与空房间错误暗斑；混合管线改为固定 32 点抖动分层采样和深度/法线引导的 3×3 空间滤波。隔离 Debug/Release 的 DX12/Vulkan 光栅、HDR、反射、滤波与材质测试各 10/10；空房间内部显示值对 Ray Query MSE 为 0、旧搜索负对照为 24.92，遮挡边界子纹素最大跳变由 0.25 降至 0.0254；静止帧原始可见性一致。RTX 5060、512²、单灯短测与性能代价见 [面光源](../docs/area-lights.md#有限性能测量)；Windows Release Editor bridge 和托管构建通过。有限范围的单张中心阴影图仍可能漏掉近灯小遮挡物，表面边界仍是近似；混合阴影至多两灯共 64 射线且未做时域滤波，长时运动、复杂场景及更多 GPU 未验收。

- HDRP 参考面光源功能基线 DONE（2026 年 11 月 10 日）：Forward、Deferred、Indexed 和透明接收使用共享矩形灯、LTC、独立阴影图及 PCSS 式近似；可见灯面参与深度；混合光追使用逐灯 Ray Query 遮挡、解析灯面反射及反射命中物面积采样。最多两盏单面恒定辐亮度灯，支持剪切变换；LTC 数据来源与许可随产品分发。隔离 Debug/Release 的 RTX 5060 DX12/Vulkan 数值、场景、材质、反射、阴影及 HDR 对照通过；Release 窗口回归双后端通过，Editor bridge 与托管 Release 构建通过；无灯路径追踪双后端 128 spp 图像与接入前 hash 一致。Intel 核显 DX12 Forward/混合各 8 帧短测无验证错误；Intel Vulkan 在 Runtime 创建前受下述既有限制阻塞，未验证此设备面灯。Cornell 单/双灯 HDR 对照和 RTX 5060 单机短测、验证入口、完整限制见 [面光源](../docs/area-lights.md) 和 [手册](../manual/build.md#面光源短测)。这是所授权功能的近似基线，并非完整 HDRP：中心图有视场、近平面与漏光限制；有限采样有噪声和偏差；阴影缓存、EVSM、质量配置、更多设备/场景、长期运动及性能尚未验收，ReSTIR 与面灯烘焙未实现。M8 并行工作仍按其状态推进。

- M1 Intel Vulkan 时间戳兼容性 TODO（2026 年 11 月 10 日发现）：Intel 核显 Vulkan 队列 `timestampValidBits` 非 64，现有 `VulkanRuntime` 在创建时拒绝设备；Forward/混合面光源均未进入渲染。需设计有限位时间戳回绕与计时契约并验证，不把 DX12 或 RTX Vulkan 的通过等同于此设备通过；日志 `out/area-light-benchmark/intel-vulkan-{forward,raytracing}.log`。

- 矩形面光源子项 DONE（2026 年 11 月 10 日）：Path Tracing 支持最多两盏单面解析矩形/剪切平行四边形灯、有限遮挡、均匀选灯及 NEE/BSDF power MIS；灯变化失效原始/时域历史，Cornell Box 已改用解析顶灯。Debug/Release 双后端面光源 GPU 专项各 3/3，Release 原有双后端光追场景回归各 1/1；两配置场景与常量打包 CPU 契约通过；无面光源旧场景双后端 128 spp BMP hash 与接入前相同；Release Editor 隔离短测双后端 validation errors/资源残留/worker_failed 为零。40² Cornell 无滤波 4096 spp NEE/BSDF 均值 0.221593/0.221921（DX12），四种子 64 spp 相对 NEE 4096 spp 参考 MSE 0.00501/0.03265；该有限场景对照不证明普遍无偏或性能收益。证据 `out/build/area-light-{debug,release}`、`out/area-light-editor-final`、`out/area-no-light-{reference,current}`。限制：两灯上限、非重合单面恒定辐亮度、四段路径与固定偏移；该阶段原始验证不覆盖光栅与混合光追，发光 Mesh/环境不做重要性采样，未做 ReSTIR、跨设备与长期运动验收。接口见 [面光源](../docs/area-lights.md)，操作见 [Cornell Box](../sample/m4/README.md#cornell-box)。M8 整体与并行时域/NRD 工作仍按各自状态推进。

- Cornell Box 示例已由发光网格改为解析矩形顶灯；原始网格灯验证记录见 Git 历史，当前验证与限制见上述面光源结果。

- M7 项目切换子项 DONE（2026 年 11 月 10 日）：项目 scope、File/Open Project、最近项目和失败回退；托管 Debug/Release 各 26/26，回退/取消为模拟测试；Debug/Vulkan 既有 23 项窗口自检通过（30 份关闭账本零泄漏/验证错误/worker_failed），Release/DX12 可见窗口通过文件选择器切换至 PBR 并显示最近列表。Vulkan 的项目切换、真实加载失败回退与混合 DPI 尚未实机验证；M7.2f 原有人工验收限制保留。使用既有原生构建树，未重建并发 M8 工作。操作和契约见 [手册](../manual/build.md#avalonia-嵌入原型) 与 [工作台](../docs/editor-workbench.md#项目会话与切换)。

- 当前实施阶段：M8 路径追踪收敛与白点修订 IN_PROGRESS（2026 年 11 月 9 日用户反馈重新打开）；B4 继续暂停，M7 其它工作仍为 DEFERRED。
- 当前工作项：研究针对间接路径上方向光窄高光的采样或引导，以多场景和独立 HDR 检验能量与方差，并验证直接高光采样；继续验证相机运动中的遮挡、高光与真实交互，并构造动态物体逐像素运动引导并验证历史拒绝，继续评估运动画质；仅按几何一致性保留静态表面历史的候选在重复与连续采样两次单轨迹试验中均因变化区域退化而撤回；继续验证两点漫反射限幅在真实交互和更多场景中的偏差，改善采样并研究成熟降噪器接入；可见物体运动的全局历史失效与静止恢复已完成有限双后端回归；三种子线性 HDR 参考与有限运动对照已完成；首个时域差值候选因运动端点退化撤回，基于空间滤波分量的预览已通过有限对照；NRD 只完成接入缺口评估；按材质调整 BSDF 混合概率的候选因固定场景误差未改善而撤回。B4.5b 仍为 DEFERRED、默认 OFF；B4.5a 的 Debug 窗口超时仍需跟踪。
- HDR 压缩域显示滤波选项 DONE（2026 年 11 月 12 日，已被上述逐样本实验取代）：编辑器 Path HDR filter 与 CLI `--path-hdr-normalize on|off` 默认关闭，仅作用于路径追踪空间降噪；开关使用独立 Shader 变体，切换只重置显示历史。RTX 5060 Release DX12/Vulkan 加速结构、完整场景及编辑器开关自检通过，validation errors=0；原始 HDR 在开关两侧逐通道一致，DX12 未勾选的 144 张运动 HDR 与修改前逐字节一致。Gallery seed 3 的一个 1024 spp 白点 0.416 降至 0.270，参考 0.063；三个种子静止全图平均 MSE 在 64–4096 spp 的四个检查点均略升，运动结果两组退化。双后端编辑器自检验证启用、关闭及持续累积；其它场景、设备、真实主观交互及稳定性能未验收。算法、操作与数据见 [路径追踪](../docs/path-tracing.md#可选-hdr-压缩域空间滤波) 和 [验证记录](../docs/performance/m8-path-tracing.md#hdr-压缩域显示实验2026-年-11-月-12-日)。该有偏显示选项不代表原始积分收敛已解决。
- 路径采样资料复查与正则化隔离实验 DONE（2026 年 11 月 12 日）：对照 pbrt、SVGF、Path Guiding 与 RTXDI 的原始文献和实现；RTX 5060 Release/DX12 两场景各 12 种子实验中，粗糙化将目标白点 1024 spp 从 0.416 降至 0.081，但另一真实高光的高样本参考由 0.897 降至 0.616。该方法有偏，候选仅在构建目录运行并已撤回，默认与原始积分不变；两次 GPU 短测差异与波动同量级。方案取舍见 [设计复查](design-review.md#间接镜面白点文献与实现对照2026-年-11-月-12-日)，数据与局限见 [验证记录](../docs/performance/m8-path-tracing.md#路径正则化隔离实验2026-年-11-月-12-日)。单机、固定场景与有限参考；未实现路径引导、ReSTIR 或有偏预览，也未解决白点与完整验收。
- 分层采样筛选与 HDR 对照工具 DONE（2026 年 11 月 12 日）：新增 `tools/compare_path_hdr.py` 复算独立参考、逐种子 MSE、RGB 通道均值和异常通道；RTX 5060 Release DX12 的 Gallery/Cornell 各 12 种子筛选三种八样本分层方案。主射线分层触发运动端点回归；仅后续维度在 Gallery 4096 spp 平均误差升约 2.7%；仅矩形灯采样在 Cornell 平均误差改善约 1%–3%，单机两次交错 Trace 约增 4%，且方向光白点无关。候选均撤回，未修改默认采样；比较工具验证恒等输入、已知误差与截断 PFM 拒绝。数据与局限见 [验证记录](../docs/performance/m8-path-tracing.md#八样本分层候选筛选2026-年-11-月-12-日)。这是有限场景的筛选，不证明通用退化或收敛问题已解决。
- 异常镜面路径逐批定位 DONE（2026 年 11 月 12 日）：Gallery 固定相机 seed 3 的 (43,33) 新增八样本批次读回；DX12 的 304–311 批平均镜面蓝色 46.0569，其余批最大约 0.0506。临时 Shader 逐条重放确定样本 309，双后端逐反弹重放确认第三个命中点方向光高光为尖峰主要来源，吞吐没有异常放大。次级余弦采样 80% 候选降低目标白点，但三个种子 4096 spp 的全图 HDR MSE 均略升，已撤回；未修改默认积分器。RTX 5060 Release DX12/Vulkan 场景回归 validation errors=0；重放、候选与局限见 [验证记录](../docs/performance/m8-path-tracing.md#异常路径的逐批和逐反弹重放2026-年-11-月-12-日)，数据 `out/path-whitepoint-batch`、`out/path-whitepoint-batch-final`。单路径不能证明所有白点同源，采样与完整验收仍未完成。
- 未滤波白点定位基线 DONE（2026 年 11 月 12 日）：RTX 5060 Release DX12/Vulkan、Gallery 96×54 固定相机，三个种子在 64–4096 spp 的总量与分量对照三个独立种子各 16384 spp 未滤波参考，输出逐点异常与 PFM；双后端场景回归及 validation errors=0。DX12 seed 3 的 (43,33) 蓝通道 256/1024/4096 spp 为 0.0562/0.4161/0.1512，参考均值 0.0631，1024 spp 异常主要为间接镜面；另一个低样本异常主要为间接漫反射。日志和数据 `out/path-raw-whitepoint-final/<backend>.log` 与 `out/path-raw-whitepoint-final/<backend>/<backend>/path-raw-convergence`；运行入口见 [验证记录](../docs/performance/m8-path-tracing.md#未滤波高亮与收敛诊断2026-年-11-月-12-日)。单场景、单设备与有限参考，未追踪具体路径、未修改采样或证明收敛，白点问题仍为 IN_PROGRESS。
- 相机运动基线及历史权重子项 DONE（2026 年 11 月 12 日）：128×72 四轨迹、三种子、逐姿态三种子 4096 spp 未滤波 HDR 参考；新增逐帧原始/空间/时域 HDR、历史保留率、纯旋转和时序误差记录。RTX 5060 Release DX12 对照中，12 组全序列 HDR MSE 降低 0.0047%–0.464%，sRGB 残差变化 MSE 降低 1.49%–7.61%；停止帧及亮区存在局部退化。Release DX12/Vulkan 场景回归通过，验证错误为零；日志与数据 `out/path-camera-round/{baseline-dx12,weight-dx12,weight-vulkan}`。运行入口为 `renderlab_sandbox --backend <dx12|vulkan> --headless --validation on --scene-test --pipeline raytracing --project sample/m4/RayTracing.rlproject --output <目录> --log <日志>`。单场景、单设备、有限参考；没有完整遮挡掩码、交互、高光运动或性能验收，不能视为噪点或原始收敛已解决。详细口径与限制见 [降噪评估](../docs/performance/m8-denoiser-evaluation.md#相机运动基线与历史权重2026-年-11-月-12-日)。
- 刚体旋转位置诊断验证 DONE（2026 年 11 月 12 日）：RTX 5060 Release DX12/Vulkan 路径场景回归在固定相机下旋转球体，分别检查 68 个首样本命中像素的上一提交位置、当前射线投影和距离；该检查不证明上一帧可见或辐射历史有效。日志 `out/path-rotation-round/{dx12,vulkan}-path.log`；变形、多设备、运动矢量及画质仍待验证。
- 首样本上一帧位置诊断 DONE（2026 年 11 月 12 日）：按需 Ray Query 计算首个网格命中点的上一提交槽世界位置；RTX 5060 Release DX12/Vulkan 场景及面光源专项通过，球体平移和静态表面的投影、射线距离及未命中规则通过，验证错误为零；各后端八张移动图与接入前一致。仅单轨迹平移和固定相机，位置有效不代表上一帧可见或历史可复用；尚未验证变形、多设备及性能，见 [路径追踪](../docs/path-tracing.md)。日志 `D:/Personal/RenderLab/out/path-previous-position-final/<backend>.log`。
- 活动时域槽实例变换子项 DONE（2026 年 11 月 12 日）：路径时域的实例矩阵随活动视图槽成功提交后发布，可按需诊断；RTX 5060 Release DX12/Vulkan 场景回归验证连续帧、提取后拒绝的重试、实例重新启用和视图来回切换，验证错误为零。仅单槽、不代表可安全复用辐射；未模拟 GPU 提交失败，未测 CPU 成本，未生成运动矢量。日志 `D:/Personal/RenderLab/out/path-committed-transform-final/<backend>.log`，契约见 [路径追踪](../docs/path-tracing.md#运动预览)。
- 动态实例变换基线 DONE（2026 年 11 月 12 日）：RTX 5060 Release DX12/Vulkan 路径场景回归验证连续成功帧中球体的前后矩阵及物体空间点映射；`scene.contracts` 通过，覆盖提取失败与实例重新出现。日志 `D:/Personal/RenderLab/out/path-transform-validation/<backend>.log`。这是 CPU 变换与有限平移检查，不是逐像素运动矢量；提取历史不等于按视图成功提交的历史，失败提交、多视图交错及动态光照仍待处理，见 [路径追踪](../docs/path-tracing.md#运动预览)。
- 动态历史候选的身份区域对照 DONE（2026 年 11 月 12 日）：RTX 5060 Release DX12/Vulkan 单球单轨迹固定首样本测试中，露出区域线性 HDR MSE 略增，覆盖及其余区域变化很小；证据不足以启用候选，实验已撤回。单种子、有限参考和仅主可见性等限制及日志见 [降噪候选评估](../docs/performance/m8-denoiser-evaluation.md#按首样本身份划分的候选对照)。
- 路径主射线身份诊断子项 DONE（2026 年 11 月 12 日）：默认关闭，按需读回首样本网格、解析灯或环境身份及表面引导；RTX 5060 Release DX12/Vulkan 完整场景回归与面灯专项通过，验证错误为零，移动球体识别 53 个露出和 68 个遮挡像素，诊断开关不改变首帧显示。身份仅限首样本与同帧快照，不代表阴影、间接可见性或持久对象 ID；动态物体历史复用仍未解决。契约和验证入口见 [路径追踪](../docs/path-tracing.md) 与 [降噪候选评估](../docs/performance/m8-denoiser-evaluation.md)。
- 编辑器 Decimal 自动化修复 DONE（2026 年 11 月 10 日）：保留 RangeValue 接口并以 Double 发送数值事件，Debug/Release 托管测试各 27/27；真实 Windows UI Automation 客户端对 DX12 线程数控件写值并收到 Double 事件，30 秒短测正常退出；Debug 双后端完整 smoke 通过，见 `out/m8-uia-client-third`、`out/m8-uia-diagnostic`。此前重试存在焦点/鼠标捕获和尺寸合并断言间歇失败（`out/m8-uia-fix*`）；已增加尺寸失败诊断，原因尚未确定，不能将本次通过视为稳定性证明。30 秒短测不替代 M7.2f 长时验收。
- 用户约定：每个子阶段验收后精简计划、标注 DONE 并提交；暂停检查点不冒充子阶段完成。恢复或切换阶段时先更新本入口，不因整个计划存在就自动执行全部阶段，也不以引入依赖本身作为性能成果。

| 阶段 | 目标 | 前置依赖 | 状态 |
| --- | --- | --- | --- |
| M0 | 工程与设备基础 | 无 | DONE |
| M1 | 最小双后端 RHI | M0 | DONE |
| M2 | Shader 与材质数据链路 | M1 | DONE |
| M3 | 单队列 Render Graph | M2 | DONE |
| M4 | 场景资源与基础 Renderer | M3 | DONE |
| R1 | Shader/Material 契约修订 | M4 | DONE |
| B1 | 样例整理与可扩展 Benchmark | M4、R1 | DONE |
| B2 | 双后端性能差异调查 | B1 | DONE |
| B3 | 逐帧资源复用优化 | B2 | DONE |
| B4 | 基础库、CPU 计算与 GPU 内存分配优化 | B3、M6 核心 | DEFERRED（用户暂停；B4.1–B4.4、B4.5a DONE，b 实验默认关闭） |
| M5 | Deferred 与光追基础 | M4 | DONE |
| M6 | GPU Driven 与执行优化 | M4；光追调度测试另需 M5 | DONE（M6.1–M6.5；可选 M6.0 延期） |
| M7 | C# 编辑器与完整项目工作流 | M4；默认在 M5、M6 的核心目标后开展 | DEFERRED（已有实现保留，M7.2f 人工复验未关闭；可另行选定子阶段，不依赖 B4 实验完成） |
| M8 | 一个深入的渲染专题与作品交付 | 所选专题依赖已满足 | IN_PROGRESS（用户反馈收敛慢与白点严重） |

默认顺序为 M0 到 M8。M5 和 M6 在 M4 后可以独立推进；单阶段内按下列子阶段顺序执行，不同时建设多个高级系统。完整编辑器后置，M4 只实现运行内容所需的最小项目与资源能力。

R1 契约修订、B1 样例整理/Benchmark、B2 调查和 B3 资源复用已完成，均按子阶段验证与提交。

### 暂停后的工作入口

- 继续 B4：直接从 B4.5b 检查点恢复，不重做已完成 a，不先改 Vulkan；恢复顺序见下方。
- 切换 M7：当前桥接 ABI 为 v12，默认场景/原生宿主/工作台可复用；原生构建用默认 OFF。
  `M7.2f` 继续真实输入、画质与混合 DPI 验收；如选择 `M7.3`，从原生材质事务/Undo 边界和 Schema Inspector 开始，不自动扩展成场景或资源编辑。
- 切换 M8：M4–M6 核心前置已满足，可独立于分配器实验开始；仍须先选一个主专题，不能将四个候选同时启动。
- 其它工作共用当前 checkout 时，不依赖忽略目录 `out` 中的草稿或旧 DLL。原生/托管使用同配置；
  已验证构建树为 `out/build/m5-{nmake,release}`，编辑器脚本显式传对应 `-NativeBuildDir`。常规命令见 [手册](../manual/build.md)。

## G1 通用渲染底层

状态：IN_PROGRESS。目标是让外部项目从空基底按需准备场景与资源，自行组合现有阶段并重建 Forward、Deferred、混合光追和路径追踪四条管线；内置管线与外部组合共享同一阶段实现，不将 reservoir 或重采样算法放进引擎。各轮独立验证并提交，现有内置管线行为保持兼容，不以简单调用整条预设管线代替阶段组合。

### G1a 光追场景输入契约

状态：DONE（2026 年 11 月 30 日）。新增借用本帧数据的场景光追输入视图，提供 TLAS 和按现有管线准备情况可用的表面资源；Graph ABI 升至 8。示例 Ray Query 使用该入口；契约、资源依赖与限制见 [项目模块](../docs/project-modules.md)。

验证：Release `renderlab_project_render_tests` 和 `example_project` 编译通过；`ctest --test-dir out/build/sample-consolidation -R '^gpu\.(dx12|vulkan)\.project_render$' --output-on-failure` 双后端 2/2，覆盖空基底拒绝不可用输入、光追/路径追踪基底输入及 Graph 资源声明。该测试不证明 Ray Query 表面材质求值正确；独立资源准备、能力声明、其他硬件及更多材质尚未验证。

### G1b 按需准备和能力声明

状态：IN_PROGRESS。依赖 G1a 与项目侧原型确定真实缺口；允许项目声明所需光追能力和场景数据，由宿主检查硬件并按需准备，不要求先执行完整内置反射/路径追踪管线。定义失败、提交与资源退休语义，维持原管线兼容。

验证与退出：覆盖支持和不支持的能力检查、失败帧及资源生命周期；双后端运行独立项目光追场景原型，验证不执行无关内置渲染 Pass 并回归内置管线。

- G1b1 DONE（2026 年 11 月 30 日）：C++ 管线可声明设备能力，加载拒绝未知位，配置验证和构帧检查已启用能力；Graph ABI 为 9，旧模块须重编。Release 模块合约及双后端项目渲染 3/3，覆盖零需求、注册需求及缺失能力诊断；未知需求的注册失败路径未独立构造 DLL 验证，设备创建策略和资源准备未改变。接口见 [项目模块](../docs/project-modules.md)。
- G1b2a DONE（2026 年 11 月 30 日）：项目可按需准备场景 TLAS，空基底的项目 Compute Shader 通过实际 Ray Query 命中场景，不执行 Forward 或无关内置光追 Pass；TLAS 沿用成功提交后发布与资源退休协议。Release 模块合约及双后端项目渲染 3/3；图与资源只覆盖有限静态场景，失败提交、动态变换及其他设备仍待进一步验证。Graph ABI 为 10；透明和 masked 等限制见 [项目模块](../docs/project-modules.md)。
- G1b2b DONE（2026 年 11 月 30 日）：项目按需准备场景 AS、表面 Buffer 与材质图集，空基底 Ray Query 通过共享表面读取函数取得材质，Graph ABI 为 11。Release 模块合约及双后端项目渲染、内置反射场景回归共 5/5；项目测试在 PBR 固定射线上对照基础色、金属度和粗糙度。法线贴图、几何变换、更多材质及动态场景未验证；支持范围与使用见 [项目模块](../docs/project-modules.md)。

### G1c 表面、时域及组合能力

状态：IN_PROGRESS。依赖 G1b 和 G2 原型，以实际需求补齐可共享的命中表面读取、必要的 GBuffer/场景阶段及可信历史输入；优先复用现有 History，静态场景先采用保守失效。动态物体、精确运动矢量和更多场景能力只在需求与可验证契约明确后实施。

- G1c1 DONE（2026 年 11 月 30 日）：项目场景光追视图暴露同会话表面 Buffer 与图集版本；Release 双后端项目图检查首次版本可用、静止帧版本稳定及切换材质后表面版本增加，2/2 通过。版本不覆盖尚未加载的磁盘更改，也不代表相机、变换或灯光未变；Graph ABI 为 16。契约见 [项目模块](../docs/project-modules.md)。
- G1c2 DONE（2026 年 11 月 30 日）：项目可读取 TLAS 版本，提交后的复用保持版本，重建产生新版本；Release 双后端项目图检查静止帧不变和物体变换后的版本增加，2/2 通过。实例 mask、BLAS 替换和失败提交版本跳号的专项 GPU 检查尚未覆盖；Graph ABI 为 17。契约见 [项目模块](../docs/project-modules.md)。

验证与退出：对命中、材质、遮挡及历史失效进行数值和 GPU 对照，测试失败提交不发布历史、场景变化与双后端资源同步；未覆盖情况保留。

### G1d 空基底可组合管线

状态：IN_PROGRESS。基于 G1a/b；G1c 的时域和表面能力按对应后续轮次需要并行补齐。分轮将当前由 `PipelineType` 隐式触发的帧准备、阶段执行、历史与输出选择，改为由项目明确声明的通用需求和可组合阶段。资源与帧对象仍借用，Graph 是依赖和同步的唯一来源，成功提交后才发布历史；禁止用整条内置管线作为外部组合的黑盒代理。

- G1d1 IN_PROGRESS：设计并实现项目声明的准备需求与阶段构图入口；定义相机/目标、场景、材质、深度、阴影和输出的可用条件，复用现有 Feature 实现与资源所有者；非法组合和缺失资源有明确诊断。用空基底外部组合重建 Forward，比较画面、Graph、配置和透明物体行为。
  - G1d1a DONE（2026 年 11 月 30 日）：实验项目从空基底逐项组合现有方向及面灯阴影、Opaque 和 Transparent Feature；Release 双后端项目渲染测试在 PBR 场景对内置 Forward 逐像素 HDR 字节一致，Graph 包含阴影和 Opaque。当前沿用空基底默认 Forward 帧准备，尚未验证透明物体、面灯、按阶段准备或独立项目运行，不能将整轮标为 DONE。
  - G1d1b TODO：明确并落实阶段的帧准备需求及缺失资源诊断；覆盖透明物体、面光源、项目配置及独立示例运行，再完成 G1d1。
  - 场景对照（2026 年 11 月 30 日）：Release 双后端 Shadow 透明物体与 Cornell Box 面光源场景中，空基底 Forward 组合和内置 Forward 的 HDR 逐像素字节一致，Graph 中对应的透明/面灯阴影 Pass 存活；准备需求、配置及独立示例运行仍待验证。
- G1d2 IN_PROGRESS：按需准备 GBuffer 和 Deferred 照明输入，从空基底组合 Deferred；对照内置管线的 HDR、深度、材质及光源，覆盖 Graph 同步和双后端。
  - G1d2a DONE（2026 年 11 月 30 日）：项目可声明 Deferred 帧输入而不自动执行内置管线，实验项目从空基底组合阴影、GBuffer、照明和透明 Feature；Release 双后端项目测试的 PBR HDR 与内置 Deferred 逐像素字节一致，Graph 含 GBuffer 和照明。Graph ABI 为 12；材质、深度、面灯与透明场景仍待单独验收。
  - G1d2b TODO：验证输入声明与基底组合、缺失 GBuffer 材质诊断、透明/面灯场景及深度；完成双后端综合回归后再关闭本轮。
  - 场景对照（2026 年 11 月 30 日）：Release 双后端 Shadow 透明物体与 Cornell Box 面光源场景中，空基底 Deferred 组合和内置 Deferred 的 HDR 逐像素字节一致，Graph 中对应的透明/面灯阴影 Pass 存活；深度及失败诊断仍待验证。
  - 声明检查（2026 年 11 月 30 日）：共用项目准备需求验证，Release 模块合约及双后端项目测试 3/3；覆盖未知位、非法基底及准备依赖、缺失 Ray Query/光追能力的直接验证。加载非法描述的独立 DLL、缺失 GBuffer 材质和深度仍待专项检查。
- G1d3 IN_PROGRESS：组合场景 AS、Ray Query 阴影、Deferred、反射和透明阶段重建混合光追；验证可见性、反射、历史、资源生命周期及缺失设备能力。
  - G1d3a DONE（2026 年 11 月 30 日）：空基底可分别请求阴影及反射输入并自行组合混合光追 Feature；Release 双后端 PBR 单样本 HDR 与内置混合管线逐像素字节一致，Graph 含阴影和反射 Trace；内置与项目反射历史分别累计 1、1、2 样本。Graph ABI 为 13；更多场景、运动重投影、失败提交及缺失能力尚待验证。
  - G1d3b TODO：覆盖反射和阴影可见性、运动与时域历史、场景变更及失败提交，验证缺失设备能力和非法输入组合，再完成本轮。
- G1d4 IN_PROGRESS：按需准备路径追踪的表面、环境、采样与累积/显示历史，组合路径追踪；对照内置管线的线性 HDR、采样数、重置和失败提交，不将有偏显示历史当作无偏累积。
  - G1d4a DONE（2026 年 11 月 30 日）：空基底可请求路径追踪输入并添加现有 `PathTracingFeature`；Release 双后端 PBR 首帧线性 HDR 与内置路径追踪逐像素字节一致，项目与内置历史各从 8 样本开始，项目次帧达 16 样本。Graph ABI 为 14；此 Feature 内仍包含追踪、累积和显示多个 Pass。
  - G1d4b IN_PROGRESS：已拆分为追踪、累积和显示 Feature，内置和项目组合共用；Release 双后端 PBR 场景的原始及滤波 HDR 与内置结果逐像素一致，项目时域历史从 1 帧推进至 2 帧。场景变更/重置、失败提交、真实运动预览及更多材质场景仍待验证；Graph ABI 为 15。
- G1d5：让内置四条管线使用相同的阶段组合及准备机制，保留现有管线 ID、配置、Editor/Player 行为和默认输出；验证四条外部组合与原有内置路径在支持范围内一致，记录未覆盖的硬件、场景与材质。

各轮退出条件：同构建项目模块能够从空基底显式构图并运行，DX12/Vulkan 的项目测试、内置回归和有限 HDR 对照通过；涉及热重载、图提交失败和历史退休的轮次覆盖相应生命周期。场景与材质功能以当前内置支持范围为基准，不因此扩展新材质、透明光追或通用编辑器。

### G1e 项目构图通用工具评估

状态：DONE（2026 年 12 月 1 日）。新增同步 Compute 管线创建辅助函数，DI 与 GI 三处编译调用共享目标、公共 include 和 SPIR-V 设置，绑定布局、Graph 访问及缓存仍由项目显式控制。现有 `context.State`、`HotComputePipeline` 与 `context.History` 已覆盖状态、热更新及事务历史；DI/GI 的历史失效条件和绑定因算法不同保留在项目内，不增加通用框架。接口与限制见 [项目模块](../docs/project-modules.md)。

验证：RTX 5060 Release DX12/Vulkan 项目模块及项目图合约 3/3，DI 初始、GI 历史/复用及整图组合 8/8。抽取前后同种子 DI/GI 对照的 160 张 PFM 哈希一致；320×180 DI + GI 首帧 Graph 排除计时和源码行号后两后端一致，validation errors 为零。历史测试覆盖失败提交等既有路径；未覆盖其他设备、热更新迁移及真实 Editor 交互，辅助函数本身不提供热更新或反射布局校验。

### G1f 项目能力接口与初始化简化

状态：DONE（2026 年 12 月 1 日）。以 ReSTIR DI/GI 和实验项目为调用方完成本轮输入、准备需求、阶段组合及初始化工具；各轮已验证并提交。现有管线 ID 和默认行为保持兼容，Graph 仍负责资源依赖与同步。G1d 的进一步帧准备拆分及原有退出条件仍为 IN_PROGRESS。

- G1f1 DONE（2026 年 12 月 1 日）：提供项目字节上传/Graph 导入和深度、GBuffer 的显式 Pass 读取入口，DI/GI 及实验项目调用；空上传和缺失各表面资源有诊断。Release 双后端项目与专项回归 9/9，追加缺失通道和 GI 复用检查 4/4；160 张固定种子 HDR 哈希与修改前一致，DI + GI 首帧 Graph 排除计时和源码行号后两后端一致。实验项目 Compute/Ray Query 双后端各一帧通过；其他设备和真实 Editor 交互未验收。接口见 [项目模块](../docs/project-modules.md)。
- G1f2 DONE（2026 年 12 月 1 日）：针对实际组合拆分反射和阴影需求，并新增空基底 GBuffer 输入声明，不准备 Deferred 照明 DrawPacket；`restirgi.direct` 已使用。Release 双后端项目测试 2/2，独立 GBuffer 与 Deferred 准备的同场景 HDR 逐像素一致且无照明 Pass；DI 初始 2/2、八张 PFM 与修改前哈希一致，历史 2/2、重新构建的模块合约通过。Graph ABI 为 19，项目模块须重编；共享场景、阴影和透明等帧准备尚未完全拆分，其他设备及更多材质未验证。
  - G1f2a DONE（2026 年 12 月 1 日）：反射输入不再依赖光追阴影输入，要求 Deferred 输入和加速结构、Ray Query、Ray Tracing Pipeline；按需构建场景 AS 和表面，未增加阴影 Pass。RTX 5060 Release 项目模块及双后端项目图测试 3/3，覆盖缺失能力与依赖诊断、独立反射 Trace 生存和无光追阴影、既有内置/项目 HDR 对照与历史隔离。旧声明兼容；其他设备、更多材质与反射画质未验证。
- G1f3 DONE（2026 年 12 月 1 日）：四条内置与项目组合共用阶段注册和帧准备解析，内置阶段可汇总项目准备标志，项目能显式插入自己的阶段；Release 项目模块、双后端项目图及 GI 历史 5/5，覆盖内置/项目 HDR 对照、插入顺序、缺失依赖、失败提交及历史隔离。G1d 原有准备拆分、更多场景和生命周期退出条件未因此完成，继续保留为 IN_PROGRESS。
  - G1f3a DONE（2026 年 12 月 1 日）：四条内置组合与实验项目共用逐阶段注册入口，项目可显式插入自己的 Feature；RTX 5060 Release 双后端项目测试 2/2，验证 GBuffer 与照明之间插入阶段、非法阶段及缺失依赖诊断、四条内置/项目 HDR 对照和反射/路径历史。实验项目模块构建通过。阶段注册不自动准备输入；四条管线的独立准备和 G1d 原有未覆盖项仍待完成，其他设备及真实 Editor 交互未验证。
  - G1f3b DONE（2026 年 12 月 1 日）：逐阶段注册可汇总所需准备标志，实验项目 Deferred 组合从同一阶段列表生成描述并构图；自定义 Feature 的需求仍由项目显式合并。Graph ABI 为 20，模块须重编；Release 双后端项目、GI 历史、DI 初始及模块合约 7/7，实验项目 Deferred 组合双后端 Player 各一帧通过。未覆盖其他设备及自定义 Feature 自动推断；G1d 独立准备和原有未覆盖项继续保留。
  - G1f3c DONE（2026 年 12 月 1 日）：内置管线类型及项目需求共用帧准备解析入口；项目组合与对应内置准备、GBuffer 单独准备及双后端项目图回归通过。此为既有准备决策归一，不表示阴影、透明、环境等均已独立按需准备。
- G1f4 DONE（2026 年 12 月 1 日）：实验项目 Ray Query 改用同步 Compute 工具；项目管线回调新增可复用异常边界，ReSTIR DI/GI 使用，标准/未知异常、有界截断和空缓冲均有检查。Release 双后端项目/历史/DI 回归 6/6；实验 Ray Query 两后端 Player 各一帧，BMP 与迁移前一致。现有热更新仍使用专用事务；内置路径、反射初始化涉及不同 Shader、宏、布局及 Shader Table，本轮未形成足够同构的公共接口，不强行抽取。其他设备和真实 Editor 交互未验证。
- G1f5 DONE（2026 年 12 月 1 日）：RTX 5060 Release 项目模块合约、双后端项目图和 ReSTIR 专项共 17/17；最终 160 张 DI/GI 固定种子 PFM 与本轮前哈希一致。实验项目模块重新构建，Deferred 组合双后端 Player 各一帧通过。综合测试首次发现准备解析遗漏项目局部光标志导致两后端整图组合失败；已修复、增加标志检查并重跑全部 17 项通过。Graph ABI 为 20，项目模块需重编；其他设备、真实 Editor 交互及 G1d 未完成的场景与生命周期验收未覆盖。

## G2 ReSTIR GI 项目

状态：IN_PROGRESS。依赖 G1 提供可用输入；新建独立 rlproject、项目模块与 Shader，复用项目内的现有场景资产及元数据。第一版以静态场景、相机运动、一次间接反弹和漫反射为目标，不自动扩展至完整镜面、多反弹或动态物体。

### G2a 项目与间接光基线

状态：IN_PROGRESS。创建项目、构建入口和 Cornell Box 等测试资产；用场景光追数据实现可输出线性 HDR 的单次间接采样，明确直接光组合、材质与光源支持、PDF 和可见性。

- G2a1 DONE（2026 年 11 月 30 日）：新增共享 `sample/Scenes/Assets` 的独立项目与空基底模块，默认 Cornell Box；Release RTX 5060 的 DX12/Vulkan Player 各运行 2 帧，validation errors=0，模块确认场景 AS 和材质输入可用，关闭时分配为零。日志 `out/restir-gi/{dx12,vulkan}.log`；DX12 clear value 和 Vulkan 顶点属性性能警告保留。此轮仅输出 Deferred 直接照明，并未实现 GI；Editor 交互及其他设备未验证。
- G2a2 IN_PROGRESS：实现单次间接漫反射采样、次级命中材质和光源可见性，按明确的 PDF 估计线性 HDR；对照已有路径追踪参考并记录光源和材质限制。
  - G2a2a DONE（2026 年 11 月 30 日）：可运行原型增加一次余弦半球采样，读取次级表面，连接方向光与最多两盏矩形面灯并对遮挡做 Ray Query，叠加 Deferred 直接光；RTX 5060 Release 双后端 64² 各两帧 validation errors=0，DX12 与仅直接光图像相比 4096 像素中 1587 个变亮，证据 `out/restir-gi/indirect-final-{dx12,vulkan}` 和 `direct-reference`。仅显示域有限对照，不证明能量正确；环境未命中、点光源、间接镜面和透明表面不支持，尚无累积或时空复用。
  - G2a2b TODO：补充与高样本参考的线性 HDR 和统计数学验证，确定噪声、偏差及受支持场景；根据结果修复基线并记录限制。

验证与退出：项目在 Editor/Player 加载；双后端同场景与已有路径追踪高样本参考作数值对照，记录不支持的材质、场景及光源。

### G2b Reservoir 与初始候选

状态：IN_PROGRESS。依赖 G2a 原型；实现候选生成、目标权重、reservoir 更新和估计补偿，处理零权重、无效值及数值稳定性，并提供无复用对照。G2a 的线性 HDR 及能量验收仍未完成，不能将候选结果视为已验证的无偏全局光照。

- G2b1 DONE（2026 年 11 月 30 日）：每像素生成四条候选，按贡献亮度选择并按权重总和/候选数补偿，暂存选中次级位置、实例/三角形、重心坐标和随机种子；非有限候选或溢出不参与。RTX 5060 Release 双后端 Cornell 64² 两帧 validation errors=0；独立 CPU 数值模型对权重 1:2:7 做 100 万次试验，选中率 0.099833/0.199712/0.700455，估计均值 0.332777/0.332853/0.333550（期望均为 1/3）。这是模型验证，不是 GPU 统计或整体能量证明；reservoir 仅帧内暂存，尚无时空复用。
- G2b2 IN_PROGRESS：GPU 共用 reservoir Shader 的已知分布和边界已验证；与不重采样及线性 HDR 高样本参考比较，核对实际路径重评估所需元数据和有效性条件。
  - GPU 统计（2026 年 11 月 30 日）：RTX 5060 Release DX12/Vulkan 各 65532 组 1:2:7 候选选中率为 0.097616/0.199139/0.703244，补偿后的三个均值为 0.325388/0.331899/0.334878（目标均为 1/3）；零权重、非有限输入、极小正常值及权重总和溢出检查通过。发现 Vulkan 极大数除法下溢，补偿前缩放后双后端通过。`ctest --test-dir out/build/restir-gi -R '^gpu\.(dx12|vulkan)\.restirgi_reservoir$' -V`；场景 Player 双后端两帧无验证错误。极端溢出候选丢弃会有偏，子法线及真实场景能量仍未验收。
- G2b3 DONE（2026 年 11 月 30 日）：reservoir 保存次级几何法线、辐射、原始方向 PDF 和接收点法线，并在同像素时间合并时保留选中样本的数据；RTX 5060 Release 双后端 reservoir 与历史测试 4/4，读回检查非零样本的法线长度、PDF 范围和有限辐射。依据 [RTXDI ReSTIR GI 接口](https://github.com/NVIDIA-RTX/RTXDI/blob/main/Doc/RestirGI.md) 核对次级顶点与概率契约；当前次级辐射包含视角相关 BRDF，只能用于原接收点，后续跨点复用必须重评估辐射、可见性与映射 Jacobian，并说明偏差。

验证与退出：对已知分布进行统计验证，画面与基线及参考的亮度/误差对照，记录样本数、随机种子与限制。

### G2c 时间复用

状态：IN_PROGRESS。依赖 G2b；保存上一提交帧 reservoir 与表面信息，静态场景相机重投影、几何一致性检查和候选重评估；变化或不兼容时保守丢弃历史。先实现相机与场景完全不变时的同像素复用，运动重投影和逐像素拒绝留待后续。

- G2c1 DONE（2026 年 11 月 30 日）：静止相机和场景同像素合并上一成功提交帧的 reservoir；按相机、光照、TLAS、表面与图集版本以及尺寸保守失效，上一帧候选限制为 64，本帧 4 个。RTX 5060 Release DX12/Vulkan 合成 reservoir 与历史测试共 4/4，覆盖历史从 4→8 至 68 的上限、构图失败不发布、相机/灯光/物体/材质/尺寸变化重置；两后端 Player 的 Cornell 64² 各三帧 validation errors=0。日志 `out/restir-gi/static-temporal-{dx12,vulkan}.log`。此为同一接收点的复用，不支持运动重投影；样本相关性、截断偏差、画质及高样本参考仍待验证。完整条件见 [手册](../manual/build.md#restir-gi-项目基线)。
- G2c2 IN_PROGRESS：默认关闭 `restirgi.motion-preview`，上一成功提交视图投影到旧像素，筛选接收点位置、法线及材质后重连并重新评估路径；光照、场景版本与尺寸变化仍整帧重置。RTX 5060 Release 双后端 reservoir/历史测试 4/4，Cornell 32² 相机平移后各 704 像素复用、288 像素拒绝；光照变化重置。固定阈值与重连截断可能有偏，反遮挡、其他轨迹、运动时失败提交、线性 HDR 参考及动态物体复用尚未验收，不能默认启用。使用方式见 [手册](../manual/build.md#restir-gi-项目基线)。
  - 基础映射（2026 年 11 月 30 日）：按引擎裁剪空间约定增加世界点到上一视口的像素映射，Release 双后端 GPU 合成测试覆盖屏幕中心与越界拒绝；该函数尚未接入历史复用，不代表相机运动已支持。
  - 重连复用（2026 年 11 月 30 日）：空间预览的路径重连与重评估提取为共享函数，准备供运动时间复用调用；Release 双后端历史/空间探针通过。尚未接入上一视图矩阵或运动复用。

验证与退出：验证相机运动、反遮挡、重置与失败提交；与无时域复用及逐帧参考比较 HDR 误差和拖影，明确偏差和动态物体限制。

### G2d 空间复用与验收

状态：IN_PROGRESS。依赖 G2c；邻域候选重评估、几何变换/PDF 修正及可见性，提供复用开关和必要诊断。与同射线预算基线及高样本路径追踪参考比较。

- G2d1 DONE（2026 年 11 月 30 日）：增加从方向 PDF 转换到同一次级顶点面积密度的比值函数；Release DX12/Vulkan 合成 GPU 测试验证距离变化的 4:1 比值及零距离/零 PDF 拒绝，reservoir 与历史专项共 4/4。此函数尚未接入空间复用，复杂几何、可见性、重评估与偏差修正仍待验证。
- G2d2 IN_PROGRESS：加入默认关闭的项目设置 `restirgi.spatial-preview`，每像素从相邻四像素中选一个候选，检查主表面相似度与重连可见性，重放次级光采样并以面积密度比调整权重；空间结果不反馈到时间历史。RTX 5060 Release 双后端 reservoir/历史测试 4/4，Cornell 32² 有限场景各有 741/1024 像素接受重连、密度比在限定范围且输出有限。相似度、密度比截断、零目标支持域和样本相关性可能带来偏差；缺少遮挡边界专项、跨场景与线性 HDR 高样本参考，暂不默认启用或标记完成。

验证与退出：两个场景、两个后端记录 HDR 误差、亮度、噪声、GPU 时间及显存，检查遮挡边界、相机运动、历史重置和资源生命周期；未验证硬件、材质和偏差明确保留。

### G2e 镜面反射组合管线

状态：IN_PROGRESS（2026 年 12 月 1 日）。新增独立 `restirgi.di-gi-reflections`，在 DI/Deferred 后复用现有镜面反射与 IBL 替换，再叠加 GI 和透明层；原四条管线和默认值不变。验证反射开关、帧间历史和相机运动、图依赖、线性 HDR/可见镜面内容、双后端及旧组合回归。

- G2e1 DONE（2026 年 12 月 1 日）：新增 `restirgi.di-gi-reflections`，DI/Deferred 后复用镜面反射、按粗糙度替换 IBL 镜面，再合成 GI 和透明层；原默认值不变。RTX 5060 Release 双后端专项 10/10（含反射开关、失败后恢复、相机运动、管线切换、透明绘制），原整图组合 2/2；隔离 Editor 双后端启动新管线并正常退出。Gallery 64² 固定视角与 4096 spp PathTracing 的有限 HDR 对照，DI+GI / 新组合 RGB MSE 为 DX12 0.01233 / 0.01129、Vulkan 0.01223 / 0.01119；每种一个种子、未滤波低样本，不证明普遍画质或能量更优。输出 `out/build/restir-reflection-isolated/restir-reflection-*`。
- 640×360 Gallery 的单次 headless 短测、预热 16/测量 64、validation off：DX12 原/新 GPU Pass 合计 0.311/0.742 ms、RHI 分配峰值 135.3/192.5 MiB；Vulkan 0.320/0.722 ms、133.8/190.7 MiB。桌面另有编辑器运行，Pass 时间不含完整屏障，不代表窗口 FPS、稳定排名或独占 GPU 成本。报告 `out/restir-reflection-perf/`。多粗糙度、其他场景与参考、多设备和真实交互仍待验收。
- 首先核对现有混合光追反射 Feature 的输入、输出、时域历史、降噪、材质及场景限制，评估与 GI 的组合顺序、资源和生命周期；优先复用现有阶段，不预设镜面部分采用 ReSTIR 或另写反射算法。 初步建议优先评估实时光追：现有 Feature 已有 GGX 镜面采样、环境未命中和 IBL 镜面替换；烘焙环境/探针只能作为成本或兼容性候选，不能直接反映场景变化，是否值得引入需另行评估。
- 明确镜面反射与 Deferred 环境镜面项的替换或回退关系，避免重复计入；保留直接镜面高光，并检查背景、未命中、粗糙度、透明层及不支持材质的行为。设备能力不足时给出明确诊断。
- 验证与退出：DX12/Vulkan 在包含金属球和遮挡物的场景中比较关闭/开启反射及高样本 PathTracing 参考，检查反射内容、能量和粗糙度变化；覆盖静止与相机运动、历史重置/失败提交，并记录噪声、GPU 时间、显存和已有反射算法限制。确认原有管线输出及 Editor/Player 选择不回归。此阶段不承诺完整镜面 GI、多次反弹或动态物体。

## 实验平台

目标：一个 Editor 打开不同课题项目；每个项目可使用多个场景、自己编译的渲染节点/管线和自定义配置。C# 管理界面、配置与项目会话，C++ 构建并执行唯一的每帧 Render Graph；Player 消费可持久化的运行描述。维持现有工作台视觉和布局，不建设通用场景编辑器或节点图编辑器。

### E1 项目设置与多场景

状态：DONE（2026 年 11 月 24 日）。项目设置和单活动场景切换已实现；验证及限制见子阶段，后续节点与热更新仍未实现。

#### E1a 项目个人设置

状态：DONE（2026 年 11 月 24 日）。项目 ID 隔离布局/预设，成功应用后保存内置管线与目标帧率；旧布局回读、旧预设手动加载，显式命令行覆盖。Release 托管 32/32，现有 DX12/Vulkan 窗口 smoke 通过，见 `out/experiment-platform/e1a/final-{dx12,vulkan}`。另用临时 smoke DI 注入将复制项目的个人设置启用，DX12 实际恢复 37 FPS 并完成保存/重建自检，见 `persistence-smoke2`；仅 Forward 场景的已保存 Forward 首帧恢复通过，后续 smoke 因其假设默认 Deferred 而停止，见 `forward-only-smoke`。临时注入已撤销，不影响正常隔离模式。未覆盖不兼容保存管线的启动恢复、真实手工交互及其他设备；多场景、项目管线和自定义参数仍属后续子阶段。契约及旧设置行为见 [工作台](../docs/editor-workbench.md#默认布局与交互)。

#### E1b 项目内场景切换

状态：DONE（2026 年 11 月 24 日）。场景目录由原生资产索引提供；Scene 菜单切换、首帧确认后按项目 ID 记录，错误回退；失效上次场景恢复 startScene。相机与临时覆盖从目标场景重新初始化，布局保持项目级。ABI v13 与操作见 [宿主](../docs/editor-host.md)、[工作台](../docs/editor-workbench.md) 和 [手册](../manual/build.md)。

验证：Release 托管 35/35、原生 content.contracts 通过，DX12/Vulkan 完整工作台 smoke 通过（`out/experiment-platform/e1b/smoke-{dx12,vulkan}`）。临时注入的隔离项目窗口探针覆盖两后端场景切换、已保存管线/37 FPS、错误场景回退及正常会话关闭账本；DX12 另覆盖上次场景缺失与文件损坏时恢复默认场景（`scene-probe-*`）。探针注入已撤销；真实手工交互、其他设备与 GPU 故障恢复未验证。

### E2 项目渲染模块与管线

状态：DONE（2026 年 11 月 24 日）。项目清单使用稳定管线 ID 和项目内模块路径；同构建 C++ 模块注册节点并在 Forward 基底中加入 Graph Pass，Editor、Player 和 Sandbox 共用原生图编译/执行。Editor 在现有控件选择和保存管线，候选首帧失败回退；可信项目可通过 CMake 将模块加入引擎构建。接口、示例与构建见 [项目模块](../docs/project-modules.md) 和 [手册](../manual/build.md#项目渲染模块示例)。

验证：Debug/Release 注册合约覆盖版本、重复、缺失及 DLL 生命周期；Release 原生项目图、提交失败和退休合约、托管 36/36、双后端项目渲染与完整工作台 smoke 通过。RTX 5060 双后端窗口/离屏验证项目 Pass、改变后的画面、内置覆盖、项目选择/预设/保存/重开及候选失败回退；缺失模块的项目切换恢复原项目与管线。关闭账本和验证错误为零，既有图形警告保留。证据分别在 `out/experiment-platform/e2-player`、`e2-editor` 和 `e2-sample`；临时窗口探针已撤销。

限制：仅 Forward 基底及现有宿主资源契约，没有项目声明设备需求、自动构建、独立分发或 C++ 热重载。未验证其他设备、设备丢失、人工交互及已应用项目管线后续帧故障恢复；E3/E4 不视为完成。

### E3 C# 配置与管线描述

状态：IN_PROGRESS。依赖 E2；E3a、E3b 已完成，E3c 配置验收仍在进行。按用户确认，优先推进 E3d 的 C++ 项目管线入口；C# 负责操作和参数，既有 C# 管线描述保留兼容。

隔离验证：NuGet 1.4.2 基于 Avalonia 11 编译，加载其面板时在 Avalonia 12.0.5 的
XAML 模板处因 `TemplateBinding.ProvideValue()` 签名不兼容而抛出 `MissingMethodException`。
替换模板后，生成字段控件时仍因 `Binding(string, BindingMode)` 签名不兼容而失败。
将同一源码改为针对 Avalonia 12.0.5 编译后，独立窗口可打开，文本、数字、复选框和
滑块经程序修改可写回 DTO（`out/experiment-platform/e3-probe`）。这不是完整工作台或
人工交互验收；发布包崩溃与源码重编译的验证均未改变工作台依赖。

AutoSettingUI 独立工作副本 `D:/Personal/AutoSettingUI` 的提交 `a54b768` 和 `c0de704`
增加共享源码的 Avalonia 12 包构建入口、无窗口回归测试及发布工作流步骤；.NET 8/9/10
构建、.NET 10 测试通过。
本地 NuGet 包的独立窗口探针通过（`out/experiment-platform/e3-package-probe`），旧入口
以 Avalonia 11.3.3 构建及窗口探针通过（`out/experiment-platform/e3-legacy`）；11.0.0、
真实人工交互及工作台集成未验证。上述提交及工作流修复 `a6b1d92` 已推送：`v1.4.3`
因重复获取标签失败；`v1.4.4` 的远程构建、测试和打包通过，但发布返回 NuGet API key
已过期，七个包均被拒绝。仓库密钥更新后重跑及同标签新建工作流仍返回相同错误；需核对
`NUGET_API_KEY` 后续已处理，2.0.0 的发布结果见下文。

AutoSettingUI 2.0.0 的独立本地化接口及可选 DynamicLocalization 适配器已随 PR #17
合并至 main，PR 和标签构建、测试、打包通过。`v2.0.0` 发布时 NuGet 已接收
`AutoSettingUI.Avalonia`，但 `AutoSettingUI.Avalonia12` 返回 403，后续包未推送。
重跑后发布工作流成功，NuGet 接收全部八个包。2026 年 11 月 24 日复查公共索引，八个
2.0.0 包均可见；`AutoSettingUI.Avalonia12` 及依赖从公共源在独立缓存还原，Release/.NET 10
独立窗口可生成文本、数字、复选框和滑块并写回 DTO（`out/experiment-platform/e3-public`）。
未逐个还原其余包，也未验证真实人工交互。

#### E3a 依赖与主题接入

状态：DONE（2026 年 11 月 24 日）。编辑器固定 AutoSettingUI.Avalonia12 2.0.0 并加载其
主题；Release 托管测试 37/37（含生成控件与 DTO 写回），RTX 5060 的 DX12/Vulkan 完整
工作台 smoke 通过，关闭账本中剩余分配、验证错误和 worker_failed 均为零；已有图形警告
保留。证据 `out/experiment-platform/e3-public`、`e3-package-smoke/{dx12,vulkan}`；主题
已载入但工作台尚未展示项目配置控件。未验证真实人工交互或生成数值控件的 Windows UI
Automation，后续配置界面验收需覆盖。

#### E3b C# 管线描述

状态：DONE（2026 年 11 月 24 日）。C# 注册并导出节点顺序，原生加载后与模块节点合并、
校验并供 Editor/Player 共用；旧模块管线仍有效。接口及限制见 [项目模块](../docs/project-modules.md)，
示例步骤见 [手册](../manual/build.md#项目渲染模块示例)。

验证：Release 托管 39/39，原生项目模块、项目内容及双后端 GPU 图测试 4/4；RTX 5060
双后端 Player 执行计划含 `Example.BlueClear`，截图与原生模块管线逐字节一致；双后端
Editor 短测应用项目管线，错误节点项目切换探针拒绝目标并恢复原项目及管线，关闭账本
无剩余分配、验证错误或 worker_failed。证据 `out/experiment-platform/e3-graph`、
`e3-graph-editor` 和 `e3-switch`；临时切换探针已撤回。已有图形警告保留；手工交互、其他
设备和更复杂图未验证，描述变更需重新打开项目。

#### E3c 项目配置

状态：IN_PROGRESS。项目提供配置 DTO；以稳定字段 ID 和版本写入可验证的运行值，项目默认、
个人设置和预设分层，项目会话负责加载、展示与释放，原生渲染节点消费已确认的值快照。

- [ ] 定义 DTO 字段 ID、支持类型、默认值和校验；实现版本化读写、合并与失败不破坏旧值。
- [ ] 项目作用域加载 DTO，嵌入现有 Render Settings，隔离项目切换与程序集生命周期；验证实际控件与 Windows UI Automation。
- [ ] 值快照交给原生节点，提供待应用、成功与拒绝状态及持久化策略；Player 使用同一运行描述和默认值。
- [ ] 补充示例及跨项目隔离、版本不匹配、错误恢复与双后端画面对照，更新文档并提交。

E3c 数据契约已实现：DTO 稳定字段 ID、基础类型、范围和跨字段校验，版本化快照、逐层
合并与失败不修改原对象；Release 托管 41/41。接口及当前未接入范围见
[项目模块](../docs/project-modules.md)。

项目 scope 现可从清单加载可信 C# 设置程序集及 DTO，合并项目默认值与个人设置；错误个人
设置保留文件并回退默认值，scope 关闭请求卸载程序集。Release 托管 46/46，覆盖两项目
隔离、错误版本/默认值、路径越界、程序集释放和文件不锁定；RTX 5060 双后端 Editor 加载
临时项目短测正常关闭，见 `out/experiment-platform/e3-settings-load`。界面、个人值保存、
编辑器个人值传递及真实项目程序集重载仍未实现；控件绑定后能否卸载也未验证。

原生默认值快照现随 `RenderFrame` 提供给项目节点，Graph ABI 升至 3，项目模块需重编；
Editor/Player 都读取项目默认文件，节点负责验证所需字段和范围。Release 原生模块、内容及
双后端项目图测试 4/4；RTX 5060 双后端 Player 默认值画面与旧版一致，修改默认值后画面
改变，Editor 双后端加载设置项目短测通过；证据 `out/experiment-platform/e3-settings-default`、
`e3-settings-alternate` 和 `e3-settings-default-editor`。编辑器尚未自动提交个人值。

桥接 ABI v15 增加项目快照与常规配置的原子提交及独立请求/应用/拒绝 ID。RTX 5060
双后端窗口探针覆盖暂停等待、单帧确认、节点拒绝后恢复上一快照以及常规配置覆盖请求；
退出账本为零，见 `out/experiment-platform/e3-settings-mailbox`、`e3-settings-supersede`。
临时探针已撤回；Release 双后端完整工作台 smoke 含错误 JSON 不改变状态检查，通过并见
`out/experiment-platform/e3-mailbox-final`。

项目设置 UI 与个人值、预设保存正在接入，尚未完成子阶段验收。RTX 5060、Release 下
双后端临时窗口探针验证了控件写回、暂停后单帧确认才保存、预设恢复和重开读取个人值，
退出账本为零，见 `out/experiment-platform/e3-ui-probe/{dx12,vulkan}-{write2,read2}`；
临时探针已移除。Release 托管测试 46/46；面板布局调整后仍需复查窗口，项目切换后绑定
程序集释放、项目设置错误恢复和程序集重载尚未完成验证。
布局调整后默认项目的 Release 双后端工作台 smoke 通过，见
`out/experiment-platform/e3-ui-final-smoke`；项目设置窗口仍需复查。

项目设置面板清空 Targets 后，无自定义绑定的隔离 DTO 可在面板关闭后回收（Release 托管
48/48）；但真实 DX12 工作台展开带数字控件的设置后切换项目，旧程序集仍未释放，见
`out/experiment-platform/e3-switch-real/dx12`。内存快照显示 Avalonia 12 的全局
`ReflectionMethodAccessorPlugin` 字典持有旧项目 DTO 类型；临时探针已撤回，具体修复与
双后端项目切换复验仍待完成，不能将简单控件测试视为完整卸载验收。

2026 年 11 月 30 日：AutoSettingUI 修复后，基于提交 `57924c6` 构建的本地包在
RTX 5060、Release 下验证了 DX12/Vulkan 数字控件写回、应用、项目切换及旧配置程序集
卸载，关闭账本与验证错误为零（`out/experiment-platform/e3-local9`）；临时探针已移除。
RenderLab 的数字控件绑定/卸载回归及托管测试 48/48，CI 正式 2.0.1 构建包也通过托管
测试。AutoSettingUI 2.0.1 发布工作流成功，8 个包已推送，Editor 与测试依赖已切换正式版本；
三个所需包从公开 NuGet 独立缓存还原，其余依赖复用本机缓存，普通锁定模式还原通过。
正式包下 Release 托管测试 48/48，RTX 5060 双后端窗口探针再次验证数字参数应用、项目
切换及旧程序集卸载，关闭账本与验证错误为零（`out/experiment-platform/e3-public`）。
临时探针已移除；自定义控件的卸载与其他硬件仍未验证，E3c 的剩余错误恢复和文档验收继续。
- [ ] 定义项目默认值、个人设置及实验预设合并和保存策略；构建时导出 Player 可消费的描述，验证跨项目隔离、版本不匹配、错误恢复与 Editor/Player 一致性。
- [ ] 托管测试、真实窗口交互和适用后端验证通过后更新文档、提交。

#### E3d 节点实例参数与管线编排

状态：IN_PROGRESS。按用户确认，项目 C++ 注册管线及构图入口，使用 Context 组织节点、
按名声明图资源和输出；C# 负责项目作用域、参数 DTO、界面和提交。空图及四条内置
管线基底均可选择，保留旧 Forward 项目管线和 C# 描述兼容；E3c 余项仍须验收。

- [x] 参数来源与类型安全读取：版本化 JSON 和字段 ID 不变，项目文件与 Editor 使用同一
  JSON 来源；其他宿主可实现来源并提供不可变快照，缺失值使用显式默认值、类型错误拒绝。
  CTest 原生合约及 RTX 5060 双后端 GPU 3/3，包含独立来源改变节点 HDR 输出；Release
  托管 48/48，Editor/Player 双后端示例短测通过，见 `out/experiment-platform/e3-settings-source-{editor,player}`。
  没有做参数读取性能测量或其他硬件验证；契约见 [项目模块](../docs/project-modules.md)。
- [ ] 继续验证项目原生管线首帧失败回退、候选切换和在途模块生命周期；完善可复用内置基底和节点目录。
- [x] 配置迁移入口：项目可转换旧个人设置和预设（含节点字段），结果仍由当前 schema 校验；
  失败保留原文件，只有实际应用后才保存。Release 托管 52/52，覆盖节点版本转换、
  预设、错误结果、文件保留和隔离测试中的迁移程序集释放；未验证真实窗口迁移。项目默认文件和
  Player 不执行托管迁移，契约见 [项目模块](../docs/project-modules.md)。
- [x] 场景覆盖首个切片：项目级与当前场景编辑可切换，场景保存差异字段，关闭保留数据；
  切换与编辑在原生帧确认后持久化。Release 托管 54/54，覆盖隔离、继承和错误文件保留；
  RTX 5060 双后端 Editor 探针验证应用、范围切换、重新打开及 CheckBox 绑定，账本和验证错误为零，
  见 `out/experiment-platform/e3-scene-override`；双后端故障注入在项目管线出帧后拒绝场景值，
  验证开关、项目值与禁用文件回退，账本和验证错误为零（`*/rejected3`）。首轮探针过早触发，
  Forward 先接受后项目管线拒绝；次轮阈值过低导致项目基线无法启动并手动终止，均保留证据。
  临时探针及故障模块已移除并重建；真实人工交互与其他设备未验收，Player 不读取个人场景
  覆盖，契约见 [项目模块](../docs/project-modules.md)。
- [x] 项目示例联合构建：`example_project_all` 部署 C++ 模块及 C# DTO，示例清单引用
  项目默认快照；原生 `example_project` 仍可单独构建。Release 锁定还原与构建通过，
  RTX 5060 双后端 Player 三帧及 Editor 短测通过；Editor 探针确认 DTO、两个节点实例和
  参数应用，关闭账本与验证错误为零，见 `out/experiment-platform/e3-project-all`。
  临时探针已移除；另将示例复制到仓库外，修改项目内管线 ID 与 Shader，联合构建和双后端
  Editor/Player 短测通过。NMake 同一构建树切换项目时曾复用旧对象，现按源码目录划分构建
  子目录；来回切换后各自管线均在 DX12 Player 出帧。首次在 NMake 尚未重新配置时直接构建
  新增目标失败，重新配置后通过。未验证离线干净机器、其他设备或实际用户交互。
- [ ] 继续验收节点实例参数的候选拒绝回退、程序集多轮替换及自定义控件释放。
- [x] 项目跨帧纹理历史：按项目/场景会话、管线、视图、节点和资源隔离双缓冲，
  描述或调用方 revision 变化时冷启动，成功提交才发布；Graph ABI 4 要求模块重编。
  RTX 5060 Release 双后端 GPU 与模块合约 3/3，覆盖像素、失败回退、重建及在途释放；
  托管 50/50，Editor/Player 双后端示例短测见 `out/experiment-platform/e3-history-{editor,player}`。
  首次 GPU 测试发现 previous 读回后的状态未恢复，修复导出状态后通过。仅支持纹理，
  相机跳变等语义失效由项目递增 revision；不自动淘汰，其他设备未验证。
- [x] 项目跨帧 Buffer：同纹理事务和身份隔离，使用普通 Device 内存，帧间为 ShaderRead，
  Graph ABI 升至 5，项目模块需重编。RTX 5060 Release 双后端项目图及模块合约 3/3，
  GPU 拷贝读回覆盖首帧、前帧、revision 重建、取消及未发布拒绝；其他硬件、特殊
  加速结构存储及 Shader Table 未验证或不支持。
- [x] 课题开发首个切片：项目构图获得目录、Shader 编译目标、只读场景快照和管线/实例
  隔离的会话状态；示例项目内 HLSL Compute 读取 Deferred GBuffer 和参数，Graph ABI 6 要求重编。
  RTX 5060 Release 双后端模块合约及 GPU 3/3，状态复用、类型拒绝和管线隔离通过；Player 双后端
  三帧短测执行该 Pass，参数变化的画面不同，Editor 双后端短测正常、验证错误及退出资源账本为零，
  证据 `out/experiment-platform/e3-research-compute`。首次构建因测试浮点字面量警告失败，首次
  Player 双后端因常量缓冲区未按 256 字节对齐而拒绝，修复后通过。Shader 首次同步编译，改动需
  重开会话；尚未验证其他设备、自动热更新、通用场景资源或完整 ReSTIR GI。
- [x] 课题光追资源首个切片：项目 Ray Query 节点声明场景 AS、深度、法线及帧参数，
  项目内 HLSL 输出命中/未命中。RTX 5060 Release 双后端 Player 64² 三帧各显示 106 个
  命中像素；实例掩码设为零的对照两后端均为零，验证错误和资源余额为零。Editor 双后端
  短测正常退出、账本为零，证据 `out/experiment-platform/e3-research-compute/*/rayquery-*`。
  首次像素脚本因本机无 PIL 失败，改用 BMP 标准库读取；仅验证一个场景和设备、有限分辨率，
  光追基底仍可能执行其他内置工作，不代表完整 ReSTIR GI 或性能验收。
- [ ] 逐步开放可复用内置阶段和场景资源；不预设完整 ReSTIR GI 已可实现。
- [ ] Editor/Player、项目隔离与 DX12/Vulkan 实际输出验证通过后更新文档、按验证切片提交。

首个 C++ 管线入口：兼容既有模块的可选构图表支持空基底和 Forward，Context 暴露借用图、
帧和 Runtime，回调必须指定视口尺寸的 RGBA32F 输出；不为新构图表添加隐式全序边。
Release 构建通过；RTX 5060 双后端项目图 GPU 测试验证空图无 Forward Pass、指定输出
的 HDR 像素及缺失输出拒绝，旧模块注册回归通过（CTest 3/3）。Editor 与 Player 使用
临时项目的双后端短测通过，Editor 验证层零错误和关闭账本零剩余，见
`out/experiment-platform/e3-cpp-empty-{editor-validation,player}`。示例及接口见
[项目模块](../docs/project-modules.md)。仅 Final/HDR，空基底仍执行宿主场景准备和显示；
当时项目节点实例参数、独立历史、可复用阶段、能力声明、人工选择和首次失败回退未验收。

节点实例参数首个切片：C# 项目定义可注册管线/实例/DTO schema，Editor 生成独立控件，
现有版本化快照以含长度和 schema 版本的字段 ID 保存实例值；C++ `NodeSettingsView` 读取
对应实例。旧项目级配置可加载，旧节点版本拒绝且个人文件保留，暂不自动迁移。Release
托管 50/50；RTX 5060 双后端原生合约及 GPU 3/3，覆盖同类型实例独立值和 HDR 输出；
Editor 双后端窗口探针覆盖编辑、应用、保存、重开和切换后程序集释放，Player 双后端
示例短测通过，证据 `out/experiment-platform/e3-node-{probe,player}`；最终布局截图见
`e3-node-layout`。临时探针已移除；未验证其他设备、节点参数候选拒绝回退、复杂自定义控件或跨场景覆盖。

候选管线首帧拒绝复验：RTX 5060、Release、DX12/Vulkan 的真实 Editor 先应用空基底
项目管线，再选择不设置输出的候选，确认候选被拒绝且上一管线继续出帧；验证错误和关闭
账本均为零，见 `out/experiment-platform/e3-candidate/{dx12-2,vulkan}`。临时探针已移除；
未覆盖所有故障阶段或设备丢失。

内置基底扩展：项目 C++ 构图表可选择 Forward、Deferred、Ray Tracing 或 Path Tracing，
宿主按真实基底校验能力；原有模块的 Forward 描述不变。RTX 5060、Release 下双后端
项目图 GPU 回归和注册合约 3/3，Editor/Player 双后端以项目 Path Tracing 基底短测通过；
Editor 关闭连续重绘后仍按实际基底继续累积，见 `out/experiment-platform/e3-base-{editor,player,accumulation}`。
Release 工作台完整 smoke 双后端通过，见 `out/experiment-platform/e3-base-smoke/{dx12-retry,vulkan}`；
DX12 首次因焦点相机输入未消费失败，重试通过，保留失败证据 `e3-base-smoke/dx12`。
项目 Ray Tracing 的反射调试视图及其他设备未验收，Path Tracing 仍要求 Direct 和 Final/HDR。

### E4 资源与项目模块热更新

状态：IN_PROGRESS。按用户授权先打通项目 HLSL 热更新，再实现 C++ 项目管线显式构建和
重载；C# 设置程序集代码重载留在后续。当前先验证后台编译与依赖快照，再接入渲染事务。

- [x] 原始 HLSL 后台编译基础：预处理记录源码和 include 内容，以预处理快照编译，合并请求并
  拒绝过期输入；Release `shader.contracts` 1/1，覆盖 DXIL/SPIR-V、依赖变化、错误和恢复。
  尚未接入文件监视、GPU 发布、Editor 或项目管线，不视为 Shader 热更新完成。
- [x] HLSL 依赖轮询首个切片：跟踪入口及成功编译的依赖，变化时合并后台请求，失败后有界
  重试以发现新建的缺失 include；Release `shader.contracts` 1/1，覆盖 include 修改及缺失后恢复。
  仅 CPU 轮询，尚未接入渲染会话或 GPU 发布；未测大型依赖集的 CPU/I/O 成本。
- [x] Compute GPU 候选首个切片：渲染 owner 线程准备新代，检查反射布局，提供提交前校验、
  成功发布和失败拒绝；RTX 5060 Release 下 `shader.contracts` 及双后端项目渲染测试 3/3，
  GPU 读回验证旧/新代、编译错误、过期输入、显式拒绝、布局变化和恢复。尚未接入项目帧事务、
  非 Compute Shader、Editor 或 Player 自动调度，不视为热更新整体完成。
- [x] 项目 Compute Shader 帧事务首个切片：示例项目注册候选，成功提交后切换；构图失败且尚未提交时拒绝并用旧代重试。Editor 对当前项目轮询，错误写日志，Player 在示例构图时轮询；Graph ABI 升至 7，项目模块需重编。RTX 5060 Release `shader.contracts` 和双后端项目渲染测试 3/3，覆盖 include 修改、编译错误、候选构图失败和恢复。
- [ ] 验证 Editor 实际交互、强制在途资源生命周期及非 Compute Shader；评估依赖轮询成本。
- [x] 项目 C++ 构建/重载首个切片：项目声明构建命令和候选模块映射；Editor 独立目录编译成功后退休旧会话、替换模块并验证原管线首帧，失败恢复旧模块和场景。Release 托管测试 63/63，覆盖构建失败、部分替换失败、首帧失败、取消及恢复失败；RTX 5060 DX12/Vulkan 编辑器探针成功构建并重载，DX12 注入节点失败后恢复旧 DLL 和原管线、编译失败保持旧会话，两后端关闭账本及验证错误为 0。菜单的人工点击尚未验证；C# 设置程序集构建与代码重载留待后续。
- [x] 自动项目 C++ 重载首个切片：监听项目声明目录并合并保存事件，源码变化时后台构建；构建期间再次修改会丢弃候选并安排重建，失败保留旧会话且错误进入状态栏和 Log。Release 托管测试 65/65；RTX 5060 DX12/Vulkan 实际编辑器探针验证保存后自动构建和重载，DX12 额外验证编译失败、修改后恢复及构建期间再次保存。使用事件监听，溢出时记录错误并保守重建；项目切换、关闭时并发和监听中断恢复仍需专项验收。
- [ ] 覆盖反复重载、编译/加载/首帧失败、项目切换和关闭；验证双后端、资源账本及 UI 状态，不要求保留 C++ 对象或时域历史。
- [ ] 汇总实际运行证据和限制，达到全部退出条件后标记完成并提交。

### E5 代表性课题项目验收

状态：IN_PROGRESS。课题最小基础已做有限验证；完整验收仍依赖 E3d、E4。用项目内的节点、
Shader、管线、参数、多场景和跨帧资源验证独立课题工作流，检查 Editor/Player、双后端、
项目切换、构建产物与设置隔离；发现通用接口缺口时补齐并复验。具体 ReSTIR GI 算法不属于本阶段。

基础验证：示例 Compute 管线组合项目 HLSL、DTO、GBuffer 和跨帧历史，以后续帧红色信号确认
使用历史。RTX 5060 Release 的 DX12/Vulkan Player 在两个场景分别运行首帧及三帧，图像随帧数
和场景变化；Editor 双后端短测正常，账本及验证错误为零。独立项目的源码和产物见
`out/experiment-platform/e3-project-all/independent-project`，日志见同目录各后端的
`combined-*`；项目曾在仓库外完成联合构建，随后复制回 `out` 以保留证据。自动热更新、完整
资源契约、真实交互、跨设备和独立分发尚未验证，不能视为 E5 整体 DONE。

## 状态与维护规则

状态使用 NOT_STARTED、IN_PROGRESS、DONE、BLOCKED、DEFERRED。通常只保留一个 IN_PROGRESS 主阶段，并在当前状态标出具体子阶段。BLOCKED 必须写明阻塞条件与恢复所需事项；DEFERRED 表示明确推迟，不能算作完成。

开始工作时更新当前阶段和工作项，按本次用户授权推进。任务复选框只表示子项完成，主阶段必须满足全部退出条件。代码未运行、测试未执行、硬件功能未验证时，直接写明，不能把“应该可用”记为通过。

每完成一个子阶段，在同一次文档更新中：

1. 核对该子阶段的交付和验收，记下实际使用的构建配置、后端和设备。
2. 把已完成子阶段的详细待办替换为简短完成记录，保留结果、验证入口及限制。未完成的后续部分继续保留详细计划。
3. 将长期接口说明放入 docs，构建运行步骤放入 manual；计划只链接入口，不复制整份说明或测试日志。
4. 更新主阶段状态和下一工作项。整个主阶段验收后，只保留一个简短完成摘要及主阶段标题；删除子阶段清单、提交列表和逐轮数据，细节通过 docs、manual 与 Git 历史追溯。

完成摘要格式如下，尖括号仅为模板占位，不能作为真实验证结果：

```text
### Mx.y 子阶段名称
状态：DONE，日期：<实际日期>
结果：<已实现能力和关键限制>
验证：<实际命令或复现入口、后端、设备和结论>
文档：<接口或使用说明路径>
后续：<仍需跟进的问题或无>
```

主阶段压缩后仍保留交付摘要、完成日期、验证入口和未解决问题。不要再建立一份复制全部待办的历史计划；过程可由版本历史追溯。代码修改使已完成能力失效时，重新标记受影响阶段或登记明确的修复工作项，不能保留过时的 DONE 结论。

## 通用验收约定

- 公共 RHI、Shader 与基础渲染能力需要在 DX12 和 Vulkan 验证；可选能力按能力矩阵记录实际支持与运行情况。
- 基础功能使用 Debug/Validation 检查，性能结果使用注明配置的构建；不混用两类数字。
- 保留小型、稳定的参考场景，固定相机、曝光和随机种子。失败应可缩小到一个资源或 Pass。
- 测试针对行为和边界，例如写后读、延迟回收、缓存失效和图剔除；不为简单包装或文档修改新增测试。
- 未支持的 GPU 能力可以明确列为硬件阻塞或推迟，不能用其他后端的成功替代该项验收。
- 阶段内发现接口不合理时，先修订最小设计再继续，不堆叠兼容分支维持尚未发布的旧接口。

## 已完成阶段

M0–M6 核心能力及 R1、B1–B3 已完成（2026 年 10 月 23–30 日）。下表保留结果、实际验证入口与限制；子阶段过程和逐轮数据通过 Git、链接文档追溯。

| 阶段 | 完成结果与验证摘要 | 接口、结果和复现 |
| --- | --- | --- |
| M0 | 工程、窗口、设备/能力报告；双后端 Debug/Release 9/9 | [基础](../docs/m0-foundation.md) |
| M1 | 双后端 RHI、同步、两帧上下文、资源/命令/计时；两配置 13/13 | [RHI](../docs/m1-rhi.md) |
| M2 | Shader/材质编译、反射、Schema、缓存与热重载；两配置 16/16 | [Shader/材质](../docs/m2-shader-material.md) |
| M3 | 声明式 Graph、依赖/剔除/屏障/池、Feature 组合；初验 19/19，后续回归见 M6 | [Graph](../docs/m3-rendergraph.md) |
| M4 | 固定场景/资源、PBR/IBL/阴影/Alpha、Player；两配置 37/37，后续阴影修复双后端专项通过 | [场景](../docs/m4-scene.md)、[阴影](../docs/m4-shadows-alpha.md)、[工具](../docs/m4-tools.md) |
| R1 | Shader/Material v2、参数 ABI、语义与迁移；两配置 40/40 | [契约](shader-material-v2.md)、[参数](../docs/shader-parameters.md) |
| B1–B2 | 固定场景 Benchmark、流式样本与双后端差异定位；两配置 41/41 | [Benchmark](../docs/benchmark.md)、[调查](../docs/performance/b2-pbr-rtx5060.md) |
| B3 | 上传/描述符/资源复用；两配置 41/41，360600 帧配对测量与参考图一致 | [复用](../docs/resource-reuse.md)、[实测](../docs/performance/b3-resource-reuse.md) |
| M5 | Deferred、AS/Ray Query/TraceRays、反射累积/空间与时间重建、误差控制及资源优化；双后端原生/GPU/窗口回归通过 | [Deferred](../docs/deferred-pipeline.md)、[光追](../docs/raytracing.md)、[时间重建](../docs/temporal-reflections.md)、[实测](../docs/performance/m5-adaptive-reflections.md) |
| M6.1–M6.5 | 索引/间接提交、GPU 剔除、并行录制、多队列与瞬态 Texture Alias；最终两配置各 28/28，补充回归各 5/5，双后端窗口错误/关闭账本为 0 | [GPU Driven](../docs/gpu-driven.md)、[Alias](../docs/memory-alias.md)、[实测](../docs/performance/m6-memory-alias.md) |

验证设备主要为 RTX 5060，早期 M3 为 RTX 4060 Laptop。GPU 回归的 validation errors=0 不代表无警告或其他设备通过；未验证项不得由上述数量推断通过。完整命令见 [构建手册](../manual/build.md)。

保留限制：静态场景/有限材质与纹理图集，单 mip/layer；无动态几何、完整设备丢失恢复、通用反射运动矢量或 4K/其他 GPU 完整验收。反射重建仍有模糊/亮度偏差/曲面拖影取舍，射线稳健偏移与 mip/footprint 延后。Alias 限同队列不重叠且首次完整 Clear 的兼容瞬态 Texture，不包括 Buffer/History；短测和串行延迟不能当窗口吞吐或普遍性能收益。

### M6.0 Forward+（可选组合）

状态：DEFERRED。不阻塞 M6 核心完成；需另行授权和建立灯光分块/剔除输入、正确性及性能对照，不能将现有 Forward 当作 Forward+。

## B4 基础库与计算/分配优化

状态：DEFERRED，2026 年 10 月 30 日按用户要求暂停并保存检查点。已完成部分保留简短验收记录，未完成部分在恢复授权后依次推进；不因计划存在而自动建设完整资产管线、通用 Job System 或新渲染功能。

### B4.1 基线与可复现测量

状态：DONE，2026 年 10 月 30 日。

结果：独立 CPU kernel/64–4096 实例提取测量入口；可选 CPU 准备分解，关闭不读额外时钟；固定场景双后端基线与二进制/源码身份。
验证：MSVC Debug/Release 全目标构建成功，所选 CPU/Graph/Core/Benchmark/双后端 PBR/Player 两配置各 10/10；Python Benchmark 15/15。Release/RTX 5060 基线 24 次、116445 帧，六组探针 PBR 截图一致，准备子区间求和正确；双后端固定帧预算光追参考 validation errors=0（仍有既有警告；报告 16 spp，测量外截图 17 spp）。
文档：[指标与接口](../docs/benchmark.md#场景准备分解与-cpu-kernel)、[基线与限制](../docs/performance/b4-foundation.md)、[命令](../manual/build.md#cpu-与基础优化基线)。原始证据 `out/b4/baseline`。
限制：CPU 校验消费计入 kernel，环境 case 是重新生成而非稳定帧；固定小场景、短测和串行 headless 不代表窗口 FPS 或其他设备收益。

### B4.2 减少重复计算与几何算法

状态：DONE，2026 年 10 月 30 日。

结果：对象值比较复用已验证层级与 ID 索引；实际 world/localBounds 比较复用 normal/Bounds，失败不推进历史；TRS 仅做线性消元校验，Bounds 改为逐轴极值角以保持八角浮点结果。
验证：Debug/Release 全目标构建成功，各 18/18 CPU/CLI + 10/10 双后端 Alias/索引/反射/PBR/Scene 回归；5000 组 shear/镜像 Bounds 与原参考一致，拒绝边界和直接编辑失效合约通过。五次 CPU 配对的十二项 checksum 相同，20 组静态/固定帧图像 hash 相同；Release 场景配对 24 次、119630 帧，validation errors=0，既有警告保留。
文档：[缓存契约](../docs/m4-scene.md#cpu-提取缓存)、[测量与限制](../docs/performance/b4-foundation.md#b42-重复工作与-bounds)。证据 `out/b4/cache`。
限制：任意对象改变仍整体验证/解析层级；快照字符串/表和实例 world 投影仍按帧生成。视锥保留原八角基线，未因本阶段引入新的平面剔除语义；小 PBR 没有明确整帧收益，时长预算光追不能当相同 spp/Pass 工作的配对比较。

### B4.3 复用成熟数学实现

状态：DONE，2026 年 10 月 30 日。

结果：固定 DirectXMath 3.21（jun2026 / `93e6399`），math.cpp 内部复用乘法、转置、四元数组合；公共类型、对齐、列向量和 Pack 保持。Player 安装包含 MIT 许可证。一般求逆仍保留带原 pivot 诊断的实现，不把库的 Inf 返回行为当异常替代。
验证：两配置全目标构建成功，各 18/18 CPU/CLI + 10/10 双后端 GPU 回归；5000 组双精度乘法误差参考、四元数顺序、shear/边界/缓存合约通过。六组固定 PBR/Shadow/光追画面 hash 相同；Release 五次 4096 乘法均值 0.080497→0.043204 ms，未推断完整帧同比加速。
文档：[数学契约](../docs/m4-scene.md#场景与变换)、[测量与限制](../docs/performance/b4-foundation.md#b43-数学库)。证据 `out/b4/math`。
限制：只采用已验证的三类运算；向量、TRS、投影与一般逆保留项目契约，未验证 AVX/其他 CPU/平台，也未为一般求逆宣称新增收益。

### B4.4 批量 SIMD 与环境预计算

状态：DONE，2026 年 10 月 30 日。a 预计算与 b 内核/SIMD 对照已独立验收并提交；原提交权限阻塞已解除，后续限制如下。

结果：固定 sRGB/方向/切线基、BRDF 行样本与跨调用 LUT 复用；普通 C++ 局部分量计算保持原始逐元素结果。可选 ISPC 1.28.2 固定包/exe 校验，默认关闭，SSE2/AVX2 分派仅用于卷积，未滤波层/BRDF 保持精确 C++，无全局 fast-math 或 Job System。Highway 作为替代候选 DEFERRED。
验证：NMake/MSVC Debug/Release 全目标构建，普通 C++ 与可选 SIMD 各配置均完成 19/19 CPU/CLI + 10/10 双后端 GPU 集合；SSE2 单目标、空/尾部/能量/并发/所有权和编译器/目标拒绝通过，Python 15/15，许可证实际安装。最终 C++ 与 SIMD 固定场景图像 hash 与基线相同，validation errors=0（既有警告保留）。Release 暖预滤波由 a 的 310.1239 降至普通 C++ 44.2981 ms，ISPC 24.8959 ms；后者相对公平 C++ 基线约 1.78 倍，非稳定帧收益。
文档：[环境契约](../docs/m4-forward-pbr.md#环境光)、[预计算与 SIMD 实测](../docs/performance/b4-foundation.md#b44a-环境预计算)、[构建](../manual/build.md#可选环境-simd)；证据 `out/b4/{precompute,simd}`。
限制：SIMD 非逐位替代，常规/8192 轴向极端输入界为 2e-6/2e-4；未验证其他 CPU、真实无 AVX2 硬件、8192² 或长期压力。Ninja 沙箱 ABI 探针未完成并已取消，不冒充通过。两配置已恢复默认 C++；GPU 分配与资产库仍属后续未完成项。

### B4.5 GPU 内存分配

状态：DEFERRED（b 用户暂停；a DONE）。恢复后按 a–c 边界独立验收和提交，不同时改两个后端的分配实现及 Graph Alias 算法。

a 状态：DONE，2026 年 10 月 30 日。范围/保留块字节与数量分离，统一限额约束 reserved；
普通与 Alias 共用账本，驱动 segment/heap 与进程内存独立导出，未知为 null，热路径不查询 OS。
验证：两配置 clean-first 全目标构建；Release CTest 66/66，Debug 65/66（Vulkan 光追窗口超时）后
该用例隔离连续 3/3；托管各 22/22、Python 15/15，两起始后端工作台各 23 项及各 30 次关闭四项计数全零。
双后端 PBR 参考 hash 不变、driver budget 实际可用，validation errors=0。契约见 [GPU 内存](../docs/gpu-memory.md)，
数据与未复现超时限制见 [验证](../docs/performance/b4-memory.md)，证据 `out/b4/memory-accounting`。
限制：本步尚未接入分配库，未进行其它 GPU/长期压力；首轮窗口超时不被复验隐去。

#### b 检查点与恢复顺序

状态：DEFERRED，未完成验收。实验开关默认 OFF；默认构建不下载/链接 D3D12MA，
不把试验路径作为其它阶段的前置或生产默认。

已保存：D3D12MA 3.1.0 / `0fa62ed3a0a69b73230a8ec1faa752d4061c8dc8` 固定依赖；
`dx12_memory.cpp/.hpp` 的具体适配层、16 MiB 固定池、整块准入、committed 回退、
资源/块分离计费和仅回收空闲池的 `Runtime::TrimMemory()`；上传、描述符和原生 Alias 路径保留。
普通资源拥有库 allocation，命令和完成点继续保活原资源；关闭时显式 Trim。

实际验证边界：开关隔离前，Release 的独立 `renderlab_gpu_memory_tests` 初次通过一次，
覆盖共享块/映射、小预算回退、拒绝不改计数、取消/提交保活与回收、超块大小资源。
这不是最终开关 ON 的整体验收。原 b 的 Release/Debug 全目标构建被用户中断，不能记为成功；
基线测量目标已构建，但尚未运行成对测量、完整 GPU/窗口/编辑器回归或许可证安装检查。
暂停收尾恢复 OFF 后的构建/检查另见本次检查点记录，不转记为 ON 通过。
检查点：OFF 模式的 Debug/Release 全目标构建成功，各 24/24（20 项 CPU/CLI + 双后端
Alias/RHI 共 4 项）通过；两棵日常构建树均已恢复 OFF，格式、UTF-8/LF 和 Git 差异检查通过。
证据 `out/b4/dx12ma/checkpoint-default-{debug,release}-{build,tests}.log`；
没有在暂停收尾中重跑完整窗口/托管验收或运行性能对照。

恢复时：

1. 阅读 [内存契约](../docs/gpu-memory.md)、`src/rhi/dx12/dx12_memory.cpp` 和
   `tests/gpu_memory_tests.cpp`；确认普通构建仍 OFF，再按 [试验命令](../manual/build.md#dx12-分配器试验入口) 使用独立构建目录开启 ON。
2. 先完成两配置构建和 `gpu.dx12.memory`、CPU/Graph、双后端 RHI/Alias。
   重点审查失败后空闲块保留/回收、整块硬预算、范围销毁先于块释放、tight alignment 关闭及 AS 地址对齐，
   不以初次单用例通过替代这些项。
3. 再跑索引/间接、多队列/并行、AS/Ray Query/反射、PBR/窗口 Resize 和工作台后端重建；
   首轮 a 的 Debug/Vulkan 光追窗口超时需串行复查并保留结果，不简单延长超时掩盖问题。
4. 用同一测量工具对照 `36f6275` 的 committed 基线与 ON：冷启动/动态创建释放、稳定帧、
   allocated/reserved、块数/峰值/空闲回收；固定帧图像与关闭四项计数必须核对。
   `out/b4/dx12ma/baseline-a-bin-36f6275` 是保存的旧 Player/Sandbox，
   `baseline-a-source-36f6275` / `a-measure-build` 是忽略的源快照与测量目标，不是权威源码。
   若 out 缺失，用 `git archive 36f6275` 重建，仅加入同一测量源码/目标并定义 `RENDERLAB_MEASURE_ONLY=1`，
   记录真实 exe/source hash；不要在主 checkout 来回切版本或回退他人的修改。
5. 完成数据、文档、安装检查后才将 b 标 DONE 并提交。是否默认启用由正确性和实测决定；
   无足够收益可以保留 opt-in/延期，不因依赖存在就强行启用。之后才开始 c。

- [ ] c：固定版本 VMA 并接入 Vulkan 普通资源，处理映射、coherent 要求、device address/AS、分配对齐与销毁顺序；保留 Alias 原生路径的合法性与同步。
- [ ] 两后端 Debug/Validation、Release、Alias/多队列/光追及编辑器重建回归；对比加载、动态分配、稳定帧、底层块数/峰值/空闲回收。关闭后存活分配与最终保留块分别检查，不能将缓存容量隐藏为零。
- [ ] 首轮不实现 defragmentation、资源搬迁或自动驻留系统，不宣称减少 Shader 工作量或纹理本体大小。

### B4.6 资产处理库与整体验收

状态：NOT_STARTED。

- [ ] 评估 meshoptimizer 的导入后 cache/fetch 优化，保持顶点属性、三角形绕序、子资源身份和缓存版本；采用时覆盖光栅/光追及退化网格。
- [ ] 对照 cgltf 与当前解析、DirectXTex 与当前纹理契约，给出采用边界；完整 importer 迁移、mip/BC 的 RHI 扩展仅在具体需求和验证支持时实施，否则明确 DEFERRED。
- [ ] 汇总实际采用/未采用库、基线对照和限制；更新 docs/manual/总体设计，完成相关原生与托管回归。所有已采用路径验证完成才标记 B4 DONE；延期能力不算已实现。

## M7 C# 编辑器与完整项目工作流

本轮状态：DEFERRED，尚未指定恢复哪个子阶段；不依赖默认关闭的 B4.5b 实验完成。
以下实现证据保留；M7.2/M7.2f 中的 IN_PROGRESS 表示未关闭的既有验收，不代表当前正在实施。

按 2026 年 10 月 30 日用户调整，先做给定固定场景下的 Dock 渲染工作台，暂不修改资源、材质或场景数据。后续再进入材质编辑与完整项目工作流。运行时规则继续由 C++ 服务维护。

### M7.1 桥接与视口试验

状态：M7.1a–g DONE（2026 年 10 月 27 日）。结果：Avalonia/MVVM/DI、代际 C ABI/UTF-8、子 HWND 与 MTA 渲染 owner、输入/关闭、帧诊断、按需刷新/Resize 合并及 0–240 FPS 调度。双后端自动自检、托管两配置和原生输入回归通过，关闭账本/验证错误为 0；运行证据 `out/m7/{mvvm-final,thread,scheduling,uncapped}`。接口与测量见 [宿主](../docs/editor-host.md)、[调度实测](../docs/performance/editor-scheduling.md)，构建见 [手册](../manual/build.md#avalonia-嵌入原型)。跨屏 96 DPI 和长期压力证据见 M7.2f；真实持续输入/人工画质及混合 DPI 仍需复验，已有自动 Present 不替代这些项目。

### M7.2 固定场景渲染工作台

状态：IN_PROGRESS；2026 年 10 月 30 日用户授权实现至 M7.2f。设计与契约见 [工作台](../docs/editor-workbench.md)，取舍与参考见 [设计复查](design-review.md#固定场景渲染工作台设计复查)。每个子阶段实施并验证后分别提交，硬件/人工未验证项明确保留。

#### M7.2a–e 已完成摘要

状态：DONE（2026 年 10 月 30 日）。各子阶段分别提交；接口见 [工作台](../docs/editor-workbench.md)、[宿主/ABI](../docs/editor-host.md)，操作见 [手册](../manual/build.md#avalonia-嵌入原型)。

| 子阶段 / 提交 | 结果 | 实际验证与证据 |
| --- | --- | --- |
| a–b / `779941e`、`e594733` | 默认 Scene/Settings、菜单诊断面板、布局/浮动、Serilog/原生日志；强类型运行配置、能力/版本确认、暂停/单帧、预设及跨宿主保留，源资产只读 | 托管两配置各 11/11；原生 Release 所选 11/11、Debug 4/4；双配置×双后端自检各 20 项、各 8 次正常及启动中关闭。`out/m72b/restored-{release,debug}-{dx12,vulkan}`、`tests` |
| c / `ced1c2e` | API/Validation 异步退休与首帧确认、代际隔离、配置/相机保留；一次回滚、Failed/Retry、取消过期事务 | 托管两配置各 14/14；Release/DX12、Debug/Vulkan 各 21 项和 10 轮 API 双向切换，暂停/最小化交叉，各 28 次关闭。`out/m72c/final-{Release-dx12,Debug-vulkan}`、`tests` |
| d / `1f307c1` | 实际提交 Plan 值快照；Pass×Resource、版本/依赖/队列/屏障/Alias/剔除、生命周期、搜索/缩放、Freeze/Live/导出 | 托管各 16/16、原生 Input/Graph 各 2/2；已知小图、容量/钉住/短缓冲/身份与非法引用通过；两起始后端各 22 项、各 29 次关闭。`out/m72d/{release-dx12,debug-vulkan,tests}` |
| e / `c639577` | 实际命令 Draw/Indirect/批次/实例/Dispatch/射线/AS/Copy；完成点确认的 CPU/GPU/内存、显式可见数读回、有界曲线/历史、同帧 Graph/导出 | 托管各 19/19、原生 Input/Graph/双后端 Indexed Scene 各 4/4；两起始后端各 23 项、各 30 次关闭；四档同尺寸观察短测每档 8 秒无丢样。`out/m72e/{accepted-Release-dx12,accepted-Debug-vulkan,tests,cost-*}` |

上述构建两配置均零警告；实机 RTX 5060/96 DPI，所有报告的关闭账本/validation errors/worker_failed 为 0，并核对 23 份源 Scene/Material/Project hash 不变。过程通过 Git 追溯；不同子阶段的用例数不相加作为覆盖数量。

保留限制：目标/回滚失败以可控状态机测试覆盖，未注入真实设备丢失；图快照单份 4 MiB、矩阵单视图 128×256，不复制 RT 像素。GPU 超过 32 Pass 计时预算仍可渲染；默认间接可见数未知。短测不代表固定性能收益或显示延迟，成本解释见 [测量](../docs/performance/editor-workbench.md)。人工/跨屏/长期及日志故障证据见 f。

#### M7.2f 固定场景集成验收

状态：IN_PROGRESS（2026 年 10 月 30 日实现及自动验收完成；下列人工/硬件复验未关闭，不提前将 M7.2 标为 DONE）。

结果：新增隔离布局/预设和墙钟长测模式，按预算流式记录、轮换三管线/诊断/布局，移动实际屏幕并校验原生像素。v10 原生日志文件写失败保留镜像、托管文件错误独立显示，修复取消 API 事务后 Dock 新宿主的实际后端标识同步。

验证：最终 Debug/Release 日常构建均零警告、托管各 22/22；原生 Core 两配置通过。Release/DX12、Debug/Vulkan 最终自检各 23 项，含配置/API、Dock 浮动/恢复、同帧 Graph/Profiler、末尾 drain；各 30 次正常 Session 及初始化中关闭账本/验证错误/worker_failed 为 0。文件实际写失败、滚动/消息洪峰有独立用例。Release 双后端实际运行 1800.87/1800.98 秒，观察到 53776/53779 帧，无丢样；各 4 次关闭全为 0，23 份源 hash 不变，所有历史/内存预算检查通过。两块实屏均 100%/96 DPI，根窗口跨屏后的像素尺寸匹配。证据 `out/m72f/{final-release-dx12,final-debug-vulkan,soak-dx12,soak-vulkan,tests}`；方法、内存峰值和版本边界见 [实测](../docs/performance/editor-workbench.md)，命令见 [手册](../manual/build.md#avalonia-嵌入原型)。

待验收：可见桌面已观察默认固定场景、Graph/Profiler，系统点击菜单/诊断页可用；持续按键、右键拖动/捕获释放、完整浮动窗口的系统输入与用户画质认可，以及 150%/混合 DPI 仍未验证。合成输入、自动 Present 与两个 96 DPI 屏幕不替代这些项。真实设备丢失、其他 GPU、资源/场景编辑不属于本轮验收覆盖。

#### M7.2 工作台 UI/UX 修订

状态：DONE（2026 年 10 月 30 日，用户追加授权并确认按当前版本收尾）。结果：中性灰紧凑主题、双列属性 Inspector、精确曝光输入、顶部图标工具栏、固定预设操作、Profiler 指标/曲线/可滚动 Pass 表、Graph 工具栏/访问图例/可调详情栏及 Live 选择保留、分列/分级着色日志与完整事件详情。默认仍只有 Scene/Settings；已有保存布局继续恢复。

验证：最终 Debug/Release 构建零警告、托管各 22/22。Release/DX12 窗口自检与末轮排版后的 Debug/Vulkan 自检各 23 项、各 30 次正常 Session 及启动中关闭账本/验证错误/worker_failed 为 0；修订焦点自检以实际展开后的控件接收焦点，暂停命令检查图标与 tooltip。可见窗口检查了默认场景、分组/滑条/关闭按钮，以及 Graph 与 Profiler 的真实渲染；用户停止 computer-use 后未继续界面操作。证据 `out/ui-workbench/{verified-release-dx12,final-debug-vulkan,tests}`。本轮未重跑 30 分钟长测或混合 DPI，M7.2f 的既有限制继续保留。设计见 [工作台](../docs/editor-workbench.md#工作台视觉与布局)，操作见 [手册](../manual/build.md#avalonia-嵌入原型)。

### M7.3 材质编辑与事务

状态：DEFERRED（本轮范围外，原 M7.2）。

- [ ] 按 [分层设计](architecture.md#总体分层) 从实际材质用例抽取原生应用服务及桥接；核心保持可独立使用，编辑专用服务不强加给 Player。
- [ ] Schema 自动 Inspector、未保存材质预览、参数验证。
- [ ] Begin/Update/Commit/Cancel 编辑事务，连续拖动形成一条 Undo。
- [ ] UI 快照和命令队列不直接暴露 GPU 对象，编译事件显示错误位置。

### M7.4 项目与资源操作

状态：DEFERRED（本轮范围外，原 M7.3）。

- [ ] 项目会话与资源操作由原生应用服务维护权威规则，C# 负责界面和状态投影；按实际用例扩展桥接。
- [ ] 创建/打开/关闭项目、资源树、搜索、导入进度。
- [ ] Move/Rename/Copy/Delete 调用统一资源服务，处理引用与冲突。
- [ ] Library 重建、损坏缓存恢复、编辑资源与外部变更冲突提示。

### M7.5 场景编辑

状态：DEFERRED（本轮范围外，原 M7.4）。

- [ ] Hierarchy、选择、Transform、拾取、Gizmo、组件属性与保存。
- [ ] Undo、dirty 状态、关闭未保存文档和重开场景。
- [ ] GPU Scene 随编辑正确更新，历史效果在必要时失效。

### M7.6 运行与构建

状态：DEFERRED（本轮范围外，原 M7.5）。

- [ ] 独立 Player 和内容处理，按配置收集资源与必需 Shader 变体。
- [ ] 从导出目录独立运行，不依赖原项目 Library 或开发机器路径。
- [ ] 原生崩溃保留诊断；首版不开发进程隔离和 IPC 恢复系统。

M7.2 出口：给定固定场景下，两面板默认布局与菜单按需打开的 Graph/Profiler/Log、Serilog 日志、运行配置、双后端切换完成上述集成验收。M7 整体出口仍为创建项目、导入模型、从 Shader 创建材质、编辑场景、保存重开、导出运行全流程通过；本轮不提前标记 M7 DONE。

## M8 专题深化与作品交付

状态：IN_PROGRESS。基础路径追踪、编辑器接入和显示降噪曾完成；用户反馈高样本仍有严重
噪点与白点，重新打开以改进采样和收敛，其余候选未实施。不得把低样本显示滤波的改善当作
积分器收敛已解决。

- [x] 建立约 19948 spp 未滤波基线；受控拆分表明间接路径上的方向光贡献是主要方差来源。
- [ ] 改进采样，保留可对照的原始结果；验证能量、收敛、图像偏差与双后端。按材质调整 BSDF 混合比例候选已撤回，原因见 [对照记录](../docs/performance/m8-path-denoise.md#bsdf-采样比例候选已撤回)。
- [ ] 完整验证快速运动、遮挡及球体高光序列和真实窗口等待时间；研究分离漫反射/镜面信号和间接光采样后再关闭阶段。

多种子运动基线（2026 年 11 月 10 日）：增加可复现采样种子并在种子变化时重置
渐进和时域历史；默认种子保持既有流。RTX 5060 上 Debug/Release 的 DX12/Vulkan
`gpu.*.reflections` 均通过，覆盖种子变化、复现和历史重置。Release 三条轨迹各三个
候选种子对照另一种子 4096 spp 参考，时域全序列 MSE 略低而停帧 MSE 略高；参考、
8 位度量和场景限制见 [评估](../docs/performance/m8-denoiser-evaluation.md#多种子运动基线)。

三种子线性 HDR 运动参考（2026 年 11 月 10 日）：新增可选显示分支 HDR 读回，
三种子各 4096 spp 在线性空间平均并输出 PFM；RTX 5060 Release DX12/Vulkan 的
`gpu.*.reflections` 各通过 1/1，九组全序列及停帧线性 MSE 时域均略低于空间结果，
多数差距很小。独立脚本复算一组指标并核对参考均值；Debug、动态物体与主观画质未
验证，方法、数据和有限参考限制见 [评估](../docs/performance/m8-denoiser-evaluation.md#三种子线性-hdr-参考)。

路径诊断与面光源阴影合并复验（2026 年 11 月 12 日）：RTX 5060、Release 下
DX12/Vulkan 的路径场景、面光源渲染、光栅面光源和阴影滤波 GPU 专项共 8/8 通过；
构建和测试入口为 `out/build/area-light-release`。本次未重跑 Debug、编辑器窗口或
人工画质验收，原有设备和动态画质限制保留。

移动几何历史回归（2026 年 11 月 12 日）：RTX 5060、Release 下 DX12/Vulkan 的
光追场景回归通过；四帧可见球体移动均重置全局渐进与时域历史，时域开关的冷启动
HDR 相同，停下后重新累积；两后端首末画面各有 207 像素超过指定变化阈值。首次选择
的球体可见变化不足，已改用前排球体；该结果不构成遮挡真值、动态区域复用或主观
画质验收，详见 [评估](../docs/performance/m8-denoiser-evaluation.md#移动物体历史失效)。

移动几何历史保留候选（2026 年 11 月 12 日）：仅用几何匹配保留显示历史的候选在
Release/DX12 单轨迹、单种子对照中全图改善极小，参考变化通道误差增加，已撤回；
回滚后 Release/DX12 场景回归通过，八张移动帧截图与候选前逐字节一致；未验证候选
的 Vulkan、其他轨迹或性能，方法和证据见
[评估](../docs/performance/m8-denoiser-evaluation.md#物体运动时保留历史候选已撤回)。

连续采样的移动历史候选（2026 年 11 月 12 日）：试验中令空间基线与候选共同推进
相同的逐帧采样序列，避免反复使用相同随机起点；Release/DX12 单轨迹对照整体收益不足 1%，变化区域
误差升高，再次撤回。恢复基线并重建；候选未做 Vulkan、多种子或性能验证，方法见
[评估](../docs/performance/m8-denoiser-evaluation.md#物体运动时保留历史候选已撤回)。

两点漫反射亮点限幅（2026 年 11 月 10 日）：定位到球体亮点因只有两个匹配样本而
绕过滤波，对明显超限的漫反射增加保守限幅并保留两点镜面；RTX 5060 Release 的
DX12/Vulkan 场景专项通过，固定 HDR 热点及镜面检查通过，三轨迹三种子线性 HDR
对照整体改善但部分受影响通道变差；固定静止 504/8184 spp 截图与旧版一致。
Release 编辑器双后端三秒 Gallery 短测正常关闭且零验证错误/剩余分配/worker_failed，
见 `D:/Personal/RenderLab/out/hdr-guarded-editor-{dx12,vulkan}`。叠加 LTC 光栅面光源后，
Release 的 DX12/Vulkan 光栅面光源、路径面光源和路径场景专项均通过，编辑器双后端
Gallery 三秒短测零验证错误/剩余分配/worker_failed；证据 `D:/Personal/RenderLab/out/hdr-ltc-*`。
Debug、真实交互及更多设备未验证，局部偏差与成本见
[评估](../docs/performance/m8-denoiser-evaluation.md#两点漫反射亮点限幅)。

合并复验（2026 年 11 月 12 日）：面光源基线与两点限幅合并后，RTX 5060、Release
下 DX12/Vulkan 的路径追踪、光栅面光源及路径面光源 GPU 专项共 6/6 通过；构建树与
结果为 `out/build/m5-release`。本次未重跑 Debug、编辑器窗口或人工画质验收，既有
限制继续保留。

分量时域差值候选（2026 年 11 月 10 日）在 Release/DX12 首项运动端点测试退化并已
撤回；重建后 Release/DX12 专项通过，312 张序列图片与候选前逐字节一致；未运行
Vulkan 或多种子候选画质测试。方法、结果和后续方向见
[评估](../docs/performance/m8-denoiser-evaluation.md#分量时域修正候选已撤回)。

空间滤波分量诊断（2026 年 11 月 10 日）：按需输出漫反射/镜面与滤波总量，验证与
直接分量重组；RTX 5060、隔离 Release 的 DX12/Vulkan 场景专项通过，诊断开关的首帧
显示图相同；日志 `D:/Personal/RenderLab/out/pc{2,3}`。只覆盖当前场景，未做独立 GPU
合成边界或性能测试；后续已用于分量时域候选并通过组合后的 Debug/Release 回归，见
[契约](../docs/path-tracing.md)。

分量时域预览（2026 年 11 月 10 日）：分别累积空间滤波后的间接漫反射与镜面，
镜面使用保守视差置信度；RTX 5060、隔离 Release 的 DX12/Vulkan 场景专项通过，
独立历史读回覆盖长度和有效数值，三轨迹各三种子对照及短时成本见
[评估](../docs/performance/m8-denoiser-evaluation.md#分量空间结果的独立时域预览)。
Release 托管编辑器配隔离 Release Bridge，双后端 Gallery 3 秒短测正常关闭，零验证
错误/剩余分配/worker_failed，`D:/Personal/RenderLab/out/pc-editor-{dx12,vulkan}`；
叠加矩形面光源接线后，隔离 Debug/Release 的 DX12/Vulkan 场景专项和 Release 面光源
HDR 专项均通过；Release 托管编辑器与隔离 Bridge 双后端 Cornell Box 三秒短测，零
验证错误/剩余分配/worker_failed（`D:/Personal/RenderLab/out/pc-{debug,area-combined,area}`、
`D:/Personal/RenderLab/out/pc-combined-editor-{dx12,vulkan}`）。尚未做完整 smoke、
动态物体、用户交互画质或多种子 HDR 参考验收。

首个次级距离与镜面视差引导（2026 年 11 月 10 日）：按主表面匹配和采样分布汇总
首条次级距离，低粗糙度时以近似视差保守调整混合历史置信度；不改变原始累积，也不
等同完整镜面重投影或 NRD 输入。RTX 5060 Debug/Release 双后端 GPU 回归各 4/4，
Debug Vulkan 编辑器完整 smoke 与双后端 Path Tracing 窗口短测通过；DX12 完整 smoke
两次因 Avalonia `UnsupportedType (Decimal)` 失败，后续修复并重新通过，见当前状态。固定轨迹的指标
变化很小，不能宣称明显画质改善；方法、成本和失败堆栈入口见
[降噪验证](../docs/performance/m8-path-denoise.md#首个次级命中引导与镜面置信度)。

主散射间接分量（2026 年 11 月 10 日）：相同路径按主散射的 BRDF 两项逐通道分配
间接贡献，独立累积漫反射，以总量减直接和漫反射得到镜面；各分量分别空间限幅，
保持原始总历史与现有开关。RTX 5060 Debug/Release 双后端 GPU 数值及场景回归
各 4/4、Debug 双后端编辑器 smoke 通过；半球积分覆盖金属/非金属、两粗糙度与多个视角，
场景 HDR 读回检查非负与切换一致。固定场景画质改善有限并仍有偏暗，额外成本与
镜面半强度候选退化见 [降噪验证](../docs/performance/m8-path-denoise.md)。尚无每分量
时域、次级 hit-distance、NRD 接入或跨多种子验收，不将此项当作降噪终点。

降噪候选评估（2026 年 11 月 10 日）：额外间接光宽尺度在高样本静止图改善，
但低样本与运动球体区域 MSE 退化，已撤回并确认回滚图与原结果一致。NRD 只读
评估了输入、资源与许可入口，尚未接入、构建或运行；见
[候选评估](../docs/performance/m8-denoiser-evaluation.md)。

主表面直接光分离（2026 年 11 月 10 日）：直接贡献单独累积，显示滤波只处理剩余
间接分量并加回直接量；原始总累积与开关不受影响，亮度统计仍为总信号。RTX 5060
Debug/Release 双后端 GPU 场景及合成测试通过，Debug 编辑器双后端 smoke 通过。
固定场景与运动轨迹指标、偏差和成本见 [降噪验证](../docs/performance/m8-path-denoise.md)。
间接漫反射/镜面尚未分离，多尺度 SVGF、NRD 对照和遮挡的真实窗口验收仍未完成。

路径追踪运动预览与序列复核（2026 年 11 月 10 日）：独立显示历史按主表面与材质重投影，
按屏幕位移降低权重、拒绝低支持度历史并加快停止后的交接，保留原始累积和开关。
RTX 5060 的 Debug/Release 双后端 GPU 场景回归及 Debug 双后端编辑器 smoke 通过；
慢速、快速和横移轨迹逐帧对照在固定场景有小幅改善，停止后仍有少量误差增加。
图像、成本与限制见 [降噪验证](../docs/performance/m8-path-denoise.md)。当前未分离
镜面信号，未确认遮挡真值、真实窗口与用户主观画质，不能认为球体噪声和拖影问题已解决。

编辑器缺失 Shader 修复（2026 年 11 月 10 日）：托管构建检查原生构建树是否包含当前
全部内置 Shader，缺失时提示重建 Bridge；检查不判断现有文件或 DLL 内容是否过旧。实测
旧构建树正确报错，重建 Debug Bridge 和托管程序后 RTX 5060 上 DX12/Vulkan 编辑器
自检均通过（`out/m8-debug-shader-fix`）；默认 Release 构建树和托管构建已更新。

批量采样与显示滤波修订：每帧最多 8 条独立路径、按真实样本数合并 HDR 历史，
显示滤波按亮度统计和样本数渐弱；不改变积分器分布，未声称消除原始高方差。RTX 5060
Debug/Release 双后端 GPU 回归各 4/4、Release 编辑器双后端 smoke 通过；
新版独立包解压后双后端 validation 启动通过（`out/RenderLab-PathTracing-batch.zip`）；对照与短测见
[降噪验证](../docs/performance/m8-path-denoise.md)。

结果：独立 PathTracing Graph，内置不透明 Lit/Unlit、四段路径、金属粗糙度漫反射与
visible-GGX、方向光/环境/发光及未滤波 HDR 累积；ABI v11 的编辑器支持管线选择、能力
校验和持续累积。默认引导空间滤波仅处理显示、保留原始历史，可关闭，并随统计不确定度和样本数渐弱。
滤波有偏，会软化细节/真实高光。接口与操作见 [路径追踪](../docs/path-tracing.md)、
[编辑器宿主](../docs/editor-host.md) 和 [手册](../manual/build.md)。两套场景、运行包、录像、
RenderDoc Capture 和技术记录见 [初版验证](../docs/performance/m8-path-tracing.md)；新的包为
`out/RenderLab-PathTracing-demo.zip`，旧录像与 Capture 对应未滤波初版。

验证：MSVC Debug/Release 全目标构建，最终初始化修正后重建 Sandbox/Player/Bridge；RTX 5060 上两配置的 DX12/Vulkan Graph、BSDF/AS 与
场景回归各 5/5，验证滤波开关不重置或污染原始历史。两配置托管测试各 22/22、双后端
工作台自检各 23 项、各 30 次关闭账本和 validation errors/worker_failed 均为零。
旧版本 Release 双后端高样本开/关图 hash 各自一致（当前滤波策略不再保证 2048 spp 精确旁路）；两个固定场景的低样本对照、异常亮点指标、
内存、成本与局限见 [降噪验证](../docs/performance/m8-path-denoise.md)，记录在
`out/m8-denoise`、`out/m8-denoise-editor{,-debug}`；最终初始化修正后的 Release 双后端工作台
自检另见 `out/m8-denoise-final-editor`。初版 CPU 独立 BSDF 积分、双场景多尺寸、
窗口、独立解压包与 Capture 的结果见初版验证；旧版更新包已解压后双后端启动验证；本轮独立包另见上述 batch 包。

限制：只在本机 RTX 5060 实测，未在第二台机器运行；不支持透明、Masked、动态几何或通用
发光体重要性采样。四段上限、固定偏移、单 mip、有限采样仍有误差与噪声；引导空间滤波有偏，
可能模糊高光，抖动引导在边缘可能闪烁。未验证其他 GPU、4K、长期压力、Vulkan Capture、
用户主观画质或 M7.2f 的真实输入/混合 DPI。演示未托管公共站点；`out` 交付物不纳入 Git，
需另行保存。
