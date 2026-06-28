# 任务一：新增支持距离动态实例数量的 Primitive


## 这个任务本质上是什么

这个任务不是简单地“画很多个 Mesh”，而是要新增一种能被 UE 渲染系统识别的场景 Primitive。它在游戏线程中表现为一个组件，在渲染线程中表现为一个 SceneProxy，最终向渲染器提交一批 MeshBatch，让同一个 Mesh 以 Instance 的方式被绘制多次。

可以把它拆成三层理解：

1. **Primitive 层**：告诉 UE 场景里有一个新的可渲染对象。通常从 `UPrimitiveComponent` 或某个已有组件派生，负责暴露属性、保存引用 Mesh、保存实例配置，并在需要时通知渲染状态更新。
2. **SceneProxy 层**：游戏线程对象不能直接在渲染线程绘制，所以组件会创建 `FPrimitiveSceneProxy`。SceneProxy 是渲染线程看到的 Primitive 代表，负责提供包围盒、材质相关性、动态 Mesh 数据，以及每个 View 下应该提交什么。
3. **Instance 绘制层**：真正减少 Draw Call 的关键在这里。多个实例共享同一份 Mesh 顶点/索引数据，只为每个实例提供不同的 Transform 或自定义数据。UE 中已有 `UInstancedStaticMeshComponent`、`UHierarchicalInstancedStaticMeshComponent`、`FInstancedStaticMeshSceneProxy` 等实现，可以作为主要参考对象。

“根据距离相机距离动态调整 Instance 数量”的意思是：同一个 Primitive 内部可能有很多候选实例，但每帧或每个 View 只绘制其中一部分。距离近时绘制更多实例，距离远时绘制更少实例，从而用视觉可接受的方式降低 GPU 负担。

需要注意，这里的“动态调整数量”不一定等于每帧真的增删组件里的实例数据。更合理的思路通常是：保留完整实例数据，然后在渲染阶段根据 View 计算本次可见/需要绘制的实例范围、实例数量或实例缓冲内容。这样可以避免频繁修改游戏线程数据，也更符合 UE 渲染线程和游戏线程分离的设计。

## 应该如何入手

建议先不要直接写一个全新的底层渲染结构，而是沿着 UE 已有的 Primitive -> SceneProxy -> MeshBatch 路线阅读和模仿。

第一步，先理解一个普通 Primitive 是如何进入渲染器的：

- 从 `UPrimitiveComponent` 看起，重点关注它如何创建渲染状态、如何提供 Bounds、如何创建 `FPrimitiveSceneProxy`。
- 接着看 `FPrimitiveSceneProxy`，重点关注 `GetDynamicMeshElements`、`GetViewRelevance`、`GetMemoryFootprint` 等接口的职责。
- 再看 `FMeshBatch` 和 `FMeshBatchElement`，理解 SceneProxy 最终提交给 Mesh Pass 的数据长什么样。

第二步，找一个最接近目标的参考实现：

- `UStaticMeshComponent` / `FStaticMeshSceneProxy`：适合理解“一个 Mesh 如何作为 Primitive 被提交绘制”。
- `UInstancedStaticMeshComponent` / `FInstancedStaticMeshSceneProxy`：适合理解“多个 Transform 如何复用同一个 StaticMesh 绘制”。
- `UHierarchicalInstancedStaticMeshComponent`：适合理解实例数量较多时如何做层级剔除、LOD 和距离相关优化。

第三步，设计自己的最小可行版本：

- 新增一个组件，例如 `UDistanceInstanceMeshComponent`，持有一个 `UStaticMesh*`、一组候选 Instance Transform，以及几个距离阈值参数。
- 新增对应的 SceneProxy，例如 `FDistanceInstanceMeshSceneProxy`，从组件复制渲染线程需要的数据。
- 在 SceneProxy 中根据当前 View 的相机位置计算距离，再决定本次绘制的实例数量。
- 先实现最简单的规则，例如：
  - 距离小于 NearDistance：绘制全部实例。
  - 距离在 NearDistance 和 FarDistance 之间：按比例减少实例。
  - 距离大于 FarDistance：只绘制少量实例或不绘制。

第四步，再考虑工程化细节：

- **数据同步**：游戏线程修改实例数据后，如何安全地更新渲染线程数据。
- **Bounds**：Primitive 的包围盒必须覆盖所有可能绘制的实例，否则会被视锥剔除错误地裁掉。
- **排序稳定性**：如果减少实例数量，最好使用稳定规则选择实例，避免相机轻微移动时实例闪烁。
- **性能目标**：减少 Instance 数量是为了降低顶点处理、材质计算和像素覆盖压力，但如果每帧重建大量 CPU 数据，可能会抵消收益。
- **多 View**：编辑器视口、分屏、阴影渲染等情况下，距离判断可能不是只有一个相机，要注意逻辑放在哪一层。

## 一个推荐的学习顺序

1. 先读 `UPrimitiveComponent` 和 `FPrimitiveSceneProxy`，搞清楚“游戏对象如何变成渲染对象”。
2. 再读 `FStaticMeshSceneProxy`，搞清楚一个 StaticMesh 如何提交 `FMeshBatch`。
3. 再读 `FInstancedStaticMeshSceneProxy`，搞清楚 Instance 数据如何进入渲染线程。
4. 最后再回到自己的任务，先做一个能画出来的最小 Primitive，再加距离控制，再优化实例数据更新方式。

这个任务的核心难点不在“距离公式”，而在理解 UE 的渲染对象生命周期：组件在游戏线程，SceneProxy 在渲染线程，MeshBatch 是提交给 Mesh Pass 的绘制描述。把这条链路跑通后，动态实例数量只是这条链路上的一个策略问题。

## 普通 Primitive 进入渲染器的源码流程

可以把一个普通 Primitive 进入渲染器的路径概括为：

```text
UPrimitiveComponent
  -> CreateRenderState_Concurrent()
  -> FScene::AddPrimitive()
  -> UPrimitiveComponent::CreateSceneProxy()
  -> FPrimitiveSceneProxy
  -> FPrimitiveSceneInfo
  -> DrawStaticElements() 或 GetDynamicMeshElements()
  -> FMeshBatch / FMeshBatchElement
  -> MeshPassProcessor
  -> FMeshDrawCommand
  -> RHI Draw
```

### 总体关系图

```mermaid
flowchart TD
    Component["UPrimitiveComponent<br/>游戏线程对象"]
    RenderState["CreateRenderState_Concurrent<br/>创建渲染状态"]
    SceneAdd["FScene::AddPrimitive<br/>加入 Renderer 场景"]
    ProxyCreate["CreateSceneProxy<br/>创建 SceneProxy"]
    Proxy["FPrimitiveSceneProxy<br/>渲染线程代表"]
    SceneInfo["FPrimitiveSceneInfo<br/>Renderer 场景节点"]
    Relevance["GetViewRelevance<br/>判断 View 相关性"]
    StaticPath["DrawStaticElements<br/>静态提交路径"]
    DynamicPath["GetDynamicMeshElements<br/>动态提交路径"]
    MeshBatch["FMeshBatch / FMeshBatchElement<br/>绘制描述"]
    PassProcessor["MeshPassProcessor<br/>按 Mesh Pass 生成命令"]
    DrawCommand["FMeshDrawCommand<br/>可提交绘制命令"]
    RHI["RHI Draw"]

    Component --> RenderState --> SceneAdd --> ProxyCreate --> Proxy
    Proxy --> SceneInfo
    SceneInfo --> Relevance
    Relevance --> StaticPath
    Relevance --> DynamicPath
    StaticPath --> MeshBatch
    DynamicPath --> MeshBatch
    MeshBatch --> PassProcessor --> DrawCommand --> RHI
```

### 1. 游戏线程：组件创建渲染状态

入口在 `Engine/Source/Runtime/Engine/Private/Components/PrimitiveComponent.cpp`：

- `UPrimitiveComponent::CreateRenderState_Concurrent`
- `UPrimitiveComponent::SendRenderTransform_Concurrent`

`CreateRenderState_Concurrent` 的关键逻辑是：

1. 调用父类创建基础渲染状态。
2. `UpdateBounds()` 更新 Primitive 包围盒。
3. 判断 `ShouldComponentAddToScene()`。
4. 调用 `GetWorld()->Scene->AddPrimitive(this)`。

这里的 Bounds 很关键。后续视锥剔除、遮挡剔除、距离剔除都会先依赖 Primitive 的 Bounds。如果要做“距离动态实例数量”的 Primitive，组件 Bounds 必须覆盖所有可能绘制的实例，否则远处或边缘实例可能被错误剔除。

以 `UStaticMeshComponent` 为例，`CalcBounds` 位于：

```text
Engine/Source/Runtime/Engine/Private/Components/StaticMeshComponent.cpp
```

普通 StaticMesh 的 Bounds 基本来自 `StaticMesh->GetBounds().TransformBy(LocalToWorld)`，再乘以 `BoundsScale`。

### 2. 场景侧：AddPrimitive 创建 SceneProxy 和 SceneInfo

入口在：

```text
Engine/Source/Runtime/Renderer/Private/RendererScene.cpp
```

关键函数：

- `FScene::AddPrimitive`
- `FScene::BatchAddPrimitivesInternal`
- `FScene::AddPrimitiveSceneInfo_RenderThread`

`FScene::AddPrimitive` 最终会进入 `BatchAddPrimitivesInternal`。这里会通过组件接口创建 SceneProxy：

```cpp
PrimitiveSceneProxy = Primitive->GetPrimitiveComponentInterface()->CreateSceneProxy();
```

随后创建 Renderer 内部的场景节点：

```cpp
FPrimitiveSceneInfo* PrimitiveSceneInfo = new FPrimitiveSceneInfo(Primitive, this);
PrimitiveSceneProxy->PrimitiveSceneInfo = PrimitiveSceneInfo;
```

接着缓存初始渲染变换和 Bounds，并通过 `ENQUEUE_RENDER_COMMAND` 切到渲染线程：

```cpp
Command.PrimitiveSceneProxy->SetTransform(...);
Command.PrimitiveSceneProxy->CreateRenderThreadResources(...);
AddPrimitiveSceneInfo_RenderThread(Command.PrimitiveSceneInfo, ...);
```

这一步是游戏线程对象进入渲染线程世界的边界：

```text
UPrimitiveComponent：游戏线程对象
FPrimitiveSceneProxy：渲染线程看到的 Primitive 代表
FPrimitiveSceneInfo：Renderer 场景内管理该 Primitive 的节点
```

### 游戏线程到渲染线程时序图

```mermaid
sequenceDiagram
    participant GT as Game Thread
    participant Comp as UPrimitiveComponent
    participant Scene as FScene
    participant RT as Render Thread
    participant Proxy as FPrimitiveSceneProxy
    participant Info as FPrimitiveSceneInfo

    GT->>Comp: Register / CreateRenderState_Concurrent
    Comp->>Comp: UpdateBounds
    Comp->>Scene: AddPrimitive(this)
    Scene->>Comp: CreateSceneProxy()
    Comp-->>Scene: FPrimitiveSceneProxy*
    Scene->>Info: new FPrimitiveSceneInfo
    Scene->>RT: ENQUEUE_RENDER_COMMAND(AddPrimitiveCommand)
    RT->>Proxy: SetTransform
    RT->>Proxy: CreateRenderThreadResources
    RT->>Scene: AddPrimitiveSceneInfo_RenderThread
```

### 3. StaticMesh 的具体参考路径

普通 StaticMesh 的组件和 Proxy 路径主要在：

```text
Engine/Source/Runtime/Engine/Private/StaticMeshRender.cpp
Engine/Source/Runtime/Engine/Private/Components/StaticMeshComponent.cpp
```

关键函数：

- `UStaticMeshComponent::CreateSceneProxy`
- `UStaticMeshComponent::CreateStaticMeshSceneProxy`
- `FStaticMeshSceneProxy::FStaticMeshSceneProxy`
- `FStaticMeshSceneProxy::GetViewRelevance`
- `FStaticMeshSceneProxy::DrawStaticElements`
- `FStaticMeshSceneProxy::GetMeshElement`

`UStaticMeshComponent::CreateSceneProxy` 会先检查 StaticMesh 和 RenderData 是否可用，例如：

- `GetStaticMesh() != nullptr`
- `GetStaticMesh()->IsCompiling()` 为 false
- `GetStaticMesh()->GetRenderData() != nullptr`
- `RenderData->IsInitialized()`
- PSO 预缓存是否允许创建 Proxy
- 是否走 Nanite Proxy

普通非 Nanite 路径会创建：

```cpp
new FStaticMeshSceneProxy(this, false);
```

`FStaticMeshSceneProxy` 构造时会从组件复制渲染线程需要的数据，例如 StaticMesh RenderData、材质、LOD、阴影、可见性和 Nanite fallback 相关状态。原则是：渲染线程不应该随意回读游戏线程 UObject 状态，而应该使用 Proxy 中镜像好的渲染数据。

### 4. FPrimitiveSceneProxy 的核心职责

接口定义在：

```text
Engine/Source/Runtime/Engine/Public/PrimitiveSceneProxy.h
```

最重要的几个接口：

```cpp
virtual void DrawStaticElements(FStaticPrimitiveDrawInterface* PDI) {}
virtual void GetDynamicMeshElements(...) const {}
virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const;
virtual uint32 GetMemoryFootprint() const = 0;
```

职责划分：

| 接口 | 作用 |
|---|---|
| `GetViewRelevance` | 判断这个 Primitive 对某个 View 是否需要绘制、走 static 还是 dynamic、是否进入 BasePass/Depth/Shadow/Translucency 等 |
| `DrawStaticElements` | 静态路径：Proxy 创建后收集一次 Mesh，缓存成 static mesh draw commands |
| `GetDynamicMeshElements` | 动态路径：每帧、每 View 收集 Mesh |
| `GetMemoryFootprint` | 统计 Proxy 内存 |

`FStaticMeshSceneProxy::GetViewRelevance` 通常会设置：

```cpp
Result.bDrawRelevance = IsShown(View) && View->Family->EngineShowFlags.StaticMeshes;
Result.bRenderInMainPass = ShouldRenderInMainPass();
Result.bRenderInDepthPass = ShouldRenderInDepthPass();
Result.bStaticRelevance = true;
```

但在碰撞视图、Bounds 显示、选中调试、特殊 ViewDependent DPG 等情况下，会切到 `bDynamicRelevance = true`。

### 5. Static 路径：DrawStaticElements 到缓存 DrawCommand

Static 路径入口在：

```text
Engine/Source/Runtime/Renderer/Private/PrimitiveSceneInfo.cpp
```

关键函数：

- `FPrimitiveSceneInfo::AddStaticMeshes`
- `FBatchingSPDI::DrawMesh`
- `FPrimitiveSceneInfo::CacheMeshDrawCommands`

流程如下：

```cpp
FBatchingSPDI BatchingSPDI(SceneInfo);
SceneInfo->Proxy->DrawStaticElements(&BatchingSPDI);
```

`DrawStaticElements` 内部会通过 `PDI->DrawMesh(MeshBatch, ScreenSize)` 提交 `FMeshBatch`。`FBatchingSPDI::DrawMesh` 会把它包装为 `FStaticMeshBatch`，放入：

```text
PrimitiveSceneInfo->StaticMeshes
PrimitiveSceneInfo->StaticMeshRelevances
```

随后 `CacheMeshDrawCommands` 会把这些 static mesh 按不同 `EMeshPass` 转成缓存的 `FMeshDrawCommand`。

### 6. Dynamic 路径：每帧 GetDynamicMeshElements

Dynamic 路径主要发生在：

```text
Engine/Source/Runtime/Renderer/Private/SceneVisibility.cpp
```

可见性阶段会先调用：

```cpp
PrimitiveSceneProxy->GetViewRelevance(&View);
```

如果 `ViewRelevance.bDynamicRelevance` 为 true，后续会调用：

```cpp
Primitive->Proxy->GetDynamicMeshElements(...);
```

收集到的动态 `FMeshBatch` 会进入：

```text
View.DynamicMeshElements
View.DynamicMeshElementsPassRelevance
```

然后 `ComputeDynamicMeshRelevance` 根据材质、ViewRelevance 和 Pass 条件决定它进入哪些 `EMeshPass`。最后 `SceneRenderer.SetupMeshPass` 把这些 MeshBatch 交给对应的 MeshPassProcessor。

### Static 与 Dynamic 两条提交路径

```mermaid
flowchart LR
    Proxy["FPrimitiveSceneProxy"]
    Relevance["GetViewRelevance"]

    Proxy --> Relevance
    Relevance --> Static["bStaticRelevance"]
    Relevance --> Dynamic["bDynamicRelevance"]

    Static --> DrawStatic["DrawStaticElements"]
    DrawStatic --> SPDI["FStaticPrimitiveDrawInterface / FBatchingSPDI"]
    SPDI --> StaticMeshes["FPrimitiveSceneInfo::StaticMeshes"]
    StaticMeshes --> Cache["CacheMeshDrawCommands"]
    Cache --> CachedCommands["Cached FMeshDrawCommand"]

    Dynamic --> GDME["GetDynamicMeshElements"]
    GDME --> Collector["FMeshElementCollector"]
    Collector --> ViewMeshes["View.DynamicMeshElements"]
    ViewMeshes --> DynRelevance["ComputeDynamicMeshRelevance"]
    DynRelevance --> SetupPass["SceneRenderer.SetupMeshPass"]
    SetupPass --> DynamicCommands["Per-frame FMeshDrawCommand"]
```

### 7. FMeshBatch 是 SceneProxy 提交给 Mesh Pass 的绘制描述

定义在：

```text
Engine/Source/Runtime/Engine/Public/MeshBatch.h
```

关键结构：

- `FMeshBatch`
- `FMeshBatchElement`

`FStaticMeshSceneProxy::GetMeshElement` 会填充一个 `FMeshBatch`，常见字段包括：

```cpp
OutMeshBatch.VertexFactory
OutMeshBatch.MaterialRenderProxy
OutMeshBatch.LODIndex
OutMeshBatch.SegmentIndex
OutMeshBatch.CastShadow
OutMeshBatch.ReverseCulling
OutMeshBatch.DepthPriorityGroup

OutMeshBatch.Elements[0].IndexBuffer
OutMeshBatch.Elements[0].MinVertexIndex
OutMeshBatch.Elements[0].MaxVertexIndex
OutMeshBatch.Elements[0].NumInstances
```

可以把 `FMeshBatch` 理解成“我要画什么”的描述：

```text
哪个 VertexFactory
哪个 IndexBuffer
哪个 Material
哪个 Section
哪个 LOD
多少 Instance
使用哪个 Primitive uniform / GPUScene primitive id
```

对于任务一，和实例数量最直接相关的是：

```cpp
FMeshBatchElement::NumInstances
FMeshBatchElement::InstanceRuns
FMeshBatchElement::PrimitiveUniformBufferResource
FMeshBatch::VertexFactory
FMeshBatch::MaterialRenderProxy
```

### 8. MeshPassProcessor：FMeshBatch 变成 FMeshDrawCommand

相关源码在：

```text
Engine/Source/Runtime/Renderer/Private/MeshPassProcessor.cpp
```

关键函数：

- `FMeshPassProcessor::GetDrawCommandPrimitiveId`
- `FMeshDrawCommand::SetDrawParametersAndFinalize`
- `FMeshDrawCommand::SubmitDraw`

MeshPassProcessor 会把 `FMeshBatch` 转换成真正可提交的 `FMeshDrawCommand`，并决定：

- PrimitiveId 来自 GPUScene 还是 DynamicPrimitive。
- 绑定哪些 shader。
- 绑定哪些 vertex/index buffer。
- 绑定哪些 material 参数。
- 设置哪个 PSO。
- 最后调用 RHI draw / indexed draw / indirect draw。

### 9. 放回 Render 主流程

在 `FDeferredShadingSceneRenderer::Render()` 的整帧流程里，Primitive 被真正使用的阶段主要是 InitViews 和 MeshPass setup：

```text
Render()
  -> BeginInitViews / EndInitViews
      -> 可见性剔除
      -> GetViewRelevance
      -> GatherDynamicMeshElements
      -> SetupMeshPass
  -> RenderPrePass
  -> RenderBasePass
  -> Shadow / Lighting / Translucency / PostProcess
```

因此，BasePass 或 DepthPass 并不是临时从 `UPrimitiveComponent` 中找对象来画。Primitive 在更早的阶段已经进入 `FScene`，并被整理成：

```text
FPrimitiveSceneInfo
FPrimitiveSceneProxy
StaticMeshes / DynamicMeshElements
Cached MeshDrawCommands / ViewCommands
```

后续各个 Mesh Pass 只是消费这些已经准备好的绘制命令。

### 对任务一的直接启发

“根据距离动态调整 Instance 数量”本质上是 per View 的决策，因此更适合放在 SceneProxy 的渲染侧逻辑里，而不是每帧在游戏线程频繁增删组件实例数据。

最小实现路径可以是：

1. 新建一个 `UPrimitiveComponent` 派生类，保存 `UStaticMesh*`、候选 Instance Transform、距离参数。
2. Override `CreateSceneProxy()`，返回自己的 `FPrimitiveSceneProxy`。
3. Proxy 构造时复制组件数据，避免渲染线程读取 UObject。
4. Override `GetViewRelevance()`，让它具备合适的 `bDynamicRelevance` 和材质相关性。
5. Override `GetDynamicMeshElements()`，根据 `View->ViewMatrices.GetViewOrigin()` 或 View 位置计算本 View 要画多少 instance。
6. 填 `FMeshBatch` / `FMeshBatchElement::NumInstances`，或参考 `FInstancedStaticMeshSceneProxy` 使用 UE 已有 instance 数据路径。

推荐阅读顺序：

1. `UPrimitiveComponent::CreateRenderState_Concurrent`
2. `FScene::AddPrimitive` / `FScene::BatchAddPrimitivesInternal`
3. `UStaticMeshComponent::CreateSceneProxy`
4. `FStaticMeshSceneProxy::GetViewRelevance`
5. `FStaticMeshSceneProxy::GetMeshElement`
6. `FPrimitiveSceneInfo::AddStaticMeshes`
7. `SceneVisibility.cpp` 中的 `GetViewRelevance` / `GetDynamicMeshElements`
8. `MeshBatch.h`
9. `MeshPassProcessor.cpp`

## 任务一执行计划：修改引擎源码实现

决定采用修改引擎源码的方式后，第一版目标不是直接重写 Renderer 底层实例系统，而是在 Engine 模块中新增一个可渲染组件，沿用 UE 现有的 `UPrimitiveComponent -> FPrimitiveSceneProxy -> FMeshBatch` 路线，把“距离动态实例数量”作为 SceneProxy 的 per View 绘制策略实现。

### 目标边界

第一版先实现一个最小可运行版本：

- 新增一个组件，能在 Actor 上挂载并引用一个 `UStaticMesh`。
- 组件持有一组候选 Instance Transform。
- SceneProxy 根据当前 View 和距离参数决定本 View 绘制多少实例。
- 先走 Dynamic 路径，通过 `GetDynamicMeshElements` 每帧提交 `FMeshBatch`。
- 先支持普通 StaticMesh 非 Nanite 路径。
- 先支持 LOD 0 和普通 Section 材质。
- 先不支持 HISM cluster culling、RayTracing 特殊路径、Nanite 特殊路径、per-instance custom data。

第一版的判断标准是：组件能画出来，实例数量能随 View 距离变化，并且不会破坏 UE 现有 StaticMesh/ISM/HISM 路径。

### 计划新增文件

新增组件公开头文件：

```text
Engine/Source/Runtime/Engine/Classes/Components/DistanceInstanceMeshComponent.h
```

新增组件实现文件：

```text
Engine/Source/Runtime/Engine/Private/Components/DistanceInstanceMeshComponent.cpp
```

第一版中，`FDistanceInstanceMeshSceneProxy` 可以先定义在 `DistanceInstanceMeshComponent.cpp` 内部，作为该组件的私有 SceneProxy。这样可以减少公开 API 面积，也避免过早设计过大的抽象。

如果后续代码量增长，再考虑拆分为：

```text
Engine/Source/Runtime/Engine/Private/DistanceInstanceMeshSceneProxy.h
Engine/Source/Runtime/Engine/Private/DistanceInstanceMeshSceneProxy.cpp
```

### 组件类设计

新增类：

```cpp
UCLASS(ClassGroup=Rendering, meta=(BlueprintSpawnableComponent))
class ENGINE_API UDistanceInstanceMeshComponent : public UPrimitiveComponent
```

建议先暴露这些数据：

```cpp
UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Mesh")
TObjectPtr<UStaticMesh> StaticMesh;

UPROPERTY(EditAnywhere, Category="Instances")
TArray<FTransform> InstanceTransforms;

UPROPERTY(EditAnywhere, Category="Distance Instances")
float NearDistance;

UPROPERTY(EditAnywhere, Category="Distance Instances")
float FarDistance;

UPROPERTY(EditAnywhere, Category="Distance Instances")
int32 MinInstanceCount;

UPROPERTY(EditAnywhere, Category="Distance Instances")
float MinInstanceFraction;
```

建议先实现这些接口：

```cpp
virtual FPrimitiveSceneProxy* CreateSceneProxy() override;
virtual FBoxSphereBounds CalcBounds(const FTransform& LocalToWorld) const override;
virtual int32 GetNumMaterials() const override;
virtual UMaterialInterface* GetMaterial(int32 ElementIndex) const override;
virtual void GetUsedMaterials(TArray<UMaterialInterface*>& OutMaterials, bool bGetDebugMaterials = false) const override;

bool SetStaticMesh(UStaticMesh* NewMesh);
int32 AddInstance(const FTransform& InstanceTransform);
void ClearInstances();
bool SetInstanceTransform(int32 InstanceIndex, const FTransform& NewTransform);
int32 GetNumInstances() const;
```

数据变化时，第一版先统一使用：

```cpp
MarkRenderStateDirty();
UpdateBounds();
```

这不是最高性能方案，但适合先验证功能。后续再优化为渲染线程增量更新实例数据。

### Bounds 实现要求

`CalcBounds` 必须覆盖所有候选实例，而不是只覆盖当前绘制出来的实例。

推荐逻辑：

```text
如果没有 StaticMesh 或没有实例：
  返回一个合理的空 Bounds

否则：
  获取 StaticMesh local bounds
  对每个 InstanceTransform 变换 mesh bounds
  合并所有实例 bounds
  最后再用组件 LocalToWorld 变换到世界空间
```

原因是视锥剔除和遮挡剔除发生在 SceneProxy 提交 MeshBatch 之前。如果 Bounds 只覆盖当前绘制实例，距离策略变化或相机移动时，Primitive 可能在进入 `GetDynamicMeshElements` 前就被错误剔除。

### SceneProxy 设计

新增私有类：

```cpp
class FDistanceInstanceMeshSceneProxy : public FPrimitiveSceneProxy
```

构造函数中从组件复制渲染线程需要的数据：

- `FStaticMeshRenderData*`
- `FMaterialRelevance`
- 每个 Section 使用的 `FMaterialRenderProxy`
- `TArray<FMatrix>` 或 `TArray<FTransform>` 形式的实例 Transform
- `NearDistance`
- `FarDistance`
- `MinInstanceCount`
- `MinInstanceFraction`

注意：渲染线程中不要直接读取组件 UObject 状态。`ComponentForDebuggingOnly` 只能用于调试，不应该参与渲染逻辑。

### ViewRelevance 策略

第一版让该组件走 Dynamic 路径：

```cpp
FPrimitiveViewRelevance Result;
Result.bDrawRelevance = IsShown(View);
Result.bDynamicRelevance = true;
Result.bRenderInMainPass = ShouldRenderInMainPass();
Result.bRenderInDepthPass = ShouldRenderInDepthPass();
Result.bShadowRelevance = IsShadowCast(View);
MaterialRelevance.SetPrimitiveViewRelevance(Result);
```

这里不走 Static 路径的原因是：实例数量是 per View 决策，同一个 Primitive 在不同 View 下可能需要不同 instance count。Dynamic 路径最适合第一版验证。

### GetDynamicMeshElements 实现策略

核心流程：

```text
for 每个 View:
  如果 VisibilityMap 不包含该 View，跳过
  根据 ViewOrigin 和 Primitive Bounds/Proxy origin 计算距离
  根据 NearDistance/FarDistance 算出 DrawInstanceCount
  如果 DrawInstanceCount <= 0，跳过
  遍历 StaticMesh LOD0 的 Sections
  为每个 Section 构造 FMeshBatch
  设置 VertexFactory、IndexBuffer、MaterialRenderProxy、LODIndex、SegmentIndex
  设置 BatchElement.NumInstances = DrawInstanceCount
  Collector.AddMesh(ViewIndex, MeshBatch)
```

第一版实例选择规则保持稳定：

```text
Distance <= NearDistance：绘制全部实例
Distance >= FarDistance：绘制 max(MinInstanceCount, InstanceCount * MinInstanceFraction)
中间距离：在全部实例和最小实例数之间线性插值
```

实例选择先使用前 N 个实例，避免随机选择造成闪烁。后续如果视觉分布不理想，再改为稳定 hash、空间排序或预分层采样。

### FMeshBatch 构造参考

主要参考：

```text
Engine/Source/Runtime/Engine/Private/StaticMeshRender.cpp
FStaticMeshSceneProxy::GetMeshElement
```

需要特别关注这些字段：

```cpp
FMeshBatch::VertexFactory
FMeshBatch::MaterialRenderProxy
FMeshBatch::LODIndex
FMeshBatch::SegmentIndex
FMeshBatch::ReverseCulling
FMeshBatch::CastShadow
FMeshBatch::DepthPriorityGroup

FMeshBatchElement::IndexBuffer
FMeshBatchElement::MinVertexIndex
FMeshBatchElement::MaxVertexIndex
FMeshBatchElement::NumPrimitives
FMeshBatchElement::FirstIndex
FMeshBatchElement::NumInstances
```

如果直接复用 StaticMesh 的 VertexFactory 无法表达自定义实例 Transform，则需要参考 `FInstancedStaticMeshSceneProxy` 的实例数据路径。第一版实现时要优先确认 VertexFactory 如何读取 instance transform，这是编码阶段的关键风险点。

### 分阶段实现

阶段 1：组件骨架

- 新增 `UDistanceInstanceMeshComponent`。
- 支持设置 StaticMesh。
- 支持添加、清空、修改 Instance Transform。
- 实现 `CalcBounds`。
- 实现 `GetUsedMaterials` / `GetMaterial` / `GetNumMaterials`。

阶段 2：SceneProxy 骨架

- 新增 `FDistanceInstanceMeshSceneProxy`。
- 实现构造函数，复制组件数据。
- 实现 `GetViewRelevance`。
- 实现 `GetMemoryFootprint`。
- 空实现或最小实现 `GetDynamicMeshElements`，先保证组件注册和创建 Proxy 不崩。

阶段 3：最小绘制

- 在 `GetDynamicMeshElements` 中提交 LOD0 Section 的 `FMeshBatch`。
- 先不做距离裁剪，确认所有实例能绘制。
- 检查材质、索引、VertexFactory、PrimitiveUniformBuffer/GPUScene 相关设置是否正确。

阶段 4：距离控制实例数量

- 加入距离到 instance count 的计算函数。
- 每个 View 单独计算 `DrawInstanceCount`。
- 将结果写入 `FMeshBatchElement::NumInstances` 或对应实例数据路径。
- 验证 Near/Far 参数变化是否能影响绘制数量。

阶段 5：编辑器和运行时可用性

- 支持属性修改后 `MarkRenderStateDirty`。
- 支持 StaticMesh 变化后重建渲染状态。
- 支持实例变化后更新 Bounds 和重建渲染状态。
- 确认 PIE、编辑器视口、多 View 下不会访问游戏线程 UObject。

阶段 6：性能和工程化优化

- 如果第一版验证可行，再考虑减少 `MarkRenderStateDirty` 的使用。
- 将实例数据更新改为渲染线程增量更新。
- 考虑 GPUScene instance data、instance culling 或 indirect draw。
- 考虑 LOD、多 Section、多材质、CustomDepth、Shadow、RayTracing、Nanite fallback 等扩展。

### 验证清单

最小验证：

- 空 StaticMesh 不崩。
- 0 instance 不崩。
- 1 instance 能绘制。
- 多 instance 能绘制。
- Bounds 覆盖所有实例。
- 修改 NearDistance/FarDistance 后，实例数量随距离变化。
- 移动相机时实例选择稳定，不出现明显随机闪烁。
- 编辑器视口和 PIE 都能正常显示。

渲染路径验证：

- `GetViewRelevance` 被调用。
- `GetDynamicMeshElements` 被调用。
- `FMeshBatch` 进入 BasePass / DepthPass。
- 材质显示正确。
- Shadow 开关行为符合 `UPrimitiveComponent` 基础属性。

风险验证：

- StaticMesh 正在编译或 RenderData 为空时不崩。
- 多 Section 材质不会越界。
- 多 View 下每个 View 的 instance count 独立计算。
- 组件销毁、反复注册/反注册不会留下失效 SceneProxy。

### 后续可能的优化方向

第一版 Dynamic 路径适合验证功能，但不是最终性能上限。后续可以逐步考虑：

- 使用 GPUScene instance count，减少 CPU 侧 MeshBatch 重建。
- 使用稳定空间采样，让减少实例时视觉分布更均匀。
- 支持分层实例组，接近 HISM 的 cluster 思路。
- 支持按距离分段生成多个 instance buffer。
- 支持间接绘制或 GPU culling。
- 支持 Nanite fallback 或专门的 Nanite 实例路径。


## 任务一补充：教学版实现与 Hook 版实现的区别


当前 `UDistanceInstanceMeshComponent` 的代码已调整为更适合学习的版本：保留新的组件和新的 `FDistanceInstanceMeshSceneProxy`，但在 `FDistanceInstanceMeshSceneProxy` 中直接 override `GetDynamicMeshElements()`，并复制 `FInstancedStaticMeshSceneProxy::GetDynamicMeshElements()` 的主要流程。

这样做的教学价值是，可以在一个自定义 SceneProxy 里直接看到动态 Primitive 提交流程：

```text
Views / VisibilityMap
-> per View 判断是否可见
-> 选择 LOD
-> 遍历 LOD Section
-> Collector.AllocateMesh()
-> GetMeshElement(...) 构造 FMeshBatch
-> 设置 FMeshBatchElement 的 UserData / LooseUniformBuffer
-> 修改 FMeshBatchElement::NumInstances
-> Collector.AddMesh(...)
```

其中真正属于任务一的自定义逻辑集中在两处：

```cpp
const uint32 MaxVisibleInstances = ComputeMaxVisibleInstancesForView(View);
```

以及：

```cpp
MeshElement.Elements[ElementIndex].NumInstances =
	FMath::Min<uint32>(MeshElement.Elements[ElementIndex].NumInstances, MaxVisibleInstances);
```

这能帮助理解：自定义 Primitive 并不是直接“画东西”，而是在 SceneProxy 阶段向 Renderer 提交一个或多个 `FMeshBatch`，Renderer 后续再把这些 `FMeshBatch` 转换为对应 Mesh Pass 的 draw command。

### Hook 版实现思路

之前的实现采用了更工程化的 hook 方案：在 `FInstancedStaticMeshSceneProxy` 中新增一个虚函数，例如：

```cpp
virtual uint32 GetMaxVisibleInstancesForView(const FSceneView* View) const;
```

然后在父类 `GetDynamicMeshElements()` 内部调用它，再由 `FDistanceInstanceMeshSceneProxy` override 这个函数，返回按距离计算出的实例数量。

这种方案的优点是：

- 改动小。
- 不复制 `GetDynamicMeshElements()` 的大段逻辑。
- Selection、Overlay、LOD、统计、Debug 等父类细节能自动沿用。
- 后续 UE 修改 ISM 动态提交逻辑时，自定义 proxy 更容易跟随父类行为。

缺点是：

- 学习时不容易看到完整的动态提交过程。
- 自定义逻辑被压缩成一个策略函数，不利于理解 `FMeshBatch` 是如何被构造和提交的。
- 需要改动 `FInstancedStaticMeshSceneProxy` 本身，给父类增加扩展点。

因此两种实现适合不同目标：

```text
学习 Primitive 渲染流程：复制并 override GetDynamicMeshElements，更直观。
工程长期维护：父类 hook + 子类覆盖策略函数，更稳妥。
```

当前代码中，hook 方案已在 `InstancedStaticMesh.h` 和 `InstancedStaticMesh.cpp` 中以注释形式保留，并用 `// Ku Custom Start` / `// Ku Custom End` 标记，方便后续对照。
