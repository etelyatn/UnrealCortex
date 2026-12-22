#include "Operations/CortexSequencerTypes.h"

#include "Bindings/MovieSceneCustomBinding.h"
#include "Bindings/MovieSceneSpawnableBinding.h"
#include "CortexCommandRouter.h"
#include "LevelSequence.h"
#include "MovieScene.h"
#include "MovieSceneBinding.h"
#include "MovieSceneBindingReferences.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSpawnable.h"
#include "Tracks/MovieScene3DTransformTrack.h"
#include "Tracks/MovieSceneAudioTrack.h"
#include "Tracks/MovieSceneBoolTrack.h"
#include "Tracks/MovieSceneCameraCutTrack.h"
#include "Tracks/MovieSceneEventTrack.h"
#include "Tracks/MovieSceneFloatTrack.h"
#include "Tracks/MovieSceneSpawnTrack.h"
#include "Tracks/MovieSceneCinematicShotTrack.h"
#include "Tracks/MovieSceneMaterialTrack.h"
#include "Tracks/MovieSceneParticleTrack.h"
#include "Tracks/MovieSceneSkeletalAnimationTrack.h"
#include "Tracks/MovieSceneSubTrack.h"
#include "MovieSceneTrack.h"
#include "MovieSceneSequence.h"
#include "MovieSceneSection.h"
#include "UniversalObjectLocator.h"

namespace
{
FCortexCommandResult SequencerTypesInvalidField(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
}

FCortexCommandResult SequencerTypesInvalidValue(const FString& Message)
{
	return FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue, Message);
}

int64 GreatestCommonDivisor(int64 A, int64 B)
{
	A = FMath::Abs(A);
	B = FMath::Abs(B);
	while (B != 0)
	{
		const int64 Remainder = A % B;
		A = B;
		B = Remainder;
	}
	return A == 0 ? 1 : A;
}

bool IsFiniteIntegralNumber(double Value)
{
	return FMath::IsFinite(Value) && Value == FMath::TruncToDouble(Value);
}
} // namespace

bool FCortexSequencerRate::TryRead(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	FFrameRate& OutRate,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		if (bRequired)
		{
			OutError = SequencerTypesInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		return true;
	}

	TSharedPtr<FJsonObject> RateObject;
	if (!FCortexSequencerJson::TryReadObject(Params, FieldName, true, RateObject, OutError))
	{
		return false;
	}

	int32 Numerator = 0;
	int32 Denominator = 0;
	if (!FCortexSequencerJson::TryReadInt32(RateObject, TEXT("numerator"), true, 0, Numerator, OutError)
		|| !FCortexSequencerJson::TryReadInt32(RateObject, TEXT("denominator"), true, 0, Denominator, OutError))
	{
		return false;
	}

	if (Numerator < 1 || Numerator > 1000000 || Denominator < 1 || Denominator > 1000000)
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(
			TEXT("%s numerator and denominator must each be between 1 and 1000000"), FieldName));
		return false;
	}

	OutRate = FFrameRate(Numerator, Denominator);
	return true;
}

TSharedPtr<FJsonObject> FCortexSequencerRate::ToJson(const FFrameRate& Rate)
{
	TSharedPtr<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetNumberField(TEXT("numerator"), Rate.Numerator);
	Json->SetNumberField(TEXT("denominator"), Rate.Denominator);
	return Json;
}

bool FCortexSequencerTime::TryReadTimeUnit(
	const TSharedPtr<FJsonObject>& Params,
	FString& OutUnit,
	FCortexCommandResult& OutError)
{
	if (!FCortexSequencerJson::TryReadString(Params, TEXT("time_unit"), true, OutUnit, OutError))
	{
		return false;
	}

	if (OutUnit != TEXT("tick") && OutUnit != TEXT("display"))
	{
		OutError = SequencerTypesInvalidValue(TEXT("time_unit must be 'tick' or 'display'"));
		return false;
	}
	return true;
}

bool FCortexSequencerTime::TryReadFrame(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	const FString& TimeUnit,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate,
	FFrameNumber& OutTick,
	FCortexCommandResult& OutError)
{
	int32 FrameValue = 0;
	if (!FCortexSequencerJson::TryReadInt32(Params, FieldName, bRequired, 0, FrameValue, OutError))
	{
		return false;
	}
	if (!bRequired && !Params->HasField(FieldName))
	{
		return true;
	}

	if (TimeUnit == TEXT("tick"))
	{
		OutTick = FFrameNumber(FrameValue);
		return true;
	}

	if (!DisplayToTick(FrameValue, DisplayRate, TickRate, OutTick))
	{
		OutError = FCortexCommandRouter::Error(
			CortexSequencerErrorCodes::TimeNotRepresentable,
			FString::Printf(
			TEXT("%s display frame %d is not an exact tick frame at display rate %d/%d and tick resolution %d/%d"),
			FieldName,
			FrameValue,
			DisplayRate.Numerator,
			DisplayRate.Denominator,
			TickRate.Numerator,
			TickRate.Denominator));
		return false;
	}
	return true;
}

bool FCortexSequencerTime::DisplayToTick(
	int32 DisplayFrame,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate,
	FFrameNumber& OutTick)
{
	// tick = display * display_den * tick_num / (display_num * tick_den)
	int64 Numerator = static_cast<int64>(DisplayRate.Denominator) * static_cast<int64>(TickRate.Numerator);
	int64 Denominator = static_cast<int64>(DisplayRate.Numerator) * static_cast<int64>(TickRate.Denominator);
	const int64 Divisor = GreatestCommonDivisor(Numerator, Denominator);
	Numerator /= Divisor;
	Denominator /= Divisor;

	if (Denominator <= 0 || Numerator <= 0)
	{
		return false;
	}

	const int64 Display = static_cast<int64>(DisplayFrame);
	if (Display < 0)
	{
		// Division truncates toward zero; use positive arithmetic and restore the sign.
		if (Display == TNumericLimits<int64>::Min())
		{
			return false;
		}
		const int64 AbsDisplay = -Display;
		if (AbsDisplay > TNumericLimits<int64>::Max() / Numerator)
		{
			return false;
		}
		const int64 Product = AbsDisplay * Numerator;
		if (Product % Denominator != 0)
		{
			return false;
		}
		const int64 Candidate = -(Product / Denominator);
		if (Candidate < TNumericLimits<int32>::Min() || Candidate > TNumericLimits<int32>::Max())
		{
			return false;
		}
		OutTick = FFrameNumber(static_cast<int32>(Candidate));
		return true;
	}

	if (Display > TNumericLimits<int64>::Max() / Numerator)
	{
		return false;
	}
	const int64 Product = Display * Numerator;
	if (Product % Denominator != 0)
	{
		return false;
	}
	const int64 Candidate = Product / Denominator;
	if (Candidate < TNumericLimits<int32>::Min() || Candidate > TNumericLimits<int32>::Max())
	{
		return false;
	}
	OutTick = FFrameNumber(static_cast<int32>(Candidate));
	return true;
}

double FCortexSequencerTime::TickToDisplay(
	FFrameNumber Tick,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate,
	bool& bOutExact)
{
	// display = tick * display_num * tick_den / (display_den * tick_num)
	int64 Numerator = static_cast<int64>(DisplayRate.Numerator) * static_cast<int64>(TickRate.Denominator);
	int64 Denominator = static_cast<int64>(DisplayRate.Denominator) * static_cast<int64>(TickRate.Numerator);
	const int64 Divisor = GreatestCommonDivisor(Numerator, Denominator);
	Numerator /= Divisor;
	Denominator /= Divisor;

	const int64 TickValue = static_cast<int64>(Tick.Value);
	if (Denominator <= 0 || Numerator <= 0)
	{
		bOutExact = false;
		return 0.0;
	}

	const int64 AbsTick = FMath::Abs(TickValue);
	if (AbsTick > TNumericLimits<int64>::Max() / Numerator)
	{
		bOutExact = false;
		return static_cast<double>(TickValue) * static_cast<double>(Numerator) / static_cast<double>(Denominator);
	}

	const int64 Product = AbsTick * Numerator;
	const int64 Whole = Product / Denominator;
	const bool bExact = Product % Denominator == 0;
	bOutExact = bExact;
	const double Magnitude = static_cast<double>(Whole)
		+ static_cast<double>(Product % Denominator) / static_cast<double>(Denominator);
	return TickValue < 0 ? -Magnitude : Magnitude;
}

void FCortexSequencerTime::WriteFrame(
	const TSharedPtr<FJsonObject>& Object,
	const FString& Prefix,
	const TOptional<FFrameNumber>& Tick,
	const FFrameRate& DisplayRate,
	const FFrameRate& TickRate)
{
	if (!Object.IsValid())
	{
		return;
	}

	if (!Tick.IsSet())
	{
		Object->SetField(Prefix + TEXT("_tick"), MakeShared<FJsonValueNull>());
		Object->SetField(Prefix + TEXT("_display"), MakeShared<FJsonValueNull>());
		Object->SetBoolField(Prefix + TEXT("_exact"), false);
		Object->SetBoolField(Prefix + TEXT("_bounded"), false);
		return;
	}

	bool bExact = false;
	const double Display = TickToDisplay(Tick.GetValue(), DisplayRate, TickRate, bExact);
	Object->SetNumberField(Prefix + TEXT("_tick"), Tick.GetValue().Value);
	Object->SetNumberField(Prefix + TEXT("_display"), Display);
	Object->SetBoolField(Prefix + TEXT("_exact"), bExact);
	Object->SetBoolField(Prefix + TEXT("_bounded"), true);
}

bool FCortexSequencerJson::TryReadString(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	FString& OutValue,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		if (bRequired)
		{
			OutError = SequencerTypesInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::String || !Value->TryGetString(OutValue))
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be a string"), FieldName));
		return false;
	}
	return true;
}

bool FCortexSequencerJson::TryReadBool(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bDefault,
	bool& OutValue,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		OutValue = bDefault;
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::Boolean)
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be a boolean"), FieldName));
		return false;
	}

	OutValue = Value->AsBool();
	return true;
}

bool FCortexSequencerJson::TryReadInt32(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	int32 DefaultValue,
	int32& OutValue,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		if (bRequired)
		{
			OutError = SequencerTypesInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		OutValue = DefaultValue;
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::Number)
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be an integer"), FieldName));
		return false;
	}

	const double Raw = Value->AsNumber();
	if (!IsFiniteIntegralNumber(Raw)
		|| Raw < TNumericLimits<int32>::Min()
		|| Raw > TNumericLimits<int32>::Max())
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be an integer in int32 range"), FieldName));
		return false;
	}

	OutValue = static_cast<int32>(Raw);
	return true;
}

bool FCortexSequencerJson::TryReadNumber(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	double& OutValue,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		if (bRequired)
		{
			OutError = SequencerTypesInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::Number || !FMath::IsFinite(Value->AsNumber()))
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be a finite number"), FieldName));
		return false;
	}

	OutValue = Value->AsNumber();
	return true;
}

bool FCortexSequencerJson::TryReadObject(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	TSharedPtr<FJsonObject>& OutObject,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		if (bRequired)
		{
			OutError = SequencerTypesInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::Object)
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be an object"), FieldName));
		return false;
	}

	OutObject = Value->AsObject();
	return OutObject.IsValid();
}

bool FCortexSequencerJson::TryReadArray(
	const TSharedPtr<FJsonObject>& Params,
	const TCHAR* FieldName,
	bool bRequired,
	const TArray<TSharedPtr<FJsonValue>>*& OutArray,
	FCortexCommandResult& OutError)
{
	if (!Params.IsValid() || !Params->HasField(FieldName))
	{
		if (bRequired)
		{
			OutError = SequencerTypesInvalidField(FString::Printf(TEXT("Missing required param: %s"), FieldName));
			return false;
		}
		return true;
	}

	const TSharedPtr<FJsonValue> Value = Params->TryGetField(FieldName);
	if (!Value.IsValid() || Value->Type != EJson::Array)
	{
		OutError = SequencerTypesInvalidValue(FString::Printf(TEXT("Param %s must be an array"), FieldName));
		return false;
	}

	OutArray = &Value->AsArray();
	return true;
}

FString FCortexSequencerBinding::GetName(UMovieScene* MovieScene, const FGuid& BindingId)
{
	if (MovieScene == nullptr)
	{
		return FString();
	}

	if (const FMovieScenePossessable* Possessable = MovieScene->FindPossessable(BindingId))
	{
		return Possessable->GetName();
	}
	if (const FMovieSceneSpawnable* Spawnable = MovieScene->FindSpawnable(BindingId))
	{
		return Spawnable->GetName();
	}
	if (UMovieSceneSequence* Sequence = MovieScene->GetTypedOuter<UMovieSceneSequence>())
	{
		if (const FMovieSceneBindingReferences* References = Sequence->GetBindingReferences())
		{
			if (const FMovieSceneBindingReference* Reference = References->GetReference(BindingId, 0))
			{
				if (Reference->CustomBinding)
				{
					const FString DesiredName = Reference->CustomBinding->GetDesiredBindingName();
					if (!DesiredName.IsEmpty())
					{
						return DesiredName;
					}
				}
			}
		}
	}
	return BindingId.ToString(EGuidFormats::DigitsWithHyphens);
}

UClass* FCortexSequencerBinding::ResolveClass(UMovieScene* MovieScene, const FGuid& BindingId)
{
	if (MovieScene == nullptr)
	{
		return nullptr;
	}

	if (FMovieScenePossessable* Possessable = MovieScene->FindPossessable(BindingId))
	{
		if (UClass* PossessedClass = const_cast<UClass*>(Possessable->GetPossessedObjectClass()))
		{
			return PossessedClass;
		}
		return const_cast<UClass*>(Possessable->GetLoadedPossessedObjectClass());
	}

	if (FMovieSceneSpawnable* Spawnable = MovieScene->FindSpawnable(BindingId))
	{
		if (UObject* Template = Spawnable->GetObjectTemplate())
		{
			return Template->GetClass();
		}
	}

	if (UMovieSceneSequence* Sequence = MovieScene->GetTypedOuter<UMovieSceneSequence>())
	{
		if (const FMovieSceneBindingReferences* References = Sequence->GetBindingReferences())
		{
			if (const FMovieSceneBindingReference* Reference = References->GetReference(BindingId, 0))
			{
				if (Reference->CustomBinding)
				{
					return Reference->CustomBinding->GetBoundObjectClass();
				}
			}
		}
	}
	return nullptr;
}

FString FCortexSequencerBinding::GetObjectPath(UMovieScene* MovieScene, const FGuid& BindingId)
{
	if (MovieScene == nullptr)
	{
		return FString();
	}

	if (UMovieSceneSequence* Sequence = MovieScene->GetTypedOuter<UMovieSceneSequence>())
	{
		if (const FMovieSceneBindingReferences* References = Sequence->GetBindingReferences())
		{
			if (const FMovieSceneBindingReference* Reference = References->GetReference(BindingId, 0))
			{
				TStringBuilder<256> Builder;
				Reference->Locator.ToString(Builder);
				return Builder.ToString();
			}
		}
	}
	return FString();
}

bool FCortexSequencerBinding::IsSpawnable(UMovieScene* MovieScene, const FGuid& BindingId)
{
	if (MovieScene == nullptr)
	{
		return false;
	}

	if (MovieScene->FindSpawnable(BindingId) != nullptr)
	{
		return true;
	}

	if (UMovieSceneSequence* Sequence = MovieScene->GetTypedOuter<UMovieSceneSequence>())
	{
		if (const FMovieSceneBindingReferences* References = Sequence->GetBindingReferences())
		{
			if (const FMovieSceneBindingReference* Reference = References->GetReference(BindingId, 0))
			{
				return Reference->CustomBinding != nullptr
					&& Reference->CustomBinding->IsA<UMovieSceneSpawnableBindingBase>();
			}
		}
	}
	return false;
}

bool FCortexSequencerBinding::TryResolve(
	UMovieScene* MovieScene,
	const FString& Selector,
	FGuid& OutBindingId,
	FCortexCommandResult& OutError)
{
	if (MovieScene == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			TEXT("Cannot resolve a binding without a movie scene"));
		return false;
	}

	FGuid Parsed;
	if (FGuid::ParseExact(Selector, EGuidFormats::DigitsWithHyphens, Parsed)
		|| FGuid::ParseExact(Selector, EGuidFormats::Digits, Parsed))
	{
		if (MovieScene->FindBinding(Parsed) != nullptr)
		{
			OutBindingId = Parsed;
			return true;
		}
		OutError = FCortexCommandRouter::Error(
			CortexSequencerErrorCodes::BindingNotFound,
			FString::Printf(TEXT("Binding not found: %s"), *Selector));
		return false;
	}

	TArray<FGuid> Matches;
	const UMovieScene* ConstMovieScene = MovieScene;
	for (const FMovieSceneBinding& Binding : ConstMovieScene->GetBindings())
	{
		if (GetName(MovieScene, Binding.GetObjectGuid()) == Selector)
		{
			Matches.Add(Binding.GetObjectGuid());
		}
	}

	if (Matches.Num() == 1)
	{
		OutBindingId = Matches[0];
		return true;
	}
	if (Matches.Num() > 1)
	{
		OutError = FCortexCommandRouter::Error(
			CortexSequencerErrorCodes::BindingAmbiguous,
			FString::Printf(TEXT("Binding name '%s' matches %d bindings; use the binding GUID"), *Selector, Matches.Num()));
		return false;
	}

	OutError = FCortexCommandRouter::Error(
		CortexSequencerErrorCodes::BindingNotFound,
		FString::Printf(TEXT("Binding not found: %s"), *Selector));
	return false;
}

ECortexSequencerTrackType FCortexSequencerTrack::FromTrack(const UMovieSceneTrack* Track)
{
	if (Track == nullptr)
	{
		return ECortexSequencerTrackType::Other;
	}
	if (Track->IsA<UMovieScene3DTransformTrack>())
	{
		return ECortexSequencerTrackType::Transform;
	}
	if (Track->IsA<UMovieSceneEventTrack>())
	{
		return ECortexSequencerTrackType::Event;
	}
	if (Track->IsA<UMovieSceneFloatTrack>())
	{
		return ECortexSequencerTrackType::Float;
	}
	if (Track->IsA<UMovieSceneBoolTrack>())
	{
		return ECortexSequencerTrackType::Bool;
	}
	if (Track->IsA<UMovieSceneAudioTrack>())
	{
		return ECortexSequencerTrackType::Audio;
	}
	if (Track->IsA<UMovieSceneSpawnTrack>())
	{
		return ECortexSequencerTrackType::Spawn;
	}
	if (Track->IsA<UMovieSceneCameraCutTrack>())
	{
		return ECortexSequencerTrackType::CameraCut;
	}
	// The shot track derives from the sub track, so it is tested first.
	if (Track->IsA<UMovieSceneCinematicShotTrack>())
	{
		return ECortexSequencerTrackType::Shot;
	}
	if (Track->GetClass() == UMovieSceneSubTrack::StaticClass())
	{
		return ECortexSequencerTrackType::SubSequence;
	}
	if (Track->IsA<UMovieSceneComponentMaterialTrack>())
	{
		return ECortexSequencerTrackType::Material;
	}
	if (Track->IsA<UMovieSceneParticleTrack>())
	{
		return ECortexSequencerTrackType::Particle;
	}
	if (Track->IsA<UMovieSceneSkeletalAnimationTrack>())
	{
		return ECortexSequencerTrackType::Animation;
	}
	return ECortexSequencerTrackType::Other;
}

const TCHAR* FCortexSequencerTrack::ToString(ECortexSequencerTrackType Type)
{
	switch (Type)
	{
	case ECortexSequencerTrackType::Transform:
		return TEXT("transform");
	case ECortexSequencerTrackType::Float:
		return TEXT("float");
	case ECortexSequencerTrackType::Bool:
		return TEXT("bool");
	case ECortexSequencerTrackType::Event:
		return TEXT("event");
	case ECortexSequencerTrackType::Audio:
		return TEXT("audio");
	case ECortexSequencerTrackType::Spawn:
		return TEXT("spawn");
	case ECortexSequencerTrackType::CameraCut:
		return TEXT("camera_cut");
	case ECortexSequencerTrackType::SubSequence:
		return TEXT("subsequence");
	case ECortexSequencerTrackType::Shot:
		return TEXT("shot");
	case ECortexSequencerTrackType::Material:
		return TEXT("material");
	case ECortexSequencerTrackType::Particle:
		return TEXT("particle");
	case ECortexSequencerTrackType::Animation:
		return TEXT("animation");
	default:
		return TEXT("other");
	}
}

bool FCortexSequencerTrack::IsBindingType(ECortexSequencerTrackType Type)
{
	return Type == ECortexSequencerTrackType::Transform
		|| Type == ECortexSequencerTrackType::Float
		|| Type == ECortexSequencerTrackType::Bool
		|| Type == ECortexSequencerTrackType::Event
		|| Type == ECortexSequencerTrackType::Material
		|| Type == ECortexSequencerTrackType::Particle
		|| Type == ECortexSequencerTrackType::Animation;
}

bool FCortexSequencerTrack::IsMasterType(ECortexSequencerTrackType Type)
{
	return Type == ECortexSequencerTrackType::Audio
		|| Type == ECortexSequencerTrackType::CameraCut
		|| Type == ECortexSequencerTrackType::SubSequence
		|| Type == ECortexSequencerTrackType::Shot;
}

bool FCortexSequencerTrack::TryParse(
	const FString& Value,
	ECortexSequencerTrackType& OutType,
	FCortexCommandResult& OutError)
{
	if (Value == TEXT("transform"))
	{
		OutType = ECortexSequencerTrackType::Transform;
		return true;
	}
	if (Value == TEXT("float"))
	{
		OutType = ECortexSequencerTrackType::Float;
		return true;
	}
	if (Value == TEXT("bool"))
	{
		OutType = ECortexSequencerTrackType::Bool;
		return true;
	}
	if (Value == TEXT("event"))
	{
		OutType = ECortexSequencerTrackType::Event;
		return true;
	}
	if (Value == TEXT("audio"))
	{
		OutType = ECortexSequencerTrackType::Audio;
		return true;
	}
	if (Value == TEXT("camera_cut"))
	{
		OutType = ECortexSequencerTrackType::CameraCut;
		return true;
	}
	for (const ECortexSequencerTrackType Type : {
		ECortexSequencerTrackType::SubSequence,
		ECortexSequencerTrackType::Shot,
		ECortexSequencerTrackType::Material,
		ECortexSequencerTrackType::Particle,
		ECortexSequencerTrackType::Animation})
	{
		if (Value == ToString(Type))
		{
			OutType = Type;
			return true;
		}
	}

	OutError = SequencerTypesInvalidField(TEXT(
		"track_type must be transform, float, bool, event, audio, camera_cut, subsequence, shot, material, particle or animation"));
	return false;
}

UMovieSceneTrack* FCortexSequencerTrack::GetMasterTrack(UMovieScene* MovieScene, int32 Index)
{
	if (MovieScene == nullptr || Index < 0)
	{
		return nullptr;
	}

	UMovieSceneTrack* CameraCutTrack = MovieScene->GetCameraCutTrack();
	if (CameraCutTrack != nullptr)
	{
		if (Index == 0)
		{
			return CameraCutTrack;
		}
		--Index;
	}

	const TArray<UMovieSceneTrack*>& Tracks = MovieScene->GetTracks();
	return Tracks.IsValidIndex(Index) ? Tracks[Index] : nullptr;
}

int32 FCortexSequencerTrack::GetMasterTrackCount(UMovieScene* MovieScene)
{
	if (MovieScene == nullptr)
	{
		return 0;
	}
	return MovieScene->GetTracks().Num() + (MovieScene->GetCameraCutTrack() != nullptr ? 1 : 0);
}

int32 FCortexSequencerTrack::GetMasterTrackIndex(UMovieScene* MovieScene, const UMovieSceneTrack* Track)
{
	if (MovieScene == nullptr || Track == nullptr)
	{
		return INDEX_NONE;
	}

	const int32 Offset = MovieScene->GetCameraCutTrack() != nullptr ? 1 : 0;
	if (Track == MovieScene->GetCameraCutTrack())
	{
		return 0;
	}

	const int32 FoundIndex = MovieScene->GetTracks().IndexOfByKey(Track);
	return FoundIndex == INDEX_NONE ? INDEX_NONE : FoundIndex + Offset;
}

UMovieSceneSection* FCortexSequencerSection::GetTrackSection(UMovieSceneTrack* Track, int32 SectionIndex)
{
	if (Track == nullptr || SectionIndex < 0)
	{
		return nullptr;
	}
	const TArray<UMovieSceneSection*>& Sections = Track->GetAllSections();
	return Sections.IsValidIndex(SectionIndex) ? Sections[SectionIndex] : nullptr;
}

TOptional<FFrameNumber> FCortexSequencerSection::GetStartTick(const UMovieSceneSection* Section)
{
	if (Section == nullptr || !Section->HasStartFrame())
	{
		return TOptional<FFrameNumber>();
	}
	return TOptional<FFrameNumber>(UE::MovieScene::DiscreteInclusiveLower(Section->GetRange()));
}

TOptional<FFrameNumber> FCortexSequencerSection::GetEndTick(const UMovieSceneSection* Section)
{
	if (Section == nullptr || !Section->HasEndFrame())
	{
		return TOptional<FFrameNumber>();
	}
	return TOptional<FFrameNumber>(UE::MovieScene::DiscreteExclusiveUpper(Section->GetRange()));
}
