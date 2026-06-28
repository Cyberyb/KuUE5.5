// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "Components/InstancedStaticMeshComponent.h"
#include "DistanceInstanceMeshComponent.generated.h"

// Ku Custom Start
UENUM(BlueprintType)
enum class ENormalOutlineExpansionMode : uint8
{
	/** Expand along the mesh vertex normal. Best for meshes with proper smooth outline normals. */
	VertexNormal UMETA(DisplayName = "Vertex Normal"),

	/** Expand away from the instance local bounds center. More stable for hard-edged split meshes such as cubes. */
	SmoothFromCenter UMETA(DisplayName = "Smooth From Center")
};

/**
 * Instanced static mesh component that reduces the submitted instance count as the view moves away.
 *
 * This component is intended for renderer-learning experiments. It reuses the normal ISM instance
 * data path and only changes the dynamic mesh submission count in the scene proxy.
 */
UCLASS(ClassGroup = Rendering, meta = (BlueprintSpawnableComponent), Blueprintable)
class ENGINE_API UDistanceInstanceMeshComponent : public UInstancedStaticMeshComponent
{
	GENERATED_BODY()

public:
	UDistanceInstanceMeshComponent(const FObjectInitializer& ObjectInitializer);

	/** Enables per-view distance based instance submission limiting. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Distance Instances")
	bool bEnableDistanceInstanceLimit = true;

	/** Distance at which the component submits MaxVisibleInstanceCount, or all instances when MaxVisibleInstanceCount is 0. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Distance Instances", meta = (ClampMin = "0.0", UIMin = "0.0", ForceUnits = "cm"))
	float NearDistance = 1000.0f;

	/** Distance at which the component submits MinVisibleInstanceCount. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Distance Instances", meta = (ClampMin = "0.0", UIMin = "0.0", ForceUnits = "cm"))
	float FarDistance = 5000.0f;

	/** Minimum number of instances submitted when the view is at or beyond FarDistance. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Distance Instances", meta = (ClampMin = "0", UIMin = "0"))
	int32 MinVisibleInstanceCount = 0;

	/** Maximum number of instances submitted near the component. 0 means all render instances. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Distance Instances", meta = (ClampMin = "0", UIMin = "0"))
	int32 MaxVisibleInstanceCount = 0;

	/** Enables the normal-expanded inverted hull outline pass for this component. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Normal Outline")
	bool bEnableNormalOutline = false;

	/** World-space distance used to expand vertices along their normals. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Normal Outline", meta = (ClampMin = "0.0", UIMin = "0.0", ForceUnits = "cm"))
	float NormalOutlineWidth = 5.0f;

	/** Linear color written by the normal outline pass. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Normal Outline")
	FLinearColor NormalOutlineColor = FLinearColor::Black;

	/** Direction source used by the outline pass when expanding vertices. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Normal Outline")
	ENormalOutlineExpansionMode NormalOutlineExpansionMode = ENormalOutlineExpansionMode::SmoothFromCenter;

	/** Whether the outline hull should write into the main SceneDepth buffer. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Normal Outline")
	bool bNormalOutlineWriteSceneDepth = false;

	UFUNCTION(BlueprintCallable, Category = "Rendering|Distance Instances")
	void SetEnableDistanceInstanceLimit(bool bInEnable);

	UFUNCTION(BlueprintCallable, Category = "Rendering|Distance Instances")
	void SetDistanceInstanceRange(float InNearDistance, float InFarDistance);

	UFUNCTION(BlueprintCallable, Category = "Rendering|Distance Instances")
	void SetDistanceInstanceLimits(int32 InMinVisibleInstanceCount, int32 InMaxVisibleInstanceCount);

	UFUNCTION(BlueprintPure, Category = "Rendering|Distance Instances")
	int32 ComputeVisibleInstanceCountForDistance(float Distance) const;

	UFUNCTION(BlueprintCallable, Category = "Rendering|Normal Outline")
	void SetEnableNormalOutline(bool bInEnable);

	UFUNCTION(BlueprintCallable, Category = "Rendering|Normal Outline")
	void SetNormalOutlineWidth(float InWidth);

	UFUNCTION(BlueprintCallable, Category = "Rendering|Normal Outline")
	void SetNormalOutlineColor(FLinearColor InColor);

	UFUNCTION(BlueprintCallable, Category = "Rendering|Normal Outline")
	void SetNormalOutlineExpansionMode(ENormalOutlineExpansionMode InExpansionMode);

	UFUNCTION(BlueprintCallable, Category = "Rendering|Normal Outline")
	void SetNormalOutlineWriteSceneDepth(bool bInWriteSceneDepth);

	virtual FBoxSphereBounds CalcBounds(const FTransform& BoundTransform) const override;

#if WITH_EDITOR
	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;
#endif

protected:
	virtual FPrimitiveSceneProxy* CreateStaticMeshSceneProxy(Nanite::FMaterialAudit& NaniteMaterials, bool bCreateNanite) override;
};
// Ku Custom End
