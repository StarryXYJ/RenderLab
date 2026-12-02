# 默认场景项目

打开 `sample/Scenes/RenderLab.rlproject`，在 Editor 的 **Scene / Open Scene** 选择场景。项目使用内置管线；场景与管线并非都兼容，具体限制见各功能说明。

| 场景 | 内容 |
| --- | --- |
| Main | 原始立方体、球和自定义 Copper Shader |
| Pbr | 金属、非金属材质球和贴图 |
| Shadow | 不透明、Masked、透明物体及方向光阴影 |
| RayTracing | 不透明参考场景，默认启动场景 |
| PathTracingGallery | 多实例路径追踪参考场景 |
| CornellBox | Cornell Box 风格室内场景及矩形顶灯 |
| LightStress | 145 个网格、两盏矩形灯、八盏点灯和一盏方向光 |

Player 和 Sandbox 可通过 `--scene` 指定相对于 `Assets` 的场景路径或场景 UUID，例如：

```powershell
./out/build/windows-release/renderlab_player.exe --backend dx12 --project sample/Scenes/RenderLab.rlproject --scene Pbr.scene
```

省略 `--scene` 时使用项目的启动场景。Editor 可切换场景并记住上次成功打开的场景；Cornell Box 的间接照明需选择 Path Tracing。场景和管线的操作与限制见 [构建手册](../../manual/build.md)。

## Cornell Box

该场景是自主搭建的 Cornell Box 风格近似，包含红绿侧墙、漫反射及金属物体和单面矩形顶灯，并非原始场景的精确复现。Path Tracing 对灯面和 BSDF 联合采样；低样本可能有噪声，显示降噪有偏差。当前至多四段路径，支持不透明几何。

## 多物体光照压测

LightStress 包含 145 个网格、两盏矩形面光源、八盏点光源和一盏方向光。矩形灯最多同时启用两盏，点灯最多八盏；光栅及透明物体的点灯目前没有阴影。运行命令和验证限制见 [构建手册](../../manual/build.md#多物体光照压测)。

[参数与渲染模块实验项目](../Experiment/Experiment.rlproject) 独立于本项目，构建步骤见[手册](../../manual/build.md#项目渲染模块示例)。
