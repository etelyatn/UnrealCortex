#include "Operations/CortexSequencerTrackOps.h"

#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "Channels/MovieSceneChannelProxy.h"
#include "Channels/MovieSceneFloatChannel.h"
#include "Components/DecalComponent.h"
#include "Components/MeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/SCS_Node.h"
#include "Engine/SimpleConstructionScript.h"
#include "Engine/SkeletalMesh.h"
#include "GameFramework/Actor.h"
#include "LevelSequence.h"
#include "Materials/MaterialInterface.h"
#include "Misc/EngineVersionComparison.h"
#include "MovieScene.h"
#include "Operations/CortexSequencerMutation.h"
#if UE_VERSION_OLDER_THAN(5, 9, 0)
#include "Particles/Emitter.h"
#include "Particles/ParticleSystemComponent.h"
#else
#include "FXCommon.h"
#endif
#include "Sections/MovieSceneAudioSection.h"
#include "Sections/MovieSceneComponentMaterialParameterSection.h"
#include "Sections/MovieSceneParticleSection.h"
#include "Sections/MovieSceneSkeletalAnimationSection.h"
#include "Sections/MovieSceneSubSection.h"
#include "Sound/SoundAttenuation.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "Tracks/MovieSceneSubTrack.h"

namespace
{
FCortexCommandResult SequencerTrackOpsError(const FString& Code, const FString& Message)
{
	return FCortexCommandRouter::Error(Code, Message);
}

/** Whether the engine's particle track drives objects of this class. */
bool IsParticleTrackClass(const UClass* Class)
{
#if UE_VERSION_OLDER_THAN(5, 9, 0)
	return Class->IsChildOf<AEmitter>() || Class->IsChildOf<UFXSystemComponent>();
#else
	// 5.9 drives only Cascade, which lives in the Cascade plugin: both lookups are null while it is disabled.
	const UClass* Emitter = FCascadeTypeLookup::GetEmitterClass();
	const UClass* Component = FCascadeTypeLookup::GetParticleSystemComponentClass();
	return (Emitter != nullptr && Class->IsChildOf(Emitter))
		|| (Component != nullptr && Class->IsChildOf(Component));
#endif
}

bool SequencerTryReadOptionalNumber(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* Field,
	TOptional<double>& OutValue,
	FCortexCommandResult& OutError)
{
	if (!Params->HasField(Field))
	{
		return true;
	}
	double Value = 0.0;
	if (!FCortexSequencerJson::TryReadNumber(Params, Field, true, Value, OutError))
	{
		return false;
	}
	OutValue = Value;
	return true;
}

/** Load an optional asset-path field as T. */
template <typename T>
bool SequencerTryReadAsset(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* Field,
	bool bRequired,
	T*& OutAsset,
	FCortexCommandResult& OutError)
{
	FString Path;
	if (!FCortexSequencerJson::TryReadString(Params, Field, bRequired, Path, OutError))
	{
		return false;
	}
	if (!Params->HasField(Field))
	{
		return true;
	}
	UObject* Loaded = nullptr;
	if (!FCortexSequencerMutation::LoadAsset(Path, Loaded, OutError))
	{
		return false;
	}
	OutAsset = Cast<T>(Loaded);
	if (OutAsset == nullptr)
	{
		OutError = SequencerTrackOpsError(
			CortexErrorCodes::TypeMismatch,
			FString::Printf(TEXT("%s is not a %s: %s"), Field, *T::StaticClass()->GetName(), *Path));
		return false;
	}
	return true;
}

bool SequencerReachesVisited(
	const UMovieSceneSequence* From,
	const UMovieSceneSequence* Target,
	TSet<const UMovieSceneSequence*>& Visited)
{
	if (From == Target)
	{
		return true;
	}
	if (From == nullptr || Visited.Contains(From) || From->GetMovieScene() == nullptr)
	{
		return false;
	}
	Visited.Add(From);
	for (const UMovieSceneSection* Section : From->GetMovieScene()->GetAllSections())
	{
		const UMovieSceneSubSection* SubSection = Cast<UMovieSceneSubSection>(Section);
		if (SubSection != nullptr && SequencerReachesVisited(SubSection->GetSequence(), Target, Visited))
		{
			return true;
		}
	}
	return false;
}

USkeletalMeshComponent* SequencerSkeletalMeshOf(UObject* Object)
{
	if (USkeletalMeshComponent* Component = Cast<USkeletalMeshComponent>(Object))
	{
		return Component;
	}
	const AActor* Actor = Cast<AActor>(Object);
	if (Actor == nullptr)
	{
		return nullptr;
	}
	if (USkeletalMeshComponent* Component = Actor->FindComponentByClass<USkeletalMeshComponent>())
	{
		return Component;
	}
	// A spawnable template has no construction-script components; they live on the Blueprint class.
	UBlueprintGeneratedClass* ActorClass = Cast<UBlueprintGeneratedClass>(Actor->GetClass());
	for (UBlueprintGeneratedClass* Class = ActorClass; Class != nullptr;
		Class = Cast<UBlueprintGeneratedClass>(Class->GetSuperClass()))
	{
		if (Class->SimpleConstructionScript == nullptr)
		{
			continue;
		}
		for (const USCS_Node* Node : Class->SimpleConstructionScript->GetAllNodes())
		{
			if (USkeletalMeshComponent* Component =
				Cast<USkeletalMeshComponent>(Node->GetActualComponentTemplate(ActorClass)))
			{
				return Component;
			}
		}
	}
	return nullptr;
}

/** The material the track animates, resolved as the engine does; null when it cannot be determined. */
UMaterialInterface* SequencerMaterialAt(UObject* Component, const FComponentMaterialInfo& Info)
{
	switch (Info.MaterialType)
	{
	case EComponentMaterialType::IndexedMaterial:
		if (const UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Component))
		{
			UMaterialInterface* Named = Info.MaterialSlotName.IsNone()
				? nullptr
				: Primitive->GetMaterialByName(Info.MaterialSlotName);
			return Named != nullptr ? Named : Primitive->GetMaterial(Info.MaterialSlotIndex);
		}
		return nullptr;
	case EComponentMaterialType::OverlayMaterial:
		{
			const UMeshComponent* Mesh = Cast<UMeshComponent>(Component);
			return Mesh != nullptr ? Mesh->GetOverlayMaterial() : nullptr;
		}
	case EComponentMaterialType::DecalMaterial:
		{
			const UDecalComponent* Decal = Cast<UDecalComponent>(Component);
			return Decal != nullptr ? Decal->GetDecalMaterial() : nullptr;
		}
	default:
		return nullptr;
	}
}
} // namespace

bool FCortexSequencerTrackOps::CheckBindingTrack(
	ECortexSequencerTrackType Type,
	const TSharedPtr<FJsonObject>& Params,
	const FCortexSequencerResolvedAsset& Asset,
	const FGuid& BindingId,
	FComponentMaterialInfo& OutMaterial,
	FCortexCommandResult& OutError)
{
	if (Params->HasField(TEXT("material_slot")) && Type != ECortexSequencerTrackType::Material)
	{
		OutError = SequencerTrackOpsError(
			CortexErrorCodes::InvalidField, TEXT("material_slot is only supported for material tracks"));
		return false;
	}
	if (Type != ECortexSequencerTrackType::Material
		&& Type != ECortexSequencerTrackType::Particle
		&& Type != ECortexSequencerTrackType::Animation)
	{
		return true;
	}

	const UClass* BoundClass = FCortexSequencerBinding::ResolveClass(Asset.MovieScene, BindingId);
	auto Refuse = [&OutError, BoundClass](const TCHAR* Needs)
	{
		OutError = SequencerTrackOpsError(
			CortexErrorCodes::TypeMismatch,
			FString::Printf(
				TEXT("This track_type needs a binding to %s; the binding's class is %s"),
				Needs,
				BoundClass != nullptr ? *BoundClass->GetName() : TEXT("unknown")));
		return false;
	};

	if (Type == ECortexSequencerTrackType::Particle)
	{
		return BoundClass != nullptr
			&& IsParticleTrackClass(BoundClass)
			? true
			: Refuse(TEXT("an Emitter or a particle system component"));
	}

	UObject* Object = FCortexSequencerMutation::ResolveBoundObject(Asset.Sequence, BindingId);
	if (Type == ECortexSequencerTrackType::Animation)
	{
		const bool bClassFits = BoundClass != nullptr
			&& (BoundClass->IsChildOf<AActor>() || BoundClass->IsChildOf<USkeletalMeshComponent>());
		return bClassFits && (Object == nullptr || SequencerSkeletalMeshOf(Object) != nullptr)
			? true
			: Refuse(TEXT("a skeletal mesh component or an actor that has one"));
	}

	const bool bDecal = BoundClass != nullptr && BoundClass->IsChildOf<UDecalComponent>();
	if (!bDecal && (BoundClass == nullptr || !BoundClass->IsChildOf<UPrimitiveComponent>()))
	{
		return Refuse(TEXT("a primitive or decal component (add_binding with actor and component)"));
	}

	int32 Slot = 0;
	if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("material_slot"), false, 0, Slot, OutError))
	{
		return false;
	}
	const UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Object);
	if (Slot < 0 || (bDecal && Slot != 0) || (Primitive != nullptr && Slot >= Primitive->GetNumMaterials()))
	{
		OutError = SequencerTrackOpsError(
			CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("material_slot %d does not exist on the bound component"), Slot));
		return false;
	}

	OutMaterial.MaterialSlotIndex = Slot;
	OutMaterial.MaterialType = bDecal ? EComponentMaterialType::DecalMaterial : EComponentMaterialType::IndexedMaterial;
	if (const UMeshComponent* Mesh = Cast<UMeshComponent>(Object))
	{
		const TArray<FName> SlotNames = Mesh->GetMaterialSlotNames();
		if (SlotNames.IsValidIndex(Slot))
		{
			OutMaterial.MaterialSlotName = SlotNames[Slot];
		}
	}
	return true;
}

bool FCortexSequencerTrackOps::ReadSectionFields(
	const TSharedPtr<FJsonObject>& Params,
	const FCortexSequencerResolvedAsset& Asset,
	const UMovieSceneTrack* Track,
	const FGuid& BindingId,
	const FString& TimeUnit,
	FFrameNumber Start,
	FFrameNumber End,
	FCortexSequencerSectionFields& OutFields,
	FCortexCommandResult& OutError)
{
	const ECortexSequencerTrackType Type = FCortexSequencerTrack::FromTrack(Track);
	const bool bSub = Type == ECortexSequencerTrackType::SubSequence || Type == ECortexSequencerTrackType::Shot;

	struct FOwnedField
	{
		const TCHAR* Name;
		bool bAllowed;
	};
	const bool bAudio = Type == ECortexSequencerTrackType::Audio;
	const bool bAnimation = Type == ECortexSequencerTrackType::Animation;
	const FOwnedField Owned[] = {
		{TEXT("sub_sequence"), bSub}, {TEXT("start_offset"), bSub}, {TEXT("time_scale"), bSub},
		{TEXT("loop"), bSub}, {TEXT("hierarchical_bias"), bSub},
		{TEXT("volume"), bAudio}, {TEXT("fade_in"), bAudio}, {TEXT("fade_out"), bAudio}, {TEXT("attenuation"), bAudio},
		{TEXT("animation"), bAnimation}, {TEXT("play_rate"), bAnimation}};
	for (const FOwnedField& Field : Owned)
	{
		if (!Field.bAllowed && Params->HasField(Field.Name))
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidField,
				FString::Printf(TEXT("%s is not supported for %s sections"), Field.Name, FCortexSequencerTrack::ToString(Type)));
			return false;
		}
	}

	const FFrameRate DisplayRate = Asset.MovieScene->GetDisplayRate();
	const FFrameRate TickRate = Asset.MovieScene->GetTickResolution();

	if (bSub)
	{
		if (!SequencerTryReadAsset(Params, TEXT("sub_sequence"), true, OutFields.SubSequence, OutError))
		{
			return false;
		}
		if (OutFields.SubSequence == nullptr || SequenceReaches(OutFields.SubSequence, Asset.Sequence))
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidValue, TEXT("sub_sequence would play this sequence inside itself"));
			return false;
		}
#if !UE_VERSION_OLDER_THAN(5, 7, 0)
		if (!Asset.Sequence->IsSubSequenceCompatible(*OutFields.SubSequence))
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidValue, TEXT("The engine reports sub_sequence as incompatible with this sequence"));
			return false;
		}
#endif
		const UMovieScene* Inner = OutFields.SubSequence->GetMovieScene();
		if (Inner == nullptr)
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("sub_sequence has no movie scene"));
			return false;
		}
		if (Params->HasField(TEXT("start_offset")))
		{
			FFrameNumber Offset;
			// The engine stores the offset in the inner sequence's tick resolution.
			if (!FCortexSequencerTime::TryReadFrame(
				Params, TEXT("start_offset"), true, TimeUnit,
				Inner->GetDisplayRate(), Inner->GetTickResolution(), Offset, OutError))
			{
				return false;
			}
			if (Offset.Value < 0)
			{
				OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("start_offset must be non-negative"));
				return false;
			}
			OutFields.StartOffset = Offset;
		}
		if (!SequencerTryReadOptionalNumber(Params, TEXT("time_scale"), OutFields.TimeScale, OutError))
		{
			return false;
		}
		if (OutFields.TimeScale.IsSet() && !(FMath::IsFinite(*OutFields.TimeScale) && *OutFields.TimeScale > 0.0))
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("time_scale must be a positive number"));
			return false;
		}
		if (Params->HasField(TEXT("loop")))
		{
			bool bLoop = false;
			if (!FCortexSequencerJson::TryReadBool(Params, TEXT("loop"), false, bLoop, OutError))
			{
				return false;
			}
			OutFields.bLoop = bLoop;
		}
		if (Params->HasField(TEXT("hierarchical_bias")))
		{
			int32 Bias = 0;
			if (!FCortexSequencerJson::TryReadInt32(Params, TEXT("hierarchical_bias"), true, 0, Bias, OutError))
			{
				return false;
			}
			OutFields.HierarchicalBias = Bias;
		}
		return true;
	}

	if (bAudio)
	{
		TOptional<double> Volume;
		if (!SequencerTryReadOptionalNumber(Params, TEXT("volume"), Volume, OutError)
			|| !SequencerTryReadAsset(Params, TEXT("attenuation"), false, OutFields.Attenuation, OutError))
		{
			return false;
		}
		if (Volume.IsSet())
		{
			if (!FMath::IsFinite(*Volume) || *Volume < 0.0 || *Volume > MAX_flt)
			{
				OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("volume must be a non-negative number"));
				return false;
			}
			OutFields.Volume = static_cast<float>(*Volume);
		}

		int64 FadeTotal = 0;
		auto ReadFade = [&](const TCHAR* Field, TOptional<FFrameNumber>& OutFade)
		{
			if (!Params->HasField(Field))
			{
				return true;
			}
			FFrameNumber Duration;
			if (!FCortexSequencerTime::TryReadFrame(
				Params, Field, true, TimeUnit, DisplayRate, TickRate, Duration, OutError))
			{
				return false;
			}
			if (Duration.Value < 0)
			{
				OutError = SequencerTrackOpsError(
					CortexErrorCodes::InvalidValue, FString::Printf(TEXT("%s must be non-negative"), Field));
				return false;
			}
			FadeTotal += Duration.Value;
			OutFade = Duration;
			return true;
		};
		if (!ReadFade(TEXT("fade_in"), OutFields.FadeIn) || !ReadFade(TEXT("fade_out"), OutFields.FadeOut))
		{
			return false;
		}
		if (FadeTotal > static_cast<int64>(End.Value) - Start.Value)
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidValue, TEXT("fade_in plus fade_out exceeds the section length"));
			return false;
		}
		return true;
	}

	if (bAnimation)
	{
		if (!SequencerTryReadAsset(Params, TEXT("animation"), true, OutFields.Animation, OutError)
			|| !SequencerTryReadOptionalNumber(Params, TEXT("play_rate"), OutFields.PlayRate, OutError))
		{
			return false;
		}
		if (OutFields.PlayRate.IsSet() && !(FMath::IsFinite(*OutFields.PlayRate) && *OutFields.PlayRate > 0.0))
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("play_rate must be a positive number"));
			return false;
		}
		const USkeletalMeshComponent* Mesh = SequencerSkeletalMeshOf(
			FCortexSequencerMutation::ResolveBoundObject(Asset.Sequence, BindingId));
		const USkeletalMesh* MeshAsset = Mesh != nullptr ? Mesh->GetSkeletalMeshAsset() : nullptr;
		const USkeleton* Skeleton = MeshAsset != nullptr ? MeshAsset->GetSkeleton() : nullptr;
		if (OutFields.Animation != nullptr && Skeleton != nullptr
			&& !Skeleton->IsCompatibleForEditor(OutFields.Animation->GetSkeleton()))
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("animation skeleton is not compatible with %s"), *Skeleton->GetName()));
			return false;
		}
	}
	return true;
}

UMovieSceneSection* FCortexSequencerTrackOps::CreateSection(
	UMovieSceneTrack* Track,
	const FCortexSequencerSectionFields& Fields,
	FFrameNumber Start,
	FFrameNumber End)
{
	const TRange<FFrameNumber> Range(
		TRangeBound<FFrameNumber>::Inclusive(Start), TRangeBound<FFrameNumber>::Exclusive(End));
	Track->Modify();

	UMovieSceneSection* Section = nullptr;
	if (UMovieSceneSubTrack* SubTrack = Cast<UMovieSceneSubTrack>(Track))
	{
		UMovieSceneSubSection* SubSection = SubTrack->AddSequenceOnRow(
			Fields.SubSequence, Start, End.Value - Start.Value, INDEX_NONE);
		if (SubSection == nullptr)
		{
			return nullptr;
		}
		if (Fields.StartOffset.IsSet())
		{
			SubSection->Parameters.StartFrameOffset = *Fields.StartOffset;
		}
		if (Fields.TimeScale.IsSet())
		{
			SubSection->Parameters.TimeScale = FMovieSceneTimeWarpVariant(*Fields.TimeScale);
		}
		if (Fields.bLoop.IsSet())
		{
			SubSection->Parameters.bCanLoop = *Fields.bLoop;
		}
		if (Fields.HierarchicalBias.IsSet())
		{
			SubSection->Parameters.HierarchicalBias = *Fields.HierarchicalBias;
		}
		Section = SubSection;
	}
	else if (UMovieSceneSkeletalAnimationTrack* AnimationTrack = Cast<UMovieSceneSkeletalAnimationTrack>(Track))
	{
		UMovieSceneSkeletalAnimationSection* AnimationSection = Cast<UMovieSceneSkeletalAnimationSection>(
			AnimationTrack->AddNewAnimationOnRow(Start, Fields.Animation, INDEX_NONE));
		if (AnimationSection == nullptr)
		{
			return nullptr;
		}
		if (Fields.PlayRate.IsSet())
		{
			AnimationSection->Params.PlayRate = FMovieSceneTimeWarpVariant(*Fields.PlayRate);
		}
		Section = AnimationSection;
	}
	else
	{
		Section = Track->CreateNewSection();
		if (Section == nullptr)
		{
			return nullptr;
		}
		Track->AddSection(*Section);
	}
	Section->SetRange(Range);

	if (UMovieSceneAudioSection* Audio = Cast<UMovieSceneAudioSection>(Section))
	{
		if (Fields.Volume.IsSet())
		{
			if (FMovieSceneFloatChannel* Channel =
				Audio->GetChannelProxy().GetChannelByName<FMovieSceneFloatChannel>(FName(TEXT("Volume"))).Get())
			{
				Channel->SetDefault(*Fields.Volume);
			}
		}
		if (Fields.FadeIn.IsSet())
		{
			Audio->Easing.bManualEaseIn = true;
			Audio->Easing.ManualEaseInDuration = Fields.FadeIn->Value;
		}
		if (Fields.FadeOut.IsSet())
		{
			Audio->Easing.bManualEaseOut = true;
			Audio->Easing.ManualEaseOutDuration = Fields.FadeOut->Value;
		}
		if (Fields.Attenuation != nullptr)
		{
			Audio->SetOverrideAttenuation(true);
			Audio->SetAttenuationSettings(Fields.Attenuation);
		}
	}
	return Section;
}

bool FCortexSequencerTrackOps::SetMaterialKeys(
	const TSharedPtr<FJsonObject>& Params,
	const FCortexSequencerResolvedAsset& Asset,
	const FGuid& BindingId,
	const UMovieSceneTrack* Track,
	UMovieSceneSection* Section,
	const TArray<TSharedPtr<FJsonValue>>& Keys,
	const FString& TimeUnit,
	TFunctionRef<void()> BeginWrite,
	int32& OutChannels,
	FCortexCommandResult& OutError)
{
	UMovieSceneComponentMaterialParameterSection* Material = Cast<UMovieSceneComponentMaterialParameterSection>(Section);
	const UMovieSceneComponentMaterialTrack* MaterialTrack = Cast<UMovieSceneComponentMaterialTrack>(Track);
	if (Material == nullptr || MaterialTrack == nullptr)
	{
		OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidOperation, TEXT("Not a component material section"));
		return false;
	}
	FString Parameter;
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("parameter"), true, Parameter, OutError))
	{
		return false;
	}
	if (Parameter.IsEmpty())
	{
		OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidField, TEXT("parameter cannot be empty"));
		return false;
	}

	const bool bColor = Keys[0].IsValid() && Keys[0]->AsObject().IsValid()
		&& Keys[0]->AsObject()->TryGetField(TEXT("value")).IsValid()
		&& Keys[0]->AsObject()->TryGetField(TEXT("value"))->Type == EJson::Array;
	const int32 Components = bColor ? 4 : 1;

	TArray<FFrameNumber> Times;
	TArray<FMovieSceneFloatValue> Values[4];
	TSet<int32> Seen;
	for (const TSharedPtr<FJsonValue>& KeyValue : Keys)
	{
		const TSharedPtr<FJsonObject> Key = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
		FFrameNumber Time;
		ERichCurveInterpMode Interp = RCIM_Linear;
		if (!Key.IsValid())
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("Each key must be an object"));
			return false;
		}
		if (!FCortexSequencerTime::TryReadFrame(
				Key, TEXT("time"), true, TimeUnit,
				Asset.MovieScene->GetDisplayRate(), Asset.MovieScene->GetTickResolution(), Time, OutError)
			|| !FCortexSequencerMutation::TryReadInterp(Key, Interp, OutError))
		{
			return false;
		}
		if (Seen.Contains(Time.Value))
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("keys must not contain duplicate times"));
			return false;
		}
		Seen.Add(Time.Value);
		Times.Add(Time);

		const TSharedPtr<FJsonValue> Value = Key->TryGetField(TEXT("value"));
		const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
		if (bColor && !(Value.IsValid() && Value->TryGetArray(Array) && Array->Num() == 4))
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidValue, TEXT("All values must be [r,g,b,a] when the first one is"));
			return false;
		}
		for (int32 Component = 0; Component < Components; ++Component)
		{
			const TSharedPtr<FJsonValue> Number = bColor ? (*Array)[Component] : Value;
			if (!Number.IsValid() || Number->Type != EJson::Number || !FMath::IsFinite(Number->AsNumber()))
			{
				OutError = SequencerTrackOpsError(
					CortexErrorCodes::InvalidValue, TEXT("value must be a finite number or [r,g,b,a]"));
				return false;
			}
			FMovieSceneFloatValue Float(static_cast<float>(Number->AsNumber()));
			Float.InterpMode = Interp;
			Values[Component].Add(Float);
		}
	}

	const FName ParameterName(*Parameter);
	const UMaterialInterface* BoundMaterial = SequencerMaterialAt(
		FCortexSequencerMutation::ResolveBoundObject(Asset.Sequence, BindingId),
		MaterialTrack->GetMaterialInfo());
	if (BoundMaterial != nullptr)
	{
		float Scalar = 0.0f;
		FLinearColor Color;
		const bool bExists = bColor
			? BoundMaterial->GetVectorParameterValue(ParameterName, Color)
			: BoundMaterial->GetScalarParameterValue(ParameterName, Scalar);
		if (!bExists)
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::PropertyNotFound,
				FString::Printf(
					TEXT("Material %s has no %s parameter '%s'"),
					*BoundMaterial->GetName(), bColor ? TEXT("vector") : TEXT("scalar"), *Parameter));
			return false;
		}
	}

	BeginWrite();
	// The engine key helpers grow the section to the key time; only the channel data is ours to set.
	const TRange<FFrameNumber> Range = Material->GetRange();
	const FMaterialParameterInfo Info(ParameterName);
	Material->RemoveScalarParameter(Info);
	Material->RemoveColorParameter(Info);
	auto Replace = [&Times](FMovieSceneFloatChannel& Channel, const TArray<FMovieSceneFloatValue>& ChannelValues)
	{
		Channel.GetData().Reset();
		Channel.AddKeys(Times, ChannelValues);
	};
	if (bColor)
	{
		Material->AddColorParameterKey(Info, Times[0], FLinearColor::White, FString(), FString());
		for (FColorMaterialParameterInfoAndCurves& Curves : Material->ColorParameterInfosAndCurves)
		{
			if (Curves.ParameterInfo == Info)
			{
				Replace(Curves.RedCurve, Values[0]);
				Replace(Curves.GreenCurve, Values[1]);
				Replace(Curves.BlueCurve, Values[2]);
				Replace(Curves.AlphaCurve, Values[3]);
			}
		}
	}
	else
	{
		Material->AddScalarParameterKey(Info, Times[0], 0.0f, FString(), FString());
		for (FScalarMaterialParameterInfoAndCurve& Curve : Material->ScalarParameterInfosAndCurves)
		{
			if (Curve.ParameterInfo == Info)
			{
				Replace(Curve.ParameterCurve, Values[0]);
			}
		}
	}
	Material->SetRange(Range);
	OutChannels = Components;
	return true;
}

bool FCortexSequencerTrackOps::SetParticleKeys(
	const FCortexSequencerResolvedAsset& Asset,
	UMovieSceneSection* Section,
	const TArray<TSharedPtr<FJsonValue>>& Keys,
	const FString& TimeUnit,
	TFunctionRef<void()> BeginWrite,
	FCortexCommandResult& OutError)
{
	UMovieSceneParticleSection* Particle = Cast<UMovieSceneParticleSection>(Section);
	if (Particle == nullptr)
	{
		OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidOperation, TEXT("Not a particle section"));
		return false;
	}

	TArray<FFrameNumber> Times;
	TArray<uint8> Values;
	TSet<int32> Seen;
	for (const TSharedPtr<FJsonValue>& KeyValue : Keys)
	{
		const TSharedPtr<FJsonObject> Key = KeyValue.IsValid() ? KeyValue->AsObject() : nullptr;
		FFrameNumber Time;
		FString Action;
		if (!Key.IsValid())
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("Each key must be an object"));
			return false;
		}
		if (!FCortexSequencerTime::TryReadFrame(
				Key, TEXT("time"), true, TimeUnit,
				Asset.MovieScene->GetDisplayRate(), Asset.MovieScene->GetTickResolution(), Time, OutError)
			|| !FCortexSequencerJson::TryReadString(Key, TEXT("value"), true, Action, OutError))
		{
			return false;
		}
		uint8 Value = 0;
		while (Value <= static_cast<uint8>(EParticleKey::Trigger) && Action != ParticleKeyToString(Value))
		{
			++Value;
		}
		if (Value > static_cast<uint8>(EParticleKey::Trigger))
		{
			OutError = SequencerTrackOpsError(
				CortexErrorCodes::InvalidValue, TEXT("value must be activate, deactivate or trigger"));
			return false;
		}
		if (Seen.Contains(Time.Value))
		{
			OutError = SequencerTrackOpsError(CortexErrorCodes::InvalidValue, TEXT("keys must not contain duplicate times"));
			return false;
		}
		Seen.Add(Time.Value);
		Times.Add(Time);
		Values.Add(Value);
	}

	BeginWrite();
	Particle->ParticleKeys.GetData().Reset();
	Particle->ParticleKeys.AddKeys(Times, Values);
	return true;
}

bool FCortexSequencerTrackOps::SequenceReaches(const UMovieSceneSequence* From, const UMovieSceneSequence* Target)
{
	TSet<const UMovieSceneSequence*> Visited;
	return SequencerReachesVisited(From, Target, Visited);
}

const TCHAR* FCortexSequencerTrackOps::ParticleKeyToString(uint8 Value)
{
	switch (static_cast<EParticleKey>(Value))
	{
	case EParticleKey::Activate:
		return TEXT("activate");
	case EParticleKey::Deactivate:
		return TEXT("deactivate");
	case EParticleKey::Trigger:
		return TEXT("trigger");
	default:
		return TEXT("unknown");
	}
}
