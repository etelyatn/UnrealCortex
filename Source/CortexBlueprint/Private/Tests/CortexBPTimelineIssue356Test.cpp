// Issue 356: Timeline/curve fidelity - full key data, explicit truncation, and extraction into a
// standalone curve asset with optional retarget.

#include "Misc/AutomationTest.h"

#include "CortexBPCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Curves/CurveFloat.h"
#include "Curves/CurveLinearColor.h"
#include "Curves/CurveVector.h"
#include "Curves/RealCurve.h"
#include "Curves/RichCurve.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "EdGraph/EdGraph.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Engine/TimelineTemplate.h"
#include "HAL/FileManager.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexBPTimelineIssue356Test
{
	struct FFixture
	{
		FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
		FString Dir = FString::Printf(TEXT("/Game/Temp/CortexIssue356Timeline_%s"), *Suffix);
		FString BlueprintName = FString::Printf(TEXT("BP_Timeline_%s"), *Suffix);
		UBlueprint* Blueprint = nullptr;
		TArray<UPackage*> CreatedPackages;

		FFixture() = default;
		FFixture(const FFixture&) = delete;
		FFixture& operator=(const FFixture&) = delete;

		~FFixture()
		{
			if (GEditor && GEditor->Trans)
			{
				GEditor->Trans->Reset(FText::FromString(TEXT("Retire issue 356 timeline fixture")));
			}
			TArray<UObject*> Objects;
			for (TObjectIterator<UObject> It; It; ++It)
			{
				UObject* Object = *It;
				if (Object && Object->IsAsset() && Object->GetOutermost()->GetName().StartsWith(Dir))
				{
					Objects.Add(Object);
				}
			}
			for (UObject* Object : Objects)
			{
				Object->GetOutermost()->ClearDirtyFlag();
				Object->ClearFlags(RF_Public | RF_Standalone);
				Object->MarkAsGarbage();
			}
			if (Blueprint)
			{
				if (Blueprint->GeneratedClass)
				{
					Blueprint->GeneratedClass->MarkAsGarbage();
				}
				if (Blueprint->SkeletonGeneratedClass)
				{
					Blueprint->SkeletonGeneratedClass->MarkAsGarbage();
				}
			}
			for (UPackage* Package : CreatedPackages)
			{
				if (Package)
				{
					Package->ClearDirtyFlag();
					Package->MarkAsGarbage();
				}
			}
			CollectGarbage(RF_NoFlags);
			IFileManager::Get().DeleteDirectory(
				*FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Temp"), FString::Printf(TEXT("CortexIssue356Timeline_%s"), *Suffix)),
				false, true);
		}

		UBlueprint* Create()
		{
			UPackage* Package = CreatePackage(*FString::Printf(TEXT("%s/%s"), *Dir, *BlueprintName));
			Blueprint = FKismetEditorUtilities::CreateBlueprint(
				AActor::StaticClass(),
				Package,
				FName(*BlueprintName),
				BPTYPE_Normal,
				UBlueprint::StaticClass(),
				UBlueprintGeneratedClass::StaticClass());
			if (Blueprint)
			{
				FKismetEditorUtilities::CompileBlueprint(Blueprint);
			}
			return Blueprint;
		}

		FString AssetPath() const
		{
			return Blueprint ? Blueprint->GetPathName() : FString();
		}

		FString CurvePath(const FString& Name) const
		{
			return FString::Printf(TEXT("%s/%s"), *Dir, *Name);
		}
	};

	TSharedPtr<FJsonObject> MakeKey(
		const double Time,
		const double Value,
		const TCHAR* InterpMode,
		const TCHAR* TangentMode,
		const double ArriveTangent,
		const double LeaveTangent,
		const TCHAR* TangentWeightMode,
		const double ArriveWeight,
		const double LeaveWeight)
	{
		TSharedPtr<FJsonObject> Key = MakeShared<FJsonObject>();
		Key->SetNumberField(TEXT("time"), Time);
		Key->SetNumberField(TEXT("value"), Value);
		Key->SetStringField(TEXT("interp_mode"), InterpMode);
		Key->SetStringField(TEXT("tangent_mode"), TangentMode);
		Key->SetNumberField(TEXT("arrive_tangent"), ArriveTangent);
		Key->SetNumberField(TEXT("leave_tangent"), LeaveTangent);
		Key->SetStringField(TEXT("tangent_weight_mode"), TangentWeightMode);
		Key->SetNumberField(TEXT("arrive_tangent_weight"), ArriveWeight);
		Key->SetNumberField(TEXT("leave_tangent_weight"), LeaveWeight);
		return Key;
	}

	TSharedPtr<FJsonObject> ConfigureParams(FFixture& Fixture)
	{
		TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
		Params->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
		Params->SetNumberField(TEXT("length"), 2.0);
		Params->SetBoolField(TEXT("loop"), false);

		TSharedPtr<FJsonObject> Track = MakeShared<FJsonObject>();
		Track->SetStringField(TEXT("type"), TEXT("float"));
		Track->SetStringField(TEXT("name"), TEXT("ZOffset"));
		Track->SetNumberField(TEXT("default_value"), 0.5);
		Track->SetStringField(TEXT("pre_infinity_extrap"), TEXT("RCCE_Cycle"));
		Track->SetStringField(TEXT("post_infinity_extrap"), TEXT("RCCE_Linear"));

		TArray<TSharedPtr<FJsonValue>> Keys;
		Keys.Add(MakeShared<FJsonValueObject>(MakeKey(0.0, 0.0, TEXT("RCIM_Cubic"), TEXT("RCTM_User"), -1.5, 2.5, TEXT("RCTWM_WeightedBoth"), 0.25, 0.75)));
		Keys.Add(MakeShared<FJsonValueObject>(MakeKey(1.0, 10.0, TEXT("RCIM_Linear"), TEXT("RCTM_Break"), -3.0, 3.0, TEXT("RCTWM_WeightedNone"), 0.0, 0.0)));
		Keys.Add(MakeShared<FJsonValueObject>(MakeKey(2.0, 0.0, TEXT("RCIM_Cubic"), TEXT("RCTM_Auto"), 0.0, 0.0, TEXT("RCTWM_WeightedNone"), 0.0, 0.0)));
		Track->SetArrayField(TEXT("keys"), Keys);
		Params->SetArrayField(TEXT("tracks"), { MakeShared<FJsonValueObject>(Track) });
		return Params;
	}


	TSharedPtr<FJsonObject> FindTrackByName(const TSharedPtr<FJsonObject>& Timeline, const TCHAR* Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
		if (!Timeline.IsValid() || !Timeline->TryGetArrayField(TEXT("tracks"), Tracks) || Tracks == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& TrackValue : *Tracks)
		{
			const TSharedPtr<FJsonObject> Track = TrackValue->AsObject();
			if (Track.IsValid() && Track->GetStringField(TEXT("name")) == Name)
			{
				return Track;
			}
		}
		return nullptr;
	}

	TArray<FString> CurveNamesOfTrack(const TSharedPtr<FJsonObject>& Track)
	{
		TArray<FString> Names;
		const TArray<TSharedPtr<FJsonValue>>* Curves = nullptr;
		if (Track.IsValid() && Track->TryGetArrayField(TEXT("curves"), Curves) && Curves)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Curves)
			{
				const TSharedPtr<FJsonObject> Curve = Value->AsObject();
				if (Curve.IsValid())
				{
					Names.Add(Curve->GetStringField(TEXT("name")));
				}
			}
		}
		return Names;
	}

	TSharedPtr<FJsonObject> FirstCurveOfTrack(const TSharedPtr<FJsonObject>& Timeline, const FString& TrackName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
		if (!Timeline.IsValid() || !Timeline->TryGetArrayField(TEXT("tracks"), Tracks) || Tracks == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& TrackValue : *Tracks)
		{
			const TSharedPtr<FJsonObject> Track = TrackValue->AsObject();
			if (!Track.IsValid() || Track->GetStringField(TEXT("name")) != TrackName)
			{
				continue;
			}
			const TArray<TSharedPtr<FJsonValue>>* Curves = nullptr;
			if (Track->TryGetArrayField(TEXT("curves"), Curves) && Curves && Curves->Num() > 0)
			{
				return (*Curves)[0]->AsObject();
			}
		}
		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPTimelineIssue356FullKeyTest,
	"Cortex.Blueprint.Timeline.FullKeyData",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPTimelineIssue356FullKeyTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPTimelineIssue356Test;

	FFixture Fixture;
	if (!TestNotNull(TEXT("timeline Blueprint"), Fixture.Create()))
	{
		return false;
	}

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("blueprint"), TEXT("Cortex Blueprint"), TEXT("1.0.0"),
		MakeShared<FCortexBPCommandHandler>());

	const FCortexCommandResult Configured = Router.Execute(TEXT("blueprint.configure_timeline"), ConfigureParams(Fixture));
	if (!TestTrue(*FString::Printf(TEXT("configure_timeline succeeds (%s: %s)"), *Configured.ErrorCode, *Configured.ErrorMessage), Configured.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("configure reports float tracks"), static_cast<int32>(Configured.Data->GetNumberField(TEXT("track_count"))), 1);

	UTimelineTemplate* TimelineTemplate = Fixture.Blueprint->FindTimelineTemplateByVariableName(TEXT("BounceTimeline"));
	if (!TestNotNull(TEXT("timeline template"), TimelineTemplate))
	{
		return false;
	}
	// Directly add vector, linear-color and event tracks so the read path covers every channel layout.
	{
		FTTVectorTrack Track;
		Track.SetTrackName(FName(TEXT("Offset")), TimelineTemplate);
		UCurveVector* Curve = NewObject<UCurveVector>(Fixture.Blueprint, NAME_None, RF_Transactional);
		Curve->FloatCurves[0].AddKey(0.0f, 1.0f);
		Curve->FloatCurves[1].AddKey(0.0f, 2.0f);
		Curve->FloatCurves[2].AddKey(0.0f, 3.0f);
		Track.CurveVector = Curve;
		TimelineTemplate->VectorTracks.Add(Track);
	}
	{
		FTTLinearColorTrack Track;
		Track.SetTrackName(FName(TEXT("Tint")), TimelineTemplate);
		UCurveLinearColor* Curve = NewObject<UCurveLinearColor>(Fixture.Blueprint, NAME_None, RF_Transactional);
		for (int32 Channel = 0; Channel < 4; ++Channel)
		{
			Curve->FloatCurves[Channel].AddKey(0.0f, static_cast<float>(Channel));
		}
		Track.CurveLinearColor = Curve;
		TimelineTemplate->LinearColorTracks.Add(Track);
	}
	{
		FTTEventTrack Track;
		Track.SetTrackName(FName(TEXT("OnEvent")), TimelineTemplate);
		UCurveFloat* Curve = NewObject<UCurveFloat>(Fixture.Blueprint, NAME_None, RF_Transactional);
		Curve->bIsEventCurve = true;
		Curve->FloatCurve.AddKey(0.5f, 1.0f);
		Track.CurveKeys = Curve;
		TimelineTemplate->EventTracks.Add(Track);
	}

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
	GetParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
	const FCortexCommandResult Read = Router.Execute(TEXT("blueprint.get_timeline"), GetParams);
	if (!TestTrue(*FString::Printf(TEXT("get_timeline succeeds (%s: %s)"), *Read.ErrorCode, *Read.ErrorMessage), Read.bSuccess))
	{
		return false;
	}

	const TArray<TSharedPtr<FJsonValue>>* Timelines = nullptr;
	if (!TestTrue(TEXT("timelines array"), Read.Data->TryGetArrayField(TEXT("timelines"), Timelines) && Timelines && Timelines->Num() == 1))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> Timeline = (*Timelines)[0]->AsObject();
	TestEqual(TEXT("timeline name"), Timeline->GetStringField(TEXT("name")), FString(TEXT("BounceTimeline")));
	const TSharedPtr<FJsonObject> Curve = FirstCurveOfTrack(Timeline, TEXT("ZOffset"));
	if (!TestNotNull(TEXT("float curve"), Curve.Get()))
	{
		return false;
	}

	TestEqual(TEXT("default value preserved"), Curve->GetNumberField(TEXT("default_value")), 0.5);
	TestEqual(TEXT("pre extrapolation"), Curve->GetStringField(TEXT("pre_infinity_extrap")), FString(TEXT("RCCE_Cycle")));
	TestEqual(TEXT("post extrapolation"), Curve->GetStringField(TEXT("post_infinity_extrap")), FString(TEXT("RCCE_Linear")));
	TestEqual(TEXT("full key count"), static_cast<int32>(Curve->GetNumberField(TEXT("key_count"))), 3);

	const TArray<TSharedPtr<FJsonValue>>* Keys = nullptr;
	if (!TestTrue(TEXT("keys array"), Curve->TryGetArrayField(TEXT("keys"), Keys) && Keys && Keys->Num() == 3))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> UserKey = (*Keys)[0]->AsObject();
	TestEqual(TEXT("user interp"), UserKey->GetStringField(TEXT("interp_mode")), FString(TEXT("RCIM_Cubic")));
	TestEqual(TEXT("user tangent mode"), UserKey->GetStringField(TEXT("tangent_mode")), FString(TEXT("RCTM_User")));
	TestEqual(TEXT("user arrive tangent"), UserKey->GetNumberField(TEXT("arrive_tangent")), -1.5);
	TestEqual(TEXT("user leave tangent"), UserKey->GetNumberField(TEXT("leave_tangent")), 2.5);
	TestEqual(TEXT("user arrive weight"), UserKey->GetNumberField(TEXT("arrive_tangent_weight")), 0.25);
	TestEqual(TEXT("user leave weight"), UserKey->GetNumberField(TEXT("leave_tangent_weight")), 0.75);
	const TSharedPtr<FJsonObject> BreakKey = (*Keys)[1]->AsObject();
	TestEqual(TEXT("break tangent mode"), BreakKey->GetStringField(TEXT("tangent_mode")), FString(TEXT("RCTM_Break")));
	TestEqual(TEXT("break arrive tangent"), BreakKey->GetNumberField(TEXT("arrive_tangent")), -3.0);
	TestEqual(TEXT("auto key stays auto"), (*Keys)[2]->AsObject()->GetStringField(TEXT("tangent_mode")), FString(TEXT("RCTM_Auto")));
	TestEqual(TEXT("all four track arrays are reported"),
		static_cast<int32>(Timeline->GetNumberField(TEXT("track_count"))), 4);

	const TSharedPtr<FJsonObject> VectorTrack = FindTrackByName(Timeline, TEXT("Offset"));
	if (TestNotNull(TEXT("vector track"), VectorTrack.Get()))
	{
		TestEqual(TEXT("vector channels"), FString::Join(CurveNamesOfTrack(VectorTrack), TEXT(",")), FString(TEXT("X,Y,Z")));
	}
	const TSharedPtr<FJsonObject> ColorTrack = FindTrackByName(Timeline, TEXT("Tint"));
	if (TestNotNull(TEXT("color track"), ColorTrack.Get()))
	{
		TestEqual(TEXT("color channels"), FString::Join(CurveNamesOfTrack(ColorTrack), TEXT(",")), FString(TEXT("R,G,B,A")));
	}
	const TSharedPtr<FJsonObject> EventTrack = FindTrackByName(Timeline, TEXT("OnEvent"));
	if (TestNotNull(TEXT("event track"), EventTrack.Get()))
	{
		TestEqual(TEXT("event property_name is empty"), EventTrack->GetStringField(TEXT("property_name")), FString());
		TestTrue(TEXT("event curve flag"), EventTrack->GetBoolField(TEXT("is_event_curve")));
		TestFalse(TEXT("event function name is present"), EventTrack->GetStringField(TEXT("function_name")).IsEmpty());
	}

	TSharedPtr<FJsonObject> LimitedParams = MakeShared<FJsonObject>();
	LimitedParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
	LimitedParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
	LimitedParams->SetNumberField(TEXT("max_keys"), 1);
	const FCortexCommandResult Limited = Router.Execute(TEXT("blueprint.get_timeline"), LimitedParams);
	if (TestTrue(TEXT("truncated read succeeds"), Limited.bSuccess))
	{
		const TArray<TSharedPtr<FJsonValue>>* LimitedTimelines = nullptr;
		if (TestTrue(TEXT("truncated timelines"), Limited.Data->TryGetArrayField(TEXT("timelines"), LimitedTimelines)
			&& LimitedTimelines && LimitedTimelines->Num() == 1))
		{
		const TSharedPtr<FJsonObject> LimitedCurve = FirstCurveOfTrack((*LimitedTimelines)[0]->AsObject(), TEXT("ZOffset"));
		if (TestNotNull(TEXT("truncated curve"), LimitedCurve.Get()))
		{
			const TArray<TSharedPtr<FJsonValue>>* LimitedKeys = nullptr;
			TestTrue(TEXT("one key returned"), LimitedCurve->TryGetArrayField(TEXT("keys"), LimitedKeys) && LimitedKeys && LimitedKeys->Num() == 1);
			TestEqual(TEXT("full count kept"), static_cast<int32>(LimitedCurve->GetNumberField(TEXT("key_count"))), 3);
			TestTrue(TEXT("truncated flag"), LimitedCurve->GetBoolField(TEXT("keys_truncated")));
		}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexBPTimelineIssue356ExtractTest,
	"Cortex.Blueprint.Timeline.ExtractCurve",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexBPTimelineIssue356ExtractTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexBPTimelineIssue356Test;

	FFixture Fixture;
	if (!TestNotNull(TEXT("extract Blueprint"), Fixture.Create()))
	{
		return false;
	}

	FCortexCommandRouter Router;
	Router.RegisterDomain(TEXT("blueprint"), TEXT("Cortex Blueprint"), TEXT("1.0.0"),
		MakeShared<FCortexBPCommandHandler>());

	if (!TestTrue(TEXT("configure_timeline succeeds"),
		Router.Execute(TEXT("blueprint.configure_timeline"), ConfigureParams(Fixture)).bSuccess))
	{
		return false;
	}

	const FString DestPath = Fixture.CurvePath(TEXT("Curve_Extract"));
	TSharedPtr<FJsonObject> ExtractParams = MakeShared<FJsonObject>();
	ExtractParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
	ExtractParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
	ExtractParams->SetStringField(TEXT("track_name"), TEXT("ZOffset"));
	ExtractParams->SetStringField(TEXT("dest_path"), DestPath);
	ExtractParams->SetBoolField(TEXT("retarget"), true);
	ExtractParams->SetBoolField(TEXT("save"), false);
	const FCortexCommandResult Extracted = Router.Execute(TEXT("blueprint.extract_timeline_curve"), ExtractParams);

	if (!TestTrue(*FString::Printf(TEXT("extract succeeds (%s: %s)"), *Extracted.ErrorCode, *Extracted.ErrorMessage), Extracted.bSuccess))
	{
		return false;
	}
	TestTrue(TEXT("retargeted"), Extracted.Data->GetBoolField(TEXT("retargeted")));
	const TArray<TSharedPtr<FJsonValue>>* SavedPackages = nullptr;
	TestTrue(TEXT("no saved packages on save:false"),
		Extracted.Data->TryGetArrayField(TEXT("saved_packages"), SavedPackages) && SavedPackages && SavedPackages->Num() == 0);

	const FString ObjectPath = FString::Printf(TEXT("%s.%s"), *DestPath, *FPackageName::GetShortName(DestPath));
	UCurveFloat* Curve = FindObject<UCurveFloat>(nullptr, *ObjectPath);
	if (!TestNotNull(TEXT("extracted curve asset"), Curve))
	{
		return false;
	}
	TestEqual(TEXT("all keys copied"), Curve->FloatCurve.GetNumKeys(), 3);
	TestEqual(TEXT("default copied"), Curve->FloatCurve.GetDefaultValue(), 0.5f);
	{
		const TArray<FRichCurveKey>& Keys = Curve->FloatCurve.GetConstRefOfKeys();
		TestEqual(TEXT("user tangent copied"), Keys[0].LeaveTangent, 2.5f);
		TestEqual(TEXT("user arrive tangent copied"), Keys[0].ArriveTangent, -1.5f);
		TestEqual(TEXT("break tangent copied"), Keys[1].LeaveTangent, 3.0f);
	}
	TestTrue(TEXT("extracted package is dirty on save:false"), Curve->GetOutermost()->IsDirty());
	TestTrue(TEXT("source Blueprint is dirty after retarget"), Fixture.Blueprint->GetOutermost()->IsDirty());

	UTimelineTemplate* Timeline = Fixture.Blueprint->FindTimelineTemplateByVariableName(TEXT("BounceTimeline"));
	if (!TestNotNull(TEXT("timeline template"), Timeline))
	{
		return false;
	}
	if (TestTrue(TEXT("float track"), Timeline->FloatTracks.Num() == 1))
	{
		TestTrue(TEXT("track points at the extracted asset"), Timeline->FloatTracks[0].CurveFloat.Get() == Curve);
		TestTrue(TEXT("track is external"), Timeline->FloatTracks[0].bIsExternalCurve);
	}

	TSharedPtr<FJsonObject> GetParams = MakeShared<FJsonObject>();
	GetParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
	GetParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
	const FCortexCommandResult Read = Router.Execute(TEXT("blueprint.get_timeline"), GetParams);
	if (TestTrue(TEXT("get_timeline after retarget"), Read.bSuccess))
	{
		const TArray<TSharedPtr<FJsonValue>>* Timelines = nullptr;
		Read.Data->TryGetArrayField(TEXT("timelines"), Timelines);
		if (Timelines && Timelines->Num() == 1)
		{
			const TArray<TSharedPtr<FJsonValue>>* Tracks = nullptr;
			(*Timelines)[0]->AsObject()->TryGetArrayField(TEXT("tracks"), Tracks);
			if (Tracks && Tracks->Num() == 1)
			{
				TestEqual(TEXT("external curve path"), (*Tracks)[0]->AsObject()->GetStringField(TEXT("external_curve_path")), ObjectPath);
			}
		}
	}

	const FCortexCommandResult Existing = Router.Execute(TEXT("blueprint.extract_timeline_curve"), ExtractParams);
	TestFalse(TEXT("existing destination refused"), Existing.bSuccess);
	TestEqual(TEXT("existing destination code"), Existing.ErrorCode, FString(CortexErrorCodes::AssetAlreadyExists));

	// save:true persists the new asset even without a retarget.
	{
		const FString SavedPath = Fixture.CurvePath(TEXT("Curve_Saved"));
		TSharedPtr<FJsonObject> SaveParams = MakeShared<FJsonObject>();
		SaveParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
		SaveParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
		SaveParams->SetStringField(TEXT("track_name"), TEXT("ZOffset"));
		SaveParams->SetStringField(TEXT("dest_path"), SavedPath);
		SaveParams->SetBoolField(TEXT("save"), true);
		const FCortexCommandResult Saved = Router.Execute(TEXT("blueprint.extract_timeline_curve"), SaveParams);
		if (TestTrue(*FString::Printf(TEXT("save:true extraction succeeds (%s: %s)"), *Saved.ErrorCode, *Saved.ErrorMessage), Saved.bSuccess))
		{
			TestTrue(TEXT("saved flag"), Saved.Data->GetBoolField(TEXT("saved")));
			const TArray<TSharedPtr<FJsonValue>>* SavedList = nullptr;
			TestTrue(TEXT("saved package listed"),
				Saved.Data->TryGetArrayField(TEXT("saved_packages"), SavedList) && SavedList && SavedList->Num() == 1);
			TestTrue(TEXT("saved file exists"), FPackageName::DoesPackageExist(SavedPath));
		}
	}

	// Vector and color tracks extract to their own curve asset classes.
	{
		FTTVectorTrack Track;
		Track.SetTrackName(FName(TEXT("Offset")), Timeline);
		UCurveVector* VectorCurve = NewObject<UCurveVector>(Fixture.Blueprint, NAME_None, RF_Transactional);
		VectorCurve->FloatCurves[0].AddKey(0.0f, 1.0f);
		VectorCurve->FloatCurves[1].AddKey(0.0f, 2.0f);
		VectorCurve->FloatCurves[2].AddKey(0.0f, 3.0f);
		Track.CurveVector = VectorCurve;
		Timeline->VectorTracks.Add(Track);

		TSharedPtr<FJsonObject> VectorParams = MakeShared<FJsonObject>();
		VectorParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
		VectorParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
		VectorParams->SetStringField(TEXT("track_name"), TEXT("Offset"));
		VectorParams->SetStringField(TEXT("dest_path"), Fixture.CurvePath(TEXT("Curve_Vector")));
		VectorParams->SetBoolField(TEXT("retarget"), true);
		const FCortexCommandResult VectorResult = Router.Execute(TEXT("blueprint.extract_timeline_curve"), VectorParams);
		if (TestTrue(*FString::Printf(TEXT("vector extraction succeeds (%s: %s)"), *VectorResult.ErrorCode, *VectorResult.ErrorMessage), VectorResult.bSuccess))
		{
			const FString VectorObjectPath = FString::Printf(TEXT("%s.%s"), *Fixture.CurvePath(TEXT("Curve_Vector")), TEXT("Curve_Vector"));
			UCurveVector* ExtractedVector = FindObject<UCurveVector>(nullptr, *VectorObjectPath);
			if (TestNotNull(TEXT("extracted vector curve"), ExtractedVector))
			{
				TestEqual(TEXT("vector X keys copied"), ExtractedVector->FloatCurves[0].GetNumKeys(), 1);
				TestTrue(TEXT("vector track retargeted"), Timeline->VectorTracks[0].CurveVector.Get() == ExtractedVector);
			}
		}
	}
	{
		FTTLinearColorTrack Track;
		Track.SetTrackName(FName(TEXT("Tint")), Timeline);
		UCurveLinearColor* ColorCurve = NewObject<UCurveLinearColor>(Fixture.Blueprint, NAME_None, RF_Transactional);
		for (int32 Channel = 0; Channel < 4; ++Channel)
		{
			// UCurveLinearColor's editor constructor seeds black/white keys; start from the test's one key.
			ColorCurve->FloatCurves[Channel].Reset();
			ColorCurve->FloatCurves[Channel].AddKey(0.0f, static_cast<float>(Channel));
		}
		Track.CurveLinearColor = ColorCurve;
		Timeline->LinearColorTracks.Add(Track);

		TSharedPtr<FJsonObject> ColorParams = MakeShared<FJsonObject>();
		ColorParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
		ColorParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
		ColorParams->SetStringField(TEXT("track_name"), TEXT("Tint"));
		ColorParams->SetStringField(TEXT("dest_path"), Fixture.CurvePath(TEXT("Curve_Color")));
		const FCortexCommandResult ColorResult = Router.Execute(TEXT("blueprint.extract_timeline_curve"), ColorParams);
		if (TestTrue(*FString::Printf(TEXT("color extraction succeeds (%s: %s)"), *ColorResult.ErrorCode, *ColorResult.ErrorMessage), ColorResult.bSuccess))
		{
			const FString ColorObjectPath = FString::Printf(TEXT("%s.%s"), *Fixture.CurvePath(TEXT("Curve_Color")), TEXT("Curve_Color"));
			UCurveLinearColor* ExtractedColor = FindObject<UCurveLinearColor>(nullptr, *ColorObjectPath);
			if (TestNotNull(TEXT("extracted color curve"), ExtractedColor))
			{
				TestEqual(TEXT("color A keys copied"), ExtractedColor->FloatCurves[3].GetNumKeys(), 1);
			}
		}
	}

	// Event tracks extract as a UCurveFloat marked bIsEventCurve so the editor keeps classifying it.
	FTTEventTrack EventTrack;
	EventTrack.SetTrackName(FName(TEXT("OnEvent")), Timeline);
	UCurveFloat* EventCurve = NewObject<UCurveFloat>(Fixture.Blueprint, NAME_None, RF_Transactional);
	EventCurve->FloatCurve.AddKey(0.5f, 1.0f);
	EventTrack.CurveKeys = EventCurve;
	Timeline->EventTracks.Add(EventTrack);

	TSharedPtr<FJsonObject> EventParams = MakeShared<FJsonObject>();
	EventParams->SetStringField(TEXT("asset_path"), Fixture.AssetPath());
	EventParams->SetStringField(TEXT("timeline_name"), TEXT("BounceTimeline"));
	EventParams->SetStringField(TEXT("track_name"), TEXT("OnEvent"));
	EventParams->SetStringField(TEXT("dest_path"), Fixture.CurvePath(TEXT("Curve_Event")));
	EventParams->SetBoolField(TEXT("retarget"), true);
	const FCortexCommandResult EventExtracted = Router.Execute(TEXT("blueprint.extract_timeline_curve"), EventParams);
	if (TestTrue(*FString::Printf(TEXT("event extraction succeeds (%s: %s)"), *EventExtracted.ErrorCode, *EventExtracted.ErrorMessage), EventExtracted.bSuccess))
	{
		const FString EventObjectPath = FString::Printf(TEXT("%s.%s"), *Fixture.CurvePath(TEXT("Curve_Event")), TEXT("Curve_Event"));
		UCurveFloat* ExtractedEvent = FindObject<UCurveFloat>(nullptr, *EventObjectPath);
		if (TestNotNull(TEXT("extracted event curve"), ExtractedEvent))
		{
			TestTrue(TEXT("event curve flag preserved"), ExtractedEvent->bIsEventCurve);
			TestTrue(TEXT("event track retargeted"), Timeline->EventTracks[0].CurveKeys.Get() == ExtractedEvent);
			TestTrue(TEXT("event track is external"), Timeline->EventTracks[0].bIsExternalCurve);
		}
	}
	return true;
}

#endif
