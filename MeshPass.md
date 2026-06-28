# 任务二：新增用于法线外扩描边的 Mesh Pass


## 实现难度评估

综合难度：**中高，约 7/10**。

法线外扩本身并不复杂，Vertex Shader 中的核心计算只是把顶点沿世界空间法线移动一段距离：

```hlsl
ExpandedWorldPosition = WorldPosition + WorldNormal * OutlineWidth;
```

真正的难点在于把它作为一个完整的 UE Mesh Pass 接入现有渲染框架，并且只让任务一新增的 `UDistanceInstanceMeshComponent` 进入该 Pass。需要同时处理：

- 在 `EMeshPass` 中声明新 Pass，并更新 Pass 名称和数量检查。
- 实现新的 `FMeshPassProcessor`，把已有 `FMeshBatch` 转换成使用描边 Shader 和特殊 Rasterizer State 的 `FMeshDrawCommand`。
- 让动态 Mesh 可见性阶段为目标 Primitive 设置新 Pass 的 `PassMask`。
- 编写兼容 `FInstancedStaticMeshVertexFactory` 的 Mesh Material Shader，继续使用任务一已有的 instance transform 和 instance count。
- 将每个 Primitive 的描边宽度、颜色从组件复制到 SceneProxy，再绑定到 Shader。
- 在 Deferred Renderer 的正确阶段创建 RDG Raster Pass，读取 SceneDepth 并写入 SceneColor。
- 正确设置 Front Face Cull、Depth Test、Depth Write 和 Blend State，形成 inverted hull 描边。
- 扩大 Primitive Bounds，避免外扩后的轮廓在视锥边缘被提前裁掉。

任务一已经完成了 `UDistanceInstanceMeshComponent -> FDistanceInstanceMeshSceneProxy -> 动态 FMeshBatch` 路径，因此实例数据、LOD、Section 和距离实例数量可以继续复用，不需要重新实现一套实例 Vertex Factory。这显著降低了任务二的工作量。

## 第一版目标边界

第一版建议严格限制范围，先完成一个可以验证 Mesh Pass 全链路的版本：

- 只支持 Deferred Shading Path。
- 只支持 SM5 及以上。
- 只支持任务一的 `UDistanceInstanceMeshComponent`。
- 只支持非 Nanite ISM 路径；组件使用 Nanite Mesh 时暂时不绘制描边。
- 只支持 Opaque 和 Masked 材质。
- 复用任务一每个 View 实际提交的 LOD、Section 和 `NumInstances`，描边实例数必须与主体一致。
- 使用固定世界空间宽度，单位为 cm。
- 每个组件支持开关、描边宽度和描边颜色。
- 描边 Pass 默认不写 SceneDepth，只读取已有 SceneDepth，并直接写入 SceneColor；可通过组件开关选择是否把外扩壳体写入主 SceneDepth。
- 暂不支持 Translucent、Forward、Mobile、Nanite、Ray Tracing、阴影 Pass 和屏幕空间恒定像素宽度。

第一版的判断标准是：只有 `UDistanceInstanceMeshComponent` 出现描边；移动相机时，主体和描边使用相同的动态实例数量；关闭组件开关后，新 Pass 不再为它生成有效 Draw Command。

## 推荐实现结构

推荐使用“SceneProxy 提供描边属性，SceneVisibility 决定 PassMask，MeshPassProcessor 负责筛选和构建命令”的结构：

```text
UDistanceInstanceMeshComponent
-> FDistanceInstanceMeshSceneProxy
-> GetDynamicMeshElements() 提交原有 FMeshBatch
-> SceneVisibility 为目标 Proxy 设置 NormalOutline PassMask
-> FNormalOutlineMeshProcessor::AddMeshBatch()
-> FNormalOutlineVS / FNormalOutlinePS
-> FParallelMeshDrawCommandPass
-> RDG Raster Pass 写入 SceneColor
```

不建议在 Renderer 中通过组件 UObject、类名字符串或 `GetTypeHash()` 判断目标类型。Renderer 运行在渲染线程，不应该访问组件 UObject；类型哈希也不适合作为功能接口。

建议在 `FPrimitiveSceneProxy` 增加默认关闭的轻量虚函数接口，例如：

```cpp
virtual bool ShouldRenderNormalOutline() const { return false; }
virtual float GetNormalOutlineWidth() const { return 0.0f; }
virtual FLinearColor GetNormalOutlineColor() const { return FLinearColor::Black; }
```

然后只在 `FDistanceInstanceMeshSceneProxy` 中 override。这样 Renderer 可以通过稳定的 SceneProxy 接口完成 Pass 筛选和 Shader 参数绑定，其他 Primitive 默认不受影响。

## 计划新增和修改的主要文件

新增：

```text
Engine/Source/Runtime/Renderer/Private/NormalOutlineRendering.h
Engine/Source/Runtime/Renderer/Private/NormalOutlineRendering.cpp
Engine/Shaders/Private/NormalOutlinePassShader.usf
```

修改：

```text
Engine/Source/Runtime/Engine/Classes/Components/DistanceInstanceMeshComponent.h
Engine/Source/Runtime/Engine/Private/Components/DistanceInstanceMeshComponent.cpp
Engine/Source/Runtime/Engine/Public/PrimitiveSceneProxy.h
Engine/Source/Runtime/Renderer/Public/MeshPassProcessor.h
Engine/Source/Runtime/Renderer/Private/SceneVisibility.cpp
Engine/Source/Runtime/Renderer/Private/DeferredShadingRenderer.h
Engine/Source/Runtime/Renderer/Private/DeferredShadingRenderer.cpp
```

最终插入点也可能位于已有的 Deferred 渲染阶段实现文件中。原则是描边应在不再被后续不透明光照覆盖、且仍早于 Translucency/Post Process 的阶段写入 SceneColor。

## 新增 Mesh Pass 通用步骤

新增 Mesh Pass 的核心不是“多写一个 Draw Call”，而是把目标 Primitive 从可见性计算、MeshBatch 收集、DrawCommand 构建到 RDG 执行阶段完整接入。可以把流程理解为：

```text
PrimitiveSceneProxy / FPrimitiveSceneInfo
-> Visibility / Mesh Relevance
-> EMeshPass::Type + PassMask
-> FMeshPassProcessor::AddMeshBatch()
-> FMeshDrawCommand
-> FParallelMeshDrawCommandPass
-> Renderer RDG Pass
```

### 步骤 1：先定义 Pass 的职责和边界

实现前必须先明确这个 Pass 解决什么问题，以及不解决什么问题。至少需要确定：

- 渲染路径：Deferred、Forward、Mobile 是否都支持。
- 执行视图：Main View、Shadow View、Reflection Capture、Scene Capture 是否需要参与。
- 输入对象：哪些 Primitive 或哪些材质会进入该 Pass。
- 几何来源：复用已有 `FMeshBatch`，还是单独生成特殊 Mesh。
- Render Target：写入 `SceneColor`、自定义 Texture、GBuffer，还是只写 Depth/Stencil。
- Depth/Stencil 策略：读取已有深度、写入深度、只写 Stencil，或完全关闭。
- Blend 策略：覆盖、Alpha Blend、Additive，还是自定义混合。
- 材质范围：Opaque、Masked、Translucent 是否支持。
- 静态缓存：是否支持 Static Mesh Draw Command 和 PSO Precache。
- 特殊路径：Nanite、Ray Tracing、Virtual Shadow Map、Instanced Stereo 是否需要处理。

边界越清楚，后续代码判断越稳定。第一版建议只选择一个最小闭环，例如 Deferred + Main View + Dynamic Mesh + Opaque/Masked。

### 步骤 2：让渲染线程拿到稳定的 Primitive 状态

Renderer 不应该直接访问组件 UObject，也不应该依赖类名字符串判断目标类型。推荐把 Pass 需要的开关和参数复制到 `FPrimitiveSceneProxy` 或其派生类中，并提供渲染线程可读的接口。

常见做法是：

- 组件上保存编辑器和运行时属性。
- 组件创建 SceneProxy 时，把属性复制到 Proxy。
- `FPrimitiveSceneProxy` 提供默认关闭的虚函数或轻量查询接口。
- 目标 Proxy override 这些接口。
- 属性变化后调用 `MarkRenderStateDirty()` 或使用合适的 Render Command 同步。
- 如果 Pass 会扩张几何范围，需要同步扩张 Primitive Bounds。

这样做可以保证 Pass 筛选、Shader 参数绑定和渲染线程访问都不依赖游戏线程对象生命周期。

### 步骤 3：注册新的 `EMeshPass`

在 `EMeshPass::Type` 中增加新枚举后，需要同步更新所有依赖 Pass 数量和名称的代码。通常包括：

- `EMeshPass::Type` 枚举值。
- `GetMeshPassName()`。
- `EMeshPass::Num` 相关 static assert。
- 依赖 Pass 数组大小的编译检查。
- MeshPassProcessor 注册宏。

注册时需要选择 Shading Path 和 Pass Flags，例如是否属于 `EMeshPassFlags::MainView`。如果第一版只处理动态 Mesh，可以先不接 Cached Mesh Draw Command；如果要支持 Static Relevance，则还要补齐缓存命令构建、无效化和 PSO Precache。

### 步骤 4：在可见性阶段设置 `PassMask`

这是新增 Mesh Pass 最容易漏掉的环节。`FMeshPassProcessor` 不会主动扫描所有 Primitive；只有可见性阶段把某个 `FMeshBatch` 的 `PassMask` 标记到目标 Pass，它才会被送入对应 Processor。

动态 Mesh 通常在 `SceneVisibility.cpp` 的动态 Mesh relevance 计算中处理：

```cpp
if (ShouldRenderMyPass(PrimitiveSceneInfo, View))
{
	PassMask.Set(EMeshPass::MyPass);
	View.NumVisibleDynamicMeshElements[EMeshPass::MyPass] += NumElements;
}
```

判断条件至少应包含：

- 当前 Shading Path 是否支持。
- Primitive 是否有 Draw Relevance。
- Primitive 是否属于当前 Pass 的目标对象。
- 材质或 MeshBatch 是否可用于该 Pass。
- 当前 View 是否允许执行该 Pass。
- Nanite、Editor-only、Selection、Hidden 等特殊状态是否需要排除。

如果该 Pass 支持静态 Mesh，还需要处理 Static Mesh relevance、Cached Draw Command 和相关 invalidation，而不能只改动态路径。

### 步骤 5：编写 Pass Shader

Mesh Pass Shader 通常需要兼容 UE 的 Mesh Material Shader 体系和 Vertex Factory。除非确实要自定义几何数据，否则应优先复用 `FVertexFactoryInput`、`GetVertexFactoryIntermediates()`、`VertexFactoryGetWorldPosition()` 等通用入口。

Shader 实现时重点检查：

- 是否包含并使用 `/Engine/Generated/VertexFactory.ush`。
- 是否需要材质 WPO、Pixel Material Inputs、Masked 裁剪。
- Vertex Factory permutation 是否覆盖目标 Mesh 类型。
- Shader 参数是否来自 View、Primitive、Material 或 Pass 自己的参数结构。
- 是否能处理 instancing、non-uniform scale、GPU Scene、Instance Culling。
- Pixel Shader 输出格式是否和 Render Target Binding 匹配。

教学版可以先让 Pixel Shader 输出固定颜色，确认 Pass 链路和实例变换正确后，再逐步加入材质逻辑和复杂参数。

### 步骤 6：实现 `FMeshPassProcessor`

`FMeshPassProcessor` 的职责是把输入的 `FMeshBatch` 转换成可执行的 `FMeshDrawCommand`。一般需要完成：

- 在 `AddMeshBatch()` 中过滤不属于本 Pass 的 Mesh。
- 获取材质、Vertex Factory 和 PrimitiveSceneProxy。
- 选择 Vertex Shader、Pixel Shader 以及必要的 permutation。
- 构造 `FMeshPassProcessorRenderState`。
- 设置 Blend、DepthStencil、Rasterizer State。
- 通过 `BuildMeshDrawCommands()` 生成 Draw Command。
- 在 Shader Binding 中写入 Pass 参数、Primitive 参数和材质参数。

这里应避免改写 `FMeshBatchElement` 中已有的实例字段，尤其是 ISM/HISM 等路径已经通过这些字段传递实例数据。Processor 更适合作为“筛选和转译层”，而不是重新组织几何数据的地方。

### 步骤 7：在 Renderer 中执行 Draw Command Pass

注册和构建 Draw Command 之后，还需要在具体 Renderer 阶段真正执行它。Deferred Renderer 中通常会新增类似：

```cpp
bool ShouldRenderMyPass(const FViewInfo& View);
void FDeferredShadingSceneRenderer::RenderMyPass(...);
```

执行时需要准备 RDG Pass 参数和 Render Target Binding，然后调用对应 View 的：

```cpp
View.ParallelMeshDrawCommandPasses[EMeshPass::MyPass]
```

Pass 的插入顺序由功能决定。例如写 `SceneColor` 的效果 Pass 要考虑是否会被后续 Lighting 覆盖，是否应被 Fog、Translucency、Post Process 继续影响；写 Depth 或 Stencil 的 Pass 则要考虑后续阶段是否依赖这些缓冲。

### 步骤 8：按最小闭环逐步验证

新增 Mesh Pass 建议按以下顺序验证，避免多个问题叠在一起：

1. 只注册 `EMeshPass` 和空 Processor，先确保 Renderer 编译通过。
2. 接入 `PassMask`，用日志、RenderDoc 或 GPU Visualizer 确认 Pass 出现。
3. Processor 先输出固定颜色，不引入复杂 Shader 逻辑。
4. 确认目标 Primitive、LOD、Section、Instance Count 与主 Pass 一致。
5. 加入目标 Render State，例如 Cull、Depth、Blend。
6. 加入真实 Shader 计算和 Pass 参数绑定。
7. 加入材质裁剪、特殊 Vertex Factory、Bounds、运行时属性更新等边界能力。
8. 最后再补 Static Mesh Commands、PSO Precache、Nanite 或 Forward/Mobile 等扩展路径。

调试时优先回答三个问题：目标 Mesh 有没有进入 `PassMask`，Processor 有没有生成 `FMeshDrawCommand`，RDG 阶段有没有真正执行该 Command Pass。只要这三点闭环，新 Mesh Pass 的主链路就是通的。

## Mesh Pass 的渲染执行步骤

实时渲染中的 Mesh Pass 不是孤立执行的函数，而是 Renderer 在每帧渲染中对“同一批可见几何”按用途进行分类、转译和提交的机制。BasePass、DepthPass、ShadowDepth、Velocity、自定义描边 Pass 本质上都在消费 Primitive 提供的 MeshBatch，只是使用不同的 Shader、Render State、Render Target 和执行时机。

一个典型帧中，Mesh Pass 参与渲染的大致流程如下：

```text
Game Thread 更新组件状态
-> Render Thread 同步 SceneProxy / PrimitiveSceneInfo
-> Renderer 创建 ViewFamily 和 View
-> InitViews 执行裁剪、可见性和 Mesh Relevance
-> 为每个可见 MeshBatch 设置 PassMask
-> 按 PassMask 分发到对应 MeshPassProcessor
-> MeshPassProcessor 构建 FMeshDrawCommand
-> FParallelMeshDrawCommandPass 保存可执行命令
-> Renderer 在指定 RDG 阶段调用 DispatchDraw
-> RHI / GPU 执行 DrawIndexed / DrawPrimitive
```

### 步骤 1：游戏线程更新组件，渲染线程持有 Proxy

实时渲染从组件状态开始。组件、Actor、材质参数、实例数据通常在游戏线程更新，但 Mesh Pass 真正执行在渲染线程。因此组件不能在 Pass 执行时被 Renderer 直接读取。

正常的数据流是：

- 游戏线程修改组件属性或实例数据。
- 组件通过 SceneProxy、Render Command 或渲染资源更新，把需要的数据同步到渲染线程。
- 渲染线程中的 `FPrimitiveSceneProxy` 表示一个可渲染 Primitive。
- `FPrimitiveSceneInfo` 把 Proxy 注册到 `FScene`，并保存 Renderer 需要的可见性、静态 Mesh、动态 Mesh 和缓存命令信息。

对于 Mesh Pass 来说，`FPrimitiveSceneProxy` 是它判断“这个 Primitive 是否应该进入某个 Pass”的稳定入口。组件 UObject 只负责生产状态，不参与每帧 Pass 执行。

### 步骤 2：Renderer 为当前帧创建 View

每帧渲染时，Renderer 会根据相机、视口、SceneCapture、反射捕获或编辑器视图创建 `FViewFamilyInfo` 和一个或多个 `FViewInfo`。后续所有 Mesh Pass 都是以 View 为单位执行的。

同一个 Primitive 是否参与某个 Pass，通常不是全局决定，而是按 View 决定。例如：

- 主相机 View 可见，反射 View 不一定可见。
- 左眼 View 可见，右眼 View 也需要独立处理实例裁剪。
- Editor View 可能显示 Selection、HitProxy 或调试 Pass。
- SceneCapture 可能禁用某些后处理或自定义效果。

因此 Mesh Pass 的可见性和 Draw Command 都会围绕 `FViewInfo` 组织，而不是只围绕全局 Scene 组织。

### 步骤 3：`InitViews` 计算可见性和 Mesh Relevance

`InitViews` 是 Mesh Pass 进入渲染流程的关键阶段。这个阶段会做视锥裁剪、遮挡查询、LOD 选择、Primitive 可见性判断，并计算每个可见 Primitive 对不同渲染路径的 relevance。

在这个阶段，Renderer 会回答几类问题：

- 这个 Primitive 对当前 View 是否可见。
- 它是否参与主渲染、阴影、CustomDepth、Velocity 等路径。
- 它提交的是 Static Mesh、Dynamic Mesh，还是 Nanite Mesh。
- 它的材质是否 Opaque、Masked、Translucent。
- 它应该进入哪些 `EMeshPass`。

对于动态 Mesh，组件通常通过 `GetDynamicMeshElements()` 提交 `FMeshBatch`。Renderer 随后根据 ViewRelevance、Primitive 状态和 Pass 条件为这些 MeshBatch 生成 `PassMask`。`PassMask` 是“这个 MeshBatch 要被哪些 Mesh Pass 消费”的位集合。

### 步骤 4：静态 Mesh 和动态 Mesh 走不同收集路径

Mesh Pass 执行前，UE 会区分静态路径和动态路径：

- Static Mesh：通常在 Primitive 注册或状态变化时提前收集，适合缓存 `FMeshDrawCommand`。
- Dynamic Mesh：每帧由 Proxy 提交 `FMeshBatch`，适合实例数量、LOD、形变或可见性频繁变化的对象。
- Nanite Mesh：走 Nanite 自己的可见性、Cluster Culling 和 Raster 路径，不一定经过传统 MeshPassProcessor。

新增 Mesh Pass 时必须先判断目标对象属于哪条路径。只支持 Dynamic Mesh 时，只改动态 relevance 和动态 Processor 即可形成教学闭环；如果要支持 Static Mesh，则要继续处理 Cached Mesh Draw Command、PSO Precache 和 Primitive 状态变化后的缓存失效。

### 步骤 5：`PassMask` 决定 MeshBatch 被哪些 Pass 消费

`FMeshBatch` 本身只是“可绘制几何”的描述，包含 Vertex Factory、MaterialRenderProxy、Index Buffer、PrimitiveType、Elements、NumInstances 等信息。它不会天然知道自己要被哪个 Pass 绘制。

`PassMask` 才是连接 MeshBatch 和 Mesh Pass 的开关：

```text
同一个 FMeshBatch
-> BasePass
-> DepthPass
-> VelocityPass
-> CustomDepthPass
-> 自定义 Mesh Pass
```

如果某个 Pass 没有在 `PassMask` 中被设置，即使已经实现并注册了 `FMeshPassProcessor`，该 MeshBatch 也不会进入该 Processor。很多“Pass 注册成功但没有 Draw”的问题，本质上都是 `PassMask` 没有接上。

### 步骤 6：MeshPassProcessor 把 MeshBatch 转换成 DrawCommand

当某个 MeshBatch 的 `PassMask` 包含目标 Pass 后，Renderer 会把它交给对应的 `FMeshPassProcessor::AddMeshBatch()`。Processor 的职责不是执行绘制，而是把高层绘制描述转换为底层可排序、可缓存、可并行提交的 `FMeshDrawCommand`。

转换过程通常包括：

- 读取 MeshBatch 的材质和 Vertex Factory。
- 选择当前 Pass 使用的 Shader permutation。
- 设置 Blend、DepthStencil、Rasterizer State。
- 绑定 View、Primitive、Material 和 Pass 参数。
- 生成 PSO 初始化信息。
- 构建 `FMeshDrawCommand` 并写入对应 Pass 的命令列表。

`FMeshDrawCommand` 是 UE Mesh Drawing Pipeline 的核心产物。它把“画什么、用什么 Shader、用什么资源和状态”整理成更接近 RHI 的形式，便于排序、合批、缓存和并行提交。

### 步骤 7：`FParallelMeshDrawCommandPass` 管理并行提交

每个 View 会为不同 `EMeshPass` 保存对应的 `FParallelMeshDrawCommandPass`。它负责保存该 Pass 的 Draw Command，并在真正执行时处理并行构建、实例裁剪参数和 RHI 命令提交。

可以把它理解为 Pass 执行前的命令容器：

```text
View.ParallelMeshDrawCommandPasses[EMeshPass::BasePass]
View.ParallelMeshDrawCommandPasses[EMeshPass::DepthPass]
View.ParallelMeshDrawCommandPasses[EMeshPass::NormalOutlinePass]
```

Renderer 后续不会重新遍历所有组件来绘制某个 Pass，而是直接执行这个 View 对应 Pass 中已经准备好的 Draw Command。

### 步骤 8：Renderer 在合适的 RDG 阶段执行 Pass

Draw Command 构建完成后，还必须被插入到 Renderer 的实际渲染流程中。UE5 的 Renderer 大量使用 RDG，因此 Mesh Pass 通常会在某个 RDG Raster Pass 内执行。

执行阶段需要明确：

- 当前 Pass 读取哪些 Texture，例如 `SceneDepth`、GBuffer、HZB。
- 当前 Pass 写入哪些 Render Target，例如 `SceneColor`、Depth、Stencil 或自定义 RDG Texture。
- Load/Store 行为是什么。
- Viewport、Scissor、DepthStencilAccess 是否正确。
- Pass 顺序是否满足依赖关系。

例如写入 `SceneColor` 的描边 Pass，如果放在 BasePass 之前，会被后续光照覆盖；如果放在 PostProcess 之后，又不会参与雾、透明和后处理。合适的执行点取决于它希望被哪些后续阶段影响。

### 步骤 9：GPU 执行的只是最终 Draw Command

到 GPU 层面时，Mesh Pass 的高级概念已经被展开成具体的 Pipeline State、Shader、资源绑定和 Draw 调用。GPU 并不知道“这是 BasePass”或“这是描边 Pass”，它只执行当前 RHI 命令列表里的绘制命令。

因此调试 Mesh Pass 时需要分层看问题：

- 可见性层：Primitive 是否进入当前 View。
- Relevance 层：MeshBatch 是否设置了目标 `PassMask`。
- Processor 层：是否生成了 `FMeshDrawCommand`。
- RDG 层：目标 Pass 是否被加入 Graph 并实际执行。
- RHI/GPU 层：Draw 调用是否存在，PSO、Shader 和资源绑定是否正确。
- 视觉层：Depth、Cull、Blend、Render Target 顺序是否符合预期。

### 步骤 10：一个 Mesh 可以在一帧中参与多个 Pass

同一个 Primitive 在同一帧中经常会被绘制多次。比如一个普通不透明 StaticMesh 可能参与：

- Depth Prepass：提前写深度。
- BasePass：写 GBuffer 或基础颜色。
- ShadowDepth：从灯光视角写阴影深度。
- VelocityPass：写运动矢量。
- CustomDepth：写自定义深度或模板。
- 自定义 Mesh Pass：写特殊效果或辅助缓冲。

这些 Pass 复用的是同一份场景对象和 Mesh 数据，但每个 Pass 可以有完全不同的 Shader、Render State、Render Target 和执行时机。新增 Mesh Pass 的本质，就是为这些已存在的可绘制对象增加一条新的“被消费方式”。

## 分阶段实现步骤

### 阶段 1：为组件增加描边配置

在 `UDistanceInstanceMeshComponent` 中增加：

```cpp
bool bEnableNormalOutline;
float NormalOutlineWidth;
FLinearColor NormalOutlineColor;
```

要求：

- Width 限制为非负值。
- 属性或运行时 Setter 修改后调用 `MarkRenderStateDirty()`。
- SceneProxy 构造时复制这些值，渲染线程不直接读取组件。
- `FDistanceInstanceMeshSceneProxy` override 描边查询接口。
- 非 Nanite Proxy 才开启该功能。

同时修改组件 Bounds，使其在原实例 Bounds 基础上按最大描边宽度向外扩张。否则主体刚好位于视锥边缘时，外扩轮廓可能在进入 Pass 前就被裁掉。

### 阶段 2：注册新的 Mesh Pass 类型

在 `MeshPassProcessor.h` 的 `EMeshPass::Type` 中增加：

```cpp
NormalOutlinePass
```

并同步修改：

- `GetMeshPassName()`。
- Editor 和非 Editor 下的 `EMeshPass::Num` static assert。
- 所有依赖 Pass 数量的编译检查。

第一版注册为 Deferred Main View Pass，参考 `AnisotropyPass`：

```cpp
REGISTER_MESHPASSPROCESSOR_AND_PSOCOLLECTOR(
	NormalOutlinePass,
	CreateNormalOutlinePassProcessor,
	EShadingPath::Deferred,
	EMeshPass::NormalOutlinePass,
	EMeshPassFlags::MainView);
```

由于任务一组件当前强制走 Dynamic Relevance，第一版不依赖 Cached Mesh Commands。后续如果恢复 Static Relevance，再评估加入 `CachedMeshCommands` 和完整 PSO Precache。

### 阶段 3：把目标动态 Mesh 加入 PassMask

在 `SceneVisibility.cpp::ComputeDynamicMeshRelevance()` 中增加目标 Pass 的 relevance：

```cpp
if (ShadingPath == EShadingPath::Deferred
	&& PrimitiveSceneInfo->Proxy->ShouldRenderNormalOutline())
{
	PassMask.Set(EMeshPass::NormalOutlinePass);
	View.NumVisibleDynamicMeshElements[EMeshPass::NormalOutlinePass] += NumElements;
}
```

还应限制：

- `ViewRelevance.bDrawRelevance` 为 true。
- Primitive 参与 Main Pass。
- 描边开关开启且 Width 大于 0。
- 非 Nanite。

这里是任务二最关键的接线点之一。只在 MeshPassProcessor 中判断还不够；如果没有提前设置 PassMask，动态 Mesh 根本不会被送入新的 Processor。

### 阶段 4：实现法线外扩 Shader

新增 `NormalOutlinePassShader.usf`，参考 `AnisotropyPassShader.usf` 获取通用 Vertex Factory 输入：

```text
FVertexFactoryInput
-> GetVertexFactoryIntermediates
-> VertexFactoryGetWorldPosition
-> VertexFactoryGetTangentToLocal
-> 获得世界空间顶点法线
-> WorldPosition += WorldNormal * OutlineWidth
-> TranslatedWorldToClip
```

Shader 必须继续走 `/Engine/Generated/VertexFactory.ush`，不能手工读取任务一的 instance buffer。这样 `FInstancedStaticMeshVertexFactory` 会自动应用每个实例的 Transform，任务一设置的 `NumInstances` 也能继续生效。

需要注意：

- 非均匀缩放下，法线必须按 Vertex Factory 提供的正确变换结果转换并归一化。
- 应先确认是否保留材质 WPO。第一版建议保留 WPO，再在 WPO 后执行法线外扩，使主体与描边动画一致。
- Masked 材质需要在 Pixel Shader 中执行材质裁剪，否则树叶卡片等 Section 会变成完整外壳。
- Pixel Shader 第一版只输出 `NormalOutlineColor`。

### 阶段 5：实现 FNormalOutlineMeshProcessor

新增 `FNormalOutlineVS`、`FNormalOutlinePS` 和 `FNormalOutlineMeshProcessor`。

`AddMeshBatch()` 中只接受：

- `PrimitiveSceneProxy != nullptr`。
- `PrimitiveSceneProxy->ShouldRenderNormalOutline()`。
- `MeshBatch.bUseForMaterial`。
- Opaque 或 Masked 材质。
- 支持当前 Vertex Factory 的 Shader permutation。

构建 Draw Command 时使用 inverted hull 状态：

- Cull Mode：反转正常 Cull Mode，只绘制外扩模型的背面。
- Depth Write：默认关闭；勾选 `bNormalOutlineWriteSceneDepth` 时开启。
- Depth Test：读取 SceneDepth，使用适配 UE Reversed-Z 的 NearOrEqual 类比较。
- Blend：第一版使用不透明覆盖；后续再增加颜色 Alpha 混合。
- Render Target：SceneColor。

描边宽度和颜色通过 `FNormalOutlineVS/PS::GetShaderBindings()` 从 `PrimitiveSceneProxy` 读取并绑定。不能占用 `FMeshBatchElement::UserData`，因为 ISM Vertex Factory 已使用该字段传递实例数据。

### 阶段 6：在 Deferred Renderer 中执行 Pass

增加：

```cpp
bool ShouldRenderNormalOutlinePass(const FViewInfo& View);
void FDeferredShadingSceneRenderer::RenderNormalOutlinePass(...);
```

每个 View 使用：

```cpp
View.ParallelMeshDrawCommandPasses[EMeshPass::NormalOutlinePass]
```

RDG Pass 参数至少包含：

- `FViewShaderParameters`。
- `FInstanceCullingDrawParams`。
- SceneColor Render Target Binding。
- SceneDepth DepthStencil Binding。

执行顺序建议放在不透明光照完成之后、Translucency 和 Post Process 之前。这样描边颜色不会被后续 Deferred Lighting 覆盖，同时可以正常被后续雾、透明和后处理影响。

### 阶段 7：保证与任务一实例数量一致

任务一已经在 `GetDynamicMeshElements()` 中修改：

```cpp
MeshElement.Elements[ElementIndex].NumInstances
```

同一个动态 `FMeshBatch` 会按 `PassMask` 分别进入 BasePass 和 NormalOutlinePass，因此描边 Pass 不应重新计算实例数量。只要 Processor 不复制或覆盖 `FMeshBatchElement` 的实例字段，主体与描边会天然保持一致。

重点验证：

- NearDistance 内主体和描边数量一致。
- Near/Far 之间变化时一致。
- FarDistance 外为 0 时，两个 Pass 都不产生可见实例。
- 编辑器 Selection 分组产生多个 MeshBatch 时，描边不会重复或遗漏实例。

### 阶段 8：编译和运行验证

建议按以下顺序验证，避免一次修改过多后难以定位错误：

1. 只增加 `EMeshPass` 和空 Processor，完成 Renderer 编译。
2. 让目标 Primitive 进入 PassMask，在 RenderDoc/GPU Visualizer 中确认 Pass 存在且有 Draw。
3. Shader 先不外扩，只输出固定颜色，确认实例 Transform、LOD、Section 和数量正确。
4. 开启 Front Face Cull，确认只绘制背面外壳。
5. 加入世界空间法线外扩。
6. 加入组件 Width/Color 参数绑定。
7. 加入 Masked 裁剪、Bounds 扩张和运行时属性更新。

## 主要风险

1. **动态 PassMask 未接入**：Processor 已注册但永远收不到任务一的动态 Mesh。
2. **Shader permutation 不兼容 ISM Vertex Factory**：会出现缺失 Shader、默认材质 fallback 或运行时 check。
3. **法线空间错误**：实例旋转、负缩放或非均匀缩放时外扩方向异常。
4. **Cull Mode 错误**：可能绘制整个放大模型，而不是只形成轮廓。
5. **Pass 时序错误**：过早写 SceneColor 可能被 Deferred Lighting 覆盖，过晚则可能绕过需要的雾或后处理。
6. **Bounds 未扩张**：视锥边缘描边突然消失。
7. **Masked 材质未裁剪**：卡片 Mesh 会显示错误的实体外壳。
8. **Nanite 路径误入**：任务一在 Nanite 情况下返回父类 Proxy，新 Pass 第一版必须明确排除。
9. **凹模型和硬法线接缝**：inverted hull 算法本身可能在凹面、分裂法线和薄片模型上产生裂缝或内部轮廓，这属于算法限制，不一定是 Pass 实现错误。

## 预计工作量

在熟悉 UE Mesh Pass 和 Shader 编译流程的前提下：

- 最小固定颜色版本：约 1 到 2 个工作日。
- 加入组件参数、Bounds、Masked 和稳定验证：约 2 到 4 个工作日。
- 补齐 PSO Precache、Static Relevance、Forward/Mobile/Nanite：属于后续扩展，工作量会明显增加。

推荐先完成“动态、Deferred、非 Nanite、固定世界宽度”的教学版本。它能覆盖 `Primitive -> Dynamic FMeshBatch -> PassMask -> MeshPassProcessor -> MeshDrawCommand -> RDG Raster Pass` 的完整链路，也与任务三的总结目标直接对应。

## 实施记录

当前已完成第一版代码接入：

- `UDistanceInstanceMeshComponent` 已增加描边开关、世界空间宽度、颜色和运行时 Setter。
- `UDistanceInstanceMeshComponent` 已增加 `NormalOutlineExpansionMode`，可在顶点法线外扩和实例中心外扩之间切换。
- `UDistanceInstanceMeshComponent` 已增加 `bNormalOutlineWriteSceneDepth`，作为细节面板 checkbox 控制描边是否写入主 SceneDepth。
- `CalcBounds()` 已按启用状态和描边宽度扩张世界 Bounds。
- `FPrimitiveSceneProxy` 已增加默认关闭的描边查询接口。
- `FDistanceInstanceMeshSceneProxy` 已复制并提供描边参数。
- `EMeshPass::NormalOutlinePass` 已注册并加入 Pass 名称与数量检查。
- `SceneVisibility.cpp` 已为 Deferred、Main Pass、非 Nanite 的目标动态 Primitive 设置 PassMask。
- 已新增 `FNormalOutlineMeshProcessor`、`FNormalOutlineVS` 和 `FNormalOutlinePS`。
- 已新增 `NormalOutlinePassShader.usf`，保留材质 WPO、Masked 裁剪和 ISM Vertex Factory 实例变换。
- Processor 已使用反向 Cull、不透明 SceneColor 写入状态，并按组件开关选择只读深度或写入 SceneDepth。
- Deferred Renderer 已在不透明光照和异构体积处理之后、雾与半透明之前执行该 Pass。
- 描边 Pass 直接消费任务一提交的 `FMeshBatch`，不重新计算或覆盖 `NumInstances`。

### 硬边模型断裂修正

立方体这类硬边模型通常会在每个面拆分顶点，顶点法线也是各自的面法线。直接使用 `VertexFactoryGetWorldNormal()` 外扩时，六个面会沿六个面法线分别平移，边缘处不会保持闭合，因此会出现描边断裂。

当前修正是在描边 Pass 中增加外扩模式：

- `VertexNormal`：沿原始顶点法线外扩，适合已经为描边准备了平滑法线的模型。
- `SmoothFromCenter`：沿“实例局部 Bounds 中心 -> 当前顶点”的方向外扩，默认用于 `UDistanceInstanceMeshComponent`，能让立方体这类硬边拆点模型的同一几何角点得到一致外扩方向。

`SmoothFromCenter` 不需要修改 StaticMesh 资产数据，适合教学版本先解决硬边立方体断裂。它不是所有模型的最终通用解：凹模型、薄片模型或需要严格等距轮廓的资产，后续仍应提供独立的“描边平滑法线”数据通道，例如额外 UV、顶点色或自定义 Vertex Buffer。

编译验证：

```text
Engine/Build/BatchFiles/Build.bat UnrealEditor Win64 Development -WaitMutex -NoHotReloadFromIDE
Engine/Build/BatchFiles/Build.bat UnrealEditor Win64 Development -WaitMutex -NoHotReloadFromIDE -Module=Engine -Module=Renderer
```

结果：

- 初版 `UnrealEditor Win64 Development` 全量构建和后续增量构建均成功，C++、UHT、链接和 Mesh Pass 注册代码已通过编译。
- 硬边模型断裂修正后，`Engine` + `Renderer` 窄编译通过，包含 `UnrealEditor-Renderer.dll` 链接。
- 曾尝试再次运行全量构建，但触发 4825 个 action，耗时过长后手动停止，未作为本次结果依据。

尚需在编辑器测试场景中验证：

- ShaderCompileWorker 是否成功编译实际材质和 `FInstancedStaticMeshVertexFactory` permutation，尤其是 `SmoothFromCenter` 分支中的实例 bounds 数据访问。
- Opaque 与 Masked 材质的视觉结果。
- 正负缩放、非均匀缩放、WPO 和多 Section Mesh。
- 描边宽度、颜色和运行时 Setter。
- Near/Far 距离变化时主体与描边的实例数量是否完全一致。
- GPU Visualizer 或 RenderDoc 中是否出现 `NormalOutlinePass`，且只包含目标组件。
