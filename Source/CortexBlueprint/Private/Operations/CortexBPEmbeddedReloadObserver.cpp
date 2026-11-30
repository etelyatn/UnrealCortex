#include "Operations/CortexBPEmbeddedReloadObserver.h"

#include "Components/Widget.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Blueprint.h"
#include "Operations/CortexBPEmbeddedTemplates.h"
#include "Operations/CortexBPWidgetUtils.h"
#include "UObject/UObjectGlobals.h"

TSharedPtr<FCortexAssetReloadObserver> FCortexBPEmbeddedReloadObserver::Create()
{
	return MakeShared<FCortexBPEmbeddedReloadObserver>();
}

void FCortexBPEmbeddedReloadObserver::CaptureBeforeReload(const TArray<FString>& AssetObjectPaths)
{
	Watches.Reset();
	for (const FString& AssetPath : AssetObjectPaths)
	{
		// core.reload_asset resolved and loaded the asset before calling the observer; never load here.
		UBlueprint* Blueprint = FindObject<UBlueprint>(nullptr, *AssetPath);
		if (Blueprint == nullptr)
		{
			continue;
		}
		const FCortexBPEmbeddedTemplates::FPreState State = FCortexBPEmbeddedTemplates::Capture(Blueprint);
		if (!State.bApplicable)
		{
			continue;
		}
		for (const TPair<FString, TSet<FName>>& Pair : State.FollowsDefault)
		{
			int32 Separator = INDEX_NONE;
			Pair.Key.FindLastChar(TEXT('|'), Separator);
			if (Separator == INDEX_NONE)
			{
				continue;
			}
			Watches.Add({AssetPath, Pair.Key.Left(Separator), Pair.Key.Mid(Separator + 1)});
		}
	}
	Watches.Sort([](const FWatch& A, const FWatch& B)
	{
		if (A.ReloadedAsset != B.ReloadedAsset) { return A.ReloadedAsset < B.ReloadedAsset; }
		if (A.OuterAsset != B.OuterAsset) { return A.OuterAsset < B.OuterAsset; }
		return A.WidgetName < B.WidgetName;
	});
}

TSharedPtr<FJsonObject> FCortexBPEmbeddedReloadObserver::BuildAfterReloadReport()
{
	TArray<FWatch> Missing;
	for (const FWatch& Watch : Watches)
	{
		UBlueprint* Outer = FindObject<UBlueprint>(nullptr, *Watch.OuterAsset);
		if (Outer == nullptr)
		{
			// The owner itself is unloaded: nothing in this session can be compiled or saved.
			continue;
		}
		bool bFound = false;
		for (const UWidget* Widget : CortexBPWidgetUtils::CollectWidgets(Outer))
		{
			if (Widget != nullptr && Widget->GetName() == Watch.WidgetName)
			{
				bFound = true;
				break;
			}
		}
		if (!bFound)
		{
			Missing.Add(Watch);
		}
	}
	if (Missing.IsEmpty())
	{
		return nullptr;
	}

	TArray<TSharedPtr<FJsonValue>> Owners;
	for (const FWatch& Watch : Missing)
	{
		TSharedRef<FJsonObject> Owner = MakeShared<FJsonObject>();
		Owner->SetStringField(TEXT("reloaded_asset"), Watch.ReloadedAsset);
		Owner->SetStringField(TEXT("asset_path"), Watch.OuterAsset);
		Owner->SetStringField(TEXT("widget_name"), Watch.WidgetName);
		Owner->SetBoolField(TEXT("null"), true);
		Owners.Add(MakeShared<FJsonValueObject>(Owner));
	}

	TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
	Report->SetArrayField(TEXT("owners"), Owners);
	Report->SetNumberField(TEXT("null_count"), Missing.Num());
	return Report;
}
