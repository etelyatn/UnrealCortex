#include "Operations/CortexNiagaraComponentAccess.h"

#include "CortexCommandRouter.h"
#include "CortexPIEUtils.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "NiagaraComponent.h"

namespace
{
	FCortexCommandResult NiagaraComponentInvalidFieldError(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}
} // namespace

bool FCortexNiagaraComponentAccess::ResolveWorldAndActor(
	const TSharedPtr<FJsonObject>& Params,
	UWorld*& OutWorld,
	AActor*& OutActor,
	FCortexCommandResult& OutError)
{
	OutWorld = nullptr;
	OutActor = nullptr;

	FString RequestedWorld = TEXT("auto");
	if (Params.IsValid() && Params->HasField(TEXT("world")))
	{
		if (!Params->TryGetStringField(TEXT("world"), RequestedWorld))
		{
			OutError = NiagaraComponentInvalidFieldError(TEXT("world must be a string"));
			return false;
		}
	}
	RequestedWorld = RequestedWorld.ToLower();

	UWorld* PIEWorld = FCortexPIEUtils::GetPIEWorld();
	if (RequestedWorld == TEXT("auto"))
	{
		OutWorld = PIEWorld != nullptr ? PIEWorld : GEditor->GetEditorWorldContext().World();
	}
	else if (RequestedWorld == TEXT("pie"))
	{
		if (PIEWorld == nullptr)
		{
			OutError = FCortexPIEUtils::PIENotActiveError();
			return false;
		}
		OutWorld = PIEWorld;
	}
	else if (RequestedWorld == TEXT("editor"))
	{
		OutWorld = GEditor->GetEditorWorldContext().World();
	}
	else
	{
		OutError = NiagaraComponentInvalidFieldError(TEXT("world must be pie, editor or auto"));
		return false;
	}

	if (OutWorld == nullptr)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::NotAvailable, TEXT("No world is available for the component query"));
		return false;
	}

	FString ActorSelector;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("actor"), ActorSelector) || ActorSelector.TrimStartAndEnd().IsEmpty())
	{
		OutError = NiagaraComponentInvalidFieldError(TEXT("Missing required param: actor"));
		return false;
	}

	if (OutWorld == PIEWorld && PIEWorld != nullptr)
	{
		OutActor = FCortexPIEUtils::FindActorInPIE(OutWorld, ActorSelector);
	}
	else
	{
		AActor* NameMatch = nullptr;
		for (TActorIterator<AActor> It(OutWorld); It; ++It)
		{
			AActor* Actor = *It;
			if (Actor == nullptr)
			{
				continue;
			}
			if (Actor->GetPathName().Equals(ActorSelector, ESearchCase::IgnoreCase)
				|| Actor->GetActorLabel().Equals(ActorSelector, ESearchCase::IgnoreCase))
			{
				OutActor = Actor;
				break;
			}
			if (Actor->GetName().Equals(ActorSelector, ESearchCase::IgnoreCase))
			{
				NameMatch = Actor;
			}
		}
		if (OutActor == nullptr)
		{
			OutActor = NameMatch;
		}
	}

	if (OutActor == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ActorNotFound,
			FString::Printf(TEXT("Actor '%s' was not found"), *ActorSelector));
		return false;
	}

	return true;
}

UNiagaraComponent* FCortexNiagaraComponentAccess::FindComponent(
	AActor* Actor,
	const FString& Selector,
	FCortexCommandResult& OutError)
{
	const FString Requested = Selector.TrimStartAndEnd();
	if (Requested.IsEmpty())
	{
		UNiagaraComponent* Found = nullptr;
		int32 Count = 0;
		for (UActorComponent* Component : Actor->GetComponents())
		{
			if (UNiagaraComponent* Niagara = Cast<UNiagaraComponent>(Component))
			{
				Found = Niagara;
				++Count;
			}
		}
		if (Count == 1)
		{
			return Found;
		}
		OutError = FCortexCommandRouter::Error(
			Count == 0 ? CortexErrorCodes::ComponentNotFound : CortexErrorCodes::AmbiguousComponent,
			Count == 0
				? TEXT("The actor has no Niagara component")
				: TEXT("The actor has several Niagara components; pass component"));
		return nullptr;
	}

	for (UActorComponent* Component : Actor->GetComponents())
	{
		UNiagaraComponent* Niagara = Cast<UNiagaraComponent>(Component);
		if (Niagara == nullptr)
		{
			continue;
		}
		if (Niagara->GetName().Equals(Requested, ESearchCase::IgnoreCase)
			|| Niagara->GetFName().ToString().Equals(Requested, ESearchCase::IgnoreCase)
			|| Niagara->GetPathName().Equals(Requested, ESearchCase::IgnoreCase))
		{
			return Niagara;
		}
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::ComponentNotFound,
		FString::Printf(TEXT("Niagara component '%s' was not found on the actor"), *Requested));
	return nullptr;
}

FString FCortexNiagaraComponentAccess::NormalizeUserParameterName(const FString& Name)
{
	FString Result = Name.TrimStartAndEnd();
	if (Result.IsEmpty())
	{
		return Result;
	}
	if (!Result.StartsWith(TEXT("User."), ESearchCase::IgnoreCase))
	{
		Result = FString::Printf(TEXT("User.%s"), *Result);
	}
	return Result;
}
