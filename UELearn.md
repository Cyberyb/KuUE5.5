# UELearn: FDeferredShadingSceneRenderer::Render() 流程梳理

> 说明：仅基于 `FDeferredShadingSceneRenderer::Render(FRDGBuilder& GraphBuilder)` 本层函数进行梳理，不深入其内部函数实现。源码位置：`Engine/Source/Runtime/Renderer/Private/DeferredShadingRenderer.cpp`。

## 目标与视角
- 关注“这一层函数做了什么、按什么顺序做、关键分支是什么”。
- 不展开各子函数内部细节，只描述它们在本函数中的调用时机与作用。

## 总览（一句话）
该函数组织了整帧的 RDG 渲染流程，从视图/资源初始化、可见性/深度预通过、BasePass、光照与阴影、体积/雾/云、半透明与后处理，到最终输出与收尾，并根据 `RendererOutput`、Nanite/Lumen/RT/Forward 等条件分支调整路径。

## 关键分支与全局状态（本函数内的“开关”）
- `RendererOutput`：决定走全流程（FinalSceneColor）、仅 BasePass、或仅 DepthPrepass。
- `bNaniteEnabled`：Nanite 可见性、渲染、可视化与流式更新。
- `bHasRayTracedOverlay`：存在 RT 覆盖时跳过部分传统路径。
- `bUseVirtualTexturing`：VT 的 Begin/End 更新与反馈。
- `bRenderDeferredLighting` / `IsForwardShadingEnabled`：决定 Deferred/Forward 路径的核心差异。
- `bShouldRenderVolumetricFog/Cloud`、`bShouldRenderTranslucency` 等：控制体积、雾、云、半透明。

## 流程梳理（按帧阶段）

### 0) 早退与全局准备
- 若 `ViewFamily.EngineShowFlags.Rendering` 关闭，直接返回。
- 根据 `RendererOutput` 以及 Nanite/RT 覆盖状态设定路径。
- 启动捕获、GPU 统计范围、RT 几何构建（仅 FinalSceneColor）。
- `OnRenderBegin` 以及 GPUScene/VT/Lumen 临时结构准备。
- 初始化系统纹理、提交最终管线状态。

### 1) 天空、Lumen、Nanite 可见性预备
- FinalSceneColor 下：
  - 更新天空大气（影响太阳光色）。
  - 初始化/更新 Lumen 场景与 VSM 开关。
- Nanite：准备可见性查询与视锥集合。
- 开始 ShaderPrint 视图范围。

### 2) 场景依赖更新与 RT 预备
- 准备 Distance Field、ShadingEnergy、Glint LUT。
- ShadowSceneRenderer BeginRender。
- RT：初始化标志、GatherInstances、准备 RT decals、LightFunction map 等。
- FX 系统 PreRender；GPUScene 动态数据上传与调试渲染。

### 3) View 初始化与可见性
- 计算 GBuffer/深度策略与 EarlyZ 相关标志。
- `BeginInitViews`、`EndInitViews` 包裹可见性/剔除与 ViewRelevance。
- Substrate 初始化（即便未启用）。
- HairStrands 书签任务准备。
- SkyAtmosphere LUT 若在 BeforePrePass，先生成。
- WaterInfo 纹理。

### 4) Depth PrePass + Velocity + Nanite（封装于 RenderPrepassAndVelocity）
- 清深度/模板；执行 PrePass 或 HMD mask。
- 若 `DDM_AllOpaqueNoVelocity`：用 Velocity 补全 EarlyZ。
- Nanite 渲染（若启用）。
- 建立 SceneDepth/PartialDepth 与 SceneTexture Uniform。

### 5) CustomRenderPass（如有）
- 自定义 RenderPass 也走 PrePass/BasePass/拷贝目标流程。
- 每个 Pass 完成后恢复 SceneTexture Uniform。

### 6) 进入主渲染路径（根据 RendererOutput）
#### A. DepthPrepassOnly / BasePass
- 可选：SingleLayerWater 预深度。
- BasePass：设置 SceneColor、执行 `RenderBasePass`。
- 可选：SingleLayerWater 渲染。
- 生成/更新 Occlusion（早或晚）。
- 提交 Nanite Streaming 请求。
- 复制 SceneCapture 到目标。

#### B. FinalSceneColor（完整路径）
- 计算光源并生成 LightGrid。
- LightFunctionAtlas；初始化体积云、Sky LUT（按 PassLocation）。
- DistanceField 阴影/本地雾体积/体积 RT 初始化。
- CustomDepth（BeforeBasePass）。
- 更新 Lumen Scene。
- Forward 路径：提前渲染阴影、雾与毛发预处理。
- Deferred 路径：DBuffer/Decal 前置组合。

### 7) BasePass + 关键后处理（FinalSceneColor）
- BasePass（若非 RT 覆盖），必要时 Resolve 深度。
- Nanite 可视化/统计。
- 组装 GBuffer/Velocity/SceneTextures Uniform。
- 可能二次 Occlusion。
- Hair、异构体积、Substrate 分类与 DBuffer。
- 处理 LightingChannels；SingleLayerWater 预深度；进入“阴影/Lumen/雾”阶段。

### 8) 阴影、Lumen、Fog、Lighting 主阶段
- Dispatch 异步 Lumen 间接光。
- 渲染/等待 ShadowDepth（含 VSM）。
- Deferred Lighting：
  - 渲染间接光/SSAO、Lights、MegaLights、反射与天空光、Subsurface。
- Forward 或 Hair-only lighting 分支。
- 体积雾、异构体积。

### 9) 体积云与环境（FinalSceneColor）
- 体积云 RT 生成、重建与合成（根据 async/visualize）。
- Light shafts、天空大气、雾与本地雾体积合成。
- SingleLayerWater 主渲染与深度替换。

### 10) 半透明与后处理前阶段
- 计算曝光；Opaque FX；PostOpaque 扩展。
- Hair 合成（Before/After translucent）。
- 半透明：
  - RT 半透明 / FrontLayer / OIT 排序 / Distortion / 透明速度。
- Debug 相关可视化（VSM/Hair/DistanceField 等）。

### 11) Post Process 与收尾
- Resolve SceneColor，调用 PostProcessing（DebugView 或标准链）。
- Lumen 反馈收尾、VRS 预览、PostRender 扩展。
- 多 GPU 传输（如启用）。
- `OnRenderFinish`、SceneTexture 抽取、Substrate/Hair/Volumes PostRender。
- 清理 PrevViewInfo，结束 Nanite 可见性、OcclusionQuery EndFrame。

## 渲染逻辑分析（高层）
- **RDG 驱动**：全流程以 `FRDGBuilder` 组织，每个阶段通过 Pass 串联与依赖控制。
- **资源与状态分层**：
  - 先建立视图/场景纹理、再进行 PrePass/BasePass、再进行光照与后处理。
  - `SceneTextures.SetupMode` 在流程中多次升级（Depth → SceneColor → GBuffer → All）。
- **关键系统插入点**：
  - Nanite：PrePass 后执行 raster、BasePass 前后插入可视化与统计。
  - Lumen：在天空 LUT 准备后更新场景，再在 BasePass 后/Lighting 阶段使用。
  - VSM/Shadow：在 BasePass 前后根据 Forward/Deferred 决定执行时机。
  - 体积云/雾：与光照、半透明存在严格的依赖与合成顺序。
- **输出分支清晰**：
  - `DepthPrepassOnly`、`BasePass` 与 `FinalSceneColor` 三条主路径。
  - RT 覆盖路径会跳过部分传统渲染阶段以避免重复。

## 简化时间线（FinalSceneColor）
1. RenderBegin/VT/Lumen/Nanite 可见性准备
2. InitViews / GPUScene 更新 / Sky LUT（条件）
3. PrePass + Velocity + Nanite
4. LightGrid / Sky/Cloud/Shadow 前置准备
5. BasePass + GBuffer + Lumen 更新
6. ShadowDepth + Deferred Lighting（或 Forward）
7. Fog/Cloud/Water 合成
8. Translucency + Distortion + Hair
9. PostProcess + Resolve + 收尾

## 注记
- 本文不展开内部函数实现，适合快速把握渲染顺序与关键条件。
- 若需深入某一阶段，可在此基础上选择对应调用点进一步追踪。

## Task Index

- [任务一：新增支持距离动态实例数量的 Primitive](Primitive.md)
- [任务二：新增用于法线外扩描边的 Mesh Pass](MeshPass.md)

## 任务三：总结 UE Primitive 与 Mesh Pass 相关设计
