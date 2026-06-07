// Copyright Epic Games, Inc. All Rights Reserved.

#include "Portal.h"
#include "MyProject.h"
#include "DrawDebugHelpers.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/StaticMesh.h"
#include "Components/StaticMeshComponent.h"
#include "Components/BoxComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "Engine/Scene.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/Character.h"
#include "GameFramework/CharacterMovementComponent.h"
#include "GameFramework/Controller.h"
#include "GameFramework/PlayerController.h"
#include "Camera/PlayerCameraManager.h"
#include "Engine/LocalPlayer.h"
#include "SceneView.h"
#include "Kismet/GameplayStatics.h"

APortal::APortal()
{
	PrimaryActorTick.bCanEverTick = true;
	// Run after the camera has been updated this frame so the capture matches the rendered view.
	PrimaryActorTick.TickGroup = TG_PostUpdateWork;

	PortalRoot = CreateDefaultSubobject<USceneComponent>(TEXT("PortalRoot"));
	SetRootComponent(PortalRoot);

	PortalMesh = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("PortalMesh"));
	PortalMesh->SetupAttachment(PortalRoot);
	PortalMesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	PortalMesh->SetCastShadow(false);
	// Don't let wall decals/AO/contact shadows bleed onto the portal surface near edges.
	PortalMesh->SetReceivesDecals(false);
	// Never let any portal surface appear inside a scene capture (avoids the black self-capture / feedback).
	PortalMesh->SetHiddenInSceneCapture(true);

	static ConstructorHelpers::FObjectFinder<UStaticMesh> PlaneMesh(TEXT("/Engine/BasicShapes/Plane.Plane"));
	if (PlaneMesh.Succeeded())
	{
		PortalMesh->SetStaticMesh(PlaneMesh.Object);
	}

	TeleportTrigger = CreateDefaultSubobject<UBoxComponent>(TEXT("TeleportTrigger"));
	TeleportTrigger->SetupAttachment(PortalRoot);
	TeleportTrigger->SetBoxExtent(FVector(40.0f, 100.0f, 100.0f));
	TeleportTrigger->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
	TeleportTrigger->SetCollisionObjectType(ECC_WorldDynamic);
	TeleportTrigger->SetCollisionResponseToAllChannels(ECR_Overlap);
	TeleportTrigger->SetGenerateOverlapEvents(true);

	MatchMeshToTrigger();

	SceneCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("SceneCapture"));
	SceneCapture->SetupAttachment(PortalRoot);
	SceneCapture->bCaptureEveryFrame = false;
	SceneCapture->bCaptureOnMovement = false;
	// SceneColorHDR is captured before exposure/tonemap, so the portal is exposed and tonemapped together
	// with the main view (matches brightness) and carries no TAA ghosting (SceneColorHDR is pre-TAA).
	SceneCapture->CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
	SceneCapture->bEnableClipPlane = false;
	// Lumen needs persistent temporal state to be stable in a capture.
	SceneCapture->bAlwaysPersistRenderingState = true;
	SceneCapture->bUseRayTracingIfEnabled = true;

	// Scene captures don't use Lumen GI/Reflections unless told to explicitly, which is why the portal
	// lighting looked flat/different from the main view. Force the same methods as the main view.
	SceneCapture->PostProcessSettings.bOverride_DynamicGlobalIlluminationMethod = true;
	SceneCapture->PostProcessSettings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;
	SceneCapture->PostProcessSettings.bOverride_ReflectionMethod = true;
	SceneCapture->PostProcessSettings.ReflectionMethod = EReflectionMethod::Lumen;
}

void APortal::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	//MatchMeshToTrigger();
}

void APortal::MatchMeshToTrigger()
{
	if (!bAutoSizeMeshToTrigger || !PortalMesh || !TeleportTrigger)
	{
		return;
	}

	// The engine Plane is a 100x100 uu quad lying on its local XY with normal +Z.
	// Pitching it -90 stands it up with the normal along +X (the portal's forward/facing axis);
	// local X then spans world height (Z) and local Y spans world width (Y).
	const float PlaneSize = 100.0f;
	const FVector Extent = TeleportTrigger->GetUnscaledBoxExtent();

	PortalMesh->SetRelativeRotation(FRotator(90.0f, 0.0f, 0.0f));
	PortalMesh->SetRelativeScale3D(FVector((Extent.Z * 2.0f) / PlaneSize, (Extent.Y * 2.0f) / PlaneSize, 1.0f));
}

void APortal::BeginPlay()
{
	Super::BeginPlay();

	GetDesiredRenderTargetSize(CachedViewportX, CachedViewportY);

	RenderTarget = NewObject<UTextureRenderTarget2D>(this);
	RenderTarget->RenderTargetFormat = RTF_RGBA16f;
	RenderTarget->ClearColor = FLinearColor::Black;
	RenderTarget->bAutoGenerateMips = false;
	RenderTarget->InitAutoFormat(CachedViewportX, CachedViewportY);
	RenderTarget->UpdateResourceImmediate(true);

	SceneCapture->TextureTarget = RenderTarget;

	UMaterialInterface* SourceMaterial = PortalMaterial ? PortalMaterial.Get() : PortalMesh->GetMaterial(0);
	if (SourceMaterial)
	{
		UTexture* ExistingValue = nullptr;
		if (!SourceMaterial->GetTextureParameterValue(FMaterialParameterInfo(TextureParameterName), ExistingValue))
		{
			UE_LOG(LogMyProject, Warning, TEXT("Portal '%s': material '%s' has no texture parameter named '%s'. The surface will keep its default texture."), *GetNameSafe(this), *GetNameSafe(SourceMaterial), *TextureParameterName.ToString());
		}

		PortalMID = UMaterialInstanceDynamic::Create(SourceMaterial, this);
		PortalMID->SetTextureParameterValue(TextureParameterName, RenderTarget);
		PortalMesh->SetMaterial(0, PortalMID);
	}
	else
	{
		UE_LOG(LogMyProject, Warning, TEXT("Portal '%s' has no material to drive: assign 'PortalMaterial' or put a material on the PortalMesh slot 0."), *GetNameSafe(this));
	}

	if (LinkedPortal)
	{
		SceneCapture->bEnableClipPlane = true;
	}
	else
	{
		UE_LOG(LogMyProject, Warning, TEXT("Portal '%s' has no LinkedPortal assigned; it will not render or teleport."), *GetNameSafe(this));
	}

	TeleportTrigger->OnComponentBeginOverlap.AddDynamic(this, &APortal::OnTriggerBeginOverlap);
	TeleportTrigger->OnComponentEndOverlap.AddDynamic(this, &APortal::OnTriggerEndOverlap);
}

void APortal::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);

	UpdateCapture();
	UpdateTeleport();
}

FTransform APortal::GetPortalTransform() const
{
	if (!LinkedPortal)
	{
		return FTransform::Identity;
	}

	// Build RIGID transforms (rotation + location only). The actors' visual scale must NOT enter the mapping,
	// otherwise the capture camera is placed at the wrong distance and the portal image looks zoomed/wrong.
	const FTransform Source(GetActorQuat(), GetActorLocation());
	const FTransform Target(LinkedPortal->GetActorQuat(), LinkedPortal->GetActorLocation());

	// The optional 180 flip about Up makes the front of this portal map to the front of the linked one.
	const FTransform Mirror = bMirrorThroughPortal ? FTransform(FQuat(FVector::UpVector, UE_PI)) : FTransform::Identity;
	return Source.Inverse() * Mirror * Target;
}

void APortal::GetDesiredRenderTargetSize(int32& OutX, int32& OutY) const
{
	float ViewW = 16.0f;
	float ViewH = 9.0f;
	if (GEngine && GEngine->GameViewport)
	{
		FVector2D ViewportSize;
		GEngine->GameViewport->GetViewportSize(ViewportSize);
		if (ViewportSize.X >= 1.0f && ViewportSize.Y >= 1.0f)
		{
			ViewW = ViewportSize.X;
			ViewH = ViewportSize.Y;
		}
	}

	// Longer axis is fixed at CaptureResolution; the other follows the viewport aspect (so portrait works too).
	const int32 LongAxis = FMath::Max(128, CaptureResolution);
	if (ViewW >= ViewH)
	{
		OutX = LongAxis;
		OutY = FMath::Max(1, FMath::RoundToInt(LongAxis * (ViewH / ViewW)));
	}
	else
	{
		OutY = LongAxis;
		OutX = FMath::Max(1, FMath::RoundToInt(LongAxis * (ViewW / ViewH)));
	}
}

void APortal::UpdateCapture()
{
	if (!LinkedPortal || !RenderTarget)
	{
		return;
	}

	const APlayerController* PC = UGameplayStatics::GetPlayerController(this, 0);
	if (!PC || !PC->PlayerCameraManager)
	{
		return;
	}

	// Perf: don't render the capture when the portal is too far or isn't on screen this frame.
	const FVector CameraLocation = PC->PlayerCameraManager->GetCameraLocation();
	if (MaxCaptureDistance > 0.0f && FVector::DistSquared(CameraLocation, GetActorLocation()) > FMath::Square(MaxCaptureDistance))
	{
		return;
	}
	if (!WasRecentlyRendered(0.2f))
	{
		return;
	}

	// Keep the render target at the configured resolution and the current viewport aspect (handles resize / portrait).
	int32 DesiredX, DesiredY;
	GetDesiredRenderTargetSize(DesiredX, DesiredY);
	if (DesiredX != CachedViewportX || DesiredY != CachedViewportY)
	{
		RenderTarget->ResizeTarget(DesiredX, DesiredY);
		CachedViewportX = DesiredX;
		CachedViewportY = DesiredY;
	}

	const FTransform CameraTransform(PC->PlayerCameraManager->GetCameraRotation(), CameraLocation);
	const FTransform CaptureTransform = CameraTransform * GetPortalTransform();
	const FVector CaptureLocation = CaptureTransform.GetLocation();

	SceneCapture->SetWorldLocationAndRotation(CaptureLocation, CaptureTransform.GetRotation());

	// Use the main view's exact projection matrix so the portal aligns 1:1 at any FOV, aspect, or viewport size.
	// (Just matching FOVAngle leaves the image slightly off, which reads as swimming/ghosting when moving.)
	if (ULocalPlayer* LocalPlayer = PC->GetLocalPlayer())
	{
		if (LocalPlayer->ViewportClient && LocalPlayer->ViewportClient->Viewport)
		{
			FSceneViewProjectionData ProjectionData;
			if (LocalPlayer->GetProjectionData(LocalPlayer->ViewportClient->Viewport, ProjectionData))
			{
				SceneCapture->bUseCustomProjectionMatrix = true;
				SceneCapture->CustomProjectionMatrix = ProjectionData.ProjectionMatrix;
			}
		}
	}

	// Clip geometry between the capture camera and the linked portal so it can't block the view.
	// Normal points from the portal toward the side the camera looks into (away from the camera),
	// so the clip is correct regardless of which side the camera ends up on.
	const FVector PortalLocation = LinkedPortal->GetActorLocation();
	FVector ClipNormal = LinkedPortal->GetActorForwardVector();
	if (FVector::DotProduct(ClipNormal, PortalLocation - CaptureLocation) < 0.0f)
	{
		ClipNormal = -ClipNormal;
	}
	SceneCapture->ClipPlaneBase = PortalLocation;
	SceneCapture->ClipPlaneNormal = ClipNormal;

	SceneCapture->CaptureScene();

#if ENABLE_DRAW_DEBUG
	if (bShowDebug)
	{
		// Green = where the virtual camera is and which way it looks. Cyan = the linked portal's facing.
		DrawDebugCamera(GetWorld(), CaptureLocation, CaptureTransform.Rotator(), SceneCapture->FOVAngle, 1.0f, FColor::Green);
		DrawDebugDirectionalArrow(GetWorld(), PortalLocation, PortalLocation + LinkedPortal->GetActorForwardVector() * 150.0f, 25.0f, FColor::Cyan);
	}
#endif
}

void APortal::UpdateTeleport()
{
	if (!LinkedPortal || TrackedActors.Num() == 0)
	{
		return;
	}

	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0f;
	const FVector PortalLocation = GetActorLocation();
	const FVector PortalForward = GetActorForwardVector();

	TArray<AActor*> ActorsToTeleport;
	for (TPair<TObjectPtr<AActor>, float>& Pair : TrackedActors)
	{
		AActor* Actor = Pair.Key;
		if (!IsValid(Actor))
		{
			continue;
		}

		const float CurrentSide = FVector::DotProduct(Actor->GetActorLocation() - PortalLocation, PortalForward);
		const float LastSide = Pair.Value;
		Pair.Value = CurrentSide;

		// Skip actors that just came through, so they don't bounce back and forth.
		if (const float* IgnoreUntil = TeleportCooldown.Find(Actor))
		{
			if (Now < *IgnoreUntil)
			{
				continue;
			}
		}

		// Crossed the portal plane this frame (in either direction, so the approach side doesn't matter).
		if (LastSide * CurrentSide < 0.0f)
		{
			ActorsToTeleport.Add(Actor);
		}
	}

	for (AActor* Actor : ActorsToTeleport)
	{
		TrackedActors.Remove(Actor);
		TeleportActor(Actor);
	}
}

void APortal::TeleportActor(AActor* Actor)
{
	if (!IsValid(Actor) || !LinkedPortal)
	{
		return;
	}

	const FTransform PortalTransform = GetPortalTransform();
	const FVector NewLocation = PortalTransform.TransformPosition(Actor->GetActorLocation());

	// Exit facing the way the destination portal points (its forward), keeping the actor upright.
	const float OldYaw = Actor->GetActorRotation().Yaw;
	const float ExitYaw = LinkedPortal->GetActorForwardVector().Rotation().Yaw;
	const float DeltaYaw = ExitYaw - OldYaw;

	const FQuat NewRotation = bExitAlignedToPortal
		? FRotator(0.0f, ExitYaw, 0.0f).Quaternion()
		: PortalTransform.GetRotation() * Actor->GetActorQuat();

	Actor->SetActorLocationAndRotation(NewLocation, NewRotation, false, nullptr, ETeleportType::TeleportPhysics);

	if (APawn* Pawn = Cast<APawn>(Actor))
	{
		if (AController* Controller = Pawn->GetController())
		{
			const FRotator ControlBefore = Controller->GetControlRotation();

			if (bExitAlignedToPortal)
			{
				// Snap the view yaw to the portal's facing, keep the player's current pitch.
				FRotator NewControlRotation = ControlBefore;
				NewControlRotation.Yaw = ExitYaw;
				NewControlRotation.Roll = 0.0f;
				Controller->SetControlRotation(NewControlRotation);
			}
			else
			{
				Controller->SetControlRotation((PortalTransform.GetRotation() * FQuat(ControlBefore)).Rotator());
			}

#if !UE_BUILD_SHIPPING
			if (bShowDebug)
			{
				UE_LOG(LogMyProject, Warning, TEXT("Portal teleport '%s': controlBefore=(P=%.1f Y=%.1f) exitYaw=%.1f controlAfter=(P=%.1f Y=%.1f) aligned=%d"),
					*GetNameSafe(Pawn), ControlBefore.Pitch, ControlBefore.Yaw, ExitYaw,
					Controller->GetControlRotation().Pitch, Controller->GetControlRotation().Yaw, bExitAlignedToPortal ? 1 : 0);
			}
#endif
		}
		else if (bShowDebug)
		{
			UE_LOG(LogMyProject, Warning, TEXT("Portal teleport '%s': pawn has NO controller, cannot rotate view."), *GetNameSafe(Pawn));
		}
	}

	if (ACharacter* Character = Cast<ACharacter>(Actor))
	{
		UCharacterMovementComponent* Movement = Character->GetCharacterMovement();
		Movement->Velocity = RedirectVelocity(Movement->Velocity, PortalTransform, DeltaYaw);
	}
	else if (UPrimitiveComponent* Root = Cast<UPrimitiveComponent>(Actor->GetRootComponent()))
	{
		if (Root->IsSimulatingPhysics())
		{
			Root->SetPhysicsLinearVelocity(RedirectVelocity(Root->GetPhysicsLinearVelocity(), PortalTransform, DeltaYaw));
			Root->SetPhysicsAngularVelocityInDegrees(RedirectVelocity(Root->GetPhysicsAngularVelocityInDegrees(), PortalTransform, DeltaYaw));
		}
	}

	// Prime the destination with the landing side and a short cooldown so it doesn't bounce the actor back.
	const float SideAtDest = FVector::DotProduct(NewLocation - LinkedPortal->GetActorLocation(), LinkedPortal->GetActorForwardVector());
	LinkedPortal->TrackedActors.Add(Actor, SideAtDest);
	const float IgnoreUntil = (GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0f) + 0.2f;
	LinkedPortal->TeleportCooldown.Add(Actor, IgnoreUntil);
	TeleportCooldown.Add(Actor, IgnoreUntil);
}

FVector APortal::RedirectVelocity(const FVector& Velocity, const FTransform& PortalTransform, float DeltaYaw) const
{
	if (!bExitAlignedToPortal)
	{
		return PortalTransform.TransformVectorNoScale(Velocity);
	}

	// Conserve momentum: rotate the velocity by the same yaw the actor was turned through.
	return FRotator(0.0f, DeltaYaw, 0.0f).RotateVector(Velocity);
}

bool APortal::ShouldTeleport(const AActor* Actor) const
{
	if (!Actor || Actor == this || Actor == LinkedPortal || Actor->IsA(APortal::StaticClass()))
	{
		return false;
	}

	if (Actor->IsA(APawn::StaticClass()))
	{
		return true;
	}

	if (const UPrimitiveComponent* Root = Cast<UPrimitiveComponent>(Actor->GetRootComponent()))
	{
		return Root->IsSimulatingPhysics();
	}

	return false;
}

void APortal::OnTriggerBeginOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex, bool bFromSweep, const FHitResult& SweepResult)
{
	if (!ShouldTeleport(OtherActor))
	{
		return;
	}

	const float Side = FVector::DotProduct(OtherActor->GetActorLocation() - GetActorLocation(), GetActorForwardVector());
	TrackedActors.Add(OtherActor, Side);
}

void APortal::OnTriggerEndOverlap(UPrimitiveComponent* OverlappedComponent, AActor* OtherActor, UPrimitiveComponent* OtherComp, int32 OtherBodyIndex)
{
	TrackedActors.Remove(OtherActor);
	TeleportCooldown.Remove(OtherActor);
}
