#include "CortexBPAdoptTestTypes.h"

ACortexBPAdoptParent::ACortexBPAdoptParent()
{
	// Differs from AActor's default so a reparent that keeps the old CDO value is detectable.
	InitialLifeSpan = 7.f;
}

ACortexBPAdoptAttachedParent::ACortexBPAdoptAttachedParent()
{
	RootComponent = CreateDefaultSubobject<USceneComponent>(TEXT("InheritedRoot"));
	InheritedBase = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("InheritedBase"));
	InheritedBase->SetupAttachment(RootComponent);
	InheritedAttached = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("InheritedAttached"));
	InheritedAttached->SetupAttachment(InheritedBase);
	InheritedSibling = CreateDefaultSubobject<UStaticMeshComponent>(TEXT("InheritedSibling"));
	InheritedSibling->SetupAttachment(RootComponent);
}

ACortexBPAdoptComponentParent::ACortexBPAdoptComponentParent()
{
	NativeMirror = CreateDefaultSubobject<UCortexBPAdoptNativeComponent>(TEXT("NativeMirror"));
	RootComponent = NativeMirror;
}

ACortexBPAdoptSocketParent::ACortexBPAdoptSocketParent()
{
	SocketMirror = CreateDefaultSubobject<UCortexBPAdoptNativeComponent>(TEXT("SocketMirror"));
	SocketMirror->SetupAttachment(NativeMirror, TEXT("NativeSocket"));
}
