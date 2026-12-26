#include "CortexBPAdoptTestTypes.h"

ACortexBPAdoptParent::ACortexBPAdoptParent()
{
	// Differs from AActor's default so a reparent that keeps the old CDO value is detectable.
	InitialLifeSpan = 7.f;
}

ACortexBPAdoptAttachedParent::ACortexBPAdoptAttachedParent()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("NativeRoot"));
	NativeBase = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("NativeBase"));
	NativeBase->SetupAttachment(RootComponent);
	NativeAttached = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("NativeAttached"));
	NativeAttached->SetupAttachment(NativeBase);
	NativeSibling = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("NativeSibling"));
	NativeSibling->SetupAttachment(RootComponent);
}

ACortexBPAdoptComponentParent::ACortexBPAdoptComponentParent()
{
	NativeMirror = CreateDefaultSubobject<UCortexBPAdoptNativeComponent>(TEXT("NativeMirror"));
	RootComponent = NativeMirror;
}
