#include "Operations/CortexSequencerAuthorOps.h"

#include "Channels/MovieSceneBoolChannel.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "Channels/MovieSceneDoubleChannel.h"
#include "Channels/MovieSceneEventChannel.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/Actor.h"
#include "LevelSequence.h"
#include "Misc/PackageName.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSpawnable.h"
#include "MovieSceneSpawnableAnnotation.h"
#include "MovieSceneTrack.h"
#include "Operations/CortexSequencerAsset.h"
#include "Operations/CortexSequencerEventEndpoint.h"
#include "Operations/CortexSequencerTypes.h"
#include "ScopedTransaction.h"
#include "UObject/CoreRedirects.h"
#include "Sections/MovieScene3DTransformSection.h"
#include "Sections/MovieSceneAudioSection.h"
#include "Sections/MovieSceneBoolSection.h"
#include "Sections/MovieSceneCameraCutSection.h"
#include "Sections/MovieSceneEventTriggerSection.h"
#include "Sections/MovieSceneFloatSection.h"
#include "Sound/SoundBase.h"
#include "Operations/CortexSequencerMutation.h"
#include "Operations/CortexSequencerTrackOps.h"
#include "Sections/MovieSceneComponentMaterialParameterSection.h"
#include "Sections/MovieSceneParticleSection.h"
#include "Tracks/MovieSceneCinematicShotTrack.h"
#include "Tracks/MovieSceneMaterialTrack.h"
#include "Tracks/MovieSceneParticleTrack.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "Tracks/MovieSceneSubTrack.h"
#include "Tracks/MovieScene3DTransformTrack.h"
#include "Tracks/MovieSceneAudioTrack.h"
#include "Tracks/MovieSceneBoolTrack.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "Tracks/MovieSceneFloatTrack.h"
#include "Tracks/MovieScenePropertyTrack.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectGlobals.h"

namespace
{
FCortexCommandResult SequencerAuthorInvalidField(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
}

FCortexCommandResult SequencerAuthorInvalidValue(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, Message);
}

FCortexCommandResult SequencerAuthorTrackNotFound(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::TrackNotFound, Message);
}

FCortexCommandResult SequencerAuthorSectionNotFound(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexSequencerErrorCodes::SectionNotFound, Message);
}

bool TryReadRequiredBool(
	const TSharedPtr<FJsonObject>& KeyObject,
	const TCHAR* FieldName,
	bool& OutValue,
	FCortexCommandResult& OutError)
{
	if (!KeyObject.IsValid() || !KeyObject->HasField(FieldName))
	{
		OutError = SequencerAuthorInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
		return false;
	}
	return FCortexSequencerJson::TryReadBool(KeyObject, FieldName, false, OutValue, OutError);
}

bool TryReadFrameArray3(
	const TSharedPtr<FJsonObject>& Object,
	const TCHAR* FieldName,
	bool bRequired,
	double (&OutValues)[3],
	bool& bOutPresent,
	FCortexCommandResult& OutError)
{
	bOutPresent = Object.IsValid() && Object->HasField(FieldName);
	if (!bOutPresent)
	{
		if (bRequired)
		{
			OutError = SequencerAuthorInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Object->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::Array)
	{
		OutError = SequencerAuthorInvalidValue(FString::Printf(TEXT("%s must be an array of three numbers"), FieldName));
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>& Values = Value->AsArray();
	if (Values.Num() != 3)
	{
		OutError = SequencerAuthorInvalidValue(FString::Printf(TEXT("%s must contain exactly three numbers"), FieldName));
		return false;
	}
	for (int32 Index = 0; Index < 3; ++Index)
	{
		if (!Values[Index].IsValid() || Values[Index]->Type != EJson::Number || !FMath::IsFinite(Values[Index]->AsNumber()))
		{
			OutError = SequencerAuthorInvalidValue(FString::Printf(TEXT("%s[%d] must be a finite number"), FieldName, Index));
			return false;
		}
		OutValues[Index] = Values[Index]->AsNumber();
	}
	return true;
}

bool TryReadOptionalString(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool& bOutPresent,
	FString& OutValue,
	FCortexCommandResult& OutError)
{
	bOutPresent = Params.IsValid() && Params->HasField(FieldName);
	if (!bOutPresent)
	{
		return true;
	}
	return FCortexSequencerJson::TryReadString(Params, FieldName, false, OutValue, OutError);
}

bool ResolveActor(const FString& Selector, AActor*& OutActor, FCortexCommandResult& OutError)
{
	OutActor = nullptr;
	if (Selector.IsEmpty() || GEditor == nullptr)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::ActorNotFound, TEXT("No editor world actor matches the selector"));
		return false;
	}

	if (AActor* Direct = FindObject<AActor>(nullptr, *Selector))
	{
		OutActor = Direct;
		return true;
	}

	UWorld* World = GEditor->GetEditorWorldContext().World();
	if (World == nullptr)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::EditorNotAvailable, TEXT("No editor world is available"));
		return false;
	}

	TArray<AActor*> Matches;
	for (TActorIterator<AActor> It(World); It; ++It)
	{
		AActor* Actor = *It;
		if (Actor != nullptr
			&& (Actor->GetPathName() == Selector
				|| Actor->GetName() == Selector
				|| Actor->GetActorLabel() == Selector))
		{
			Matches.Add(Actor);
		}
	}

	if (Matches.Num() == 1)
	{
		OutActor = Matches[0];
		return true;
	}
	if (Matches.Num() > 1)
	{
		TArray<TSharedPtr<FJsonValue>> Paths;
		for (const AActor* Match : Matches)
		{
			Paths.Add(MakeShared<FJsonValueString>(Match->GetPathName()));
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("matches"), Paths);
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AmbiguousActor,
			FString::Printf(TEXT("Actor selector '%s' matches %d actors"), *Selector, Matches.Num()),
			Details);
		return false;
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::ActorNotFound,
		FString::Printf(TEXT("Actor not found: %s"), *Selector));
	return false;
}

bool ResolveSpawnableSource(const FString& Selector, UObject*& OutObject, FCortexCommandResult& OutError)
{
	OutObject = nullptr;
	const FString PackageName = FPackageName::ObjectPathToPackageName(Selector);
	if (PackageName.IsEmpty())
	{
		OutError = SequencerAuthorInvalidField(TEXT("spawnable selector is empty or invalid"));
		return false;
	}
	if (!PackageName.StartsWith(TEXT("/Script/"))
		&& FindPackage(nullptr, *PackageName) == nullptr
		&& !FPackageName::DoesPackageExist(PackageName))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Spawnable source not found: %s"), *Selector));
		return false;
	}

	// Native classes move between modules across engine versions
	// (5.9: /Script/Engine.Emitter -> /Script/CascadeRuntime.Emitter).
	const FString ClassPath = FCoreRedirects::GetRedirectedName(
		ECoreRedirectFlags::Type_Class, FCoreRedirectObjectName(Selector)).ToString();
	if (UClass* Class = LoadObject<UClass>(nullptr, *ClassPath))
	{
		OutObject = Class;
		return true;
	}
	if (UBlueprint* Blueprint = LoadObject<UBlueprint>(nullptr, *Selector))
	{
		if (Blueprint->GeneratedClass != nullptr)
		{
			OutObject = Blueprint->GeneratedClass.Get();
			return true;
		}
	}
	if (UObject* Object = LoadObject<UObject>(nullptr, *Selector))
	{
		OutObject = Object;
		return true;
	}

	OutError = FCortexCommandRouter::Error(
		CortexErrorCodes::AssetNotFound,
		FString::Printf(TEXT("Spawnable source not found: %s"), *Selector));
	return false;
}

bool ResolveProperty(
	UClass* BoundClass,
	const FString& Property,
	FName& OutName,
	FString& OutPath,
	FProperty*& OutProperty,
	FCortexCommandResult& OutError)
{
	if (BoundClass == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The binding has no resolvable class; cannot validate a property"));
		return false;
	}
	if (Property.IsEmpty())
	{
		OutError = SequencerAuthorInvalidField(TEXT("property is required for float and bool tracks"));
		return false;
	}

	TArray<FString> Segments;
	Property.ParseIntoArray(Segments, TEXT("."), true);
	if (Segments.Num() == 0 || Segments[0].IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidPropertyPath,
			FString::Printf(TEXT("Property path '%s' is empty"), *Property));
		return false;
	}

	FProperty* Found = BoundClass->FindPropertyByName(FName(*Segments[0]));
	if (Found == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			Segments.Num() > 1 ? CortexErrorCodes::InvalidPropertyPath : CortexErrorCodes::PropertyNotFound,
			FString::Printf(TEXT("Property '%s' was not found on %s"), *Property, *BoundClass->GetPathName()));
		return false;
	}

	for (int32 Index = 1; Index < Segments.Num(); ++Index)
	{
		FProperty* Next = nullptr;
		if (FStructProperty* StructProperty = CastField<FStructProperty>(Found))
		{
			Next = StructProperty->Struct != nullptr
				? StructProperty->Struct->FindPropertyByName(FName(*Segments[Index]))
				: nullptr;
		}
		else if (FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Found))
		{
			Next = ObjectProperty->PropertyClass != nullptr
				? ObjectProperty->PropertyClass->FindPropertyByName(FName(*Segments[Index]))
				: nullptr;
		}

		if (Next == nullptr)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidPropertyPath,
				FString::Printf(
					TEXT("Property path '%s' does not resolve at segment '%s'"),
					*Property,
					*Segments[Index]));
			return false;
		}
		Found = Next;
	}

	OutName = Found->GetFName();
	OutPath = Property;
	OutProperty = Found;
	return true;
}

const FMovieSceneBinding* FindBinding(UMovieScene* MovieScene, const FGuid& BindingId)
{
	return MovieScene != nullptr ? MovieScene->FindBinding(BindingId) : nullptr;
}

bool SelectTrack(
	UMovieScene* MovieScene,
	bool bHasBinding,
	const FString& BindingSelector,
	int32 TrackIndex,
	UMovieSceneTrack*& OutTrack,
	FCortexCommandResult& OutError)
{
	OutTrack = nullptr;
	if (bHasBinding)
	{
		FGuid BindingId;
		if (!FCortexSequencerBinding::TryResolve(MovieScene, BindingSelector, BindingId, OutError))
		{
			return false;
		}
		const FMovieSceneBinding* Binding = FindBinding(MovieScene, BindingId);
		if (Binding == nullptr || !Binding->GetTracks().IsValidIndex(TrackIndex))
		{
			OutError = SequencerAuthorTrackNotFound(FString::Printf(TEXT("Track index %d not found on binding '%s'"), TrackIndex, *BindingSelector));
			return false;
		}
		OutTrack = Binding->GetTracks()[TrackIndex];
		return OutTrack != nullptr;
	}

	OutTrack = FCortexSequencerTrack::GetMasterTrack(MovieScene, TrackIndex);
	if (OutTrack == nullptr)
	{
		OutError = SequencerAuthorTrackNotFound(FString::Printf(TEXT("Master track index %d not found"), TrackIndex));
		return false;
	}
	return true;
}

bool AcceptsSections(const UMovieSceneTrack* Track)
{
	const ECortexSequencerTrackType Type = FCortexSequencerTrack::FromTrack(Track);
	return Type != ECortexSequencerTrackType::Spawn && Type != ECortexSequencerTrackType::Other;
}

/** Track types set_keys refuses outright; any other track is decided by its section class. */
bool RefusesKeys(ECortexSequencerTrackType Type)
{
	return Type == ECortexSequencerTrackType::Spawn
		|| Type == ECortexSequencerTrackType::Event
		|| Type == ECortexSequencerTrackType::Audio
		|| Type == ECortexSequencerTrackType::CameraCut
		|| Type == ECortexSequencerTrackType::SubSequence
		|| Type == ECortexSequencerTrackType::Shot
		|| Type == ECortexSequencerTrackType::Animation;
}

/** Whether set_keys can write this track: fade and slomo read as "float" but hold no channel it writes. */
bool AcceptsKeys(const UMovieSceneTrack* Track)
{
	const ECortexSequencerTrackType Type = FCortexSequencerTrack::FromTrack(Track);
	if (RefusesKeys(Type))
	{
		return false;
	}
	const TArray<UMovieSceneSection*>& Sections = Track->GetAllSections();
	if (Sections.Num() == 0)
	{
		return Type != ECortexSequencerTrackType::Other;
	}
	return Sections.ContainsByPredicate([](const UMovieSceneSection* Section)
	{
		return Section->IsA<UMovieSceneFloatSection>()
			|| Section->IsA<UMovieSceneBoolSection>()
			|| Section->IsA<UMovieScene3DTransformSection>()
			|| Section->IsA<UMovieSceneComponentMaterialParameterSection>()
			|| Section->IsA<UMovieSceneParticleSection>();
	});
}

bool AcceptsEventKeys(const UMovieSceneTrack* Track)
{
	return FCortexSequencerTrack::FromTrack(Track) == ECortexSequencerTrackType::Event;
}

/** Refuses a command the selected track does not support and lists the indices of the same owner that do. */
FCortexCommandResult SequencerAuthorUnsupportedTrack(
	UMovieScene* MovieScene,
	const UMovieSceneTrack* Track,
	bool bHasBinding,
	const FString& BindingSelector,
	int32 TrackIndex,
	const TCHAR* Command,
	bool (*Supports)(const UMovieSceneTrack*))
{
	TArray<FString> Usable;
	auto Collect = [&Usable, Supports](const UMovieSceneTrack* Candidate, int32 Index)
	{
		if (Candidate != nullptr && Supports(Candidate))
		{
			Usable.Add(FString::Printf(
				TEXT("%d (%s)"), Index, FCortexSequencerTrack::ToString(FCortexSequencerTrack::FromTrack(Candidate))));
		}
	};

	if (bHasBinding)
	{
		FGuid BindingId;
		FCortexCommandResult Unused;
		if (FCortexSequencerBinding::TryResolve(MovieScene, BindingSelector, BindingId, Unused))
		{
			if (const FMovieSceneBinding* Binding = FindBinding(MovieScene, BindingId))
			{
				for (int32 Index = 0; Index < Binding->GetTracks().Num(); ++Index)
				{
					Collect(Binding->GetTracks()[Index], Index);
				}
			}
		}
	}
	else
	{
		for (int32 Index = 0; Index < FCortexSequencerTrack::GetMasterTrackCount(MovieScene); ++Index)
		{
			Collect(FCortexSequencerTrack::GetMasterTrack(MovieScene, Index), Index);
		}
	}

	const FString Owner = bHasBinding
		? FString::Printf(TEXT("binding '%s'"), *BindingSelector)
		: FString(TEXT("the master list"));
	const FString Hint = Usable.Num() > 0
		? FString::Printf(TEXT("Tracks there that do: %s."), *FString::Join(Usable, TEXT(", ")))
		: FString(bHasBinding
			? TEXT("No track there does; create one with add_track.")
			: TEXT("No master track does; pass binding to target a binding track."));
	return FCortexCommandRouter::Error(
		CortexErrorCodes::InvalidOperation,
		FString::Printf(
			TEXT("Track %d on %s has type '%s' (%s), which does not support %s. %s"),
			TrackIndex,
			*Owner,
			FCortexSequencerTrack::ToString(FCortexSequencerTrack::FromTrack(Track)),
			*Track->GetClass()->GetName(),
			Command,
			*Hint));
}

UMovieSceneSection* SelectSection(
	UMovieSceneTrack* Track,
	int32 SectionIndex,
	FCortexCommandResult& OutError)
{
	UMovieSceneSection* Section = FCortexSequencerSection::GetTrackSection(Track, SectionIndex);
	if (Section == nullptr)
	{
		OutError = SequencerAuthorSectionNotFound(FString::Printf(TEXT("Section index %d not found on the track"), SectionIndex));
		return nullptr;
	}
	return Section;
}

bool TryReadKeys(
	const TSharedPtr<FJsonObject>& Params,
	const TArray<TSharedPtr<FJsonValue>>*& OutKeys,
	FCortexCommandResult& OutError)
{
	if (!FCortexSequencerJson::TryReadArray(Params, TEXT("keys"), true, OutKeys, OutError) || OutKeys == nullptr)
	{
		return false;
	}
	if (OutKeys->Num() < 1 || OutKeys->Num() > 500)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::LimitExceeded, TEXT("keys must contain between 1 and 500 items"));
		return false;
	}
	return true;
}

bool TryReadKeyTime(
	const TSharedPtr<FJsonObject>& KeyObject,
	const FString& TimeUnit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate,
	FFrameNumber& OutTick,
	FCortexCommandResult& OutError)
{
	if (!KeyObject.IsValid())
	{
		OutError = SequencerAuthorInvalidValue(TEXT("Each key must be an object"));
		return false;
	}
	return FCortexSequencerTime::TryReadFrame(KeyObject, TEXT("time"), true, TimeUnit, DisplayRate, TickRate, OutTick, OutError);
}

void ApplyTransformGroup(
	UMovieScene3DTransformSection* Section,
	const FName& ChannelName,
	const TArray<FFrameNumber>& Times,
	const TArray<FMovieSceneDoubleValue>& Values)
{
	const auto Handle = Section->GetChannelProxy().GetChannelByName<FMovieSceneDoubleChannel>(ChannelName);
	if (FMovieSceneDoubleChannel* Channel = Handle.Get())
	{
		Channel->GetData().Reset();
		Channel->AddKeys(Times, Values);
	}
}

void AddTransformMask(UMovieScene3DTransformSection* Section, EMovieSceneTransformChannel Extra)
{
	const FMovieSceneTransformMask Current = Section->GetMask();
	const EMovieSceneTransformChannel Channels = Current.GetChannels() | Extra;
	Section->SetMask(FMovieSceneTransformMask(Channels));
}
} // namespace

FCortexCommandResult FCortexSequencerAuthorOps::Create(const TSharedPtr<FJsonObject>& Params)
{
	return FCortexSequencerAsset::Create(Params);
}

FCortexCommandResult FCortexSequencerAuthorOps::AddBinding(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error))
	{
		return Error;
	}

	bool bHasActor = false;
	bool bHasSpawnable = false;
	FString ActorSelector;
	FString SpawnableSelector;
	if (!TryReadOptionalString(Params, TEXT("actor"), bHasActor, ActorSelector, Error)
		|| !TryReadOptionalString(Params, TEXT("spawnable"), bHasSpawnable, SpawnableSelector, Error))
	{
		return Error;
	}
	if (bHasActor == bHasSpawnable)
	{
		return SequencerAuthorInvalidField(TEXT("add_binding accepts exactly one of actor or spawnable"));
	}

	UObject* SourceObject = nullptr;
	AActor* Actor = nullptr;
	if (bHasActor)
	{
		if (!ResolveActor(ActorSelector, Actor, Error))
		{
			return Error;
		}
		SourceObject = Actor;
	}
	else
	{
		if (!ResolveSpawnableSource(SpawnableSelector, SourceObject, Error))
		{
			return Error;
		}
	}

	bool bHasComponent = false;
	FString ComponentName;
	if (!TryReadOptionalString(Params, TEXT("component"), bHasComponent, ComponentName, Error))
	{
		return Error;
	}
	UActorComponent* Component = nullptr;
	if (bHasComponent)
	{
		if (Actor == nullptr)
		{
			return SequencerAuthorInvalidField(TEXT("component is only supported together with actor"));
		}
		for (UActorComponent* Candidate : Actor->GetComponents())
		{
			if (Candidate != nullptr && Candidate->GetName() == ComponentName)
			{
				Component = Candidate;
				break;
			}
		}
		if (Component == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::ComponentNotFound,
				FString::Printf(TEXT("Actor '%s' has no component '%s'"), *ActorSelector, *ComponentName));
		}
	}

	FString RequestedName;
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("name"), false, RequestedName, Error))
	{
		return Error;
	}

	// Find what is already bound and check names before the first write.
	FGuid ActorId = Actor != nullptr
		? Asset.Sequence->FindPossessableObjectId(*Actor, Actor->GetWorld())
		: FGuid();
	if (Actor != nullptr)
	{
		// An actor this sequence spawned stands for its spawnable binding.
		const TOptional<FMovieSceneSpawnableAnnotation> Spawned = FMovieSceneSpawnableAnnotation::Find(Actor);
		if (Spawned.IsSet() && Spawned->OriginatingSequence.Get() == Asset.Sequence)
		{
			if (Component != nullptr)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidOperation,
					TEXT("This actor is spawned by the sequence; component bindings under spawnables are not supported"));
			}
			ActorId = Spawned->ObjectBindingID;
		}
	}
	const FGuid ExistingTargetId = Component == nullptr
		? ActorId
		: (ActorId.IsValid() ? Asset.Sequence->FindPossessableObjectId(*Component, Actor) : FGuid());
	const UMovieScene* ConstMovieScene = Asset.MovieScene;
	if (!RequestedName.IsEmpty())
	{
		if (ExistingTargetId.IsValid())
		{
			const FString CurrentName = FCortexSequencerBinding::GetName(Asset.MovieScene, ExistingTargetId);
			if (CurrentName != RequestedName)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::NameCollision,
					FString::Printf(
						TEXT("The object is already bound as '%s'; use that name or omit name to keep it unchanged"),
						*CurrentName));
			}
		}
		for (const FMovieSceneBinding& Binding : ConstMovieScene->GetBindings())
		{
			if (Binding.GetObjectGuid() != ExistingTargetId
				&& FCortexSequencerBinding::GetName(Asset.MovieScene, Binding.GetObjectGuid()) == RequestedName)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::NameCollision,
					FString::Printf(TEXT("A binding named '%s' already exists"), *RequestedName));
			}
		}
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Add Sequence Binding")));
	Asset.MovieScene->Modify();

	TSet<FGuid> ExistingBindings;
	for (const FMovieSceneBinding& Binding : ConstMovieScene->GetBindings())
	{
		ExistingBindings.Add(Binding.GetObjectGuid());
	}

	FGuid BindingId;
	FGuid ParentId;
	bool bChanged = true;
	UMovieSceneSequence* BaseSequence = Asset.Sequence;
	if (Component != nullptr)
	{
		ParentId = ActorId.IsValid() ? ActorId : BaseSequence->CreatePossessable(Actor);
		BindingId = ExistingTargetId;
		bChanged = !BindingId.IsValid();
		if (bChanged && ParentId.IsValid())
		{
			BindingId = Asset.MovieScene->AddPossessable(Component->GetName(), Component->GetClass());
			if (FMovieScenePossessable* Child = Asset.MovieScene->FindPossessable(BindingId))
			{
				Child->SetParent(ParentId, Asset.MovieScene);
			}
			BaseSequence->BindPossessableObject(BindingId, *Component, Actor);
		}
	}
	else if (bHasActor)
	{
		BindingId = ActorId.IsValid() ? ActorId : BaseSequence->CreatePossessable(Actor);
		bChanged = !ExistingBindings.Contains(BindingId);
	}
	else
	{
		BindingId = BaseSequence->CreateSpawnable(SourceObject);
	}

	if (!BindingId.IsValid())
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			bHasActor
				? TEXT("The object could not be bound to this sequence")
				: TEXT("No spawnable binding type supports this object"));
	}

	if (!RequestedName.IsEmpty())
	{
		if (FMovieScenePossessable* Possessable = Asset.MovieScene->FindPossessable(BindingId))
		{
			Possessable->SetName(RequestedName);
		}
		else if (FMovieSceneSpawnable* Spawnable = Asset.MovieScene->FindSpawnable(BindingId))
		{
			Spawnable->SetName(RequestedName);
		}
	}

	Asset.Sequence->GetPackage()->MarkPackageDirty();

	const FString BindingIdString = BindingId.ToString(EGuidFormats::DigitsWithHyphens);
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetStringField(TEXT("binding_id"), BindingIdString);
	Data->SetStringField(TEXT("name"), FCortexSequencerBinding::GetName(Asset.MovieScene, BindingId));
	Data->SetStringField(TEXT("kind"), FCortexSequencerBinding::IsSpawnable(Asset.MovieScene, BindingId) ? TEXT("spawnable") : TEXT("possessable"));
	Data->SetBoolField(TEXT("changed"), bChanged);
	if (ParentId.IsValid())
	{
		Data->SetStringField(TEXT("parent_binding_id"), ParentId.ToString(EGuidFormats::DigitsWithHyphens));
	}
	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Data);
}

FCortexCommandResult FCortexSequencerAuthorOps::AddTrack(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error))
	{
		return Error;
	}

	FString TrackTypeText;
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("track_type"), true, TrackTypeText, Error))
	{
		return Error;
	}
	ECortexSequencerTrackType TrackType;
	if (!FCortexSequencerTrack::TryParse(TrackTypeText, TrackType, Error))
	{
		return Error;
	}

	bool bHasBinding = false;
	FString BindingSelector;
	if (!TryReadOptionalString(Params, TEXT("binding"), bHasBinding, BindingSelector, Error))
	{
		return Error;
	}
	if (FCortexSequencerTrack::IsBindingType(TrackType) && !bHasBinding)
	{
		return SequencerAuthorInvalidField(TEXT("This track_type requires a binding"));
	}
	if (FCortexSequencerTrack::IsMasterType(TrackType) && bHasBinding)
	{
		return SequencerAuthorInvalidField(TEXT("audio, camera_cut, subsequence and shot are master tracks; omit binding"));
	}

	FString Property;
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("property"), false, Property, Error))
	{
		return Error;
	}

	FGuid BindingId;
	UClass* BoundClass = nullptr;
	const FMovieSceneBinding* Binding = nullptr;
	if (bHasBinding)
	{
		if (!FCortexSequencerBinding::TryResolve(Asset.MovieScene, BindingSelector, BindingId, Error))
		{
			return Error;
		}
		Binding = FindBinding(Asset.MovieScene, BindingId);
		if (Binding == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexSequencerErrorCodes::BindingNotFound,
				FString::Printf(TEXT("Binding not found: %s"), *BindingSelector));
		}
		BoundClass = FCortexSequencerBinding::ResolveClass(Asset.MovieScene, BindingId);
	}

	FName PropertyName = NAME_None;
	FString PropertyPath;
	if (TrackType == ECortexSequencerTrackType::Float || TrackType == ECortexSequencerTrackType::Bool)
	{
		if (Property.IsEmpty())
		{
			return SequencerAuthorInvalidField(TEXT("property is required for float and bool tracks"));
		}
		FProperty* Found = nullptr;
		if (!ResolveProperty(BoundClass, Property, PropertyName, PropertyPath, Found, Error))
		{
			return Error;
		}
		if (Found == nullptr)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::PropertyNotFound, TEXT("Property disappeared during validation"));
		}
		if (TrackType == ECortexSequencerTrackType::Float
			&& !Found->IsA<FFloatProperty>()
			&& !Found->IsA<FDoubleProperty>())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TypeMismatch,
				FString::Printf(TEXT("Property '%s' is not a float or double property"), *Property));
		}
		if (TrackType == ECortexSequencerTrackType::Bool && !Found->IsA<FBoolProperty>())
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TypeMismatch,
				FString::Printf(TEXT("Property '%s' is not a bool property"), *Property));
		}
	}
	else if (!Property.IsEmpty())
	{
		return SequencerAuthorInvalidField(TEXT("property is only supported for float and bool tracks"));
	}

	FComponentMaterialInfo MaterialInfo;
	if (!FCortexSequencerTrackOps::CheckBindingTrack(TrackType, Params, Asset, BindingId, MaterialInfo, Error))
	{
		return Error;
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Add Sequence Track")));
	Asset.MovieScene->Modify();

	UMovieSceneTrack* ExistingTrack = nullptr;
	auto TrackMatches = [TrackType, PropertyName, &PropertyPath, &MaterialInfo](UMovieSceneTrack* Candidate)
	{
		if (Candidate == nullptr || FCortexSequencerTrack::FromTrack(Candidate) != TrackType)
		{
			return false;
		}
		if (TrackType == ECortexSequencerTrackType::Material)
		{
			const FComponentMaterialInfo& Other =
				CastChecked<UMovieSceneComponentMaterialTrack>(Candidate)->GetMaterialInfo();
			return Other.MaterialSlotIndex == MaterialInfo.MaterialSlotIndex
				&& Other.MaterialType == MaterialInfo.MaterialType;
		}
		if (TrackType == ECortexSequencerTrackType::Float)
		{
			const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Candidate);
			return PropertyTrack != nullptr
				&& PropertyTrack->GetPropertyName() == PropertyName
				&& PropertyTrack->GetPropertyPath() == PropertyPath;
		}
		if (TrackType == ECortexSequencerTrackType::Bool)
		{
			const UMovieScenePropertyTrack* PropertyTrack = Cast<UMovieScenePropertyTrack>(Candidate);
			return PropertyTrack != nullptr
				&& PropertyTrack->GetPropertyName() == PropertyName
				&& PropertyTrack->GetPropertyPath() == PropertyPath;
		}
		return true;
	};

	if (bHasBinding)
	{
		for (UMovieSceneTrack* Candidate : Binding->GetTracks())
		{
			if (TrackMatches(Candidate))
			{
				ExistingTrack = Candidate;
				break;
			}
		}
	}
	else if (TrackType == ECortexSequencerTrackType::CameraCut)
	{
		ExistingTrack = Asset.MovieScene->GetCameraCutTrack();
	}
	else
	{
		for (UMovieSceneTrack* Candidate : Asset.MovieScene->GetTracks())
		{
			if (TrackMatches(Candidate))
			{
				ExistingTrack = Candidate;
				break;
			}
		}
	}

	if (ExistingTrack != nullptr)
	{
		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
		Data->SetStringField(TEXT("track_type"), FCortexSequencerTrack::ToString(TrackType));
		Data->SetNumberField(TEXT("track_index"), bHasBinding
			? Binding->GetTracks().IndexOfByKey(ExistingTrack)
			: FCortexSequencerTrack::GetMasterTrackIndex(Asset.MovieScene, ExistingTrack));
		Data->SetStringField(TEXT("property_name"), PropertyName.ToString());
		Data->SetStringField(TEXT("property_path"), PropertyPath);
		Data->SetBoolField(TEXT("changed"), false);
		return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Data);
	}

	UMovieSceneTrack* NewTrack = nullptr;
	switch (TrackType)
	{
	case ECortexSequencerTrackType::Transform:
		NewTrack = Asset.MovieScene->AddTrack(UMovieScene3DTransformTrack::StaticClass(), BindingId);
		break;
	case ECortexSequencerTrackType::Float:
	{
		UMovieSceneFloatTrack* FloatTrack = Cast<UMovieSceneFloatTrack>(
			Asset.MovieScene->AddTrack(UMovieSceneFloatTrack::StaticClass(), BindingId));
		if (FloatTrack != nullptr)
		{
			FloatTrack->SetPropertyNameAndPath(PropertyName, PropertyPath);
		}
		NewTrack = FloatTrack;
		break;
	}
	case ECortexSequencerTrackType::Bool:
	{
		UMovieSceneBoolTrack* BoolTrack = Cast<UMovieSceneBoolTrack>(
			Asset.MovieScene->AddTrack(UMovieSceneBoolTrack::StaticClass(), BindingId));
		if (BoolTrack != nullptr)
		{
			BoolTrack->SetPropertyNameAndPath(PropertyName, PropertyPath);
		}
		NewTrack = BoolTrack;
		break;
	}
	case ECortexSequencerTrackType::Event:
		NewTrack = Asset.MovieScene->AddTrack(UMovieSceneEventTrack::StaticClass(), BindingId);
		break;
	case ECortexSequencerTrackType::Audio:
		NewTrack = Asset.MovieScene->AddTrack(UMovieSceneAudioTrack::StaticClass());
		break;
	case ECortexSequencerTrackType::CameraCut:
		NewTrack = Asset.MovieScene->AddCameraCutTrack(UMovieSceneCameraCutTrack::StaticClass());
		break;
	case ECortexSequencerTrackType::SubSequence:
		NewTrack = Asset.MovieScene->AddTrack(UMovieSceneSubTrack::StaticClass());
		break;
	case ECortexSequencerTrackType::Shot:
		NewTrack = Asset.MovieScene->AddTrack(UMovieSceneCinematicShotTrack::StaticClass());
		break;
	case ECortexSequencerTrackType::Material:
	{
		UMovieSceneComponentMaterialTrack* MaterialTrack = Cast<UMovieSceneComponentMaterialTrack>(
			Asset.MovieScene->AddTrack(UMovieSceneComponentMaterialTrack::StaticClass(), BindingId));
		if (MaterialTrack != nullptr)
		{
			MaterialTrack->SetMaterialInfo(MaterialInfo);
		}
		NewTrack = MaterialTrack;
		break;
	}
	case ECortexSequencerTrackType::Particle:
		NewTrack = Asset.MovieScene->AddTrack(UMovieSceneParticleTrack::StaticClass(), BindingId);
		break;
	case ECortexSequencerTrackType::Animation:
		NewTrack = Asset.MovieScene->AddTrack(UMovieSceneSkeletalAnimationTrack::StaticClass(), BindingId);
		break;
	default:
		break;
	}

	if (NewTrack == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Failed to create %s track"), FCortexSequencerTrack::ToString(TrackType)));
	}

	Asset.Sequence->GetPackage()->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetStringField(TEXT("track_type"), FCortexSequencerTrack::ToString(TrackType));
	Data->SetNumberField(TEXT("track_index"), bHasBinding
		? Binding->GetTracks().IndexOfByKey(NewTrack)
		: FCortexSequencerTrack::GetMasterTrackIndex(Asset.MovieScene, NewTrack));
	Data->SetStringField(TEXT("property_name"), PropertyName.ToString());
	Data->SetStringField(TEXT("property_path"), PropertyPath);
	Data->SetBoolField(TEXT("changed"), true);
	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Data);
}

FCortexCommandResult FCortexSequencerAuthorOps::AddSection(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error))
	{
		return Error;
	}

	int32 TrackIndex = 0;
	if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("track"), true, 0, TrackIndex, Error))
	{
		return Error;
	}
	if (TrackIndex < 0)
	{
		return SequencerAuthorInvalidValue(TEXT("track must be non-negative"));
	}

	bool bHasBinding = false;
	FString BindingSelector;
	if (!TryReadOptionalString(Params, TEXT("binding"), bHasBinding, BindingSelector, Error))
	{
		return Error;
	}

	FString TimeUnit;
	if (!FCortexSequencerTime::TryReadTimeUnit(Params, TimeUnit, Error))
	{
		return Error;
	}
	const FFrameRate DisplayRate = Asset.MovieScene->GetDisplayRate();
	const FFrameRate TickRate = Asset.MovieScene->GetTickResolution();
	FFrameNumber StartTick;
	FFrameNumber EndTick;
	if (!FCortexSequencerTime::TryReadFrame(Params, TEXT("start"), true, TimeUnit, DisplayRate, TickRate, StartTick, Error)
		|| !FCortexSequencerTime::TryReadFrame(Params, TEXT("end"), true, TimeUnit, DisplayRate, TickRate, EndTick, Error))
	{
		return Error;
	}
	if (EndTick <= StartTick)
	{
		return SequencerAuthorInvalidValue(TEXT("end must be greater than start (the range is half-open)"));
	}

	UMovieSceneTrack* Track = nullptr;
	if (!SelectTrack(Asset.MovieScene, bHasBinding, BindingSelector, TrackIndex, Track, Error))
	{
		return Error;
	}
	if (!AcceptsSections(Track))
	{
		return SequencerAuthorUnsupportedTrack(
			Asset.MovieScene, Track, bHasBinding, BindingSelector, TrackIndex, TEXT("add_section"), &AcceptsSections);
	}

	FString SoundPath;
	bool bHasSound = false;
	if (!TryReadOptionalString(Params, TEXT("sound_asset"), bHasSound, SoundPath, Error))
	{
		return Error;
	}
	FString CameraBindingSelector;
	bool bHasCameraBinding = false;
	if (!TryReadOptionalString(Params, TEXT("camera_binding"), bHasCameraBinding, CameraBindingSelector, Error))
	{
		return Error;
	}

	FGuid CameraGuid;
	if (bHasCameraBinding)
	{
		if (!FCortexSequencerBinding::TryResolve(Asset.MovieScene, CameraBindingSelector, CameraGuid, Error))
		{
			return Error;
		}
		if (FCortexSequencerTrack::FromTrack(Track) != ECortexSequencerTrackType::CameraCut)
		{
			return SequencerAuthorInvalidField(TEXT("camera_binding is only supported for camera_cut track sections"));
		}
	}
	if (bHasSound && FCortexSequencerTrack::FromTrack(Track) != ECortexSequencerTrackType::Audio)
	{
		return SequencerAuthorInvalidField(TEXT("sound_asset is only supported for audio track sections"));
	}

	FGuid SectionBindingId;
	if (bHasBinding
		&& !FCortexSequencerBinding::TryResolve(Asset.MovieScene, BindingSelector, SectionBindingId, Error))
	{
		return Error;
	}
	FCortexSequencerSectionFields Fields;
	if (!FCortexSequencerTrackOps::ReadSectionFields(
		Params, Asset, Track, SectionBindingId, TimeUnit, StartTick, EndTick, Fields, Error))
	{
		return Error;
	}

	USoundBase* Sound = nullptr;
	if (bHasSound)
	{
		UObject* Loaded = nullptr;
		if (!FCortexSequencerMutation::LoadAsset(SoundPath, Loaded, Error))
		{
			return Error;
		}
		Sound = Cast<USoundBase>(Loaded);
		if (Sound == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::TypeMismatch,
				FString::Printf(TEXT("sound_asset is not a USoundBase: %s"), *SoundPath));
		}
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Add Sequence Section")));
	UMovieSceneSection* Section = FCortexSequencerTrackOps::CreateSection(Track, Fields, StartTick, EndTick);
	if (Section == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("The track did not create a section"));
	}

	if (bHasSound)
	{
		if (UMovieSceneAudioSection* AudioSection = Cast<UMovieSceneAudioSection>(Section))
		{
			AudioSection->SetSound(Sound);
		}
		else
		{
			return SequencerAuthorInvalidField(TEXT("sound_asset is only supported for audio track sections"));
		}
	}

	if (bHasCameraBinding)
	{
		if (UMovieSceneCameraCutSection* CameraSection = Cast<UMovieSceneCameraCutSection>(Section))
		{
			CameraSection->SetCameraGuid(CameraGuid);
		}
		else
		{
			return SequencerAuthorInvalidField(TEXT("camera_binding is only supported for camera_cut track sections"));
		}
	}

	Asset.Sequence->GetPackage()->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetNumberField(TEXT("section_index"), Track->GetAllSections().IndexOfByKey(Section));
	Data->SetStringField(TEXT("binding_id"), bHasBinding ? BindingSelector : FString());
	Data->SetNumberField(TEXT("track_index"), TrackIndex);
	const TOptional<FFrameNumber> StartResult = FCortexSequencerSection::GetStartTick(Section);
	const TOptional<FFrameNumber> EndResult = FCortexSequencerSection::GetEndTick(Section);
	FCortexSequencerTime::WriteFrame(Data, TEXT("start"), StartResult, DisplayRate, TickRate);
	FCortexSequencerTime::WriteFrame(Data, TEXT("end"), EndResult, DisplayRate, TickRate);
	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Data);
}

FCortexCommandResult FCortexSequencerAuthorOps::SetKeys(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error))
	{
		return Error;
	}

	int32 TrackIndex = 0;
	int32 SectionIndex = 0;
	if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("track"), true, 0, TrackIndex, Error)
		|| !FCortexSequencerJson::TryReadInt32(Params, TEXT("section"), true, 0, SectionIndex, Error))
	{
		return Error;
	}
	if (TrackIndex < 0 || SectionIndex < 0)
	{
		return SequencerAuthorInvalidValue(TEXT("track and section must be non-negative"));
	}

	bool bHasBinding = false;
	FString BindingSelector;
	if (!TryReadOptionalString(Params, TEXT("binding"), bHasBinding, BindingSelector, Error))
	{
		return Error;
	}

	FString TimeUnit;
	if (!FCortexSequencerTime::TryReadTimeUnit(Params, TimeUnit, Error))
	{
		return Error;
	}

	const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
	if (!TryReadKeys(Params, Keys, Error))
	{
		return Error;
	}
	// Channels store keys in insertion order and evaluate by binary search, so write them ascending.
	// Malformed keys keep their place and are refused by the per-type parser.
	TArray<TSharedPtr<FJsonValue>> SortedKeys = *Keys;
	auto KeyTime = [](const TSharedPtr<FJsonValue>& Key)
	{
		const TSharedPtr<FJsonObject>* Object = nullptr;
		double Time = 0.0;
		return Key.IsValid() && Key->TryGetObject(Object) && (*Object)->TryGetNumberField(TEXT("time"), Time) ? Time : 0.0;
	};
	SortedKeys.StableSort([&KeyTime](const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
	{
		return KeyTime(A) < KeyTime(B);
	});
	Keys = &SortedKeys;

	UMovieSceneTrack* Track = nullptr;
	if (!SelectTrack(Asset.MovieScene, bHasBinding, BindingSelector, TrackIndex, Track, Error))
	{
		return Error;
	}
	// A spawn section is a bool section, so the section class alone cannot gate set_keys.
	// "other" tracks stay gated by section class: authored property tracks can hold keyable sections.
	if (RefusesKeys(FCortexSequencerTrack::FromTrack(Track)))
	{
		return SequencerAuthorUnsupportedTrack(
			Asset.MovieScene, Track, bHasBinding, BindingSelector, TrackIndex, TEXT("set_keys"), &AcceptsKeys);
	}
	UMovieSceneSection* Section = SelectSection(Track, SectionIndex, Error);
	if (Section == nullptr)
	{
		return Error;
	}

	const FFrameRate DisplayRate = Asset.MovieScene->GetDisplayRate();
	const FFrameRate TickRate = Asset.MovieScene->GetTickResolution();

	TSet<int32> SeenTimes;
	int32 ChannelCount = 0;
	int32 KeyCount = 0;

	// Opened only once every key is validated, so a refusal never dirties the asset.
	TOptional<FScopedTransaction> Transaction;
	auto BeginWrite = [&Transaction, Section]()
	{
		Transaction.Emplace(FText::FromString(TEXT("Cortex: Set Sequence Keys")));
		Section->Modify();
	};

	if (Params->HasField(TEXT("parameter")) && !Section->IsA<UMovieSceneComponentMaterialParameterSection>())
	{
		return SequencerAuthorInvalidField(TEXT("parameter is only supported for material sections"));
	}

	if (Section->IsA<UMovieSceneComponentMaterialParameterSection>())
	{
		FGuid MaterialBindingId;
		if (!FCortexSequencerBinding::TryResolve(Asset.MovieScene, BindingSelector, MaterialBindingId, Error)
			|| !FCortexSequencerTrackOps::SetMaterialKeys(
				Params, Asset, MaterialBindingId, Track, Section, *Keys, TimeUnit, BeginWrite, ChannelCount, Error))
		{
			return Error;
		}
		KeyCount = Keys->Num();
	}
	else if (Section->IsA<UMovieSceneParticleSection>())
	{
		if (!FCortexSequencerTrackOps::SetParticleKeys(Asset, Section, *Keys, TimeUnit, BeginWrite, Error))
		{
			return Error;
		}
		ChannelCount = 1;
		KeyCount = Keys->Num();
	}
	else if (UMovieSceneFloatSection* FloatSection = Cast<UMovieSceneFloatSection>(Section))
	{
		TArray<FFrameNumber> Times;
		TArray<FMovieSceneFloatValue> Values;
		Times.Reserve(Keys->Num());
		Values.Reserve(Keys->Num());
		for (const TSharedPtr<FJsonValue>& KeyValue : *Keys)
		{
			const TSharedPtr<FJsonObject> KeyObject = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
			FFrameNumber Time;
			double Value = 0.0;
			ERichCurveInterpMode Interp = RCIM_Linear;
			if (!TryReadKeyTime(KeyObject, TimeUnit, DisplayRate, TickRate, Time, Error)
				|| !FCortexSequencerJson::TryReadNumber(KeyObject, TEXT("value"), true, Value, Error)
				|| !FCortexSequencerMutation::TryReadInterp(KeyObject, Interp, Error))
			{
				return Error;
			}
			if (SeenTimes.Contains(Time.Value))
			{
				return SequencerAuthorInvalidValue(TEXT("keys must not contain duplicate times"));
			}
			SeenTimes.Add(Time.Value);

			FMovieSceneFloatValue FloatValue(static_cast<float>(Value));
			FloatValue.InterpMode = Interp;
			Times.Add(Time);
			Values.Add(FloatValue);
		}
		BeginWrite();
		FloatSection->GetChannel().GetData().Reset();
		FloatSection->GetChannel().AddKeys(Times, Values);
		ChannelCount = 1;
		KeyCount = Times.Num();
	}
	else if (UMovieSceneBoolSection* BoolSection = Cast<UMovieSceneBoolSection>(Section))
	{
		TArray<FFrameNumber> Times;
		TArray<bool> Values;
		Times.Reserve(Keys->Num());
		Values.Reserve(Keys->Num());
		for (const TSharedPtr<FJsonValue>& KeyValue : *Keys)
		{
			const TSharedPtr<FJsonObject> KeyObject = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
			FFrameNumber Time;
			bool Value = false;
			if (!TryReadKeyTime(KeyObject, TimeUnit, DisplayRate, TickRate, Time, Error)
				|| !TryReadRequiredBool(KeyObject, TEXT("value"), Value, Error))
			{
				return Error;
			}
			if (SeenTimes.Contains(Time.Value))
			{
				return SequencerAuthorInvalidValue(TEXT("keys must not contain duplicate times"));
			}
			SeenTimes.Add(Time.Value);
			Times.Add(Time);
			Values.Add(Value);
		}
		BeginWrite();
		BoolSection->GetChannel().GetData().Reset();
		BoolSection->GetChannel().AddKeys(Times, Values);
		ChannelCount = 1;
		KeyCount = Times.Num();
	}
	else if (UMovieScene3DTransformSection* TransformSection = Cast<UMovieScene3DTransformSection>(Section))
	{
		struct FTransformKey
		{
			FFrameNumber Time = FFrameNumber(0);
			ERichCurveInterpMode Interp = RCIM_Linear;
			bool bLocation = false;
			bool bRotation = false;
			bool bScale = false;
			double Location[3] = { 0.0, 0.0, 0.0 };
			double Rotation[3] = { 0.0, 0.0, 0.0 };
			double Scale[3] = { 1.0, 1.0, 1.0 };
		};

		TArray<FTransformKey> TransformKeys;
		TransformKeys.Reserve(Keys->Num());
		for (const TSharedPtr<FJsonValue>& KeyValue : *Keys)
		{
			const TSharedPtr<FJsonObject> KeyObject = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
			FTransformKey Key;
			if (!TryReadKeyTime(KeyObject, TimeUnit, DisplayRate, TickRate, Key.Time, Error)
				|| !FCortexSequencerMutation::TryReadInterp(KeyObject, Key.Interp, Error)
				|| !TryReadFrameArray3(KeyObject, TEXT("location"), false, Key.Location, Key.bLocation, Error)
				|| !TryReadFrameArray3(KeyObject, TEXT("rotation"), false, Key.Rotation, Key.bRotation, Error)
				|| !TryReadFrameArray3(KeyObject, TEXT("scale"), false, Key.Scale, Key.bScale, Error))
			{
				return Error;
			}
			if (!Key.bLocation && !Key.bRotation && !Key.bScale)
			{
				return SequencerAuthorInvalidValue(TEXT("Each transform key must provide location, rotation or scale"));
			}
			if (SeenTimes.Contains(Key.Time.Value))
			{
				return SequencerAuthorInvalidValue(TEXT("keys must not contain duplicate times"));
			}
			SeenTimes.Add(Key.Time.Value);
			TransformKeys.Add(Key);
		}

		BeginWrite();
		auto AddGroup = [&TransformSection, &TransformKeys](
			const TCHAR* ChannelName,
			bool (FTransformKey::*HasGroup),
			double (FTransformKey::*Group)[3],
			int32 GroupIndex,
			EMovieSceneTransformChannel MaskBit)
		{
			TArray<FFrameNumber> Times;
			TArray<FMovieSceneDoubleValue> Values;
			for (const FTransformKey& Key : TransformKeys)
			{
				if (!(Key.*HasGroup))
				{
					continue;
				}
				FMovieSceneDoubleValue Value((Key.*Group)[GroupIndex]);
				Value.InterpMode = Key.Interp;
				Times.Add(Key.Time);
				Values.Add(Value);
			}
			if (Times.Num() > 0)
			{
				ApplyTransformGroup(TransformSection, FName(ChannelName), Times, Values);
				AddTransformMask(TransformSection, MaskBit);
			}
		};

		AddGroup(TEXT("Location.X"), &FTransformKey::bLocation, &FTransformKey::Location, 0, EMovieSceneTransformChannel::TranslationX);
		AddGroup(TEXT("Location.Y"), &FTransformKey::bLocation, &FTransformKey::Location, 1, EMovieSceneTransformChannel::TranslationY);
		AddGroup(TEXT("Location.Z"), &FTransformKey::bLocation, &FTransformKey::Location, 2, EMovieSceneTransformChannel::TranslationZ);
		AddGroup(TEXT("Rotation.Y"), &FTransformKey::bRotation, &FTransformKey::Rotation, 0, EMovieSceneTransformChannel::RotationY);
		AddGroup(TEXT("Rotation.Z"), &FTransformKey::bRotation, &FTransformKey::Rotation, 1, EMovieSceneTransformChannel::RotationZ);
		AddGroup(TEXT("Rotation.X"), &FTransformKey::bRotation, &FTransformKey::Rotation, 2, EMovieSceneTransformChannel::RotationX);
		AddGroup(TEXT("Scale.X"), &FTransformKey::bScale, &FTransformKey::Scale, 0, EMovieSceneTransformChannel::ScaleX);
		AddGroup(TEXT("Scale.Y"), &FTransformKey::bScale, &FTransformKey::Scale, 1, EMovieSceneTransformChannel::ScaleY);
		AddGroup(TEXT("Scale.Z"), &FTransformKey::bScale, &FTransformKey::Scale, 2, EMovieSceneTransformChannel::ScaleZ);

		ChannelCount = 9;
		KeyCount = TransformKeys.Num();
	}
	else
	{
		return SequencerAuthorUnsupportedTrack(
			Asset.MovieScene, Track, bHasBinding, BindingSelector, TrackIndex, TEXT("set_keys"), &AcceptsKeys);
	}

	Asset.Sequence->GetPackage()->MarkPackageDirty();

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetNumberField(TEXT("key_count"), KeyCount);
	Data->SetNumberField(TEXT("channels_written"), ChannelCount);
	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Data);
}

FCortexCommandResult FCortexSequencerAuthorOps::AddEventKey(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error))
	{
		return Error;
	}

	bool bHasBinding = false;
	FString BindingSelector;
	if (!TryReadOptionalString(Params, TEXT("binding"), bHasBinding, BindingSelector, Error))
	{
		return Error;
	}
	if (!bHasBinding)
	{
		return SequencerAuthorInvalidField(TEXT("add_event_key requires a binding"));
	}

	int32 TrackIndex = 0;
	int32 SectionIndex = 0;
	if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("track"), true, 0, TrackIndex, Error)
		|| !FCortexSequencerJson::TryReadInt32(Params, TEXT("section"), true, 0, SectionIndex, Error))
	{
		return Error;
	}
	if (TrackIndex < 0 || SectionIndex < 0)
	{
		return SequencerAuthorInvalidValue(TEXT("track and section must be non-negative"));
	}

	FString TimeUnit;
	if (!FCortexSequencerTime::TryReadTimeUnit(Params, TimeUnit, Error))
	{
		return Error;
	}
	const FFrameRate DisplayRate = Asset.MovieScene->GetDisplayRate();
	const FFrameRate TickRate = Asset.MovieScene->GetTickResolution();
	FFrameNumber TimeTick;
	if (!FCortexSequencerTime::TryReadFrame(Params, TEXT("time"), true, TimeUnit, DisplayRate, TickRate, TimeTick, Error))
	{
		return Error;
	}

	FString FunctionName;
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("function"), true, FunctionName, Error))
	{
		return Error;
	}

	FGuid BindingId;
	if (!FCortexSequencerBinding::TryResolve(Asset.MovieScene, BindingSelector, BindingId, Error))
	{
		return Error;
	}

	UMovieSceneTrack* Track = nullptr;
	if (!SelectTrack(Asset.MovieScene, true, BindingSelector, TrackIndex, Track, Error))
	{
		return Error;
	}
	UMovieSceneEventTrack* EventTrack = Cast<UMovieSceneEventTrack>(Track);
	if (EventTrack == nullptr)
	{
		return SequencerAuthorUnsupportedTrack(
			Asset.MovieScene, Track, true, BindingSelector, TrackIndex, TEXT("add_event_key"), &AcceptsEventKeys);
	}
	UMovieSceneSection* Section = SelectSection(Track, SectionIndex, Error);
	if (Section == nullptr)
	{
		return Error;
	}
	UMovieSceneEventTriggerSection* EventSection = Cast<UMovieSceneEventTriggerSection>(Section);
	if (EventSection == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("The selected section is not an event trigger section; create it with add_section"));
	}

	UFunction* TargetFunction = nullptr;
	if (!FCortexSequencerEventEndpoint::TryResolveTargetFunction(
		Asset.MovieScene, BindingId, FunctionName, TargetFunction, Error))
	{
		return Error;
	}
	TArray<FCortexSequencerPayload> Payload;
	if (!FCortexSequencerEventEndpoint::TryReadPayload(Params, TargetFunction, Payload, Error))
	{
		return Error;
	}

	auto Data = EventSection->EventChannel.GetData();
	if (Data.FindKey(TimeTick) != INDEX_NONE)
	{
		return SequencerAuthorInvalidValue(TEXT("An event key already exists at this time"));
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Add Sequence Event Key")));
	EventSection->Modify();

	FMovieSceneEvent Event;
	const int32 KeyIndex = Data.AddKey(TimeTick, Event);
	if (!Data.GetValues().IsValidIndex(KeyIndex))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation, TEXT("Failed to add the event key"));
	}
	FMovieSceneEvent* EventValue = &Data.GetValues()[KeyIndex];

	FString DirectorFunction;
	if (!FCortexSequencerEventEndpoint::EnsureEndpoint(
		Asset.Sequence, EventTrack, EventSection, EventValue, TargetFunction, Payload, DirectorFunction, Error))
	{
		TArray<FKeyHandle> KeysToDelete;
		KeysToDelete.Add(Data.GetHandle(KeyIndex));
		Data.DeleteKeys(KeysToDelete);
		return Error;
	}

	Asset.Sequence->GetPackage()->MarkPackageDirty();

	TSharedPtr<FJsonObject> Result = MakeShared<FJsonObject>();
	Result->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Result->SetNumberField(TEXT("time_tick"), TimeTick.Value);
	Result->SetStringField(TEXT("function"), FunctionName);
	Result->SetStringField(TEXT("director_function"), DirectorFunction);
	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Result);
}

FCortexCommandResult FCortexSequencerAuthorOps::SetRange(const TSharedPtr<FJsonObject>& Params)
{
	FCortexSequencerResolvedAsset Asset;
	bool bSave = false;
	FCortexCommandResult Error;
	if (!FCortexSequencerMutation::Prepare(Params, Asset, bSave, Error))
	{
		return Error;
	}

	FString TimeUnit;
	if (!FCortexSequencerTime::TryReadTimeUnit(Params, TimeUnit, Error))
	{
		return Error;
	}
	const FFrameRate DisplayRate = Asset.MovieScene->GetDisplayRate();
	const FFrameRate TickRate = Asset.MovieScene->GetTickResolution();
	FFrameNumber StartTick;
	FFrameNumber EndTick;
	if (!FCortexSequencerTime::TryReadFrame(Params, TEXT("start"), true, TimeUnit, DisplayRate, TickRate, StartTick, Error)
		|| !FCortexSequencerTime::TryReadFrame(Params, TEXT("end"), true, TimeUnit, DisplayRate, TickRate, EndTick, Error))
	{
		return Error;
	}
	if (EndTick <= StartTick)
	{
		return SequencerAuthorInvalidValue(TEXT("end must be greater than start (the range is half-open)"));
	}

	FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Set Sequence Range")));
	Asset.MovieScene->Modify();
	Asset.MovieScene->SetPlaybackRange(TRange<FFrameNumber>(
		TRangeBound<FFrameNumber>::Inclusive(StartTick),
		TRangeBound<FFrameNumber>::Exclusive(EndTick)));
	Asset.Sequence->GetPackage()->MarkPackageDirty();

	TSharedPtr<FJsonObject> Range = MakeShared<FJsonObject>();
	FCortexSequencerTime::WriteFrame(Range, TEXT("start"), TOptional<FFrameNumber>(StartTick), DisplayRate, TickRate);
	FCortexSequencerTime::WriteFrame(Range, TEXT("end"), TOptional<FFrameNumber>(EndTick), DisplayRate, TickRate);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset.AssetPath);
	Data->SetObjectField(TEXT("playback_range"), Range);
	return FCortexSequencerMutation::Finish(Asset.Sequence, bSave, Data);
}
