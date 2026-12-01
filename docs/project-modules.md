# 项目原生渲染模块

模块注册入口为 `renderlab_project_module_v1`，定义见 `src/renderer/project_module.h`；返回的静态描述包含模块 ID、节点及管线。管线当前声明 Forward 基底和有序节点 ID，可引用同一加载集合中其他模块的节点。ID 限于 128 字节以内的小写 ASCII 字母、数字、`.`、`-`、`_`。注册器拒绝缺失入口、版本或构建配置不匹配、重复 ID、无效描述和缺失节点；一次加载集合失败不发布部分注册结果。

模块可额外导出 `renderlab_project_pipeline_table_v1`，提供 C++ 构图回调与管线 ID。
`RENDERLAB_PROJECT_EMPTY` 不构建内置渲染阶段；`RENDERLAB_PROJECT_FORWARD`、
`RENDERLAB_PROJECT_DEFERRED`、`RENDERLAB_PROJECT_RAYTRACING` 和
`RENDERLAB_PROJECT_PATHTRACING` 先构建对应内置管线，回调在其后声明项目图工作。
旧的节点列表和描述格式继续有效。回调通过借用的
`renderer::ProjectPipelineContext` 获取本帧 `Graph`、`RenderFrame` 和 `Runtime`，使用
现有 Graph API 按名称创建或获取资源并声明读写，然后调用 `SetOutput` 指定最终纹理。
输出必须存在、与视口尺寸相同且为 `RGBA32F`；缺失或不合格会拒绝该管线。宿主负责显示、
输出导出和图提交，Graph 负责资源依赖与同步。构图 Context、Frame 和图句柄不能跨帧保留，
延迟回调只能按值捕获所需数据；管线模块随图和 GPU 在途提交保活。

构图 Context 的 `Project()` 提供本项目的根目录和资源路径，`ShaderTarget()` 标识当前设备
所需的 DXIL 或 SPIR-V，`Scene()` 是当前场景的只读提取快照。它们只在当前构图回调中借用；
延迟回调必须按值捕获所需数据。项目可按需链接 `renderlab_shader` 编译自己的 HLSL，
`sample/Experiment/ExperimentSource/shaders/experiment.hlsl` 展示读取 Deferred 的
`GBuffer.AlbedoMetallic`、项目参数和跨帧纹理历史的 Compute 节点；后续帧增加可见的红色
时序信号，以便观察历史复用。示例 revision 包含参数、视图矩阵和实例身份/变换，不能
检测材质或几何文件原地变化，项目必须自行决定所有语义失效条件。示例首次使用时同步编译，之后由 `HotComputePipeline` 跟踪 HLSL 入口和 include，在后台编译候选；布局兼容且项目图成功提交后切换，失败保留旧程序。Editor 对当前项目管线轮询并在候选就绪时请求新帧，错误写入日志；暂停时等待恢复或单步。Player 在示例构图时轮询。此能力目前仅覆盖接入该接口的 Compute Shader，布局变更须重建项目管线。`example.rayquery` 使用 Ray Tracing
基底，从 `Frame().rayTracing` 获取场景加速结构、Graph 存储名称和参数范围，声明 AS、
`CameraDepth`、`GBuffer.NormalRoughness` 的读取后执行项目 HLSL 中的 Ray Query。
当前光追基底要求宿主现有的光追能力检查，GBuffer 与光追参数布局是同构建的内部契约，
并不等同可独立组合的全部内置阶段；内置光追工作也可能产生额外开销。

项目可包含 `renderer/project_ray_scene.hpp` 并从借用的 `RenderFrame` 构造
`ProjectRayScene`。`HasAcceleration()` 检查场景 TLAS 和其 Graph 存储名称是否可用；
`Acceleration()`、`Storage()` 在不可用时抛出 `logic_error`。TLAS 使用前仍须在本帧
Graph 中以 `AccelerationStructureRead` 声明对应存储的读取，并按值捕获需要的对象。
`HasSurfaces()` 表示宿主已准备五个表面 Buffer、材质图集和采样器；`SurfaceBuffers()`
依次返回顶点、索引、网格、实例、材质，`SurfaceAtlas()` 与 `SurfaceSampler()` 返回
该图集及采样器。各资源仍须按其 Graph 名称、访问类型和范围声明读取。该视图只借用
本帧数据，不可跨帧保存；视图本身不触发资源准备。内置反射/路径追踪和下述表面请求
可准备这些数据。纹理图集、材质和数据布局沿用内置光追的限制。HLSL 包含
`RaySurface.hlsli` 前定义 `RENDERLAB_RAY_QUERY_SURFACE`，即可调用
`EvaluateRaySurfaceData` 并显式传入实例、三角形、重心坐标、世界/物体变换及射线方向；
光追命中着色器继续使用原来的 `EvaluateRaySurface` 包装。项目负责绑定表面 Buffer、
图集和采样器及声明 Graph 读取。

表面可用时 `SurfaceRevision()` 和 `AtlasRevision()` 分别标识本 Renderer 会话中打包
的几何/实例/材质 Buffer 与材质图集版本；版本改变表示依赖它们的历史应重新评估。
未准备表面时访问会抛出 `logic_error`。这些值只反映 Renderer 已准备的数据，不承诺
检测尚未重新加载的外部文件，也不包含相机、对象变换、光照或环境；项目仍须为这些
输入建立历史失效条件。版本值不可在不同 Renderer 会话间比较。
`AccelerationRevision()` 标识本帧准备的 TLAS 版本；实例变换、实例 mask、成员关系或
底层 BLAS 更换导致 TLAS 重建时会改变。复用已提交 TLAS 时保持不变；失败帧不发布新
TLAS，后续重试的版本可以跳号。它不包含材质着色、相机或光照，仍须结合其他条件使用。

项目 C++ 管线描述的 `requirements` 可按位声明
`RENDERLAB_PROJECT_REQUIRE_ACCELERATION_STRUCTURE`、`RENDERLAB_PROJECT_REQUIRE_RAY_QUERY`
和 `RENDERLAB_PROJECT_REQUIRE_RAY_TRACING_PIPELINE`。省略尾部初始化时为零；旧式节点
列表和 C# Forward 描述没有额外需求。模块注册拒绝未知标志；Renderer 在验证配置及实际
构帧时检查 Runtime 已启用的能力并报告缺少的功能。标志分别声明，Ray Query 项目需同时
声明它实际使用的加速结构需求。这三个标志不创建设备、不启用新特性，也不准备场景
资源；当前宿主创建设备的能力策略和内置基底各自的检查仍然生效。

`RENDERLAB_PROJECT_CONTINUOUS` 声明项目管线需要持续帧；Editor 在视口可见且未暂停时持续提交，不受静止按需重绘的 Idle 限制。切离该管线后恢复普通调度；此标志本身不控制帧率或实现累积。

`RENDERLAB_PROJECT_REQUIRE_SCENE_ACCELERATION` 另外请求当前帧场景 TLAS，隐含
Runtime 加速结构能力检查。它与项目自有的 Ray Query/TraceRays 能力声明分别指定；空
基底可使用该资源而无需运行内置光追或 Forward Pass。BLAS/TLAS 继续由宿主准备，TLAS
只在成功提交后发布；项目必须在 Graph 中声明读取。当前跳过透明对象，拒绝 masked
材质，具体支持范围沿用现有场景 AS；该标志不准备表面 Buffer、材质图集或 GBuffer。
`RENDERLAB_PROJECT_REQUIRE_SCENE_SURFACES` 请求同一场景的 TLAS、表面 Buffer 与
材质图集，隐含加速结构能力检查；它不准备 GBuffer 或执行内置反射/路径追踪 Pass。
当前仅支持内置 Lit/Unlit 材质；其他限制和图集精度与内置光追保持一致。

`context.State<T>(instanceId, factory)` 为管线及节点实例保存项目自有状态，如 Shader 和
Pipeline；重复访问同一 ID 复用对象，类型不一致或超过 256 项会拒绝。状态归当前 Renderer
会话，切换场景或项目会释放；Graph 及在途提交仍保活模块和所需资源。它不是配置存储，
也不提供失败帧自动回滚，项目应在成功提交后发布需要事务语义的数据；跨帧图资源使用
下文的 History。项目模块必须与宿主同构建，且不得将临时图句柄放进缓存。

项目可使用 `renderer/project_compute.hpp` 的 `CreateProjectComputePipeline` 同步编译
Compute 入口并创建管线：传入完整源码路径、入口名和显式绑定布局，可指定 Shader profile；
函数使用项目的 Shader 目标、引擎公共 include 和 SPIR-V 宏。调用者可通过 `context.State`
缓存结果，仍负责布局与 Graph 资源声明。此函数在 Runtime 所有线程同步编译，不监视文件、
校验反射布局或提供热更新；需要热更新时继续使用 `HotComputePipeline` 和项目帧事务。

`renderer/project_graph_inputs.hpp` 提供 `ProjectSurfaceInputs`，按需在 Pass 上声明
`CameraDepth` 及 GBuffer 的法线/粗糙度、基础色/金属度、自发光/遮蔽读取；所需资源
尚未构建或类型不匹配时沿用 Graph 的资源名诊断。这些函数不准备资源、不保留跨帧句柄。
`UploadProjectBuffer` 将非空字节复制到本帧 Upload Buffer 并导入 Graph，调用者仍须
声明 Pass 读取及绑定；Graph 管理导入资源的生命周期。

`renderer/project_callback.hpp` 的 `InvokeProjectPipeline` 可包装项目 C 管线回调：
原样返回成功状态，将标准异常或未知异常转为失败状态和有界错误文本；空错误缓冲
可用。此包装不负责 Graph 提交或回滚，历史和 Shader 候选仍由帧事务发布。

空基底仅指不注入内置渲染阶段，当前宿主仍准备自身场景、材质、`CameraColor`、
`CameraDepth` 和显示资源，尚未开放全部内置阶段所需的独立准备；
空基底和 Path Tracing 基底目前仅支持 Final/HDR 视图。项目 Ray Tracing 管线的反射调试视图
尚未接入 Editor 配置验证；设备与场景能力仍按所选基底验证。接口与模块继续要求同一构建的 C++ ABI；回调不得抛出
异常，应以返回值和错误缓冲报告失败。`sample/Experiment/ExperimentSource/experiment.cpp` 的
`example.empty` 示例使用空基底及项目设置，并可在 Editor 管线列表中选择。

空基底项目可以链接 `renderlab_renderer`，创建 `CreatePipeline(PipelineType::Custom)`，
显式加入现有 `ShadowFeature`、`AreaShadowFeature`、`OpaqueFeature` 和
`TransparentFeature`，再以本帧 Graph 和 Frame 构图，输出 `CameraColor`。
`example.composed-forward` 使用与内置 Forward 相同的 Feature。项目也可通过
`RenderPipelineBuilder::AddBuiltinStage` 单独注册 Forward 不透明、GBuffer、光追阴影、
Deferred 照明、反射、透明和路径追踪的追踪/累积/显示阶段，沿用内置管线的阶段顺序；
透明阶段可传入前驱 Feature 名称。它不会自动添加其他阶段或准备帧输入，缺失 Feature
依赖仍由 `Create()` 诊断；`PreparationRequirements()` 汇总通过该入口注册的内置阶段
所需准备标志，可用于项目管线描述的 `requirements`。自定义 Feature 和通过 `AddFeature`
注册的阶段不自动贡献需求，项目必须合并其显式需求。阶段声明不执行资源准备或 Pass，
构图与注册必须使用一致的阶段列表；`example.composed-deferred` 展示这一用法。项目可
通过 `AddFeature` 插入自有阶段。
空基底目前沿用宿主
的 Forward 帧准备，因此此例尚不代表准备工作已按各阶段独立请求。

`RENDERLAB_PROJECT_REQUIRE_GBUFFER_INPUTS` 可在空基底中仅请求 GBuffer 绘制输入，
项目自行加入 `GBufferFeature`；它不准备 Deferred 照明 DrawPacket，也不自动执行
GBuffer 或照明 Pass。当前宿主仍有共享场景、阴影和透明等帧准备，不能将该标志视为
完全按需准备。`restirgi.direct` 使用此声明；与路径追踪输入互斥。

`RENDERLAB_PROJECT_REQUIRE_DEFERRED_INPUTS` 请求宿主准备 GBuffer 绘制和 Deferred
照明所需的帧数据。项目自行构建 GBuffer、阴影、照明和透明等阶段。此标志支持空、Deferred 和 Ray Tracing 基底。`example.composed-deferred` 展示从空基底组合这些 Feature。

`RENDERLAB_PROJECT_PROVIDE_LOCAL_LIGHTING` 配合空基底和 Deferred 输入使用。项目在
Deferred 照明前写入与视口同尺寸的线性 HDR 纹理 `Deferred.LocalLighting`，提供点灯
和矩形灯在不透明接收面上的直接光之和。Deferred 在原有位置读取该项，继续计算主方向光、
IBL、自发光和可见灯面。透明物体仍使用 Forward 照明。示例为 `restirgi.di`。

空基底项目可进一步声明 `RENDERLAB_PROJECT_REQUIRE_RAY_SHADOW_INPUTS` 和
`RENDERLAB_PROJECT_REQUIRE_REFLECTION_INPUTS`，分别准备 Ray Query 阴影与反射
Feature 所需输入。两者均要求同时声明 Deferred 输入；反射输入可单独请求，不要求
Ray Query 阴影阶段。反射要求加速结构、Ray Query 和 Ray Tracing Pipeline 能力。
标志隐含相关 Runtime 能力检查，不自动执行对应 Pass。
`example.composed-raytracing` 从空基底组合这些 Feature；反射渐进历史按项目管线及视图
隔离，切换管线不会将两套历史混用。当前组合仅允许空基底。

空基底项目可声明 `RENDERLAB_PROJECT_REQUIRE_PATH_INPUTS`，请求路径追踪的场景、
着色和历史输入，再自行加入 `PathTraceFeature`、`PathAccumulateFeature` 和
`PathDisplayFeature`；`example.composed-path` 是示例。
该需求与 Deferred、混合光追输入不能同时使用，要求设备支持加速结构、Ray Query 和
光追管线。路径累积按项目管线及视图隔离，成功提交后才发布。内置路径追踪使用相同的
三个阶段，原 `PathTracingFeature` 保留为依次构建三阶段的兼容包装；显示阶段根据已有
设置选择原始累积、空间滤波或时域重建。依赖排序、图句柄和帧借用寿命仍遵循
`RenderPipeline` 和本页契约。当前路径输入准备仍要求完整历史写入并随提交发布；仅
执行部分路径阶段的资源及提交契约尚未开放。

项目 C++ 构图回调可包含 `renderer/project_history.hpp`，通过 `context.History()` 获取当前
帧事务，按节点实例 ID 和资源 ID 调用 `AcquireTexture`。返回的 `previousValid` 为真时可
读取 `previous`；始终使用 `current` 声明本帧写入，并用 `Publish(writtenHandle)` 发布写入
后的版本。未写入或未发布会拒绝构图；previous 仅供读取。事务将资源导出为采样状态，
成功提交后才发布新历史；失败不会替换上一次提交的历史。

历史由当前项目场景的 Renderer 持有，按管线、活动相机视图、节点实例和资源 ID 隔离；
首次使用或描述变化会重建双缓冲；`revision` 变化会使历史失效。Buffer 描述兼容时保留分配，写入非当前槽，并继续按完成点同步；纹理历史在版本变化时重建。失败帧不替换已提交历史。项目负责在相机跳变、
算法或参数发生不兼容变化时增加 revision；不会自动判断画面历史是否仍有效。最多缓存
64 组纹理历史和 64 组 Buffer 历史，不自动淘汰，且受原生显存预算约束。
`AcquireBuffer` 和 `Publish` 使用相同事务与失效规则，Buffer 使用非空 Device 内存，
帧间导出为 `ShaderRead`；不支持加速结构存储或 Shader Table。
返回的 Graph 句柄和事务只能在本帧构图使用，不得跨帧保存。`example.history` 展示基本用法。

项目清单可选 `rendering`，缺失时保持原项目行为：

```json
"rendering": {
  "version": 1,
  "modules": ["Library/Modules/experiment.dll"],
  "defaultPipeline": "experiment.forward"
}
```

模块路径相对项目根目录，不能越出项目；最多 64 个且不能重复。`defaultPipeline` 使用稳定 ID，`renderlab.` 前缀保留给内置管线。SceneRenderer 加载清单中的模块并验证默认管线存在；模块是宿主进程内的原生代码。Player、Sandbox 和 Editor 使用项目默认管线；Editor 可在现有管线下拉框选择项目管线，显式 `--pipeline` 选择内置管线会覆盖默认值。宿主不会自动构建模块。

项目也可用 `RenderLab.Project.PipelineCatalog` 在 C# 中注册 Forward 管线及原生节点 ID，
通过 `Save` 生成运行描述。清单的 `rendering.pipelines` 是相对项目根目录的描述文件路径：

```json
"pipelines": "Library/experiment-pipelines.json"
```

描述格式为 `{"version":1,"pipelines":[{"id":"example.managed-blue","base":"forward","nodes":["example.clear"]}]}`。
注册器将其与模块中的管线合并；管线 ID 不得重复，节点必须由所加载的原生模块提供，
每个文件最多 256 条管线、每条最多 256 个不重复节点，文件最大 1 MiB。读取、版本、
路径、ID 或节点错误会使项目加载失败；不会发布部分注册结果。生成文件属于可重建的
Library，构建和运行之前须执行项目自己的导出程序。Editor 和 Player 读取相同文件，
不会执行 C# 代码或自动重建导出；修改描述后需重新打开项目。只有 Forward 基底，
这套接口描述节点组成和顺序，不直接在 C# 中调用 RHI 或定义 C++ 节点实现。

`RenderLab.Project.SettingsSchema<T>` 为项目配置 DTO 提供版本化值快照：公共可读写属性用
`[ProjectSetting("stable.id")]` 注册，支持 `bool`、`int`、`float`、`double` 和非空
`string`；数值可指定 `Minimum`/`Maximum`，DTO 可实现 `IProjectSettingsValidator` 做
跨字段校验。ID 使用与管线相同的小写 ASCII 规则，最多 256 项。`CreateDefaults()`
创建默认实例，`Apply` 在副本上逐层应用同版本的 `{"version":1,"values":{...}}`，
`Serialize` 输出所有字段；未知或重复 ID、错误类型、无效数值及版本不匹配会被拒绝，
原 DTO 不受影响。快照限 64 KiB。项目程序集可实现 `IProjectSettingsDefinition` 并返回
schema，在清单顶层声明：

```json
"settings": {
  "version": 1,
  "assembly": "Library/Managed/Experiment.dll",
  "entry": "Experiment.SettingsDefinition",
  "defaults": "ProjectSettings/experiment.json"
}
```

`defaults` 可省略，此时使用 DTO 构造默认值。程序集和默认值路径相对项目目录，不能越出
项目或经过符号链接。编辑器项目 scope 加载可信项目代码，合并 DTO、项目默认值和
`UserSettings/Editor/<项目 ID>/project-settings.json`；无效个人设置保留原文件并使用项目
默认值。关闭 scope 后释放 DTO 并请求卸载程序集上下文。Player 与 Editor 的原生渲染器也
读取 `defaults` 快照，项目节点从借用的 `RenderFrame::projectSettings` 访问只读值；
`ProjectSettingValue` 包含布尔、32 位整数、双精度数和字符串，整数形式的浮点数可能表示为
整数，节点应接受两种数值形式并自行验证版本、必填字段和算法范围。缺失默认文件时指针为
空，节点决定自身默认值；每帧回调不得保留借用的 Frame，延迟回调应按值捕获所需数据。
Editor 已接入配置 UI 和个人值提交：编辑后显式 Apply，原生帧确认成功后保存个人值；
Player 读取项目默认值，不读取 Editor 个人值。程序集热重载、自定义控件的卸载及剩余错误恢复
仍在验收，实施状态见 [阶段计划](../design/phaseplan.md)。

宿主可实现 `renderer::ProjectSettingsSource::Load()` 提供一份
`shared_ptr<const ProjectSettings>`，并把它赋给 `SceneRenderOptions::projectSettings`；
传空值使用项目默认快照。`JsonProjectSettingsSource` 使用现有版本化 JSON 解析，Player
默认文件和 Editor 配置提交都使用它；其他宿主可以自行提供符合相同字段、版本和值约束的
不可变快照，并负责在提交前完成校验，不要求启动 Editor 或托管运行时。来源应在加载或
配置变化时调用，不在每帧调用；帧与节点只使用已确认的快照。

`ProjectSettings` 的 `GetBool`、`GetInt`、`GetNumber` 和 `GetString` 以稳定 ID 读取：
只有字段缺失时才使用调用方提供的默认值，类型错误会抛出异常；`GetNumber` 接受整数或
有限浮点数。节点仍应检查项目 schema 版本及算法范围；若构图时拒绝值，现有项目管线错误
路径会拒绝候选帧。快照只能传递基础配置值，大数据和逐帧 GPU 数据应使用资源接口。
来源不能在发布后继续修改已返回的快照或其可变别名。

项目设置入口还可实现 `IProjectNodeSettingsDefinition`，为管线 ID、节点实例 ID 注册
显示名和独立 DTO schema；同一 DTO 类型可以注册多次。Editor 在 Project settings 中为每个
实例生成独立控件，Apply 时将项目与所有实例的值一起校验、提交并在帧确认后保存。版本化
JSON 仍使用原来的 `version`/`values`，节点字段采用带长度和 schema 版本的稳定 ID；旧的
项目级文件缺失节点字段时使用各 DTO 默认值。实例或字段被删除、版本变化后，默认不自动迁移；项目可通过下述迁移接口转换旧配置，
否则旧字段会被拒绝，个人文件保留并回退项目默认值。

C++ 项目构图回调从 `context.Frame().projectSettings` 获取快照，使用
`NodeSettingsView(*snapshot, pipelineId, instanceId, schemaVersion)` 及类型安全读取方法
获取对应实例字段。项目负责让 C# 注册的管线、实例、schema 版本和 C++ 读取使用相同 ID；
目前不会自动发现 C++ 函数中的节点实例。相同实例 ID 的不同 schema 版本被拒绝，而不是
静默使用默认值。Player 不运行 C# DTO，读取项目默认 JSON：新增节点时须同时更新或导出该
文件。`sample/Experiment/ExperimentSource/settings/ExperimentSettings.cs` 和 `experiment.cpp` 展示
`example.empty` 管线中两个同类型实例的参数。

Editor 的 Project settings 面板提供 Scene override 开关：关闭时编辑项目个人值；开启时
编辑当前场景的值。场景值继承项目个人值，只保存与其不同的字段；关闭后场景数据保留，
重新开启时恢复。开关和 Apply 的结果在原生确认成功提交帧后才保存；切换范围会丢弃未应用
的编辑，Defaults 在场景范围恢复继承的项目值。场景文件按项目 ID 和场景 ID 隔离，损坏或
不兼容时保留文件并回退项目值。场景覆盖属于 Editor 个人设置，Player 继续读取项目默认值，
不读取 Editor 的个人设置或场景覆盖。

项目入口可选实现 `IProjectSettingsMigration.Migrate`。Editor 在个人设置、场景覆盖或预设不能通过当前
schema 校验时调用它，传入原始 JSON；返回 `null` 表示不支持迁移，否则返回当前 schema 的
完整或部分快照（包括需要变更的节点实例字段 ID）。结果仍经过 schema 校验；失败时个人
文件保留并使用项目默认值，预设加载失败也不修改现有值。迁移本身不写文件，只有用户提交的
值被原生帧确认应用后才保存个人设置。项目默认文件和独立 Player 不执行 C# 迁移，项目需
自行更新运行用的默认快照。

模块需与宿主使用同一 RenderLab 源码、MSVC 编译器、CRT 和 Debug/Release 配置构建。入口是 C ABI；调用节点时，Graph、RenderFrame 和 Runtime 是同构建的借用 C++ 对象，不构成跨版本 C++ ABI。版本检查包含显式模块/Graph ABI、MSVC 版本、CRT 和迭代器调试级别，但不能自动证明源码或所有编译选项一致；这些接口变化时必须同步提升 Graph ABI 并重编模块。`RenderFrame::submissionIndex` 按 renderer 的成功场景提交递增，可配合项目历史拒绝跳过的帧。当前 Graph ABI 为 20，旧版模块需要重新编译。节点回调返回零表示成功，失败通过有界 UTF-8 缓冲报告，不得向宿主抛异常。

`ProjectModules` 拥有模块 DLL，查询返回的引用和函数指针仅在该对象存活期间有效。`SceneRenderer` 持有模块，并让项目图及其提交保留模块：图的回调和资源销毁后、在途命令退休后才释放相应所有权，包括构图或提交失败路径。调用方仍须遵循 Runtime 的线程及 GPU 资源退休契约；设备丢失恢复不在本次验证范围。节点不得跨帧保留临时 Graph、帧引用或 Graph 句柄；Graph 内回调需按值捕获所需数据并遵循 Graph/RHI 资源所有权约定。

`SceneRenderer` 的 `SceneRenderOptions.projectPipeline` 可指定已注册项目管线。旧式节点列表使用 Forward 基底，按节点声明顺序插入 Pass；构图表的基底与输出规则见上文。Graph 负责依赖、剔除和同步，顺序边不会保活无输出的 Pass。节点失败或管线不存在会报告错误；项目自定义设备能力声明尚未提供。

`sample/Experiment/ExperimentSource` 是项目自行提供 CMake 目标和节点的可运行示例，通过可选的 `RENDERLAB_PROJECT_SOURCE_DIR` 加入同一引擎构建；该目录中的 CMake 脚本会在配置时执行，只应指定可信项目。`example_project_all` 构建并部署示例的 C++ 模块和 C# 设置程序集，`example_project` 保留原生构建入口；示例清单引用项目默认快照和设置程序集。构建与运行步骤见 [手册](../manual/build.md#项目渲染模块示例)。Editor 的 File / Build and Reload Project 可执行项目清单的 `reload` 声明，构建成功后重建当前项目会话；仅支持声明的原生模块，C# 设置程序集构建/重载不在此入口范围内。构建命令在项目根目录运行，获得环境变量 `RENDERLAB_RELOAD_DIR`，必须把候选模块写入该空目录，不得覆盖活动 DLL。声明包含 `version: 1`、可执行文件 `command`、逐项传参的 `arguments`，以及 `artifacts` 数组：每项 `candidate` 相对候选目录，`module` 必须是 `rendering.modules` 中声明的项目相对路径。`reload.buildOnOpen: true` 显式启用 Editor 打开项目时的候选构建；未声明时沿用原有行为。
Editor 向构建进程传递 `RENDERLAB_RELOAD_CONFIGURATION`（Debug 或 Release）和可用时的
`RENDERLAB_EDITOR_NATIVE_DIR`，供项目选择匹配宿主的构建树及依赖。构建失败前不会关闭
当前会话；候选加载或首帧失败时恢复原项目 DLL，切换项目时恢复前一会话。关闭 Editor 会
取消构建并终止子进程树。构建命令由项目提供，打开时会自动执行，必须只打开可信项目。

ReSTIR GI 项目启用了打开时构建与 C++ 源码监听，候选模块在独立 Debug/Release 构建树
中生成，不由 VS Editor 构建硬编码。当前模块仍与同构建的引擎静态库链接，尚不是稳定的
独立 SDK；ReSTIR GI 的 HLSL 尚未接入 Shader 热更新，重新打开项目会重新加载 Shader。

项目可在 `reload.watch` 中声明项目根目录内的源码目录，例如 `"watch": ["ExperimentSource"]`。Editor 打开项目后递归监听 C/C++ 源文件、头文件和 CMake 文件；保存安静 750 ms 后自动构建并重载，连续保存会合并。HLSL 和 C# 不触发此构建，项目内 Shader 使用自己的热更新路径。构建期间再次修改时丢弃候选并重新构建；失败保留旧会话并在状态栏和 Log 报告，下一次修改后重试。项目切换时更换监听目录；源码目录应排除构建输出。监听器异常写入 Log，外部依赖和引擎目录未被声明时不会触发构建；修改监听声明后需要重新打开项目。可继续使用手动构建入口。

编译完成并检查产物后，Editor 备份活动模块，关闭项目及视口以退休 GPU 工作，替换 DLL 并重开当前场景；此前所选管线成功提交首帧后视为成功。构建失败时活动会话继续运行；替换、加载或首帧失败时关闭候选、恢复旧 DLL 并尝试重开旧项目。回滚也失败时保留临时备份并在错误中报告位置。重载不保留项目 C++ 对象和时域历史；尚不支持自动迁移、同名原生依赖的独立换代或应用崩溃中断时的自动恢复。

独立 DLL 的图执行测试在 `tests/project_render_fixture.cpp`；注册测试在 `tests/project_module_fixture.cpp`。构建 `renderlab_project_render_tests`、`renderlab_project_module_tests` 后，运行 `ctest -R "^(project_module.contracts|gpu\.(dx12|vulkan)\.project_render)$" --output-on-failure`。
