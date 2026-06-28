// Copyright Epic Games, Inc. All Rights Reserved.

#include "Components/DistanceInstanceMeshComponent.h"

#include "Engine/InstancedStaticMesh.h"
#include "Engine/World.h"
#include "EngineStats.h"
#include "EngineLogs.h"
#include "HAL/LowLevelMemTracker.h"
#include "NaniteSceneProxy.h"
#include "PSOPrecache.h"
#include "SceneView.h"

// Ku Custom Start
class FDistanceInstanceMeshSceneProxy final : public FInstancedStaticMeshSceneProxy
{
public:
	FDistanceInstanceMeshSceneProxy(UDistanceInstanceMeshComponent* InComponent, ERHIFeatureLevel::Type InFeatureLevel)
		: FInstancedStaticMeshSceneProxy(InComponent, InFeatureLevel)
		, bEnableDistanceInstanceLimit(InComponent->bEnableDistanceInstanceLimit)
		, NearDistance(InComponent->NearDistance)
		, FarDistance(InComponent->FarDistance)
		, MinVisibleInstanceCount(InComponent->MinVisibleInstanceCount)
		, MaxVisibleInstanceCount(InComponent->MaxVisibleInstanceCount)
		, TotalRenderInstanceCount(InComponent->GetNumRenderInstances())
		, bEnableNormalOutline(InComponent->bEnableNormalOutline)
		, NormalOutlineWidth(FMath::Max(InComponent->NormalOutlineWidth, 0.0f))
		, NormalOutlineColor(InComponent->NormalOutlineColor)
		, NormalOutlineExpansionMode(InComponent->NormalOutlineExpansionMode)
		, bNormalOutlineWriteSceneDepth(InComponent->bNormalOutlineWriteSceneDepth)
	{
	}

	virtual SIZE_T GetTypeHash() const override
	{
		static size_t UniquePointer;
		return reinterpret_cast<size_t>(&UniquePointer);
	}

	virtual bool ShouldRenderNormalOutline() const override
	{
		return bEnableNormalOutline && NormalOutlineWidth > 0.0f;
	}

	virtual float GetNormalOutlineWidth() const override
	{
		return NormalOutlineWidth;
	}

	virtual FLinearColor GetNormalOutlineColor() const override
	{
		return NormalOutlineColor;
	}

	virtual uint32 GetNormalOutlineExpansionMode() const override
	{
		return static_cast<uint32>(NormalOutlineExpansionMode);
	}

	virtual bool ShouldNormalOutlineWriteSceneDepth() const override
	{
		return bNormalOutlineWriteSceneDepth;
	}

	// Ku Custom Start
	virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
	{
		FPrimitiveViewRelevance Result = FInstancedStaticMeshSceneProxy::GetViewRelevance(View);
		if (View->Family->EngineShowFlags.InstancedStaticMeshes)
		{
			Result.bStaticRelevance = false;
			Result.bDynamicRelevance = true;
		}
		return Result;
	}
	// Ku Custom End

	virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily, uint32 VisibilityMap, FMeshElementCollector& Collector) const override
	{
		QUICK_SCOPE_CYCLE_COUNTER(STAT_InstancedStaticMeshSceneProxy_GetMeshElements);

		const bool bSelectionRenderEnabled = GIsEditor && ViewFamily.EngineShowFlags.Selection;

		// If the first pass rendered selected instances only, render deselected instances in a second pass.
		const int32 NumSelectionGroups = (bSelectionRenderEnabled && bHasSelectedInstances) ? 2 : 1;

		const FInstancingUserData* PassUserData[2] =
		{
			bHasSelectedInstances && bSelectionRenderEnabled ? &UserData_SelectedInstances : &UserData_AllInstances,
			&UserData_DeselectedInstances
		};

		bool BatchRenderSelection[2] =
		{
			bSelectionRenderEnabled && IsSelected(),
			false
		};

		const bool bIsWireframe = ViewFamily.EngineShowFlags.Wireframe;

		for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ViewIndex++)
		{
			if (VisibilityMap & (1 << ViewIndex))
			{
				const FSceneView* View = Views[ViewIndex];
				FPrimitiveDrawInterface* PDI = Collector.GetPDI(ViewIndex);

				// Ku Custom Start
				const uint32 MaxVisibleInstances = ComputeMaxVisibleInstancesForView(View);
				// Ku Custom End

				for (int32 SelectionGroupIndex = 0; SelectionGroupIndex < NumSelectionGroups; SelectionGroupIndex++)
				{
					const int32 FirstLODIndex = RenderData->GetFirstValidLODIdx(RenderData->CurrentFirstLODIdx);
					const int32 LODIndex = FMath::Max(GetLOD(View), FirstLODIndex);
					const FStaticMeshLODResources& LODModel = RenderData->LODResources[LODIndex];

					FInstancedStaticMeshVFLooseUniformShaderParametersRef LooseUniformBuffer = CreateLooseUniformBuffer(View, PassUserData[SelectionGroupIndex], /*InstancedLODRange=*/0, LODIndex, EUniformBufferUsage::UniformBuffer_SingleFrame);

					for (int32 SectionIndex = 0; SectionIndex < LODModel.Sections.Num(); SectionIndex++)
					{
						const int32 NumBatches = GetNumMeshBatches();

						for (int32 BatchIndex = 0; BatchIndex < NumBatches; BatchIndex++)
						{
							FMeshBatch& MeshElement = Collector.AllocateMesh();

							if (GetMeshElement(LODIndex, BatchIndex, SectionIndex, GetDepthPriorityGroup(View), BatchRenderSelection[SelectionGroupIndex], true, MeshElement))
							{
								//@todo-rco this is only supporting selection on the first element
								MeshElement.Elements[0].UserData = PassUserData[SelectionGroupIndex];
								MeshElement.Elements[0].bUserDataIsColorVertexBuffer = false;
								MeshElement.Elements[0].LooseParametersUniformBuffer = LooseUniformBuffer;
								MeshElement.bCanApplyViewModeOverrides = true;
								MeshElement.bUseSelectionOutline = BatchRenderSelection[SelectionGroupIndex];
								MeshElement.bUseWireframeSelectionColoring = BatchRenderSelection[SelectionGroupIndex];

								if (View->bRenderFirstInstanceOnly)
								{
									for (int32 ElementIndex = 0; ElementIndex < MeshElement.Elements.Num(); ElementIndex++)
									{
										MeshElement.Elements[ElementIndex].NumInstances = FMath::Min<uint32>(MeshElement.Elements[ElementIndex].NumInstances, 1);
									}
								}
								else
								{
									// Ku Custom Start
									for (int32 ElementIndex = 0; ElementIndex < MeshElement.Elements.Num(); ElementIndex++)
									{
										MeshElement.Elements[ElementIndex].bFetchInstanceCountFromScene = false;
										MeshElement.Elements[ElementIndex].NumInstances = FMath::Min<uint32>(MeshElement.Elements[ElementIndex].NumInstances, MaxVisibleInstances);
									}
									// Ku Custom End
								}

								Collector.AddMesh(ViewIndex, MeshElement);
								INC_DWORD_STAT_BY(STAT_StaticMeshTriangles, MeshElement.GetNumPrimitives());

								if (OverlayMaterial != nullptr)
								{
									FMeshBatch& OverlayMeshBatch = Collector.AllocateMesh();
									OverlayMeshBatch = MeshElement;
									OverlayMeshBatch.bOverlayMaterial = true;
									OverlayMeshBatch.CastShadow = false;
									OverlayMeshBatch.bSelectable = false;
									OverlayMeshBatch.MaterialRenderProxy = OverlayMaterial->GetRenderProxy();
									// make sure overlay is always rendered on top of base mesh
									OverlayMeshBatch.MeshIdInPrimitive += LODModel.Sections.Num();
									Collector.AddMesh(ViewIndex, OverlayMeshBatch);

									INC_DWORD_STAT_BY(STAT_StaticMeshTriangles, OverlayMeshBatch.GetNumPrimitives());
								}
							}
						}
					}
				}

				// Draw the bounds
				RenderBounds(PDI, View->Family->EngineShowFlags, GetBounds(), IsSelected());

#if ENABLE_DRAW_DEBUG
				if (AllowDebugViewmodes())
				{
					if (ViewFamily.EngineShowFlags.InstancedStaticMeshes)
					{
						RenderBounds(Collector.GetPDI(ViewIndex), ViewFamily.EngineShowFlags, GetBounds(), IsSelected());
					}
				}
#endif
			}
		}
	}

private:
	uint32 ComputeMaxVisibleInstancesForView(const FSceneView* View) const
	{
		if (!bEnableDistanceInstanceLimit || View == nullptr || TotalRenderInstanceCount <= 0)
		{
			return MAX_uint32;
		}

		const float Distance = FVector::Dist(View->ViewMatrices.GetViewOrigin(), GetBounds().Origin);
		const int32 VisibleInstanceCount = ComputeVisibleInstanceCount(Distance);
		return static_cast<uint32>(FMath::Max(VisibleInstanceCount, 0));
	}

	int32 ComputeVisibleInstanceCount(float Distance) const
	{
		const int32 EffectiveMaxInstanceCount = MaxVisibleInstanceCount > 0
			? FMath::Min(MaxVisibleInstanceCount, TotalRenderInstanceCount)
			: TotalRenderInstanceCount;
		const int32 EffectiveMinInstanceCount = FMath::Clamp(MinVisibleInstanceCount, 0, EffectiveMaxInstanceCount);

		const float SafeNearDistance = FMath::Max(NearDistance, 0.0f);
		const float SafeFarDistance = FMath::Max(FarDistance, SafeNearDistance);

		const float Alpha = SafeFarDistance > SafeNearDistance
			? FMath::Clamp((Distance - SafeNearDistance) / (SafeFarDistance - SafeNearDistance), 0.0f, 1.0f)
			: (Distance > SafeNearDistance ? 1.0f : 0.0f);

		return FMath::RoundToInt(FMath::Lerp(static_cast<float>(EffectiveMaxInstanceCount), static_cast<float>(EffectiveMinInstanceCount), Alpha));
	}

	bool bEnableDistanceInstanceLimit;
	float NearDistance;
	float FarDistance;
	int32 MinVisibleInstanceCount;
	int32 MaxVisibleInstanceCount;
	int32 TotalRenderInstanceCount;
	bool bEnableNormalOutline;
	float NormalOutlineWidth;
	FLinearColor NormalOutlineColor;
	ENormalOutlineExpansionMode NormalOutlineExpansionMode;
	bool bNormalOutlineWriteSceneDepth;
};

UDistanceInstanceMeshComponent::UDistanceInstanceMeshComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
{
}

void UDistanceInstanceMeshComponent::SetEnableDistanceInstanceLimit(bool bInEnable)
{
	if (bEnableDistanceInstanceLimit != bInEnable)
	{
		bEnableDistanceInstanceLimit = bInEnable;
		MarkRenderStateDirty();
	}
}

void UDistanceInstanceMeshComponent::SetDistanceInstanceRange(float InNearDistance, float InFarDistance)
{
	const float NewNearDistance = FMath::Max(InNearDistance, 0.0f);
	const float NewFarDistance = FMath::Max(InFarDistance, NewNearDistance);

	if (!FMath::IsNearlyEqual(NearDistance, NewNearDistance) || !FMath::IsNearlyEqual(FarDistance, NewFarDistance))
	{
		NearDistance = NewNearDistance;
		FarDistance = NewFarDistance;
		MarkRenderStateDirty();
	}
}

void UDistanceInstanceMeshComponent::SetDistanceInstanceLimits(int32 InMinVisibleInstanceCount, int32 InMaxVisibleInstanceCount)
{
	const int32 NewMinVisibleInstanceCount = FMath::Max(InMinVisibleInstanceCount, 0);
	const int32 NewMaxVisibleInstanceCount = FMath::Max(InMaxVisibleInstanceCount, 0);

	if (MinVisibleInstanceCount != NewMinVisibleInstanceCount || MaxVisibleInstanceCount != NewMaxVisibleInstanceCount)
	{
		MinVisibleInstanceCount = NewMinVisibleInstanceCount;
		MaxVisibleInstanceCount = NewMaxVisibleInstanceCount;
		MarkRenderStateDirty();
	}
}

int32 UDistanceInstanceMeshComponent::ComputeVisibleInstanceCountForDistance(float Distance) const
{
	const int32 TotalRenderInstanceCount = GetNumRenderInstances();
	if (!bEnableDistanceInstanceLimit || TotalRenderInstanceCount <= 0)
	{
		return TotalRenderInstanceCount;
	}

	const int32 EffectiveMaxInstanceCount = MaxVisibleInstanceCount > 0
		? FMath::Min(MaxVisibleInstanceCount, TotalRenderInstanceCount)
		: TotalRenderInstanceCount;
	const int32 EffectiveMinInstanceCount = FMath::Clamp(MinVisibleInstanceCount, 0, EffectiveMaxInstanceCount);

	const float SafeNearDistance = FMath::Max(NearDistance, 0.0f);
	const float SafeFarDistance = FMath::Max(FarDistance, SafeNearDistance);
	const float Alpha = SafeFarDistance > SafeNearDistance
		? FMath::Clamp((Distance - SafeNearDistance) / (SafeFarDistance - SafeNearDistance), 0.0f, 1.0f)
		: (Distance > SafeNearDistance ? 1.0f : 0.0f);

	return FMath::RoundToInt(FMath::Lerp(static_cast<float>(EffectiveMaxInstanceCount), static_cast<float>(EffectiveMinInstanceCount), Alpha));
}

void UDistanceInstanceMeshComponent::SetEnableNormalOutline(bool bInEnable)
{
	if (bEnableNormalOutline != bInEnable)
	{
		bEnableNormalOutline = bInEnable;
		UpdateBounds();
		MarkRenderStateDirty();
	}
}

void UDistanceInstanceMeshComponent::SetNormalOutlineWidth(float InWidth)
{
	const float NewWidth = FMath::Max(InWidth, 0.0f);
	if (!FMath::IsNearlyEqual(NormalOutlineWidth, NewWidth))
	{
		NormalOutlineWidth = NewWidth;
		UpdateBounds();
		MarkRenderStateDirty();
	}
}

void UDistanceInstanceMeshComponent::SetNormalOutlineColor(FLinearColor InColor)
{
	if (NormalOutlineColor != InColor)
	{
		NormalOutlineColor = InColor;
		MarkRenderStateDirty();
	}
}

void UDistanceInstanceMeshComponent::SetNormalOutlineExpansionMode(ENormalOutlineExpansionMode InExpansionMode)
{
	if (NormalOutlineExpansionMode != InExpansionMode)
	{
		NormalOutlineExpansionMode = InExpansionMode;
		MarkRenderStateDirty();
	}
}

void UDistanceInstanceMeshComponent::SetNormalOutlineWriteSceneDepth(bool bInWriteSceneDepth)
{
	if (bNormalOutlineWriteSceneDepth != bInWriteSceneDepth)
	{
		bNormalOutlineWriteSceneDepth = bInWriteSceneDepth;
		MarkRenderStateDirty();
	}
}

FBoxSphereBounds UDistanceInstanceMeshComponent::CalcBounds(const FTransform& BoundTransform) const
{
	FBoxSphereBounds Result = Super::CalcBounds(BoundTransform);
	if (bEnableNormalOutline && NormalOutlineWidth > 0.0f)
	{
		Result.BoxExtent += FVector(NormalOutlineWidth);
		Result.SphereRadius += NormalOutlineWidth;
	}
	return Result;
}

#if WITH_EDITOR
void UDistanceInstanceMeshComponent::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	NearDistance = FMath::Max(NearDistance, 0.0f);
	FarDistance = FMath::Max(FarDistance, NearDistance);
	MinVisibleInstanceCount = FMath::Max(MinVisibleInstanceCount, 0);
	MaxVisibleInstanceCount = FMath::Max(MaxVisibleInstanceCount, 0);
	NormalOutlineWidth = FMath::Max(NormalOutlineWidth, 0.0f);
	UpdateBounds();
	MarkRenderStateDirty();
}
#endif

FPrimitiveSceneProxy* UDistanceInstanceMeshComponent::CreateStaticMeshSceneProxy(Nanite::FMaterialAudit& NaniteMaterials, bool bCreateNanite)
{
	LLM_SCOPE(ELLMTag::InstancedMesh);

	if (CheckPSOPrecachingAndBoostPriority() && GetPSOPrecacheProxyCreationStrategy() == EPSOPrecacheProxyCreationStrategy::DelayUntilPSOPrecached)
	{
		UE_LOG(LogStaticMesh, Verbose, TEXT("Skipping CreateSceneProxy for UDistanceInstanceMeshComponent %s (PSOs are still compiling)"), *GetFullName());
		return nullptr;
	}

	if (bCreateNanite)
	{
		return Super::CreateStaticMeshSceneProxy(NaniteMaterials, bCreateNanite);
	}

	return ::new FDistanceInstanceMeshSceneProxy(this, GetWorld()->GetFeatureLevel());
}
// Ku Custom End
