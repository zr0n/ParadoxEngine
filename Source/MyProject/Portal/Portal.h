// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "Portal.generated.h"

class UStaticMeshComponent;
class UBoxComponent;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UMaterialInterface;
class UMaterialInstanceDynamic;

/**
 *  A Portal-style portal. The portal surface faces along the actor's +X (forward) axis.
 *  Each portal renders the view from its LinkedPortal into a render target shown on its
 *  surface, and teleports actors that cross the surface through to the linked portal.
 */
UCLASS()
class MYPROJECT_API APortal : public AActor
{
	GENERATED_BODY()

public:
	APortal();

	virtual void Tick(float DeltaSeconds) override;

	/** Maps a world-space transform on this portal's side to the equivalent transform on the linked portal's side (mirrored 180 around Up). */
	FTransform GetPortalTransform() const;

protected:
	virtual void BeginPlay() override;
	virtual void OnConstruction(const FTransform& Transform) override;

	/** Orients the plane vertical (face along +X) and scales it to fill the trigger's width/height. */
	void MatchMeshToTrigger();

	/** Places the capture camera relative to the linked portal to match the player's view of this portal, then captures. */
	void UpdateCapture();

	/** Render target size: CaptureResolution on the longer axis, the other derived from the current viewport aspect. */
	void GetDesiredRenderTargetSize(int32& OutX, int32& OutY) const;

	/** Detects actors crossing the portal surface and teleports them. */
	void UpdateTeleport();

	void TeleportActor(AActor* Actor);

	/** Maps a velocity through the portal: rotated by the exit yaw delta when aligned, full portal transform otherwise. */
	FVector RedirectVelocity(const FVector& Velocity, const FTransform& PortalTransform, float DeltaYaw) const;

	bool ShouldTeleport(const AActor* Actor) const;

	UFUNCTION()
	void OnTriggerBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult);

	UFUNCTION()
	void OnTriggerEndOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex);

protected:
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	USceneComponent* PortalRoot;

	/** Flat surface the portal view is drawn on. Should face +X. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	UStaticMeshComponent* PortalMesh;

	/** Volume straddling the surface used to detect actors crossing through. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	UBoxComponent* TeleportTrigger;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Portal")
	USceneCaptureComponent2D* SceneCapture;

	/** The portal this one connects to. Set on each instance; both portals should reference each other. */
	UPROPERTY(EditInstanceOnly, BlueprintReadWrite, Category = "Portal")
	TObjectPtr<APortal> LinkedPortal;

	/** Base material exposing the texture parameter, sampled with screen-aligned UVs. If left empty, the material already on PortalMesh (slot 0) is used. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	TObjectPtr<UMaterialInterface> PortalMaterial;

	/** Name of the texture parameter in the portal material that receives the live render target. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	FName TextureParameterName = TEXT("PortalTexture");

	/** Render target resolution on its longer axis, in pixels. Fixed regardless of viewport size; the other axis is
	 *  derived from the viewport's aspect, so the portal looks/costs the same at any resolution and works in portrait. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "128", ClampMax = "4096"))
	int32 CaptureResolution = 1440;

	/** Beyond this distance from the player camera the portal stops capturing (0 = always capture). Saves GPU. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal", meta = (ClampMin = "0.0"))
	float MaxCaptureDistance = 8000.0f;

	/** When true, the portal plane is kept vertical (facing +X) and scaled to match the trigger's width/height. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	bool bAutoSizeMeshToTrigger = true;

	/**
	 * Flips the mapping 180 around Up so the FRONT of this portal maps to the FRONT of the linked one
	 * (Portal-game layout: portals facing each other / into their rooms). Drives BOTH the capture camera
	 * and the teleport so they stay consistent. Leave OFF when the two portals face the same direction.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	bool bMirrorThroughPortal = false;

	/** Draws the virtual capture camera and the linked portal's facing for debugging the mapping. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	bool bShowDebug = false;

	/**
	 * On teleport, exit facing the way the destination portal points (snaps view yaw, keeps pitch) and
	 * rotates velocity by the same yaw to conserve momentum. Off = full physically-mirrored transform.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Portal")
	bool bExitAlignedToPortal = true;

private:
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> RenderTarget;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> PortalMID;

	/** Actors currently inside the trigger, mapped to their signed distance to the surface last frame. */
	UPROPERTY(Transient)
	TMap<TObjectPtr<AActor>, float> TrackedActors;

	/** Actors that just teleported, mapped to the world time until which this portal ignores them. */
	UPROPERTY(Transient)
	TMap<TObjectPtr<AActor>, float> TeleportCooldown;

	int32 CachedViewportX = 0;
	int32 CachedViewportY = 0;
};
