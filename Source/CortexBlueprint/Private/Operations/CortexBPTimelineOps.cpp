#include "Operations/CortexBPTimelineOps.h"
#include "Operations/CortexBPAssetOps.h"
#include "Operations/CortexBPCommandParams.h"
#include "CortexBlueprintModule.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexRichCurveJson.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveLinearColor.h"
#include "Curves/CurveVector.h"
#include "Curves/RealCurve.h"
#include "Curves/RichCurve.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Engine/Blueprint.h"
#include "Engine/TimelineTemplate.h"
#include "K2Node_Timeline.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "ScopedTransaction.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/PackageName.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace CortexBPTimelineOpsPrivate
{
	struct FFloatTrackSpec
	{
		FString Name;
		FCortexRichCurveData Curve;
	};

	struct FVectorTrackSpec
	{
		FString Name;
		TArray<TPair<float, FVector>> Keys;
	};

	bool IsBlueprintCompiled(UBlueprint* Blueprint)
	{
		return Blueprint != nullptr
			&& (Blueprint->Status == BS_UpToDate || Blueprint->Status == BS_UpToDateWithWarnings);
	}

	TSharedPtr<FJsonObject> BuildBlueprintCompileDetails(UBlueprint* Blueprint)
	{
		TArray<TSharedPtr<FJsonValue>> ErrorsArray;
		TArray<TSharedPtr<FJsonValue>> WarningsArray;

		if (Blueprint == nullptr)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("errors"), ErrorsArray);
			Details->SetArrayField(TEXT("warnings"), WarningsArray);
			return Details;
		}

		TArray<UEdGraph*> AllGraphs;
		Blueprint->GetAllGraphs(AllGraphs);
		for (UEdGraph* Graph : AllGraphs)
		{
			if (Graph == nullptr)
			{
				continue;
			}

			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node == nullptr || !Node->bHasCompilerMessage)
				{
					continue;
				}

				TSharedPtr<FJsonObject> MsgObj = MakeShared<FJsonObject>();
				MsgObj->SetStringField(TEXT("node"), Node->GetName());
				MsgObj->SetStringField(TEXT("message"), Node->ErrorMsg);
				if (Node->ErrorType <= EMessageSeverity::Error)
				{
					ErrorsArray.Add(MakeShared<FJsonValueObject>(MsgObj));
				}
				else
				{
					WarningsArray.Add(MakeShared<FJsonValueObject>(MsgObj));
				}
			}
		}

		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("errors"), ErrorsArray);
		Details->SetArrayField(TEXT("warnings"), WarningsArray);
		return Details;
	}

	bool ParseVectorKey(
		const TSharedPtr<FJsonObject>& KeyObj,
		const FString& TimelineName,
		const FString& TrackName,
		FString& OutError,
		float& OutTime,
		FVector& OutValue)
	{
		double Time = 0.0;
		if (!KeyObj->TryGetNumberField(TEXT("time"), Time))
		{
			OutError = FString::Printf(TEXT("Vector track '%s' key in timeline '%s' is missing 'time'"),
				*TrackName, *TimelineName);
			return false;
		}

		double X = 0.0;
		double Y = 0.0;
		double Z = 0.0;
		if (!KeyObj->TryGetNumberField(TEXT("x"), X)
			|| !KeyObj->TryGetNumberField(TEXT("y"), Y)
			|| !KeyObj->TryGetNumberField(TEXT("z"), Z))
		{
			OutError = FString::Printf(TEXT("Vector track '%s' key in timeline '%s' requires x, y, z"),
				*TrackName, *TimelineName);
			return false;
		}

		OutTime = static_cast<float>(Time);
		OutValue = FVector(static_cast<float>(X), static_cast<float>(Y), static_cast<float>(Z));
		return true;
	}

	FCortexRichCurveData CurveToData(const FRichCurve& Curve)
	{
		FCortexRichCurveData Data;
		if (Curve.GetDefaultValue() != MAX_flt)
		{
			Data.bHasDefaultValue = true;
			Data.DefaultValue = Curve.GetDefaultValue();
		}
		Data.bHasPreInfinityExtrap = true;
		Data.PreInfinityExtrap = Curve.PreInfinityExtrap.GetValue();
		Data.bHasPostInfinityExtrap = true;
		Data.PostInfinityExtrap = Curve.PostInfinityExtrap.GetValue();

		const TArray<FRichCurveKey>& Keys = Curve.GetConstRefOfKeys();
		Data.Keys.Reserve(Keys.Num());
		for (const FRichCurveKey& Key : Keys)
		{
			FCortexRichCurveKey& Out = Data.Keys.AddDefaulted_GetRef();
			Out.Time = Key.Time;
			Out.Value = Key.Value;
			Out.ArriveTangent = Key.ArriveTangent;
			Out.LeaveTangent = Key.LeaveTangent;
			Out.ArriveTangentWeight = Key.ArriveTangentWeight;
			Out.LeaveTangentWeight = Key.LeaveTangentWeight;
			Out.InterpMode = static_cast<int32>(Key.InterpMode.GetValue());
			Out.TangentMode = static_cast<int32>(Key.TangentMode.GetValue());
			Out.TangentWeightMode = static_cast<int32>(Key.TangentWeightMode.GetValue());
		}
		return Data;
	}

	void ApplyCurveData(const FCortexRichCurveData& Data, FRichCurve& Curve)
	{
		TArray<FRichCurveKey> Keys;
		Keys.Reserve(Data.Keys.Num());
		for (const FCortexRichCurveKey& In : Data.Keys)
		{
			FRichCurveKey& Key = Keys.AddDefaulted_GetRef();
			Key.Time = static_cast<float>(In.Time);
			Key.Value = static_cast<float>(In.Value);
			Key.ArriveTangent = static_cast<float>(In.ArriveTangent);
			Key.LeaveTangent = static_cast<float>(In.LeaveTangent);
			Key.ArriveTangentWeight = static_cast<float>(In.ArriveTangentWeight);
			Key.LeaveTangentWeight = static_cast<float>(In.LeaveTangentWeight);
			Key.InterpMode = static_cast<ERichCurveInterpMode>(In.InterpMode);
			Key.TangentMode = static_cast<ERichCurveTangentMode>(In.TangentMode);
			Key.TangentWeightMode = static_cast<ERichCurveTangentWeightMode>(In.TangentWeightMode);
		}
		// SetKeys re-derives RCTM_Auto tangents; User/Break/None tangents are preserved verbatim.
		Curve.SetKeys(Keys);
		if (Data.bHasDefaultValue)
		{
			Curve.SetDefaultValue(static_cast<float>(Data.DefaultValue));
		}
		if (Data.bHasPreInfinityExtrap)
		{
			Curve.PreInfinityExtrap = static_cast<ERichCurveExtrapolation>(Data.PreInfinityExtrap);
		}
		if (Data.bHasPostInfinityExtrap)
		{
			Curve.PostInfinityExtrap = static_cast<ERichCurveExtrapolation>(Data.PostInfinityExtrap);
		}
	}

	/**
	 * Timeline nodes read their pins through the display order without bounds checks, so it must list every
	 * track exactly once. Entries that are still valid keep their place.
	 */
	void SyncTrackDisplayOrder(UTimelineTemplate& Timeline)
	{
		int32 Counts[4] = {};
		Counts[FTTTrackBase::TT_Event] = Timeline.EventTracks.Num();
		Counts[FTTTrackBase::TT_FloatInterp] = Timeline.FloatTracks.Num();
		Counts[FTTTrackBase::TT_VectorInterp] = Timeline.VectorTracks.Num();
		Counts[FTTTrackBase::TT_LinearColorInterp] = Timeline.LinearColorTracks.Num();

		// Read everything first: RemoveDisplayTrack renumbers the entries that remain.
		TArray<FTTTrackId> Previous;
		for (int32 Index = 0; Index < Timeline.GetNumDisplayTracks(); ++Index)
		{
			Previous.Add(Timeline.GetDisplayTrackId(Index));
		}
		for (int32 Index = Previous.Num() - 1; Index >= 0; --Index)
		{
			Timeline.RemoveDisplayTrack(Index);
		}

		TSet<FIntPoint> Added;
		auto Add = [&Timeline, &Added, &Counts](const FTTTrackId& Id)
		{
			const FIntPoint Key(Id.TrackType, Id.TrackIndex);
			if (Id.TrackType >= 0 && Id.TrackType < UE_ARRAY_COUNT(Counts)
				&& Id.TrackIndex >= 0 && Id.TrackIndex < Counts[Id.TrackType]
				&& !Added.Contains(Key))
			{
				Added.Add(Key);
				Timeline.AddDisplayTrack(Id);
			}
		};
		for (const FTTTrackId& Id : Previous)
		{
			Add(Id);
		}
		for (int32 TrackType = 0; TrackType < UE_ARRAY_COUNT(Counts); ++TrackType)
		{
			for (int32 TrackIndex = 0; TrackIndex < Counts[TrackType]; ++TrackIndex)
			{
				Add(FTTTrackId(TrackType, TrackIndex));
			}
		}
	}

	/** Exact copy, including the MAX_flt "no default" sentinel and Auto tangents (SetKeys re-derives those). */
	void CopyCurve(const FRichCurve& Source, FRichCurve& Destination)
	{
		Destination.SetKeys(Source.GetConstRefOfKeys());
		Destination.DefaultValue = Source.DefaultValue;
		Destination.PreInfinityExtrap = Source.PreInfinityExtrap;
		Destination.PostInfinityExtrap = Source.PostInfinityExtrap;
	}

	bool ParseCurveSettings(const TSharedPtr<FJsonObject>& TrackObj, FCortexRichCurveData& OutData, FString& OutError)
	{
		if (TrackObj->HasField(TEXT("default_value")))
		{
			double Value = 0.0;
			if (!TrackObj->TryGetNumberField(TEXT("default_value"), Value)
				|| !FMath::IsFinite(Value)
				|| !FMath::IsFinite(static_cast<float>(Value)))
			{
				OutError = TEXT("default_value must be a finite number");
				return false;
			}
			OutData.bHasDefaultValue = true;
			OutData.DefaultValue = Value;
		}

		FString Text;
		if (TrackObj->HasField(TEXT("pre_infinity_extrap")))
		{
			if (!TrackObj->TryGetStringField(TEXT("pre_infinity_extrap"), Text))
			{
				OutError = TEXT("pre_infinity_extrap must be a string");
				return false;
			}
			if (!CortexRichCurveJson::ParseExtrapolation(Text, OutData.PreInfinityExtrap, OutError))
			{
				OutError = FString::Printf(TEXT("pre_infinity_extrap: %s"), *OutError);
				return false;
			}
			OutData.bHasPreInfinityExtrap = true;
		}
		if (TrackObj->HasField(TEXT("post_infinity_extrap")))
		{
			if (!TrackObj->TryGetStringField(TEXT("post_infinity_extrap"), Text))
			{
				OutError = TEXT("post_infinity_extrap must be a string");
				return false;
			}
			if (!CortexRichCurveJson::ParseExtrapolation(Text, OutData.PostInfinityExtrap, OutError))
			{
				OutError = FString::Printf(TEXT("post_infinity_extrap: %s"), *OutError);
				return false;
			}
			OutData.bHasPostInfinityExtrap = true;
		}
		return true;
	}

	TSharedPtr<FJsonObject> MakeCurveJson(const FRichCurve& Curve, const FString& ChannelName, const int32 MaxKeys)
	{
		return CortexRichCurveJson::SerializeCurve(CurveToData(Curve), ChannelName, MaxKeys);
	}

	FString ExternalCurvePath(const UObject* CurveObject, const UBlueprint* Blueprint)
	{
		if (!CurveObject || !Blueprint || CurveObject->GetOutermost() == Blueprint->GetOutermost())
		{
			return FString();
		}
		return CurveObject->GetPathName();
	}
}

FCortexCommandResult FCortexBPTimelineOps::ConfigureTimeline(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	FString TimelineName;
	if (!Params.IsValid()
		|| !Params->TryGetStringField(TEXT("asset_path"), AssetPath)
		|| !Params->TryGetStringField(TEXT("timeline_name"), TimelineName))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required params: asset_path, timeline_name")
		);
	}

	FString ValidationError;
	if (!FCortexBPAssetOps::ValidateWritableBlueprintAssetPath(AssetPath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	FString LoadError;
	UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	UTimelineTemplate* Timeline = Blueprint->FindTimelineTemplateByVariableName(FName(*TimelineName));
	if (Timeline == nullptr)
	{
		FScopedTransaction AddTimelineTxn(FText::FromString(
			FString::Printf(TEXT("Cortex: Add Timeline %s"), *TimelineName)));
		Blueprint->Modify();
		Timeline = FBlueprintEditorUtils::AddNewTimeline(Blueprint, FName(*TimelineName));
		if (Timeline == nullptr)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Failed to create timeline '%s'"), *TimelineName)
			);
		}
	}

	FScopedTransaction ConfigureTimelineTxn(FText::FromString(
		FString::Printf(TEXT("Cortex: Configure Timeline %s"), *TimelineName)));
	Timeline->Modify();
	Blueprint->Modify();

	double Length = 0.0;
	if (Params->TryGetNumberField(TEXT("length"), Length))
	{
		Timeline->TimelineLength = static_cast<float>(Length);
	}

	bool bLoop = false;
	if (Params->TryGetBoolField(TEXT("loop"), bLoop))
	{
		Timeline->bLoop = bLoop;
	}

	const TArray<TSharedPtr<FJsonValue>>* TracksArray = nullptr;
	TArray<CortexBPTimelineOpsPrivate::FFloatTrackSpec> FloatSpecs;
	TArray<CortexBPTimelineOpsPrivate::FVectorTrackSpec> VectorSpecs;
	if (Params->TryGetArrayField(TEXT("tracks"), TracksArray) && TracksArray != nullptr)
	{
		for (const TSharedPtr<FJsonValue>& TrackValue : *TracksArray)
		{
			const TSharedPtr<FJsonObject>& TrackObj = TrackValue->AsObject();
			if (!TrackObj.IsValid())
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("Each tracks entry must be an object")
				);
			}

			FString TrackType;
			FString TrackName;
			if (!TrackObj->TryGetStringField(TEXT("type"), TrackType)
				|| !TrackObj->TryGetStringField(TEXT("name"), TrackName))
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					TEXT("Each track requires 'type' and 'name'")
				);
			}

			const TArray<TSharedPtr<FJsonValue>>* KeysArray = nullptr;
			if (!TrackObj->TryGetArrayField(TEXT("keys"), KeysArray) || KeysArray == nullptr)
			{
				return FCortexCommandRouter::Error(
					CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Track '%s' is missing keys array"), *TrackName)
				);
			}

			if (TrackType == TEXT("float"))
			{
				CortexBPTimelineOpsPrivate::FFloatTrackSpec TrackSpec;
				TrackSpec.Name = TrackName;

				FString ParseError;
				if (!CortexBPTimelineOpsPrivate::ParseCurveSettings(TrackObj, TrackSpec.Curve, ParseError))
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(TEXT("Track '%s': %s"), *TrackName, *ParseError));
				}
				if (!CortexRichCurveJson::ParseKeys(
						*KeysArray,
						TrackSpec.Curve.Keys,
						static_cast<int32>(RCIM_Cubic),
						/*bRequireSorted*/ false,
						ParseError))
				{
					return FCortexCommandRouter::Error(
						CortexErrorCodes::InvalidField,
						FString::Printf(TEXT("Float track '%s': %s"), *TrackName, *ParseError));
				}
				// SetKeys expects sorted input; the JSON order is not part of the timeline contract.
				TrackSpec.Curve.Keys.Sort([](const FCortexRichCurveKey& A, const FCortexRichCurveKey& B)
				{
					return A.Time < B.Time;
				});

				FloatSpecs.Add(TrackSpec);
				continue;
			}

			if (TrackType == TEXT("vector"))
			{
				CortexBPTimelineOpsPrivate::FVectorTrackSpec TrackSpec;
				TrackSpec.Name = TrackName;

				for (const TSharedPtr<FJsonValue>& KeyValue : *KeysArray)
				{
					const TSharedPtr<FJsonObject>& KeyObj = KeyValue->AsObject();
					if (!KeyObj.IsValid())
					{
						return FCortexCommandRouter::Error(
							CortexErrorCodes::InvalidField,
							FString::Printf(TEXT("Track '%s' contains non-object key"), *TrackName)
						);
					}

					float KeyTime = 0.0f;
					FVector KeyVector = FVector::ZeroVector;
					FString ParseError;
					if (!CortexBPTimelineOpsPrivate::ParseVectorKey(KeyObj, TimelineName, TrackName, ParseError, KeyTime, KeyVector))
					{
						return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ParseError);
					}
					TrackSpec.Keys.Add(TPair<float, FVector>(KeyTime, KeyVector));
				}

				VectorSpecs.Add(TrackSpec);
				continue;
			}

			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("Unsupported track type '%s' (supported: float, vector)"), *TrackType)
			);
		}

		Timeline->FloatTracks.Reset();
		Timeline->VectorTracks.Reset();
		for (const CortexBPTimelineOpsPrivate::FFloatTrackSpec& FloatSpec : FloatSpecs)
		{
			UCurveFloat* Curve = NewObject<UCurveFloat>(
				Blueprint,
				NAME_None,
				RF_Transactional
			);
			Curve->Modify();
			CortexBPTimelineOpsPrivate::ApplyCurveData(FloatSpec.Curve, Curve->FloatCurve);

			FTTFloatTrack NewTrack;
			NewTrack.SetTrackName(FName(*FloatSpec.Name), Timeline);
			NewTrack.CurveFloat = Curve;
			Timeline->FloatTracks.Add(NewTrack);
		}

		for (const CortexBPTimelineOpsPrivate::FVectorTrackSpec& VectorSpec : VectorSpecs)
		{
			UCurveVector* Curve = NewObject<UCurveVector>(
				Blueprint,
				NAME_None,
				RF_Transactional
			);
			Curve->Modify();
			for (const TPair<float, FVector>& Key : VectorSpec.Keys)
			{
				Curve->FloatCurves[0].UpdateOrAddKey(Key.Key, Key.Value.X);
				Curve->FloatCurves[1].UpdateOrAddKey(Key.Key, Key.Value.Y);
				Curve->FloatCurves[2].UpdateOrAddKey(Key.Key, Key.Value.Z);
			}

			FTTVectorTrack NewTrack;
			NewTrack.SetTrackName(FName(*VectorSpec.Name), Timeline);
			NewTrack.CurveVector = Curve;
			Timeline->VectorTracks.Add(NewTrack);
		}
	}

	CortexBPTimelineOpsPrivate::SyncTrackDisplayOrder(*Timeline);

	// Refresh pins and the cached loop flag on nodes that already show this timeline.
	TArray<UK2Node_Timeline*> TimelineNodes;
	FBlueprintEditorUtils::GetAllNodesOfClass(Blueprint, TimelineNodes);
	for (UK2Node_Timeline* Node : TimelineNodes)
	{
		if (Node->TimelineName == Timeline->GetVariableName())
		{
			Node->Modify();
			Node->ReconstructNode();
		}
	}

	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(Blueprint);
	FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave);
	if (!CortexBPTimelineOpsPrivate::IsBlueprintCompiled(Blueprint))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::CompileFailed,
			FString::Printf(TEXT("Blueprint compilation failed after configuring timeline: %s"), *AssetPath),
			CortexBPTimelineOpsPrivate::BuildBlueprintCompileDetails(Blueprint));
	}

	const int32 TrackCount = Timeline->FloatTracks.Num() + Timeline->VectorTracks.Num()
		+ Timeline->LinearColorTracks.Num() + Timeline->EventTracks.Num();
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("timeline_name"), TimelineName);
	Data->SetNumberField(TEXT("track_count"), TrackCount);
	Data->SetNumberField(TEXT("length"), Timeline->TimelineLength);
	Data->SetBoolField(TEXT("loop"), Timeline->bLoop);

	UE_LOG(LogCortexBlueprint, Log, TEXT("Configured timeline '%s' on %s with %d tracks"),
		*TimelineName, *AssetPath, TrackCount);

	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexBPTimelineOps::GetTimeline(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			TEXT("Missing required param: asset_path (string)"));
	}

	FString LoadError;
	UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	FString TimelineFilter;
	Params->TryGetStringField(TEXT("timeline_name"), TimelineFilter);

	int32 MaxKeys = 0;
	if (Params->HasField(TEXT("max_keys")))
	{
		double Requested = 0.0;
		if (!Params->TryGetNumberField(TEXT("max_keys"), Requested) || !FMath::IsFinite(Requested) || Requested < 0.0)
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidField,
				TEXT("max_keys must be a non-negative number"));
		}
		MaxKeys = static_cast<int32>(Requested);
	}

	TArray<TSharedPtr<FJsonValue>> TimelinesArray;
	bool bFoundRequested = false;
	for (UTimelineTemplate* Timeline : Blueprint->Timelines)
	{
		if (Timeline == nullptr)
		{
			continue;
		}
		const FString Name = Timeline->GetVariableName().ToString();
		if (!TimelineFilter.IsEmpty() && Name != TimelineFilter)
		{
			continue;
		}
		bFoundRequested = true;

		TArray<TSharedPtr<FJsonValue>> TracksArray;
		for (const FTTFloatTrack& Track : Timeline->FloatTracks)
		{
			TSharedPtr<FJsonObject> TrackObj = MakeShared<FJsonObject>();
			TrackObj->SetStringField(TEXT("name"), Track.GetTrackName().ToString());
			TrackObj->SetStringField(TEXT("type"), TEXT("float"));
			TrackObj->SetStringField(TEXT("property_name"), Track.GetPropertyName().ToString());
			TrackObj->SetBoolField(TEXT("external_curve"), Track.bIsExternalCurve);
			const FString ExternalPath = CortexBPTimelineOpsPrivate::ExternalCurvePath(Track.CurveFloat, Blueprint);
			if (!ExternalPath.IsEmpty())
			{
				TrackObj->SetStringField(TEXT("external_curve_path"), ExternalPath);
			}
			TArray<TSharedPtr<FJsonValue>> Curves;
			if (Track.CurveFloat)
			{
				TrackObj->SetBoolField(TEXT("is_event_curve"), Track.CurveFloat->bIsEventCurve);
				Curves.Add(MakeShared<FJsonValueObject>(
					CortexBPTimelineOpsPrivate::MakeCurveJson(Track.CurveFloat->FloatCurve, TEXT("Float"), MaxKeys)));
			}
			TrackObj->SetArrayField(TEXT("curves"), Curves);
			TracksArray.Add(MakeShared<FJsonValueObject>(TrackObj));
		}

		for (const FTTVectorTrack& Track : Timeline->VectorTracks)
		{
			TSharedPtr<FJsonObject> TrackObj = MakeShared<FJsonObject>();
			TrackObj->SetStringField(TEXT("name"), Track.GetTrackName().ToString());
			TrackObj->SetStringField(TEXT("type"), TEXT("vector"));
			TrackObj->SetStringField(TEXT("property_name"), Track.GetPropertyName().ToString());
			TrackObj->SetBoolField(TEXT("external_curve"), Track.bIsExternalCurve);
			const FString ExternalPath = CortexBPTimelineOpsPrivate::ExternalCurvePath(Track.CurveVector, Blueprint);
			if (!ExternalPath.IsEmpty())
			{
				TrackObj->SetStringField(TEXT("external_curve_path"), ExternalPath);
			}
			TArray<TSharedPtr<FJsonValue>> Curves;
			if (Track.CurveVector)
			{
				static const TCHAR* ChannelNames[] = { TEXT("X"), TEXT("Y"), TEXT("Z") };
				for (int32 Channel = 0; Channel < 3; ++Channel)
				{
					Curves.Add(MakeShared<FJsonValueObject>(CortexBPTimelineOpsPrivate::MakeCurveJson(
						Track.CurveVector->FloatCurves[Channel], ChannelNames[Channel], MaxKeys)));
				}
			}
			TrackObj->SetArrayField(TEXT("curves"), Curves);
			TracksArray.Add(MakeShared<FJsonValueObject>(TrackObj));
		}

		for (const FTTLinearColorTrack& Track : Timeline->LinearColorTracks)
		{
			TSharedPtr<FJsonObject> TrackObj = MakeShared<FJsonObject>();
			TrackObj->SetStringField(TEXT("name"), Track.GetTrackName().ToString());
			TrackObj->SetStringField(TEXT("type"), TEXT("linear_color"));
			TrackObj->SetStringField(TEXT("property_name"), Track.GetPropertyName().ToString());
			TrackObj->SetBoolField(TEXT("external_curve"), Track.bIsExternalCurve);
			const FString ExternalPath = CortexBPTimelineOpsPrivate::ExternalCurvePath(Track.CurveLinearColor, Blueprint);
			if (!ExternalPath.IsEmpty())
			{
				TrackObj->SetStringField(TEXT("external_curve_path"), ExternalPath);
			}
			TArray<TSharedPtr<FJsonValue>> Curves;
			if (Track.CurveLinearColor)
			{
				static const TCHAR* ChannelNames[] = { TEXT("R"), TEXT("G"), TEXT("B"), TEXT("A") };
				for (int32 Channel = 0; Channel < 4; ++Channel)
				{
					Curves.Add(MakeShared<FJsonValueObject>(CortexBPTimelineOpsPrivate::MakeCurveJson(
						Track.CurveLinearColor->FloatCurves[Channel], ChannelNames[Channel], MaxKeys)));
				}
			}
			TrackObj->SetArrayField(TEXT("curves"), Curves);
			TracksArray.Add(MakeShared<FJsonValueObject>(TrackObj));
		}

		for (const FTTEventTrack& Track : Timeline->EventTracks)
		{
			TSharedPtr<FJsonObject> TrackObj = MakeShared<FJsonObject>();
			TrackObj->SetStringField(TEXT("name"), Track.GetTrackName().ToString());
			TrackObj->SetStringField(TEXT("type"), TEXT("event"));
			TrackObj->SetStringField(TEXT("property_name"), FString());
			TrackObj->SetStringField(TEXT("function_name"), Track.GetFunctionName().ToString());
			TrackObj->SetBoolField(TEXT("external_curve"), Track.bIsExternalCurve);
			const FString ExternalPath = CortexBPTimelineOpsPrivate::ExternalCurvePath(Track.CurveKeys, Blueprint);
			if (!ExternalPath.IsEmpty())
			{
				TrackObj->SetStringField(TEXT("external_curve_path"), ExternalPath);
			}
			TArray<TSharedPtr<FJsonValue>> Curves;
			if (Track.CurveKeys)
			{
				TrackObj->SetBoolField(TEXT("is_event_curve"), Track.CurveKeys->bIsEventCurve);
				Curves.Add(MakeShared<FJsonValueObject>(
					CortexBPTimelineOpsPrivate::MakeCurveJson(Track.CurveKeys->FloatCurve, TEXT("Float"), MaxKeys)));
			}
			TrackObj->SetArrayField(TEXT("curves"), Curves);
			TracksArray.Add(MakeShared<FJsonValueObject>(TrackObj));
		}

		TSharedPtr<FJsonObject> TimelineObj = MakeShared<FJsonObject>();
		TimelineObj->SetStringField(TEXT("name"), Name);
		TimelineObj->SetNumberField(TEXT("length"), Timeline->TimelineLength);
		TimelineObj->SetStringField(TEXT("length_mode"),
			StaticEnum<ETimelineLengthMode>()->GetNameStringByValue(Timeline->LengthMode.GetValue()));
		TimelineObj->SetBoolField(TEXT("auto_play"), Timeline->bAutoPlay);
		TimelineObj->SetBoolField(TEXT("loop"), Timeline->bLoop);
		TimelineObj->SetBoolField(TEXT("replicated"), Timeline->bReplicated);
		TimelineObj->SetBoolField(TEXT("ignore_time_dilation"), Timeline->bIgnoreTimeDilation);
		TimelineObj->SetNumberField(TEXT("track_count"), TracksArray.Num());
		TimelineObj->SetArrayField(TEXT("tracks"), TracksArray);
		TimelinesArray.Add(MakeShared<FJsonValueObject>(TimelineObj));
	}

	if (!TimelineFilter.IsEmpty() && !bFoundRequested)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TimelineNotFound,
			FString::Printf(TEXT("Timeline '%s' not found on %s"), *TimelineFilter, *AssetPath));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Blueprint->GetPathName());
	Data->SetNumberField(TEXT("timeline_count"), TimelinesArray.Num());
	Data->SetArrayField(TEXT("timelines"), TimelinesArray);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexBPTimelineOps::ExtractTimelineCurve(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("params object is required"));
	}

	FString AssetPath;
	FString TimelineName;
	FString TrackName;
	FString DestPath;
	FCortexCommandResult ParamError;
	if (!CortexBPParams::ReadRequiredString(Params, TEXT("asset_path"), AssetPath, ParamError)
		|| !CortexBPParams::ReadRequiredString(Params, TEXT("timeline_name"), TimelineName, ParamError)
		|| !CortexBPParams::ReadRequiredString(Params, TEXT("track_name"), TrackName, ParamError)
		|| !CortexBPParams::ReadRequiredString(Params, TEXT("dest_path"), DestPath, ParamError))
	{
		return ParamError;
	}

	bool bRetarget = false;
	bool bSave = false;
	if (!CortexBPParams::ReadOptionalBool(Params, TEXT("retarget"), false, bRetarget, ParamError)
		|| !CortexBPParams::ReadOptionalBool(Params, TEXT("save"), false, bSave, ParamError))
	{
		return ParamError;
	}

	FString ValidationError;
	if (!FCortexBPAssetOps::ValidateWritableBlueprintAssetPath(AssetPath, ValidationError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, ValidationError);
	}

	FString LoadError;
	UBlueprint* Blueprint = FCortexBPAssetOps::LoadBlueprint(AssetPath, LoadError);
	if (Blueprint == nullptr)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::BlueprintNotFound, LoadError);
	}

	UTimelineTemplate* Timeline = Blueprint->FindTimelineTemplateByVariableName(FName(*TimelineName));
	if (Timeline == nullptr)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TimelineNotFound,
			FString::Printf(TEXT("Timeline '%s' not found on %s"), *TimelineName, *AssetPath));
	}

	enum class ETrackKind : uint8 { Float, Vector, LinearColor, Event };
	struct FFoundTrack
	{
		ETrackKind Kind = ETrackKind::Float;
		int32 Index = INDEX_NONE;
	};
	TArray<FFoundTrack> Matches;
	for (int32 Index = 0; Index < Timeline->FloatTracks.Num(); ++Index)
	{
		if (Timeline->FloatTracks[Index].GetTrackName().ToString() == TrackName)
		{
			Matches.Add({ ETrackKind::Float, Index });
		}
	}
	for (int32 Index = 0; Index < Timeline->VectorTracks.Num(); ++Index)
	{
		if (Timeline->VectorTracks[Index].GetTrackName().ToString() == TrackName)
		{
			Matches.Add({ ETrackKind::Vector, Index });
		}
	}
	for (int32 Index = 0; Index < Timeline->LinearColorTracks.Num(); ++Index)
	{
		if (Timeline->LinearColorTracks[Index].GetTrackName().ToString() == TrackName)
		{
			Matches.Add({ ETrackKind::LinearColor, Index });
		}
	}
	for (int32 Index = 0; Index < Timeline->EventTracks.Num(); ++Index)
	{
		if (Timeline->EventTracks[Index].GetTrackName().ToString() == TrackName)
		{
			Matches.Add({ ETrackKind::Event, Index });
		}
	}
	if (Matches.Num() == 0)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::TrackNotFound,
			FString::Printf(TEXT("Track '%s' not found on timeline '%s'"), *TrackName, *TimelineName));
	}
	if (Matches.Num() > 1)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(TEXT("Track name '%s' is ambiguous on timeline '%s'"), *TrackName, *TimelineName));
	}
	const FFoundTrack Found = Matches[0];

	UCurveFloat* SourceFloat = nullptr;
	UCurveVector* SourceVector = nullptr;
	UCurveLinearColor* SourceColor = nullptr;
	FString TrackType;
	switch (Found.Kind)
	{
		case ETrackKind::Float:
			SourceFloat = Timeline->FloatTracks[Found.Index].CurveFloat;
			TrackType = TEXT("float");
			break;
		case ETrackKind::Vector:
			SourceVector = Timeline->VectorTracks[Found.Index].CurveVector;
			TrackType = TEXT("vector");
			break;
		case ETrackKind::LinearColor:
			SourceColor = Timeline->LinearColorTracks[Found.Index].CurveLinearColor;
			TrackType = TEXT("linear_color");
			break;
		case ETrackKind::Event:
			SourceFloat = Timeline->EventTracks[Found.Index].CurveKeys;
			TrackType = TEXT("event");
			break;
	}
	const bool bHasSource = SourceFloat != nullptr || SourceVector != nullptr || SourceColor != nullptr;
	if (!bHasSource)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("Track '%s' has no curve to extract"), *TrackName));
	}

	const FString PackagePath = FPackageName::ObjectPathToPackageName(DestPath);
	const FString AssetName = FPackageName::GetShortName(PackagePath);
	if (DestPath.Contains(TEXT(".")) && FPackageName::ObjectPathToObjectName(DestPath) != AssetName)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidField,
			FString::Printf(
				TEXT("dest_path object name must match the package asset name '%s'"), *AssetName));
	}
	FString PackageFilename;
	FString PathError;
	if (!FCortexEditorUtils::ValidateNewAssetPackageName(PackagePath, PackageFilename, PathError))
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, PathError);
	}
	if (FindPackage(nullptr, *PackagePath) != nullptr || FPackageName::DoesPackageExist(PackagePath))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::AssetAlreadyExists,
			FString::Printf(TEXT("Asset already exists: %s"), *PackagePath));
	}

	int32 KeyCount = 0;
	FScopedTransaction Transaction(FText::FromString(
		FString::Printf(TEXT("Cortex: Extract Timeline Curve %s"), *AssetName)));
	UPackage* Package = CreatePackage(*PackagePath);
	UObject* NewAsset = nullptr;

	auto CopyFloat = [&KeyCount](const FRichCurve& Source, FRichCurve& Destination)
	{
		CortexBPTimelineOpsPrivate::CopyCurve(Source, Destination);
		KeyCount += Source.GetNumKeys();
	};
	auto CopyVector = [&CopyFloat](const UCurveVector* Source, UCurveVector* Destination)
	{
		for (int32 Channel = 0; Channel < 3; ++Channel)
		{
			CopyFloat(Source->FloatCurves[Channel], Destination->FloatCurves[Channel]);
		}
	};
	auto CopyColor = [&CopyFloat](const UCurveLinearColor* Source, UCurveLinearColor* Destination)
	{
		for (int32 Channel = 0; Channel < 4; ++Channel)
		{
			CopyFloat(Source->FloatCurves[Channel], Destination->FloatCurves[Channel]);
		}
	};

	if (SourceFloat != nullptr)
	{
		UCurveFloat* NewCurve = NewObject<UCurveFloat>(
			Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
		CopyFloat(SourceFloat->FloatCurve, NewCurve->FloatCurve);
		NewCurve->bIsEventCurve = Found.Kind == ETrackKind::Event || SourceFloat->bIsEventCurve;
		NewAsset = NewCurve;
	}
	else if (SourceVector != nullptr)
	{
		UCurveVector* NewCurve = NewObject<UCurveVector>(
			Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
		CopyVector(SourceVector, NewCurve);
		NewAsset = NewCurve;
	}
	else
	{
		UCurveLinearColor* NewCurve = NewObject<UCurveLinearColor>(
			Package, FName(*AssetName), RF_Public | RF_Standalone | RF_Transactional);
		CopyColor(SourceColor, NewCurve);
		NewAsset = NewCurve;
	}

	if (NewAsset == nullptr)
	{
		Package->MarkAsGarbage();
		return FCortexCommandRouter::Error(
			CortexErrorCodes::SerializationError,
			FString::Printf(TEXT("Failed to create the extracted curve asset: %s"), *PackagePath));
	}

	FAssetRegistryModule::AssetCreated(NewAsset);
	Package->MarkPackageDirty();

	if (bRetarget)
	{
		Timeline->Modify();
		Blueprint->Modify();
		switch (Found.Kind)
		{
			case ETrackKind::Float:
				Timeline->FloatTracks[Found.Index].CurveFloat = Cast<UCurveFloat>(NewAsset);
				Timeline->FloatTracks[Found.Index].bIsExternalCurve = true;
				break;
			case ETrackKind::Vector:
				Timeline->VectorTracks[Found.Index].CurveVector = Cast<UCurveVector>(NewAsset);
				Timeline->VectorTracks[Found.Index].bIsExternalCurve = true;
				break;
			case ETrackKind::LinearColor:
				Timeline->LinearColorTracks[Found.Index].CurveLinearColor = Cast<UCurveLinearColor>(NewAsset);
				Timeline->LinearColorTracks[Found.Index].bIsExternalCurve = true;
				break;
			case ETrackKind::Event:
				Timeline->EventTracks[Found.Index].CurveKeys = Cast<UCurveFloat>(NewAsset);
				Timeline->EventTracks[Found.Index].bIsExternalCurve = true;
				break;
		}
		FBlueprintEditorUtils::MarkBlueprintAsModified(Blueprint);
		FKismetEditorUtilities::CompileBlueprint(Blueprint, EBlueprintCompileOptions::SkipSave);
		if (!CortexBPTimelineOpsPrivate::IsBlueprintCompiled(Blueprint))
		{
			return FCortexCommandRouter::Error(
				CortexErrorCodes::CompileFailed,
				FString::Printf(TEXT("Blueprint compilation failed after retargeting the extracted curve: %s"), *AssetPath),
				CortexBPTimelineOpsPrivate::BuildBlueprintCompileDetails(Blueprint));
		}
	}

	TArray<FString> SavedPackages;
	if (bSave)
	{
		FSavePackageArgs SaveArgs;
		SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
		SaveArgs.SaveFlags = SAVE_NoError;
		if (!UPackage::SavePackage(Package, NewAsset, *PackageFilename, SaveArgs))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("package"), Package->GetName());
			Details->SetStringField(TEXT("filename"), PackageFilename);
			return FCortexCommandRouter::Error(
				CortexErrorCodes::SaveFailed,
				FString::Printf(TEXT("Failed to save the extracted curve: %s"), *PackagePath),
				Details);
		}
		SavedPackages.Add(Package->GetName());

		if (bRetarget)
		{
			const FString BlueprintFilename = FPackageName::LongPackageNameToFilename(
				Blueprint->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension());
			FSavePackageArgs BlueprintSaveArgs;
			BlueprintSaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
			BlueprintSaveArgs.SaveFlags = SAVE_NoError;
			if (!UPackage::SavePackage(Blueprint->GetOutermost(), Blueprint, *BlueprintFilename, BlueprintSaveArgs))
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("package"), Blueprint->GetOutermost()->GetName());
				Details->SetStringField(TEXT("filename"), BlueprintFilename);
				return FCortexCommandRouter::Error(
					CortexErrorCodes::SaveFailed,
					FString::Printf(TEXT("Failed to save the retargeted Blueprint: %s"), *AssetPath),
					Details);
			}
			SavedPackages.Add(Blueprint->GetOutermost()->GetName());
		}
	}

	FCortexEditorUtils::NotifyAssetModified(NewAsset);

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), NewAsset->GetPathName());
	Data->SetStringField(TEXT("curve_class"), NewAsset->GetClass()->GetName());
	Data->SetStringField(TEXT("timeline_name"), TimelineName);
	Data->SetStringField(TEXT("track_name"), TrackName);
	Data->SetStringField(TEXT("track_type"), TrackType);
	Data->SetNumberField(TEXT("key_count"), KeyCount);
	Data->SetBoolField(TEXT("retargeted"), bRetarget);
	Data->SetBoolField(TEXT("saved"), bSave);
	TArray<TSharedPtr<FJsonValue>> SavedValues;
	for (const FString& Saved : SavedPackages)
	{
		SavedValues.Add(MakeShared<FJsonValueString>(Saved));
	}
	Data->SetArrayField(TEXT("saved_packages"), SavedValues);
	return FCortexCommandRouter::Success(Data);
}
