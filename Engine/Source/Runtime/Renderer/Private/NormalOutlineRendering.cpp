// Copyright Epic Games, Inc. All Rights Reserved.

#include "NormalOutlineRendering.h"

#include "DeferredShadingRenderer.h"
#include "MeshPassProcessor.inl"
#include "PrimitiveSceneProxy.h"
#include "RenderCore.h"
#include "ScenePrivate.h"

DECLARE_GPU_STAT_NAMED(RenderNormalOutlinePass, TEXT("Render Normal Outline Pass"));

static bool IsNormalOutlineSupportedVertexFactory(const FVertexFactoryType* VertexFactoryType)
{
	static const FVertexFactoryType* InstancedStaticMeshVertexFactoryType = FindVertexFactoryType(TEXT("FInstancedStaticMeshVertexFactory"));
	return VertexFactoryType == InstancedStaticMeshVertexFactoryType;
}

class FNormalOutlineVS : public FMeshMaterialShader
{
public:
	DECLARE_SHADER_TYPE(FNormalOutlineVS, MeshMaterial);

	FNormalOutlineVS() = default;

	FNormalOutlineVS(const ShaderMetaType::CompiledShaderInitializerType& Initializer)
		: FMeshMaterialShader(Initializer)
	{
		NormalOutlineWidth.Bind(Initializer.ParameterMap, TEXT("NormalOutlineWidth"));
		NormalOutlineExpansionMode.Bind(Initializer.ParameterMap, TEXT("NormalOutlineExpansionMode"));
	}

	static bool ShouldCompilePermutation(const FMeshMaterialShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5)
			&& IsNormalOutlineSupportedVertexFactory(Parameters.VertexFactoryType)
			&& IsOpaqueOrMaskedBlendMode(Parameters.MaterialParameters)
			&& FMeshMaterialShader::ShouldCompilePermutation(Parameters);
	}

	void GetShaderBindings(
		const FScene* Scene,
		ERHIFeatureLevel::Type FeatureLevel,
		const FPrimitiveSceneProxy* PrimitiveSceneProxy,
		const FMaterialRenderProxy& MaterialRenderProxy,
		const FMaterial& Material,
		const FMeshMaterialShaderElementData& ShaderElementData,
		FMeshDrawSingleShaderBindings& ShaderBindings) const
	{
		FMeshMaterialShader::GetShaderBindings(Scene, FeatureLevel, PrimitiveSceneProxy, MaterialRenderProxy, Material, ShaderElementData, ShaderBindings);
		ShaderBindings.Add(NormalOutlineWidth, PrimitiveSceneProxy ? PrimitiveSceneProxy->GetNormalOutlineWidth() : 0.0f);
		ShaderBindings.Add(NormalOutlineExpansionMode, PrimitiveSceneProxy ? PrimitiveSceneProxy->GetNormalOutlineExpansionMode() : 0u);
	}

private:
	LAYOUT_FIELD(FShaderParameter, NormalOutlineWidth);
	LAYOUT_FIELD(FShaderParameter, NormalOutlineExpansionMode);
};

class FNormalOutlinePS : public FMeshMaterialShader
{
public:
	DECLARE_SHADER_TYPE(FNormalOutlinePS, MeshMaterial);

	FNormalOutlinePS() = default;

	FNormalOutlinePS(const ShaderMetaType::CompiledShaderInitializerType& Initializer)
		: FMeshMaterialShader(Initializer)
	{
		NormalOutlineColor.Bind(Initializer.ParameterMap, TEXT("NormalOutlineColor"));
	}

	static bool ShouldCompilePermutation(const FMeshMaterialShaderPermutationParameters& Parameters)
	{
		return FNormalOutlineVS::ShouldCompilePermutation(Parameters);
	}

	void GetShaderBindings(
		const FScene* Scene,
		ERHIFeatureLevel::Type FeatureLevel,
		const FPrimitiveSceneProxy* PrimitiveSceneProxy,
		const FMaterialRenderProxy& MaterialRenderProxy,
		const FMaterial& Material,
		const FMeshMaterialShaderElementData& ShaderElementData,
		FMeshDrawSingleShaderBindings& ShaderBindings) const
	{
		FMeshMaterialShader::GetShaderBindings(Scene, FeatureLevel, PrimitiveSceneProxy, MaterialRenderProxy, Material, ShaderElementData, ShaderBindings);
		const FLinearColor OutlineColor = PrimitiveSceneProxy ? PrimitiveSceneProxy->GetNormalOutlineColor() : FLinearColor::Black;
		ShaderBindings.Add(NormalOutlineColor, FVector4f(OutlineColor));
	}

private:
	LAYOUT_FIELD(FShaderParameter, NormalOutlineColor);
};

IMPLEMENT_SHADER_TYPE(, FNormalOutlineVS, TEXT("/Engine/Private/NormalOutlinePassShader.usf"), TEXT("MainVertexShader"), SF_Vertex);
IMPLEMENT_SHADER_TYPE(, FNormalOutlinePS, TEXT("/Engine/Private/NormalOutlinePassShader.usf"), TEXT("MainPixelShader"), SF_Pixel);

static bool GetNormalOutlinePassShaders(
	const FMaterial& Material,
	const FVertexFactoryType* VertexFactoryType,
	ERHIFeatureLevel::Type FeatureLevel,
	TShaderRef<FNormalOutlineVS>& VertexShader,
	TShaderRef<FNormalOutlinePS>& PixelShader)
{
	FMaterialShaderTypes ShaderTypes;
	ShaderTypes.AddShaderType<FNormalOutlineVS>();
	ShaderTypes.AddShaderType<FNormalOutlinePS>();

	FMaterialShaders Shaders;
	if (!Material.TryGetShaders(ShaderTypes, VertexFactoryType, Shaders))
	{
		return false;
	}

	Shaders.TryGetVertexShader(VertexShader);
	Shaders.TryGetPixelShader(PixelShader);
	return VertexShader.IsValid() && PixelShader.IsValid();
}

FNormalOutlineMeshProcessor::FNormalOutlineMeshProcessor(
	const FScene* Scene,
	ERHIFeatureLevel::Type InFeatureLevel,
	const FSceneView* InViewIfDynamicMeshCommand,
	const FMeshPassProcessorRenderState& InPassDrawRenderState,
	FMeshPassDrawListContext* InDrawListContext)
	: FMeshPassProcessor(EMeshPass::NormalOutlinePass, Scene, InFeatureLevel, InViewIfDynamicMeshCommand, InDrawListContext)
	, PassDrawRenderState(InPassDrawRenderState)
{
}

static FMeshPassProcessor* CreateNormalOutlinePassProcessor(
	ERHIFeatureLevel::Type InFeatureLevel,
	const FScene* Scene,
	const FSceneView* InViewIfDynamicMeshCommand,
	FMeshPassDrawListContext* InDrawListContext)
{
	const ERHIFeatureLevel::Type FeatureLevel = InViewIfDynamicMeshCommand ? InViewIfDynamicMeshCommand->GetFeatureLevel() : InFeatureLevel;

	FMeshPassProcessorRenderState PassState;
	PassState.SetBlendState(TStaticBlendState<>::GetRHI());
	PassState.SetDepthStencilState(TStaticDepthStencilState<false, CF_DepthNearOrEqual>::GetRHI());

	return new FNormalOutlineMeshProcessor(Scene, FeatureLevel, InViewIfDynamicMeshCommand, PassState, InDrawListContext);
}

REGISTER_MESHPASSPROCESSOR_AND_PSOCOLLECTOR(
	NormalOutlinePass,
	CreateNormalOutlinePassProcessor,
	EShadingPath::Deferred,
	EMeshPass::NormalOutlinePass,
	EMeshPassFlags::MainView);

void FNormalOutlineMeshProcessor::AddMeshBatch(
	const FMeshBatch& RESTRICT MeshBatch,
	uint64 BatchElementMask,
	const FPrimitiveSceneProxy* RESTRICT PrimitiveSceneProxy,
	int32 StaticMeshId)
{
	if (!PrimitiveSceneProxy
		|| !PrimitiveSceneProxy->ShouldRenderNormalOutline()
		|| PrimitiveSceneProxy->IsNaniteMesh()
		|| !MeshBatch.bUseForMaterial
		|| MeshBatch.bOverlayMaterial)
	{
		return;
	}

	const FMaterialRenderProxy* MaterialRenderProxy = MeshBatch.MaterialRenderProxy;
	while (MaterialRenderProxy)
	{
		const FMaterial* Material = MaterialRenderProxy->GetMaterialNoFallback(FeatureLevel);
		if (Material)
		{
			if (!IsOpaqueOrMaskedBlendMode(*Material))
			{
				return;
			}

			if (Process(MeshBatch, BatchElementMask, StaticMeshId, PrimitiveSceneProxy, *MaterialRenderProxy, *Material))
			{
				return;
			}
		}

		MaterialRenderProxy = MaterialRenderProxy->GetFallback(FeatureLevel);
	}
}

bool FNormalOutlineMeshProcessor::Process(
	const FMeshBatch& MeshBatch,
	uint64 BatchElementMask,
	int32 StaticMeshId,
	const FPrimitiveSceneProxy* RESTRICT PrimitiveSceneProxy,
	const FMaterialRenderProxy& RESTRICT MaterialRenderProxy,
	const FMaterial& RESTRICT MaterialResource)
{
	TMeshProcessorShaders<FNormalOutlineVS, FNormalOutlinePS> PassShaders;
	if (!GetNormalOutlinePassShaders(
		MaterialResource,
		MeshBatch.VertexFactory->GetType(),
		FeatureLevel,
		PassShaders.VertexShader,
		PassShaders.PixelShader))
	{
		return false;
	}

	const FMeshDrawingPolicyOverrideSettings OverrideSettings = ComputeMeshOverrideSettings(MeshBatch);
	const ERasterizerFillMode MeshFillMode = ComputeMeshFillMode(MaterialResource, OverrideSettings);
	const bool bReverseCullMode = !!(OverrideSettings.MeshOverrideFlags & EDrawingPolicyOverrideFlags::ReverseCullMode);
	const ERasterizerCullMode MeshCullMode = bReverseCullMode ? CM_CW : CM_CCW;

	FMeshMaterialShaderElementData ShaderElementData;
	ShaderElementData.InitializeMeshMaterialData(ViewIfDynamicMeshCommand, PrimitiveSceneProxy, MeshBatch, StaticMeshId, false);

	const FMeshDrawCommandSortKey SortKey = CalculateMeshStaticSortKey(PassShaders.VertexShader, PassShaders.PixelShader);
	FMeshPassProcessorRenderState DrawRenderState = PassDrawRenderState;
	if (PrimitiveSceneProxy->ShouldNormalOutlineWriteSceneDepth())
	{
		DrawRenderState.SetDepthStencilState(TStaticDepthStencilState<true, CF_DepthNearOrEqual>::GetRHI());
	}
	else
	{
		DrawRenderState.SetDepthStencilState(TStaticDepthStencilState<false, CF_DepthNearOrEqual>::GetRHI());
	}

	BuildMeshDrawCommands(
		MeshBatch,
		BatchElementMask,
		PrimitiveSceneProxy,
		MaterialRenderProxy,
		MaterialResource,
		DrawRenderState,
		PassShaders,
		MeshFillMode,
		MeshCullMode,
		SortKey,
		EMeshPassFeatures::Default,
		ShaderElementData);

	return true;
}

bool ShouldRenderNormalOutlinePass(const FViewInfo& View)
{
	return View.FeatureLevel >= ERHIFeatureLevel::SM5
		&& !IsForwardShadingEnabled(View.GetShaderPlatform())
		&& !View.CustomRenderPass
		&& View.ShouldRenderView()
		&& View.ParallelMeshDrawCommandPasses[EMeshPass::NormalOutlinePass].HasAnyDraw();
}

bool ShouldRenderNormalOutlinePass(TArrayView<FViewInfo> Views)
{
	for (const FViewInfo& View : Views)
	{
		if (ShouldRenderNormalOutlinePass(View))
		{
			return true;
		}
	}
	return false;
}

BEGIN_SHADER_PARAMETER_STRUCT(FNormalOutlinePassParameters, )
	SHADER_PARAMETER_STRUCT_INCLUDE(FViewShaderParameters, View)
	SHADER_PARAMETER_STRUCT_INCLUDE(FInstanceCullingDrawParams, InstanceCullingDrawParams)
	RENDER_TARGET_BINDING_SLOTS()
END_SHADER_PARAMETER_STRUCT()

void FDeferredShadingSceneRenderer::RenderNormalOutlinePass(
	FRDGBuilder& GraphBuilder,
	TArrayView<FViewInfo> InViews,
	FSceneTextures& SceneTextures,
	const FScene* Scene)
{
	RDG_CSV_STAT_EXCLUSIVE_SCOPE(GraphBuilder, RenderNormalOutlinePass);
	RDG_EVENT_SCOPE_STAT(GraphBuilder, RenderNormalOutlinePass, "RenderNormalOutlinePass");
	RDG_GPU_STAT_SCOPE(GraphBuilder, RenderNormalOutlinePass);

	for (FViewInfo& View : InViews)
	{
		if (!ShouldRenderNormalOutlinePass(View))
		{
			continue;
		}

		FParallelMeshDrawCommandPass& ParallelMeshPass = View.ParallelMeshDrawCommandPasses[EMeshPass::NormalOutlinePass];
		View.BeginRenderView();

		FNormalOutlinePassParameters* PassParameters = GraphBuilder.AllocParameters<FNormalOutlinePassParameters>();
		PassParameters->View = View.GetShaderParameters();
		PassParameters->RenderTargets[0] = FRenderTargetBinding(SceneTextures.Color.Target, ERenderTargetLoadAction::ELoad);
		PassParameters->RenderTargets.DepthStencil = FDepthStencilBinding(
			SceneTextures.Depth.Target,
			ERenderTargetLoadAction::ELoad,
			FExclusiveDepthStencil::DepthWrite_StencilNop);

		ParallelMeshPass.BuildRenderingCommands(GraphBuilder, Scene->GPUScene, PassParameters->InstanceCullingDrawParams);
		GraphBuilder.AddDispatchPass(
			RDG_EVENT_NAME("NormalOutlinePass"),
			PassParameters,
			ERDGPassFlags::Raster,
			[&ParallelMeshPass, PassParameters](FRDGDispatchPassBuilder& DispatchPassBuilder)
			{
				ParallelMeshPass.Dispatch(DispatchPassBuilder, &PassParameters->InstanceCullingDrawParams);
			});
	}
}
