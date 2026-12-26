#pragma once

#include "CoreMinimal.h"

#include "Components/StaticMeshComponent.h"
#include "CortexBPTestLiftActor.h"
#include "GameFramework/Actor.h"
#include "UObject/Interface.h"
#include "UObject/Object.h"
#include "CortexBPAdoptTestTypes.generated.h"

/** Actor-family native parent used by reparent, adoption and parent-rule tests. */
UCLASS(Blueprintable)
class ACortexBPAdoptParent : public AActor
{
	GENERATED_BODY()

public:
	ACortexBPAdoptParent();

	/** Same name/type as the Blueprint variable; SaveGame kept. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame)
	bool bPowerOn = false;

	/** Rename target; deliberately not SaveGame. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	bool bIsOpen = false;

	/** Blueprint double variable maps to this float (numeric convertible). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	float Speed = 1.f;

	/** Exact SaveGame match. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, SaveGame)
	FString SavedName;

	/** Blueprint string variable of the same name is incompatible. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	int32 TypeMismatch = 0;

	/** Blueprint SaveGame variable maps here: flag missing. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	bool bNotSave = false;

	/** Function collision target. */
	UFUNCTION(BlueprintCallable)
	void NativeCall() {}

	/** Unique BlueprintImplementableEvent for override-removal tests. */
	UFUNCTION(BlueprintImplementableEvent)
	void CortexIssue339Event();

	/** Class-typed default target for adopt_native_member readback tests. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	TSubclassOf<AActor> SpawnClass;

	/** Object-typed default target for adopt_native_member readback tests. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	TObjectPtr<UObject> ObjectRef;
};

/** Second Actor-family parent without members. */
UCLASS(Blueprintable)
class ACortexBPAdoptOtherActorParent : public AActor
{
	GENERATED_BODY()
};

/** Native parent whose Transient object property replaces a same-named (unexposed) Blueprint variable. */
UCLASS(Blueprintable)
class ACortexBPTransientParent : public AActor
{
	GENERATED_BODY()

public:
	UPROPERTY(Transient, BlueprintReadWrite)
	TObjectPtr<UObject> RuntimeRef;

	/** Same, for a Blueprint variable that was exposed to the editor and the snapshot. */
	UPROPERTY(Transient, BlueprintReadWrite)
	TObjectPtr<UObject> ExposedRuntimeRef;

	/** Non-transient target: a Blueprint variable marked Transient must still move its persisted CDO default here. */
	UPROPERTY(BlueprintReadWrite)
	TObjectPtr<UObject> PersistentRuntimeRef;
};

/** Non-actor parent: placed-instance tests without a world. */
UCLASS(Blueprintable)
class UCortexBPAdoptObjectParent : public UObject
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	bool bPowerOn = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	bool bIsOpen = false;
};

/** Component with an instanced subobject. */
UCLASS(Blueprintable)
class UCortexBPAdoptNativeComponent : public UStaticMeshComponent
{
	GENERATED_BODY()

public:
	UPROPERTY(EditAnywhere, BlueprintReadWrite)
	bool bFilled = false;

	UPROPERTY(Instanced, EditAnywhere)
	TObjectPtr<UCortexBPTestSubobjPayload> Payload;
};

/** Native default-subobject target. */
UCLASS(Blueprintable)
class ACortexBPAdoptComponentParent : public AActor
{
	GENERATED_BODY()

public:
	ACortexBPAdoptComponentParent();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UCortexBPAdoptNativeComponent> NativeMirror;
};

/** Native default-subobject target that is attached to a socket. */
UCLASS(Blueprintable)
class ACortexBPAdoptSocketParent : public ACortexBPAdoptComponentParent
{
	GENERATED_BODY()

public:
	ACortexBPAdoptSocketParent();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UCortexBPAdoptNativeComponent> SocketMirror;
};

/** Native parent with a component attached to another, and a third beside them. */
UCLASS(Blueprintable)
class ACortexBPAdoptAttachedParent : public AActor
{
	GENERATED_BODY()

public:
	ACortexBPAdoptAttachedParent();

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> InheritedBase;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> InheritedAttached;

	UPROPERTY(VisibleAnywhere)
	TObjectPtr<UStaticMeshComponent> InheritedSibling;
};

/** Native interface whose value-returning event is implemented as an interface function graph. */
UINTERFACE(Blueprintable, MinimalAPI)
class UCortexBPAdoptInterface : public UInterface
{
	GENERATED_BODY()
};

class ICortexBPAdoptInterface
{
	GENERATED_BODY()

public:
	UFUNCTION(BlueprintNativeEvent, BlueprintCallable)
	int32 CortexAdoptGetValue();
};
