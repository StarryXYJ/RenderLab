# RenderLab 总体设计

设计日期：2026 年 10 月 23 日。架构已按设计复查收紧状态所有权、资源生命周期、材质布局与扩展边界，后续通过可运行的里程碑验证接口。

本文件维护架构和数据契约。[阶段计划](phaseplan.md) 单独维护实施任务和阶段状态；[设计复查](design-review.md) 记录参考依据、问题与修订结论。

RenderLab 是面向引擎岗和渲染岗求职的渲染引擎项目。核心采用 C++20，支持 DX12 和 Vulkan，统一 Shader 工具链、Shader 驱动材质、声明式 Render Graph，以及可组合的光栅化和光追渲染。GPU Driven 是可选的场景处理与提交方式，可以与不同渲染算法组合。

开发先完成原生渲染运行时和调试工具，再建设 C# 编辑器与完整项目工作流。Project、资源身份和模块边界提前预留；项目面板、文件管理、自动 Inspector 等界面后期实现。

路径追踪的运动预览使用独立的有偏显示历史，主射线几何和材质引导时域复用；
未滤波渐进 HDR 总量、主射线直接贡献及间接漫反射贡献分别累积；间接镜面由差值
计算，显示滤波独立处理两个间接分量并分别保存时域历史后加回直接贡献。每帧首个
次级命中引导用于保守调整镜面时域置信度；可选逐样本压缩实验使用独立采样变体和压缩域累积，切换时重置不兼容的累积和显示历史；原链路仍独立保留。历史及其活动视图槽的实例变换只在成功提交后发布。契约与局限见
[路径追踪](../docs/path-tracing.md)。可选主射线身份诊断通过独立 Ray Query 与读回提供首样本可见性依据，不参与路径积分或时域重建。

光栅直接照明使用独立的场景面光源参数契约，与路径追踪共用提取结果及两灯上限；内置 Forward、Deferred 和 Indexed Forward 使用同一组 LTC 拟合数据。灯面、阴影和混合反射各自独立实现；普通光栅使用逐灯中心阴影图与 PCSS 式滤波，混合管线对不透明主表面另用逐灯 Ray Query 可见性。当前能力及限制见 [面光源](../docs/area-lights.md)。

## 目标与范围

核心成果包括双后端一致的资源和命令语义、可检查的 Render Graph 编译结果、可靠的 Shader 与材质热重载，以及有画面和测量数据支撑的渲染专题。

| 领域 | 设计目标 | 实施原则 |
| --- | --- | --- |
| 运行时 | C++20 和现代显式图形 API | 固定现代工具链，明确对象所有权和线程边界 |
| 后端 | DX12 和 Vulkan | 每个关键功能先打通一个后端，再及时验证另一个 |
| Shader | 一份 HLSL，生成 DXIL 和 SPIR-V | 编译目标和功能要求由能力检测决定 |
| 材质 | 从 Shader 元数据生成 Template | 用户直接从 Shader 创建 Material |
| Render Graph | 声明访问，自动生成依赖、同步和执行计划 | 正确性优先，再实现并行录制和多队列 |
| 渲染算法 | 光栅、混合光追、后续完整光追实验 | 共享场景和材质数据，保留各自专用管线 |
| GPU Driven | GPU 剔除和间接绘制 | 保留 CPU 提交路径作为基线和对照 |
| 编辑器 | C#、Avalonia 与 Dock.Avalonia | 原生运行时独立于 UI 框架，先交付固定场景渲染工作台 |
| 项目 | Shader、Material、Scene、Model 等资源的边界 | 先定义身份和目录约定，后实现完整操作界面 |

首期范围以渲染为中心。物理、网络、通用脚本、完整 Prefab 系统、节点式 Shader 编辑器后置；项目 C++ 重载按阶段计划增量实现。早期内部接口允许调整，不建立历史 API 或旧资源格式兼容层；仍保留格式版本和清晰诊断。

### 控制复杂度

同一事实只保留一个权威所有者。新增模块先提供具体数据结构和少量函数，出现真实扩展需求后再抽象接口。目录分层不意味着每层都必须有 Manager、Factory、Registry、插件协议和独立 DLL。

- 后端选择只发生在 Device 创建时；编辑器运行中切换 API 通过退休并重建设备/视口完成，不改变活动 Device 的后端。上层不重复检查 DX12/Vulkan。功能能力通过明确的 FeatureRequirements 验证，首版默认关闭高级功能，显式开启但不支持时直接诊断；回落路径只在单一策略入口选择。
- 首期一个 Device、一个项目、一个主视口和一条 Graphics Queue。多视图历史数据仍按 ViewID 命名，避免未来改成全局单例。
- Render Graph 是图内同步计划的唯一生成者；RHI 执行计划并验证，不另做隐式自动状态切换。
- Schema 是材质属性的权威描述，Template 是 ShaderPackage 的只读视图，GPU 数据是可重建投影。
- 内置 Feature 使用薄基类并按显式依赖组合；内置和项目可逐个注册同一标准顺序的阶段并汇总内置阶段的准备需求，自定义阶段仍显式插入并声明需求；项目原生扩展采用项目作用域模块，不引入全局插件市场。场景 Renderer 从可选项目运行描述加载模块，项目 C++ 构图可选择空基底或四条内置管线，图和在途命令持有模块；项目构图获得只读场景快照、项目路径及 Shader 目标，节点状态按会话、管线和实例缓存；项目纹理与 Buffer 历史按会话、管线、视图、节点和资源隔离，成功提交后发布，语义失效由项目通过 revision 指定；Editor/Player 管线选择状态见阶段计划，接口与寿命边界见 [项目模块](../docs/project-modules.md)。
- 项目构图可通过借用的场景光追输入视图访问宿主已准备的 TLAS 和表面资源，依旧由图声明访问并由宿主管理寿命；项目可声明按需准备场景 TLAS、表面及材质图集，视图自身不请求资源，也不改变既有管线能力要求。可用条件见 [项目模块](../docs/project-modules.md)。 项目可独立请求反射阶段输入，不要求准备或执行光追阴影；反射需要 Deferred 输入及相应设备能力。 空基底项目也可只请求 GBuffer 绘制输入而不准备 Deferred 照明 DrawPacket；共享场景和其他帧准备尚未完全拆分。 内置基底及项目声明共用帧准备解析，解析结果不隐式执行渲染阶段。
- 项目管线可声明需要持续提交帧，Editor 对该管线保持活动调度；累积策略、历史失效与资源由项目管线负责，普通项目管线仍按需绘制。
- 不提前实现执行计划缓存、通用属性表达式语言、跨进程编辑协议、通用资源流送或通用 Job System。

## 总体分层

```mermaid
flowchart TD
    Editor["C# Editor：项目界面和面板"] --> Bridge["Editor Bridge：C ABI"]
    Bridge --> Services["C++ 应用服务：编辑与运行会话"]
    Services --> Assets["Project 和 Asset Services"]
    Services --> Scene["Scene Document"]
    Host["C++ Sandbox 和 Player"] --> Assets
    Host --> Scene
    Scene --> Extract["Render Scene Extraction"]
    Extract --> GPUScene["GPU Scene"]
    Extract --> Renderer["Renderer 和 Render Features"]
    GPUScene --> Renderer
    Assets --> Shader["Shader 和 Material"]
    Shader --> Renderer
    Renderer --> Graph["Render Graph"]
    Graph --> RHI["RHI"]
    Shader --> RHI
    RHI --> DX12["DX12"]
    RHI --> Vulkan["Vulkan"]
```

RHI 定义 GPU 对象与命令语义。Render Graph 编译一帧工作的资源访问和调度。Renderer 决定采用哪些渲染算法。Shader 和 Material 提供 GPU 程序、参数接口与数据。Scene 向渲染系统提取快照，不直接录制 GPU 命令。

C++ 引擎核心提供场景、资源、材质、渲染与底层能力；原生应用服务组织项目会话、视口、编辑事务和保存等用例，调用核心而不依赖 Avalonia。运行时服务可供 Player、Sandbox 与编辑器复用，Undo 和未保存文档等编辑专用服务不成为 Player 的强制依赖。C# 负责窗口、交互和界面投影，按用例通过桥接调用原生服务；运行时不反向依赖编辑器。服务边界随实际工作项逐步抽取，不为分层一次性迁移全部模块或建立全局注册/插件框架。现有桥接主要提供视口会话，完整项目、材质与场景编辑服务尚未实现。

依赖保持单向：RHI 不依赖 Render Graph，Render Graph 不依赖具体 Renderer，运行时不依赖 C# 编辑器。调试数据通过快照和事件向上暴露。

## C++ 与 C# 的职责

| C++ 核心与服务 | C# 编辑器 |
| --- | --- |
| RHI、同步、GPU 资源生命周期 | 窗口布局、Docking、菜单和快捷键 |
| Render Graph、渲染算法、GPU Scene | 场景层级、资源浏览和文件操作界面 |
| Shader 编译、反射、材质运行时 | 根据属性 Schema 构建 Inspector |
| 资源导入、Asset Database、序列化 | 导入进度、日志、错误和依赖展示 |
| 场景数据、编辑服务、视口渲染和拾取 | 用户操作、选择状态和 ViewModel |
| 可独立运行的 Player 和命令行工具 | 编辑命令编排与 Undo 的界面交互 |

项目文件操作的入口在 C#，资源索引、引用更新和导入规则由 C++ 服务统一处理。当前新建项目和空场景由 C# 按项目与资源元数据契约创建文件和 UUID，随后由原生资产数据库扫描；完整文件编辑服务尚未抽取。例如移动一个模型时，UI 发起 MoveAsset 命令，由服务处理源文件和元数据，再发布数据库更新事件。这样命令行工具和编辑器使用同一套资源规则。

场景文档和未保存资源由原生编辑服务维护权威状态。C# ViewModel 是界面投影，避免出现两套独立的材质或场景事实源。编辑事务支持连续预览和一次性 Undo 提交。

编辑器阶段先使用进程内原生库与 P/Invoke，桥接接口采用不透明 Handle、固定宽度字段、UTF-8 和明确的缓冲区所有权。STL 容器、C++ 异常和内部对象指针不跨边界。按编辑操作批量交互，不把 RHI 逐个包装成 C# 对象。桥接双方随同一版本发布，不建设跨版本插件 ABI。

Windows 编辑器使用 Avalonia 管理整个窗口和普通面板，NativeControlHost 托管由 C++ 创建的渲染子 HWND；C++ 使用该窗口创建 Surface，复用 SceneRenderer 与双后端 Swapchain。[提前集成原型](../docs/editor-host.md) 已验证双后端 Present，采用代际 Handle、UTF-8 和显式关闭协议。UI STA 拥有 HWND/输入，专用 MTA 渲染线程创建、使用并销毁 Device/Runtime/SceneRenderer/Swapchain；最新值邮箱传递配置与输入，完成帧快照用有界队列发布，RHI 线程所有权检查保留。关闭先停止线程、释放 GPU/展示，再在 UI 销毁 HWND；等待期间处理 Win32 同步消息以防 DXGI 死锁。目标帧率调度支持 0 表示无 CPU 限速且关闭强制 VSync；RHI Swapchain 创建参数显式选择展示同步，默认保持 VSync。Resize 合并与静态按需重绘的契约和实际验收见宿主说明及阶段计划。跨屏 DPI、Docking、浮动窗口重挂接和真实交互仍需完整编辑器阶段验证。

托管宿主按官方 Avalonia MVVM 模板组织 App、Views 与 ViewModels；XAML 使用编译绑定，CommunityToolkit.Mvvm 生成属性通知和命令，App 通过 Microsoft.Extensions.DependencyInjection 装配具体依赖。ViewModel 保存 UI 状态和服务投影，不调用 P/Invoke 或持有 HWND；NativeViewportService 管理原生 Session、已接受的视口配置与错误，NativeControlHost 适配窗口生命周期和 Timer。项目参数的个人值按项目保存，可选当前场景覆盖并继承未覆盖字段，范围切换成功提交后才持久化；项目和项目内场景切换以应用级窗口和项目级 DI scope 划分生命周期；项目 scope 的视口由现有原生 owner 协议退休后再释放，失败可重开旧项目或场景。项目 C++ 重载由 Editor 监听项目声明的源码目录并合并保存事件，执行项目声明的构建命令到独立候选目录，再退休会话、替换模块并验证原管线首帧；失败时恢复模块并重开会话，不迁移项目对象或历史。场景目录由 Asset Database 提供，成功首帧后按项目 ID 保存上次场景；始终只有一个活动场景。当前服务与视口一一对应，不建设通用模块框架；后续编辑面板沿同一结构增量加入，场景、材质和资源的权威状态继续归 C++ 服务。

Editor 采用 [固定场景渲染工作台](../docs/editor-workbench.md)：Dock.Avalonia 12.0.0.2 管理固定面板和版本化布局，Scene 复用原生宿主，Ursa 按实际控件需要选用。固定源场景与资源保持只读，运行覆盖、预设与布局保存于 UserSettings。v15 桥接以定宽配置、单调 request_id 和可选项目值快照传递请求，owner 校验后在成功提交首帧时确认 Applied；暂停改动保持 Pending，单帧/恢复后确认。照明/环境/曝光在 SceneRenderer 提取后的 Snapshot 上覆盖，原文档保持权威；能力与拒绝原因来自原生 Runtime/Renderer。后续图查看器消费真实 Plan 的值快照，性能面板消费带 Session/源帧/配置版本的计数与完成结果，不持有 GPU 资源或构造第二套依赖图；Graph 已消费有界实际 Plan 快照并支持矩阵/依赖/生命周期与 Freeze/导出，Profiler 消费成功提交且完成点已确认的计数/时间/内存值，并可选显式可见性读回；图与性能冻结帧共享来源身份，实施状态只见阶段计划。

工作台默认只打开 Scene 与 Render Settings；Render Graph、Profiler、Log 从顶部 Window 菜单按需打开，保留诊断预设及上次布局恢复。托管日志统一经 Serilog/DI ILogger 写结构化滚动文件和有界内存 sink；原生 Logger 保留独立文件与运行时所有权，通过可选有界镜像队列批量送入工作台日志，不在渲染/验证回调内调用托管 UI。关闭 Log 面板不停止记录，关闭程序先收取原生末尾日志再释放 Serilog。

Dock 迁移优先保证原生窗口生命周期：跨父窗口时停止并退休旧 Session，销毁再创建，保持相机与运行配置；airspace 内的 Dock 拖放提示通过临时隐藏原生视口避免遮挡。DX12/Vulkan 切换沿用同一重建事务，目标失败后尝试重新创建原后端，回滚失败进入明确 Failed 状态。正常重建等待采用异步生命周期通知，UI STA 与渲染 MTA 的 HWND/Device 所有权保持不变。

子 HWND 存在 airspace 限制，视口内 Gizmo 和调试覆盖由原生编辑器渲染层绘制；普通 Avalonia 控件安排在视口周边。独立 Sandbox 使用自己的原生窗口。视口宿主明确窗口所有权和销毁协议，避免窗口销毁后仍提交渲染。

Windows Sandbox 在窗口和设备创建前为窗口线程初始化 COM STA，持有至宿主对象销毁后；headless 使用 MTA。WIC 资源解码复用已有 apartment，仅无宿主初始化的导入线程临时持有 MTA，避免首帧纹理解码结束时卸载展示线程的 COM。具体契约见 [场景资源](../docs/m4-scene.md#静态-gltf-与缓存)。

## 渲染方式与能力模型

### 正交的配置维度

光栅化和光追描述图像生成算法，GPU Driven 描述场景处理和命令生成方式。二者分别配置，不设计成三个互斥 Renderer。

| 维度 | 可选项 |
| --- | --- |
| 图像生成 | Forward、Deferred、混合光追、路径追踪实验 |
| 几何提交 | CPU 剔除和直接绘制、GPU 剔除和间接绘制 |
| 执行调度 | 单队列、多线程命令录制、多队列异步执行 |

例如 Deferred 可以搭配 GPU 剔除和光追反射；Forward 可以使用 CPU 提交并启用 Ray Query 阴影。纯路径追踪主要通过加速结构访问场景，不要求使用光栅间接绘制链路。各算法对透明、蒙皮、材质类型等的支持范围分别声明。

这些能力共享基础架构，但仍需各自实现专用资源、Shader、Pass 和同步。提前预留边界可以减少结构性返工，不能保证后续完全不调整接口。

### 设备能力

基础目标是 Windows x64、DX12 和 Vulkan 1.3。Vulkan 基础路径使用 Dynamic Rendering、Synchronization2 和 Timeline Semaphore，并检查具体特性、格式和限制。DX12 的 Shader Model 与可选功能按实际能力验证。

Masked 材质的 HLSL clip 在 DXC SPIR-V 中使用 helper invocation demote；Vulkan 基础设备同时检查并启用 shaderDemoteToHelperInvocation，不只查询支持而遗漏启用。

DeviceCapabilities 至少区分：

- 基础图形与计算能力、格式和附件限制。
- 多队列及其实际队列族关系。
- 间接绘制、多绘制、GPU Count Buffer 与可用索引机制。
- 描述符数组、非一致索引、相关数量限制和更新规则。
- 加速结构、Ray Query、Ray Tracing Pipeline。
- Mesh Shader 等后续扩展能力。

高级路径声明所需能力；用户启用后进行验证，诊断列出缺少的功能和限制。默认运行基础光栅路径，自动回落只在配置明确允许时执行并报告最终配置。GPU Driven 首版采用 Compute 和传统间接绘制，不依赖 Mesh Shader。

## RHI

### 对象与命令

固定功能状态采用类型化 Raster/Depth/Blend/Stencil，附件格式独立于测试/写开关；StencilRef 为每 Draw 动态命令。D32S8 及 Graph 的逐面 Load/Clear/写权限已接入双后端，资源版本暂保守跟踪整个组合附件；接口见 [渲染状态](../docs/render-states.md)。Shader 作者层的完整配方与静态轴仍在后续修订中。

| 分类 | 主要对象与操作 |
| --- | --- |
| 设备与展示 | Adapter、Device、Surface、Swapchain |
| 基础资源 | Buffer、Texture、TextureView、Sampler |
| 程序与绑定 | ShaderModule、BindingLayout、BindingGroup |
| 管线 | GraphicsPipeline、ComputePipeline、RayTracingPipeline |
| 命令 | CommandPool、CommandList、Queue、Draw、Dispatch、Copy |
| 间接执行 | DrawIndirect、DrawIndexedIndirect、DispatchIndirect、可选 Count 形式 |
| 光追 | BLAS、TLAS、Build/Update、ShaderTable、TraceRays |
| 同步与分析 | 提交完成点、资源屏障、QueryPool、Debug Marker |

RenderPipeline 是组织渲染算法的上层对象，与 RHI 的 Pipeline State Object 分开命名和使用。

光追对象和命令可以后期实现，基础资源描述从一开始允许表达其用途、对齐、GPU 地址及访问语义。ShaderTable 的布局、对齐和程序标识由后端生成，不假设 DX12 与 Vulkan 的二进制记录相同。

间接绘制提供两后端可映射的公共语义，不直接向上暴露 DX12 任意 ExecuteIndirect 命令签名。跨绘制变化的对象数据通过索引访问 GPU Scene，PSO 和资源布局按批次组织。

公共间接 ABI 采用紧密排列的 16 字节非索引/20 字节索引命令，Count 在 GPU 按最大命令数截断；对象身份通过 firstInstance 和统一 Shader helper 显式传递，不依赖原生 DrawID。helper 处理 DXIL 的实例内 ID 与 SPIR-V 的绝对实例 ID 差异，DX12 索引路径单独要求 SM 6.8，基础路径保持 SM 6.0。参数与 Count 都是图内 Indirect 读取和命令保活对象，已启用能力与硬件支持区分；契约见 [GPU Driven](../docs/gpu-driven.md)。

### 绑定模型

逻辑上区分 Frame/View、Material 和 Draw/Object 数据。引擎约定映射 HLSL register space、不同资源寄存器类别与 Vulkan set/binding，编译阶段检查冲突。

基础路径使用显式 BindingGroup。高级路径可使用可索引资源表，TextureHandle 等引擎身份不等同于物理描述符索引。逻辑资源表与材质参数接口在早期确定，完整 Bindless 后期按能力启用。

描述符、上传区和 GPU Scene 更新采用安全的帧版本或提交完成点回收。句柄回收包含代际检查；不能在旧帧仍访问时复用物理索引。

M6 的有界 sampled-texture 数组按布局声明固定 count，组内每个元素显式绑定并保活。描述符为不可变快照；Graph 声明全部动态可达纹理，计数与原生页/块容量按数组元素统计。首版仅提供最多 64 项的非一致 sampled-image 索引，不引入全资源 Bindless、更新在途描述符或部分未绑定数组。

### 资源访问与生命周期

屏障描述区分资源用途、Pipeline Stage、读写访问、Texture Layout 语义和子资源范围。后端翻译为对应 API 的状态与屏障。即使状态名称不变，也要处理 Storage/UAV 写入后的内存依赖。

CPU 所有权通过 RAII 管理，GPU 实际销毁按所有相关队列的完成进度延迟。每个工作线程和在途帧有独立命令分配上下文。资源状态以编译和提交计划为依据，工作线程录制时不竞争修改全局状态。

录制上下文持有资源及绑定对象的使用引用，直到提交后交给完成点回收，或命令被取消。资源依赖也需要保活，例如 View 对应的 Texture、TLAS 使用的 BLAS 和动态索引可访问的纹理。已录制未提交的命令同样受保护；取消录制只释放 CPU 使用引用，不伪造 GPU 完成点。

绑定快照从交给录制任务开始保持不变，直至相关提交完成。材质编辑创建新的安全版本。Bindless 资源集合由驻留快照保活，不能把描述符表当成自动拥有纹理的容器。

图外的早期 RHI 示例和上传工具显式提交前后状态与屏障。导入图时交接状态和完成点，导出时返回最终状态和提交结果；不维护第二套猜测式状态机，也不在每个 Pass 后强制恢复默认状态。NVRHI 的命令列表状态边界说明了并行录制时不能依据录制顺序推断全局状态，RenderLab 采用显式计划处理这一边界。[NVRHI 状态管理](https://github.com/NVIDIA-RTX/NVRHI/blob/main/doc/ProgrammingGuide.md)

编译计划中的最终状态不代表 GPU 已完成转换。提交成功后，持久资源所有者保存计划的最终状态及对应提交完成点，供后续导入产生正确等待；编译、录制或提交失败时，不发布未执行计划的最终状态。完成点只描述真实提交，回收必须等待所需队列实际完成。

FrameContext 按自身提交完成点复用，与交换链图像索引分开。窗口最小化或尺寸为零时暂停该视口，重建后使尺寸相关历史失效；首期 resize 可以使用明确的粗粒度等待，但正常逐帧提交不使用 DeviceIdle。设备丢失先保留日志和诊断并退出，不自动重建整个引擎。

M1 采用拥有资源引用的命令包序列，在 Submit 时由后端生成原生命令；提交完成后回收命令包并复用原生命令上下文。绑定描述和快照构造后只读。展示完成与图形提交完成分开处理：DX12 在 resize/关闭时等待 Present 之后的队列尾部，Vulkan 按图像管理展示信号量，并在重建前等待展示队列。最小资源与 API 边界见 [M1 RHI](../docs/m1-rhi.md)。

实现文件按资源、管线、命令提交和展示职责拆分，仍由单一 Runtime 维护提交与退休所有权。公共资源/命令/上传/展示契约分别包含，后端对象声明只在各自实现中共享。示例渲染、验收、Shader 文件读取和宿主展示循环分别组织；不通过拆文件增加新层级或重复状态。具体入口见 [M1 文件职责](../docs/m1-rhi.md#文件职责与依赖)。

显存分配可以采用 VMA 和 D3D12 Memory Allocator；上传、描述符分配、驻留策略、资源池和图内复用仍由引擎管理。帧内临时分配器避免零散堆分配，按实际用途选择 std::pmr。上传、光追 scratch 和资源池记录当前占用与高水位，设置容量上限，并在相关提交完成后按预算或显式请求清理闲置分配。容量不足时明确扩容、分批处理或报错，避免无限增长及每帧缩扩容。

统一账本区分资源分配范围与底层 reserved backing，普通分配和原生 Alias 共享同一个应用限额；
Alias backing 不逐成员重复计费，空闲保留块不因 used 为零而隐藏。应用预算约束 reserved，
驱动 usage/budget 按原生 segment/heap 显式查询，进程 working set/private commit 另计，
不在每帧账本读取中调用 OS/driver。计数、拒绝、释放和导出口径见 [GPU 内存](../docs/gpu-memory.md)。

DX12 的 D3D12MA 适配器当前保留为默认关闭的试验选项
`RENDERLAB_DX12_MEMORY_ALLOCATOR`，不作为其它阶段的前置；正式默认仍 committed，
Vulkan 仍 dedicated。具体 pool/allocation 仅在后端内拥有，不把库类型扩散到 RHI 公共数据或
材质/场景。显式 `TrimMemory()` 只回收完全空闲池，不引入逐帧 DeviceIdle、搬迁或第二套状态机。
是否启用及实际验收以阶段计划为准，存在实现不表示阶段完成。

B2 实测发现常量、描述符与读回存在逐帧原生分配。[B3 复用方案](resource-reuse.md) 按帧数据、不可变材质和结果持有期分别管理。帧上传使用有界 UploadPool，以 CPU Buffer 引用、活动批次和实际提交完成共同保护整页复用；材质在包代际内有界缓存不可变常量版本。DX12 描述符从持久 heap 页分配不可变区间，Vulkan 复用无外部引用的同布局 pool/set 块；逻辑组与命令保活分配，缓存页/块不持有场景资源，容量与高水位独立统计。Timestamp 读回进入现有 Graph Pool，CPU profiling 结果继续保活读回；默认 View 由 Texture 弱缓存、物理分配/宿主/交换链分别持有，交换链在 resize 前清除自己的 View。接口见 [资源复用](../docs/resource-reuse.md)，实际验收与性能以阶段计划和测量结果为准。

## 场景数据与 GPU Driven

Scene Document 使用稳定对象 ID，运行时使用类型明确的 Handle。每帧提取 RenderSceneSnapshot，Renderer 不在录制期间遍历可被 UI 修改的场景文档。

Extractor 可缓存上次成功提取的已验证层级及实例几何投影，文档仍是唯一可编辑状态。直接编辑通过对象值比较、实际 world/localBounds 比较使缓存失效，不依赖调用方 dirty 标记；异常不发布缓存或推进 previousWorld，移除实例清除历史。首版对象变化仍整体验证/解析层级，不引入局部更新或 ECS；契约见 [CPU 提取缓存](../docs/m4-scene.md#cpu-提取缓存)。

即使首期使用 CPU 提交，也提前建立可索引的渲染数据：

- InstanceData：当前和历史 Transform、Bounds、MeshID、MaterialID。
- MeshData：顶点和索引范围、布局、LOD 描述。
- MaterialData：材质参数位置、纹理逻辑句柄、特性和分类。
- LightData：光源类型与参数。
- Visibility/DrawData：可见实例、绘制参数与批次信息。

CPU 和 GPU 剔除路径消费相同的场景身份与数据契约。首期只建立当前用到的表和字段，并上传必要数据；LOD、完整 Bindless 和增量更新在对应功能需要时再实现。GPU Scene 是渲染快照的投影，不单独维护第二套可编辑场景。

索引光栅投影以固定布局的对象/材质/可见实例表和最多 64 项原分辨率 sampled-image 数组消费内置 Lit/Unlit；静态几何按导入身份打包，旧版本由命令保活。CPU 原始提交、索引直接和 CPU 间接各有独立选择，保持相同 Shader 与绑定建立间接基线。透明和光栅阴影继续使用既有 CPU 路径；光追的有限图集暂不与光栅采样 ABI 混合。资源边界见 [GPU Driven](../docs/gpu-driven.md)。

GPU Driven 的第一条工作流为：

```text
GPU Scene 更新
    → Compute Frustum Culling
    → 可见实例列表与 Indirect Args / Count
    → 按 Pipeline 和材质类别组织的间接绘制
```

首版仍由 CPU 遍历有限的 Pipeline 批次。GPU Driven 并不意味着 GPU 可以任意切换所有图形状态。后续再增加 Hi-Z Occlusion、LOD 选择、压缩和更复杂的批次生成。

DX12 与 Vulkan 的 DrawID、InstanceID、firstInstance 和间接 Count 能力需要逐项映射验证，不能依赖某个后端的隐含行为。传统透明物体先保留 CPU 排序和独立提交路径；蒙皮和动态顶点更新另行声明依赖。

Hi-Z 使用跨帧历史时，规定首帧、相机跳变和分辨率变化下的失效策略。GPU Scene 的更新、剔除结果和间接参数全部进入 Render Graph 访问声明。

当前视锥 Compute 以每批次全部候选数预留容量，64 线程分块稳定压缩，再直接消费 GPU Count；清零、Storage 写后读及 Indirect 读取显式进入图。GPU 模式跳过 CPU 相机剔除，并标记 CPU 可见集不可用；Count/索引诊断是独立的可选读回，不影响本帧提交。每帧冻结和复用同材质准备，实例表仍由场景快照投影。

M4 的首个场景闭环见 [项目、场景](../docs/m4-scene.md)，Forward PBR/HDR 见 [M4.3](../docs/m4-forward-pbr.md)。Scene 使用值类型组件和层级 Transform，不引入 ECS 管理器。DirectionalLight 可有多个，按稳定 UUID 选择一个启用对象，其世界旋转、颜色和强度提取到显式 Lighting 数据；View/Object/Shadow 分块，入口把数据传给 HLSL 库。点光源正在实现，场景组件提取到世界空间，Forward、Deferred 和混合主表面提供最多八盏点光源直接照明；混合主表面与路径追踪以有限距离射线查询遮挡，其他能力及验证以阶段计划为准。矩形面光源的光栅、混合和路径追踪支持及限制见 [面光源契约](../docs/area-lights.md)。

## Shader 与材质

### M4 后契约修订

[Shader 与材质 v2](shader-material-v2.md) 将 Pass role、队列分类、固定功能状态和静态属性轴分别声明。类型化 role 解析代际 PassHandle，Surface/Blend/AlphaClip 分离，有限状态配方支持显式覆盖；bool/enum 仅在带 keyword 特性时产生局部变体。绑定 handle、生成参数契约与 HLSL 显式传参贯穿同一链路。Shader 以资产 ID 引用，glTF 按类型化属性语义映射；旧具名变体和独立 variant 字符串已删除。接口见 [渲染状态](../docs/render-states.md)、[静态轴](../docs/shader-features.md)、[资产身份与迁移](../docs/shader-assets.md)，实际验收以阶段计划为准。

### Shader 工具链

参数块声明稳定 Schema ID、版本和数据类型名，布局 hash 排除绑定别名与槽；同一声明生成 C++ 数据/打包代码及独立 HLSL 类型头。Package 解析代际 BindingHandle，按 Schema 或固定资源语义验证接口。Material 准备使用 handle，Scene 按包/Pass 缓存适配并绑定分块数据；共享 HLSL 库通过显式参数求值。契约见 [参数接口](../docs/shader-parameters.md)。

ShaderDefinition 是作者维护的 Shader 资产，包含 HLSL 来源、入口点、材质属性、合法变体、Pass 角色和状态选择。M2 采用简洁声明语法作为唯一作者入口，共享参数模块由 use 引入，HLSL 函数与工具仍由普通 Include 组织。内部描述统一，不并存另一份手写 JSON 元数据。

普通 material 数值自动生成 Material 常量缓冲，显式 cbuffer 声明共享数据块及 frame/view/draw/pass 作用域。参数 Schema、绑定映射和 PackingPlan 从同一声明生成。Shader 编译层仅产生 CPU 程序/接口数据，不依赖 RHI Device；DXC 处理 HLSL 预处理、Include 和程序编译，反射验证保留字段与资源接口。生成头按编译任务隔离，缓存覆盖共享声明及传递 Include。后台编译成功后，由设备所有线程在准备阶段创建 GPU 对象并在帧边界整体切换，失败保留旧代。Material 返回不可变绑定值：直接 RHI 建立绑定组，Graph 适配先导入并声明资源，由 Graph 录制时组装绑定，避免重复准备。

M2 的具体声明、布局和准备/发布接口见 [Shader 与材质](../docs/m2-shader-material.md)。RHI 的唯一 CreatePipeline 入口按不可变程序/布局身份、顶点布局、附件格式和完整状态查找有界弱引用缓存。数值/纹理修改创建不可变绑定快照，静态属性选择每 Pass 的有限 VariantKey，新代编译包创建新的程序身份。热重载通过 LiveMaterial 成组 Stage，调用方在帧边界 Publish；依赖监视器只负责请求编译，不进入 RHI。

材质 GPU generation 最多驻留 64 个 PSO，跨帧保活以避免提交退休后重复创建；PSO 查找仍统一走 RHI 弱缓存。驻留淘汰或 generation 释放不影响命令快照对在途对象的保活。

元数据生成材质参数声明，再编译各后端和变体，Reflection 校验实际 GPU 布局。作者元数据负责默认值、显示语义、分组、范围、条件显示和资源用途，Reflection 负责实际绑定、布局和阶段接口。

```text
ShaderDefinition + HLSL
    → 参数声明生成
    → DXIL / SPIR-V 编译
    → Reflection 和接口校验
    → ShaderPackage（程序、绑定映射、材质 Schema 和 PackingPlan）
    → MaterialTemplate（包内 Schema 的只读视图）
```

ShaderPackage 包含程序及每个后端、Pass、变体的绑定映射。MaterialTemplate 是包内生成且不可手工编辑的逻辑属性 Schema 视图，不单独引入模板资产 ID、数据库或模板缓存。它不包含固定的后端 GPU 偏移。

每个 Shader 的逻辑属性 Schema 是唯一来源。对于同一后端和同一代 ShaderPackage，MaterialLayout 跨 Pass 和变体保持稳定，禁止条件宏改变材质参数结构。生成器输出声明和 PackingPlan，明确标量宽度、矩阵、数组和纹理引用表示；Reflection 校验所有实际保留的字段，布局不符时报编译诊断，不临时增加逐 Pass 重打包逻辑。

后端对齐差异由各自 PackingPlan 处理，不要求 DXIL 与 SPIR-V 的参数二进制完全相同。材质在当前后端打包后供不同 Pass 使用，参数变化时生成新版本，不为每个变体维护数据副本。不同 Shader 可以有不同布局，GPU Scene 保存布局身份与参数位置；Layout 身份包含后端与包代际，不能跨重载直接复用旧 GPU 数据。

Shader Cache Key 包含传递 Include 内容、元数据、生成器和编译器版本、目标与编译选项。Pipeline Cache 另外管理，持久化二进制缓存按后端、设备和驱动兼容条件使用。

开发模式允许按需后台编译，缺少的组合在准备阶段进入队列，Execute 不编译 Shader 或同步创建 PSO。首次尚无可用程序时，在准备阶段选择预先就绪的错误材质或跳过受影响绘制并报告，已有有效版本继续使用；配置要求严格执行时，在进入 Execute 前终止该次渲染准备。

发布构建按声明的渲染配置检查必需变体清单，缺失时在构建阶段失败。变体上限、合法约束和最终数量可检查，避免为实现便利遍历全部关键字组合。PSO Key 完整包含程序代际、BindingLayout、顶点输入、附件格式、采样数与固定状态，渲染器和材质共用同一个缓存入口。

### 材质模型

| 对象 | 内容 |
| --- | --- |
| MaterialTemplate | 属性 ID、类型、默认值、编辑语义、合法功能和 Pass 契约 |
| MaterialAsset | Shader Asset ID、属性值、纹理引用和功能选择 |
| MaterialRuntime | 已解析参数、资源引用、变体选择和 GPU 绑定数据 |
| MaterialOverride | 可选的逐对象临时覆盖，不复制整个材质资产 |

用户选择 Shader 创建 Material，编辑器由 Template 自动生成 Inspector。材质之间的父子继承后置。资源序列化使用逻辑值和 Asset ID，不保存 GPU 地址或描述符索引。

属性 ID 稳定，显示名和 HLSL symbol 可以分别调整。Template 保留声明属性，允许某个变体没有使用对应属性。普通数值更新参数数据，静态功能选择变体，渲染状态选择影响 PSO Key。对关键字组合提供合法性约束和裁剪，避免枚举所有组合。

Shader Pass 声明 Forward、GBuffer、Shadow 等角色，Renderer 按契约选择程序。Shader Pass 不负责安排一帧的资源生命周期，Render Graph Pass 可以绘制许多材质。Shader 参数通过显式 BindingGroup 或已声明的资源表提供，Frame/View 数据也经过这一通道，不增加绕过图声明的全局 Shader 状态。

### 光栅与光追的材质共享

统一 MaterialSurface 描述 BaseColor、Normal、Metallic、Roughness、Emission、Opacity 等表面属性。顶点/像素着色与 Ray Hit/Query 路径各自准备几何信息，再调用可共享的材质求值代码。Lighting 和 BRDF 也尽量拆成可重用函数。MaterialSurface 不保存已经应用屏幕空间 AO、阴影或 Tone Mapping 的最终照明结果。

首个完整光追管线使用有限的内置材质类别和通用 Hit Group，通过实例身份索引材质数据，不为每个 MaterialAsset 创建 Hit Group。自定义任意命中程序另行扩展。路径追踪的 BSDF Evaluation、Sampling 和 PDF 属于积分器与着色库的契约，不能只复用光栅最终颜色；首版采用简单积分器，有数据证明必要后再选择 Wavefront 等组织方式。

依赖 ddx/ddy 的纹理采样不能原样假设可用于 Ray Shader。定义采样上下文和显式 LOD/梯度策略，让光栅和光追使用各自可用的导数信息。自定义 Shader 声明自身支持的渲染角色；任意光栅 Shader 不保证自动支持光追。

首个光追演示只支持不透明三角形和基础 PBR。Masked 后续通过相应命中或查询逻辑处理，透明材质单独定义策略；缺少角色时显示明确诊断或选定的替代材质。

### 热重载

后台编译新一代 ShaderPackage，完成接口和相关对象准备后，在安全的帧边界整体切换。失败继续使用上一版，旧 GPU 对象等待所有相关提交完成后回收。

新增属性采用默认值，同 ID 同类型保留已有值，不兼容变化报告诊断。异步编译结果带版本，过期结果不能覆盖更晚的源码。需要切换 PSO、BindingLayout 或光追 ShaderTable 时一起处理依赖。

## Render Graph

### 定义与每帧实例

Pass 通过 Raster/Compute/Copy Builder 立即声明资源，用一个 Execute 保存延迟录制闭包。具体 API 见 [Render Graph](../docs/m3-rendergraph.md)。每帧创建图，Create/Import/Get/Set/Export 区分声明、查询、名称重定向和输出。名称仅在单图建图时解析为类型化版本 handle，不存在运行时全局资源查找。

Compile 仅 CPU 分析；Execute(pool) 内部完成物理准备、受限录制与提交。绑定组按已声明 handle 组装。Shader/PSO 事先准备，Material/Draw 适配属于 Renderer。公共 API 不暴露 PassData 或 Prepare/Record/Submit 多段调用。

Graph 拥有闭包值，调用者保证嵌套指针、引用和 span 生命周期。handle 仅属于本图；写入产生版本，名称查询返回最新版本，旧 handle 不保存历史图像。真实快照必须复制。Pass 记录源位置，Context 仅能访问已声明版本、用途与范围。资源池复用受图租约、资源引用及真实完成点保护，状态只在成功提交后发布。

先每帧构建和编译，测量后决定是否缓存计划；分辨率、功能、队列或接口改变时重新验证。

### 访问声明

声明至少包含资源、子资源或 Buffer 范围、读写模式和具体用途。Texture 优先支持 mip、layer 和 aspect。Buffer 首版保守按整资源跟踪，接口保留范围描述；细粒度区间调度有收益后再实现。常见用途如下：

| 用途 | 含义 |
| --- | --- |
| SampledRead / UniformRead | Shader 采样或常量读取 |
| StorageRead / StorageWrite / ReadWrite | Compute 或其他 Shader 的存储访问 |
| ColorAttachment / DepthStencilAttachment | 附件读取、写入和清除 |
| CopySource / CopyDestination | 资源拷贝 |
| VertexRead / IndexRead | 顶点和索引访问 |
| IndirectArgumentRead | GPU 生成参数后的间接命令读取 |
| AccelerationStructureBuildInput / BuildWrite / Read | 加速结构构建及遍历 |
| ShaderTableRead | 光追管线读取记录表 |

普通 Pass API 隐藏后端屏障细节，同时利用 Pass 类型与用途推导阶段和布局；需要精确控制的访问提供显式阶段信息。光追构建的 scratch、输入几何、实例数据、目标 AS 和 ShaderTable 都必须计入依赖。Vulkan 对这些资源有专门的同步语义，不能当成普通纹理读写处理。[Khronos 光追指南](https://docs.vulkan.org/guide/latest/extensions/ray_tracing.html)

逻辑写入生成资源版本，编译器还要保留物理资源上的 RAW、WAR、WAW 约束。版本编号并不意味着原地修改自动变成独立资源。附件 Load、Clear、Store 和深度/模板各自的访问要明确表达。ReadWrite 与部分写入保留旧内容依赖，整资源覆盖或 Clear 才可声明丢弃旧值；声明覆盖不代表图能静态证明 Shader 确实写满范围。

绑定资源同样必须声明。对于动态索引的 Bindless 表，不能仅靠单个句柄推断 Shader 实际访问集合：由 GPU Scene 或资源驻留服务提供保守资源集合与生命周期约束；其中动态写入的资源还要显式声明。调试模式检查声明、绑定和命令使用是否一致。

### 编译流程

1. 验证句柄、用途和设备能力，检查访问声明是否完整。
2. 构建资源依赖以及显式的外部顺序依赖。
3. 从导出输出、Present、Readback 和其他副作用根节点剔除无效工作，验证保留访问的初始化要求。
4. 确定合法的 Pass 顺序、队列分配和跨队列依赖，形成执行先后关系。
5. 基于该执行关系计算资源生命周期，安排兼容资源池和可用的内存 Alias。
6. 分配物理资源，生成状态屏障、Alias 屏障、跨队列等待和命令录制批次。
7. 准备所需 View、绑定快照和已就绪的 Shader/PSO，冻结可录制执行计划。
8. 录制并提交命令，发布成功提交的资源状态与完成点，记录调试信息。

Imported 资源描述初始状态、外部完成点、所有权和最终需求。History 由跨帧资源管理器持有，再导入本帧。外部写入、Present、Readback 等副作用显式标记，不能被剔除。Import 只表示外部所有权，不自动把所有使用该资源的 Pass 标为不可剔除。

先实现资源池，再实现同一帧的物理内存 Alias。多队列下，拓扑排序中的先后位置不能证明两个资源不重叠；Alias 必须基于实际执行的 happens-before 关系。首个 Alias 实现只利用已有执行关系，不为节省内存额外串行化 Pass。后续若要联合优化内存和调度，必须先更新执行关系、重新验证生命周期，再重新生成同步计划。

M6.5 默认关闭的 Alias 只覆盖同 Graphics Queue、不导入/导出、首次附件 Clear 的瞬态纹理，按相同格式/用途分组；同队列真实提交顺序证明生命周期不重叠。DX12 placed resources 共享 Heap，Vulkan ALIAS images 共享兼容 Memory；激活包含跨别名依赖和附件初始化转换，Vulkan 从 UNDEFINED 丢弃旧内容/元数据。池按组保活、计费与退休，提交成功后才发布成员状态/活动身份；取消不改变缓存状态。长期契约见 [内存 Alias](../docs/memory-alias.md)。

### 自动并行化的边界

| 层级 | 图系统的职责 | 限制 |
| --- | --- | --- |
| CPU 多线程录制 | 把可录制工作分派给独立 CommandContext | 需要线程安全快照、局部分配器和无副作用的录制代码 |
| GPU 多队列 | 将适合的 Compute/Copy 放到兼容队列并生成等待 | 实际重叠取决于依赖、队列、硬件与带宽 |
| GPU 内部执行 | 提供足够并行工作并避免过度屏障 | Shader 内部算法和硬件调度不由图自动改写 |

没有资源依赖不等于可以无条件并行。只读共享也要满足兼容状态、布局和队列所有权要求；有副作用的工作需显式顺序约束。GPU 顺序有关联的 Pass 也可能在 CPU 上提前并行录制，只要资源和执行计划已确定。

M6.3 先在 owner 线程完成 Graph 回调、资源/视图/不可变绑定准备与命令包生成，再冻结包并按闭合 Pass 边界分配给持久录制工作线程。各块有独立原生 Allocator/List 或 CommandPool/Buffer，不继承绑定状态；所有块完成后按原序提交同一 Graphics Queue，由一个真实完成点保活。工作线程不修改 Graph、Pool 或共享 CPU 计时器；失败先 join 再丢弃全部受影响上下文，不提交部分录制。串行/1..16 线程共用执行器，默认 1；契约与测量含义见 [并行录制](../docs/parallel-recording.md)。

Pass 提供队列兼容性和 AsyncEligible 等提示，编译器决定合法调度。TraceRays 不预设永远只能在 Graphics Queue，后续按后端与设备支持的队列命令能力扩展；基础路径和当前光追仍在 Graphics Queue，M6.4 仅允许下述 feeder 范围异步执行。

M6.4 首个可选异步范围为 Buffer feeder Compute：只读 Upload 输入与瞬态 Storage 输出，禁止纹理、AS、导入 Device Buffer 和 Graphics 前置依赖。Graphics prologue 准备初态，消费者显式等待；Graphics 尾部汇合所有 Compute 后才发布既有整帧完成点，跨帧 History/上传/池租约仍由真实整点保护。DX12 使用独立 COMPUTE 队列；Vulkan 仅使用同 Graphics family 的第二队列，无跨族转移。原生部分提交失败后保留整批引用、停止后续提交，实际排空后释放；不发布虚构完成点或图最终状态。默认关闭，范围、时钟校准、提交事件捕获及限制见 [异步 Compute](../docs/async-compute.md)。

Execute 只读取声明的数据并录制命令，使用预先准备的 View、绑定和程序，不进行会改变执行计划的资源创建、同步等待或全局状态修改。录制用的临时命令内存由局部上下文提供。原生逃生接口首版不公开；接入外部 SDK 确实需要时，新增有边界的 ExternalPass，完整声明资源、前后状态和队列需求，并限制优化范围。仅把 Pass 标为 Unsafe 无法补回缺失依赖。

### 调试输出

至少能导出 Pass 依赖、资源版本、用途、生命周期、队列分配、屏障、等待点、剔除原因、内存分配与耗时。早期先使用日志和文件导出，后期接入可视化面板。增加单队列串行、禁用剔除、禁用 Alias 等诊断开关，共用同一套编译与执行代码，不长期保留第二套立即渲染实现。

Graph 的可选 profiling 在存活 Pass 两端录制 Timestamp，由提交结果持有读回和完成点，宿主在退休后读取；每命令列表 64 个 slot，单图最多 32 个已计时 Pass，默认关闭。Sandbox 与独立原生 Player 共用宿主循环；Win32 modeless 调试面板只在帧间修改 CPU 控制值，纹理查看仍通过 Graph 声明和普通显示 Shader。固定场景/质量/尺寸与预热测量导出 CPU/GPU/内存数据，交互统计和关闭验证层的性能基线分开。接口见 [M4 工具](../docs/m4-tools.md)。

离线 Benchmark 复用同一场景 Capture 路径，支持帧数/时长及独立预热预算。src/benchmark 以动态指标映射流式记录完成帧，不依赖 Renderer 或 RHI；宿主负责定义计时边界与版本化报告。CPU render、GPU wait、串行帧延迟和 GPU Pass 范围分别保存，单帧 GPU 等待模式不冒充窗口流水吞吐。Python 工具按配置顺序运行和核对源内容，聚合/绘图独立消费 JSON/JSONL；扩展指标无需修改 Renderer 核心。接口见 [Benchmark](../docs/benchmark.md)。

性能诊断可显式启用 RHI owner-thread CPU scopes，累计创建 Buffer/View/BindingGroup、原生 Execute/Signal、Collect 与 Fence 等待的调用次数和时间。默认关闭且不读计时钟，宿主按测量帧取增量并复用已有指标导出。该诊断不引入第二套执行路径，也不改变资源复用或队列策略；区间定义与基线分开。

## 光追路线

BLAS 管理几何，TLAS 管理场景实例；通过统一的 InstanceID、MeshID、MaterialID 找到 GPU Scene 数据。BLAS 和 TLAS 在跨帧管理器中持有，构建与更新通过图声明，不能每帧无条件重建全部结构。

静态网格先构建一次 BLAS，Transform 变化更新 TLAS。动态几何和蒙皮涉及顶点更新、BLAS Build/Update 与 TLAS 的先后关系，并受构建标志限制。以后再增加压缩、异步构建和更细的更新策略。

实施分两条能力：

- Ray Query：在图形或计算 Shader 中进行查询，先用于混合阴影或 AO 等简单效果。
- Ray Tracing Pipeline：引入 RayGen、Miss、Hit Group 和 ShaderTable，用于反射或路径追踪实验。

两者都依赖加速结构，但设备能力分别检测。完整光追作为正式目标保留，第一阶段只完成最小可验证样例。路径追踪的采样序列、累积和降噪是独立渲染功能；相机、场景、材质或分辨率变化时明确失效历史。

M5 的 AS 实现通过明确的 BuildInput、BuildWrite 与 Read 用途把底层存储 Buffer 纳入图依赖；构建 Context 核对目标、scratch、几何/实例输入和 BLAS 引用，绑定 Context 核对 TLAS 与已声明存储的对应关系。静态 Mesh 复用 BLAS，实例变化重建不可变 TLAS 版本；命令包单独保活 scratch，提交后可释放宿主引用。Ray Tracing 组合在 GBuffer 后用独立 Ray Query Pass 生成 ShadowVisibility，再由 Deferred Lighting 消费。能力、资源和材质边界见 [光追基础](../docs/raytracing.md)。

Ray Tracing Pipeline 使用类型化 RayTracing Pass 与显式 ShaderTableRead；单个通用三角形 Hit Group 通过 InstanceID、Mesh 和 Material 索引消费基础 PBR。ShaderTable 保持不可变并持有对应 PSO；Shader 代际变化同时重建 PSO 和表，旧命令引用保护在途版本。有限图集与显式 LOD 0 先于 M6 的描述符数组，数据 ABI 和限制见上述光追文档。

光追几何投影按有序唯一 Mesh 身份和导入内容 key 缓存，静态顶点/索引仅在选择变化时重打包；实例/材质表单独比较，同帧相同材质身份只求值一次。变化表合并为一次 staging 上传与完成等待，完成后发布不可变 Buffer，旧命令继续保活旧版。该优化依赖当前不可变导入模型，不把未来动态几何隐式当成静态缓存；累计打包/上传工作通过 Renderer 统计和 headless 报告暴露。

M5 混合反射由独立 Trace、静止历史累积、显示重建和 Combine Pass 实现；一次可见法线 GGX（VNDF）specular 采样使用通用 PBR Hit Group，Miss 消费环境，合成显式替换 IBL specular。ViewID 使用相机身份，未滤波双缓冲按 1/N 持续求平均；相机/场景/材质/尺寸/照明变化失效，采样序列在兼容场景的相机运动中继续。原始单样本与未滤波历史保持独立正确性入口。

原始单帧另经 Statistics Pass 维护与 progressive 样本/计数匹配的去调制亮度中心矩，以及稳定的局部滤波控制值；每个 progressive View 的双槽各使用八字节/像素结构化缓冲，与均值一起失效和提交发布。显示开关关闭时仍维护统计，避免重开后丢失历史样本。

历史缓存最多四个 View，并按最近成功使用与 native 预算的 1/8 软字节目标淘汰非活动 progressive View；活动 View 可超过缓存目标，但不能超过 native 上限。在途命令继续保活已淘汰版本。显示降噪使用无损 R32F 命中距离，未滤波路径使用无引导 RayGen；2048 spp 及以上直接选择原始均值，省去显示重建 Pass。时间降噪不活动时在成功提交后释放 CPU 引导图引用，恢复时冷启动；原始累积、HDR 矩、世界位置仍使用 FP32。

默认显示分支消费独立单帧信号，以材质去调制、几何约束预滤波和稳定命中距离准备输入，时间 Pass 比较接收表面与局部平面反射虚拟位置重投影，逐 tap 验证几何并积累亮度矩和有界历史。三尺度重建以局部误差和有效样本支持连续结合 progressive 均值与时间先验，大尺度权重随稳定置信度优先减弱；中间 alpha 传播滤波方差，Resolve 仅恢复材质并执行显示包络，移除固定 8–64 spp 交接及后置空间核。2048 spp、镜面、背景与 Unlit 精确旁路。空间输出与 progressive 均值不递归反馈到时间矩。关闭时间重建可回到原 5×5 空间基线。

场景变化与相机大幅跳转使时间来源失效，仅当前活动视图保留双套四张 RGBA32F 时间目标；版本仅在提交成功后发布，在途所有权沿用 Graph/RHI。没有对象运动矢量或通用曲面反射跟踪，有限历史仍有细节模糊、高光偏差和拖影边界。显示滤波不截断原始输入亮度；内存/诊断契约见 [反射重建](../docs/temporal-reflections.md)，具体材质与图集边界见光追文档。

场景宿主在 Renderer 创建前显式设置 tracked native 分配预算（默认 2048 MiB，可由 CLI 覆盖），资源图缓存取该上限的 3/4，给图外资产/AS/历史/上传留出余量；RHI 工具默认 256 MiB。预算不预留显存，不代表硬件实时预算，超额错误包含请求、占用与上限。

渲染图描述可静态组织的 GPU 阶段，射线遍历、路径队列和逐路径分支留在 Shader 与积分器内部，不为每条射线生成图节点。GPU 生成的数量通过间接执行或有界 Dispatch 消费，不在热路径读回 CPU 再决定本帧命令。射线 Payload 和队列元素只携带后续工作必需的数据，避免把完整表面对象跨阶段搬运。组织方式以正确的简单基线为起点，测量分支、寄存器和内存流量后再拆分。[pbrt GPU 任务组织](https://pbr-book.org/4ed/Wavefront_Rendering_on_GPUs/Mapping_Path_Tracing_to_the_GPU)

## 可组合渲染管线

RenderPipeline 是组织渲染工作的 C++ 入口；RenderFeature 表示一组相关 Pass 的构建逻辑。首期以普通函数和有类型的输入输出结构添加 Pass，配置只选择编译进程序的功能和参数。需要复用与状态封装时再提供具体 Feature 对象，不要求共同虚基类、全局注册表或动态插件。

候选 Feature 包括 Depth、Shadow、GBuffer、DeferredLighting、ForwardOpaque、ForwardTransparent、IBL、SSAO、Bloom、ToneMapping、GPUCulling、AccelerationStructureUpdate 和 RayTracedEffect。

Feature 之间使用明确契约，例如 GBufferResources、ShadowResources、SceneData。资源格式、法线空间、运动矢量和深度语义属于契约的一部分。按相机与渲染功能传递本帧上下文，名称查询限制在本帧 Graph 内，也不把每个辅助函数拆成一个 Graph Pass。只有资源依赖、执行类型或独立调度确有需要时才增加 Pass。

Feature 使用 RenderFeature 基类，构造时声明稳定名称、Feature 依赖与长期配置，唯一 Build 方法声明本帧 Graph。RenderPipelineBuilder 流式收集实例；Create 根据依赖与阶段检查缺失、重名和环，按名称打破无关工作平局，注册顺序不影响结果。Create 不执行 Build 或 GPU 工作，返回组合固定的可复用 RenderPipeline；每帧 Build 再创建资源与 Pass。

Custom 与 Forward 仅是预先注入 Feature 的不同组合，共用 Create 和 Build。Forward 注入 Opaque、Transparent 与可选颜色快照；用户 Feature 可指定阶段。Feature 名称依赖解决构图先后，Graph 资源名称与读写声明解决本帧数据依赖，两者不混为一个全局资源表。执行回调仅保存本帧解析的 handle 与数据副本。

CameraColor/CameraDepth 由宿主创建或导入，可选 OpaqueColor/AfterTransparentColor 使用真实复制。M4.3 场景宿主使用 RGBA32F CameraColor，Forward 结束后显式添加 Display.ToneMapping，写入导入的 sRGB DisplayColor；快照保留 HDR 值。Demo 使用空 Custom 组合注册 Noise、Scene 和 Readback，不传递 Feature 返回 handle，也不使用 Forward 内置流程。Deferred 是第二个内置组合：三个 RGBA32F GBuffer 目标、可采样 Reversed-Z 深度和全屏 Deferred Lighting，透明仍在其后走 Forward。普通 Forward、Deferred、以及未来路径通过类型化 Pipeline 选项选择，不把未实现的管线暴露为可运行模式。接口见 [Feature 与管线组合](../docs/forward-pipeline.md) 与 [Deferred](../docs/deferred-pipeline.md)。

M4.4 的 ShadowFeature 以 BeforeOpaque 生成单张方向光图，RGBA32F 记录 Reversed-Z 片元深度。该阶段的 RHI 仅有单颜色附件且深度不可采样。M5.1 扩展至最多八个颜色附件并增加 D32/D32S8 的采样视图；阴影图仍用颜色存深度，CameraDepth 可用于 Deferred 世界位置重建。Extractor 保留相机视野外的启用实例，Renderer 按材质 ShadowCaster 角色筛选投影。Masked 在主绘制/阴影中复用同一 alpha 裁剪；标准 Transparent 配方不投影、关闭深度写入，同队列按 view 深度排序，Pass 可显式覆盖状态。Lit 的 PCF 仅调制直接光。数据与限制见 [阴影与 Alpha](../docs/m4-shadows-alpha.md)。

一个后期混合示例是：

```mermaid
flowchart LR
    Scene["GPU Scene 更新"] --> Cull["GPU Culling"]
    Cull --> GBuffer["GBuffer 间接绘制"]
    Scene --> AS["BLAS 和 TLAS 更新"]
    GBuffer --> Rays["光追反射"]
    AS --> Rays
    GBuffer --> Light["Deferred Lighting"]
    Rays --> Combine["反射合成"]
    Light --> Combine
    Combine --> Transparent["Forward Transparent"]
    Transparent --> Tone["Tone Mapping 和 Present"]
```

图中的分支表达潜在调度空间。实际是否重叠由资源声明、队列能力和测量结果决定。

## Project 与资源

ProjectManifest 定义项目 ID、引擎版本要求、资源根目录、启动场景和渲染配置。AssetDatabase 管理稳定身份、路径、类型、依赖和导入产物。初期用简单文件和轻量索引即可，完整数据库与编辑界面后置。

项目清单可声明同构建的原生渲染模块及默认管线 ID。可信项目可通过可选 CMake 源目录构建自己的模块；Editor 可按项目清单显式启用打开时构建与源码热重载，先生成候选 DLL，再在会话和首帧验证后发布，Player 不自动构建。原生项目模块可注册 C++ 构图回调，选择空基底或现有内置管线作为基底并指定最终输出；旧 C# 节点列表描述和 Forward 模块继续兼容。Editor 和 Player 共用原生 SceneRenderer 的图构建路径；Editor 通过会话内能力目录把稳定 ID 映射到现有配置控件，并在项目作用域保存个人选择。图资源声明、编译和提交由原生层负责，空基底仍复用宿主场景准备与显示。项目也可向 Deferred 提供不透明面的逐像素局部直接光，沿用主方向光、IBL、自发光和透明绘制。接口与限制见 [项目模块](../docs/project-modules.md)。

项目配置以稳定字段 ID 和版本作为跨语言契约：C# 项目 scope 管理 DTO、校验、界面与
个人设置，原生宿主负责将来自文件、Editor 或其他宿主的数据转换为不可变快照。JSON 是
保存和提交边界的首选格式，加载或变更时解析；管线与节点消费同一帧已确认的 C++ 快照，
不依赖 Editor 或每帧解析 JSON。Player 可只使用项目默认配置。来源接口属于宿主边界，
节点使用带类型检查的读取；字段缺失可以使用明确默认值，类型错误拒绝候选配置。大规模
逐帧或 GPU 数据仍使用运行时资源而非配置快照。节点实例身份、场景覆盖与版本迁移在
后续实现，不将设计本身视为已支持能力。

```text
ExampleProject/
  Example.rlproject
  Assets/
    Shaders/
    Materials/
    Scenes/
    Models/
    Textures/
  ProjectSettings/
  Source/
  Library/
  Builds/
  UserSettings/
```

Assets 和元数据、ProjectSettings、Source、项目文件纳入版本管理。Library 是可重建产物，Builds 和 UserSettings 通常忽略。资源引用使用 UUID 和稳定子资源 ID，路径仅表示当前位置。移动资源保留身份，复制资源生成新身份，重复 UUID 报告诊断。

导入缓存键包含源内容、导入设置、Importer 版本和依赖产物。模型生成 Mesh、材质等子资源，保留稳定映射。用户材质覆盖与模型导入产物分开存储，重新导入不能覆盖手工编辑内容。

引擎内置资源和项目资源使用明确挂载根，不把开发机器绝对路径写入资产。首期通过命令行或原生 Sandbox 读取最小项目描述即可。后期 BuildService 从入口场景和显式包含项收集依赖，运行包使用处理后的资源，不依赖编辑器缓存目录。

## 坐标与数据约定

首版统一右手世界坐标，Y 向上，相机前方为局部负 Z，长度单位为米。数学约定使用列向量，GPU 矩阵布局由明确生成与上传规则验证。两后端最终使用 0 到 1 的深度范围，采用 Reversed-Z，远端为 0，近端为 1。

CPU math 保持轻量存储类型和显式上传布局，内部复用固定版本 DirectXMath 的已验证运算，不将 SIMD 寄存器类型或额外对齐泄漏至 Vertex、Scene 或 C ABI。TRS/投影、一般求逆的拒绝语义仍由项目契约约束；库的行向量辅助函数不改变上层列向量约定。具体采用范围见 [数学契约](../docs/m4-scene.md#场景与变换)。

环境 CPU 烘焙复用只读方向/切线基/sRGB 表和固定 BRDF LUT，返回值保持独立所有权且不持有
GPU 对象。卷积有默认关闭的固定版本 ISPC 选项，SSE2/AVX2 分派只在此内核发生，不扩展为
通用 Job System 或全局 fast-math；未滤波层保留 C++ 精确采样，数值误差与实测边界见
[环境光](../docs/m4-forward-pbr.md#环境光)。普通构建不依赖 SIMD 编译器。

投影、Viewport Y、屏幕 UV 和正面绕序统一在平台适配规则中处理，上层不分散添加 Vulkan 或 DX12 修正。纹理上传、渲染附件和屏幕采样的原点转换用测试图验证。深度重建、阴影和 Hi-Z 都遵守相同约定。

光照在统一的线性工作空间计算，颜色纹理按声明进行 sRGB 解码，法线和普通数据纹理使用线性数据。M4.2 先用 Blinn–Phong/sRGB LDR 验证场景，M4.3 改为 Shader/Material 驱动的 Lit/Unlit 与 RGBA32F HDR；View/Object/Lighting/Shadow 从 .params 生成 CPU/HLSL 数据，Core/Lighting 等库接受显式参数，不重复手写 cbuffer。Surface/BRDF 与光栅采样上下文分开，环境采用 CPU 准备的低分辨率 2D 预滤波图集和 split-sum LUT。HDR 中间结果在输出阶段执行曝光、ACES fitted Tone Mapping，最后由 sRGB 附件编码。此阶段环境输入是 sRGB 图像加线性强度，原生 HDR 图像、cubemap/mip 和高级 IBL 后置。

Object、View、Projection 的历史值、相机 jitter 和运动矢量采用明确语义。即使 TAA 后置，也避免在接口中混淆当前与历史变换。

## 工程组织

沿用当前 src、design、docs、manual、tests 的顶层目录，后续按职责增加子目录。

编码、换行、源码格式和命名以 [工程约定](../manual/conventions.md) 及根目录 EditorConfig、Git Attributes、clang-format 配置为准。基础规则采用 UTF-8 无 BOM 与 LF，自有 C++ 的 MSVC 构建显式启用 `/utf-8`。

```text
RenderLab/
  design/                  架构与设计决策
  docs/                    模块接口与技术文档
  manual/                  构建和使用说明
  src/
    core/
    platform/
    rhi/common/
    rhi/dx12/
    rhi/vulkan/
    shader/
    material/
    rendergraph/
    scene/
    renderer/
    assets/
    project/
    tools/
    apps/sandbox/
    apps/player/
    editor/
      native/              C ABI 桥接与视口输入适配
      managed/
        RenderLab.Editor/  Avalonia、MVVM 与原生视口宿主
  shaders/                 引擎内置 Shader
  sample/                  演示项目
  tests/
  cmake/
  external/
```

构建采用 CMake Presets、C++20 和固定依赖版本。第三方优先使用 DXC、volk、VMA、D3D12 Memory Allocator、Dear ImGui 和一个 glTF 导入库。窗口层先满足 Windows 原生宿主，后续根据需要引入 SDL3。C# 编辑器单独构建，通过统一脚本编排。

根目录 `RenderLab.slnx` 是托管 IDE 入口；`global.json` 锁定 SDK，`Directory.Build.props` 统一 C# 构建规则，并按项目隔离 `out/dotnet/<项目名>/bin` 与 `obj`。原生目标和依赖图仍以 CMake 为准，不将生成的 vcxproj 加入解决方案。编辑器的 Configuration、Diagnostics、Interop、Controls、Services、Views、ViewModels 分别组织参数、诊断、P/Invoke、窗口适配、服务、界面与状态；在出现实际共享需求前保留一个托管应用项目。

Concepts 用于有价值的泛型约束，std::span 用于非拥有视图，std::jthread 等用于明确生命周期的后台任务。动态后端边界可以使用虚接口或函数表，帧内高频数据路径尽量采用紧凑数据结构。C++ Modules、协程和通用 Job System 根据真实需求引入。

## 分阶段实施

实施任务、依赖、验收条件和状态统一保存在 [phaseplan.md](phaseplan.md)。按基础运行时、声明式渲染、完整画面、高级能力和编辑器逐步推进，各子阶段独立验证。光追的 AS/Ray Query、TraceRays 和效果集成分别交付；间接提交、GPU 剔除、CPU 并行录制、GPU 多队列和内存 Alias 也分别验证。阶段完成后在计划中保留简短结果和验证入口，把长期有效的接口与使用说明移入 docs 和 manual。

## 验证与展示

CPU 逻辑测试集中在 Render Graph 的依赖、资源版本、剔除、生命周期、多队列 Alias 合法性，以及 Shader 缓存和材质布局。RHI 小场景验证 Compute 写后采样、间接参数写后执行、AS 构建后读取、跨队列传递、延迟销毁和连续 resize。

画面回归固定场景、相机、随机序列和曝光。同一后端检查回归，跨后端使用明确误差阈值；不要求逐像素相同。光追路径同时检查累积失效、材质支持范围和静态/动态场景更新。

性能测量记录 GPU、驱动、分辨率、配置、CPU/GPU 帧时、Pass 耗时和内存。比较 CPU 与 GPU 剔除、单队列与异步调度、资源复用前后的收益；功能开关能够回到基线。调试层开销与正式性能数据分开说明。

项目展示最终应包含可运行包、演示场景、架构说明、Render Graph 调试输出和 PIX/RenderDoc Capture。求职讲解从画面出发，能够追踪到 Shader 接口、场景数据、屏障和 GPU 提交。

## 参考项目与设计取舍

- [Unity ShaderLab Properties](https://docs.unity3d.com/6000.0/Documentation/Manual/SL-Properties.html)：参考 Shader 暴露属性和材质数据的使用方式。
- [Unity Render Graph](https://docs.unity3d.com/6000.0/Documentation/Manual/urp/render-graph-introduction.html)：参考声明式访问和图管理资源的工作流；本文的并行调度规则是 RenderLab 的设计。
- [O3DE Material Type](https://docs.o3de.org/docs/atom-guide/look-dev/materials/material-type-file-spec/)：参考属性 Schema 和 Shader 输入映射。
- [NVRHI](https://github.com/NVIDIA-RTX/NVRHI)：研究显式 API 绑定、资源生命周期和后端边界，自行实现 RenderLab 所需的 RHI。
- [Falcor](https://github.com/NVIDIAGameWorks/Falcor)：参考可组合 Render Pass 与渲染实验工作流。
- [Khronos Ray Tracing Guide](https://docs.vulkan.org/guide/latest/extensions/ray_tracing.html)：用于核对加速结构、Ray Query、TraceRays 与同步边界。
- [Microsoft Indirect Drawing](https://github.com/microsoft/DirectX-Specs/blob/master/d3d/IndirectDrawing.md)：用于核对间接命令语义与跨后端公共范围。
- [Unreal RDG](https://dev.epicgames.com/documentation/en-us/unreal-engine/render-dependency-graph-in-unreal-engine)：参考延迟执行、参数生命周期和声明式依赖。
- [Filament FrameGraph](https://google.github.io/filament/notes/framegraph.html) 与 [Material Guide](https://google.github.io/filament/main/materials.html)：参考小型图模型、材质定义和变体边界。
- [pbrt GPU Rendering](https://pbr-book.org/4ed/Wavefront_Rendering_on_GPUs/Mapping_Path_Tracing_to_the_GPU)：参考离线积分器的 GPU 数据组织，避免把实时 Pass 和逐路径调度强行统一。

开发 GPU、驱动、SDK 与 Shader 编译器通过基础设备报告和双后端最小样例验证。最小 RHI 的具体接口与限制见 [M1 RHI](../docs/m1-rhi.md)，各阶段实际完成状态与硬件证据以 [阶段计划](phaseplan.md) 为准。
