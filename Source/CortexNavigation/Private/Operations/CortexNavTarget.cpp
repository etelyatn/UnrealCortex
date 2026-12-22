#include "Operations/CortexNavTarget.h"

#include "CortexCommandRouter.h"
#include "Operations/CortexNavParams.h"
#include "CortexPIEUtils.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "Misc/PackageName.h"
#include "NavFilters/NavigationQueryFilter.h"
#include "NavigationData.h"
#include "NavigationSystem.h"
#include "UObject/UObjectGlobals.h"

namespace
{
	UWorld* FindEditorWorld()
	{
		if (GEngine == nullptr)
		{
			return nullptr;
		}
		UWorld* PreviewFallback = nullptr;
		for (const FWorldContext& Context : GEngine->GetWorldContexts())
		{
			if (Context.WorldType == EWorldType::Editor && Context.World() != nullptr)
			{
				return Context.World();
			}
			if (Context.WorldType == EWorldType::EditorPreview && Context.World() != nullptr && PreviewFallback == nullptr)
			{
				PreviewFallback = Context.World();
			}
		}
		return PreviewFallback;
	}

	UClass* ResolveFilterClass(const FString& Name)
	{
		if (Name.StartsWith(TEXT("/Script/")))
		{
			return FindObject<UClass>(nullptr, *Name);
		}
		if (Name.StartsWith(TEXT("/")))
		{
			// Blueprint generated class path. Guard the load so an absent package never reaches StaticLoadClass (SkipPackage warnings).
			const FString PackageName = FPackageName::ObjectPathToPackageName(Name);
			if (!FPackageName::DoesPackageExist(PackageName) && FindPackage(nullptr, *PackageName) == nullptr)
			{
				return nullptr;
			}
			return StaticLoadClass(UNavigationQueryFilter::StaticClass(), nullptr, *Name);
		}
		return FindFirstObject<UClass>(*Name, EFindFirstObjectOptions::NativeFirst);
	}

	FString SupportedAgentList(const UNavigationSystemV1& NavSys)
	{
		TArray<FString> Names;
		for (const FNavDataConfig& Config : NavSys.GetSupportedAgents())
		{
			if (Config.IsValid())
			{
				Names.Add(Config.Name.ToString());
			}
		}
		return Names.Num() > 0 ? FString::Join(Names, TEXT(", ")) : FString(TEXT("(none)"));
	}
}

bool FCortexNavTargetResolver::ResolveWorld(
	const TSharedPtr<FJsonObject>& Params,
	FCortexNavWorld& OutWorld,
	FCortexCommandResult& OutError)
{
	FString Mode = TEXT("auto");
	bool bPresent = false;
	if (!CortexNavParams::ParseOptionalString(Params, TEXT("world"), Mode, bPresent, OutError))
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue,
			TEXT("world must be 'auto', 'editor' or 'pie'"));
		return false;
	}
	if (!bPresent)
	{
		Mode = TEXT("auto");
	}

	const bool bAuto = Mode.Equals(TEXT("auto"), ESearchCase::IgnoreCase);
	const bool bEditor = Mode.Equals(TEXT("editor"), ESearchCase::IgnoreCase);
	const bool bPie = Mode.Equals(TEXT("pie"), ESearchCase::IgnoreCase);
	if (!bAuto && !bEditor && !bPie)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue,
			FString::Printf(TEXT("world must be 'auto', 'editor' or 'pie', got '%s'"), *Mode));
		return false;
	}

	if (bPie || bAuto)
	{
		if (UWorld* PlayWorld = FCortexPIEUtils::GetPIEWorld())
		{
			OutWorld.World = PlayWorld;
			OutWorld.Label = TEXT("pie");
			return true;
		}
		if (bPie)
		{
			OutError = FCortexPIEUtils::PIENotActiveError();
			return false;
		}
	}

	UWorld* EditorWorld = FindEditorWorld();
	if (EditorWorld == nullptr)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("Editor world is not available"));
		return false;
	}
	OutWorld.World = EditorWorld;
	OutWorld.Label = TEXT("editor");
	return true;
}

bool FCortexNavTargetResolver::ResolveTarget(
	UWorld& World,
	const FString& WorldLabel,
	const TSharedPtr<FJsonObject>& Params,
	FCortexNavTarget& OutTarget,
	FCortexCommandResult& OutError)
{
	OutTarget = FCortexNavTarget();
	OutTarget.World = &World;
	OutTarget.WorldLabel = WorldLabel;

	FString AgentName;
	bool bAgentPresent = false;
	if (!CortexNavParams::ParseOptionalString(Params, TEXT("agent"), AgentName, bAgentPresent, OutError))
	{
		return false;
	}

	FString FilterName;
	bool bFilterPresent = false;
	if (!CortexNavParams::ParseOptionalString(Params, TEXT("query_filter"), FilterName, bFilterPresent, OutError))
	{
		return false;
	}

	TSubclassOf<UNavigationQueryFilter> FilterClass;
	if (bFilterPresent)
	{
		UClass* Resolved = ResolveFilterClass(FilterName);
		if (Resolved == nullptr || !Resolved->IsChildOf(UNavigationQueryFilter::StaticClass()))
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(
					TEXT("query_filter '%s' is not a UNavigationQueryFilter class (use a native class name, /Script/... path or Blueprint generated class path)"),
					*FilterName));
			return false;
		}
		FilterClass = Resolved;
	}

	OutTarget.AgentName = AgentName;
	OutTarget.NavSys = FNavigationSystem::GetCurrent<UNavigationSystemV1>(&World);
	if (OutTarget.NavSys == nullptr)
	{
		// Without a navigation system the agent name cannot be validated; the query answers no_nav_data.
		return true;
	}

	if (bAgentPresent)
	{
		bool bKnownAgent = false;
		for (const FNavDataConfig& Config : OutTarget.NavSys->GetSupportedAgents())
		{
			if (Config.IsValid() && Config.Name.ToString().Equals(AgentName, ESearchCase::IgnoreCase))
			{
				AgentName = Config.Name.ToString();
				bKnownAgent = true;
				break;
			}
		}
		if (!bKnownAgent)
		{
			OutError = FCortexCommandRouter::Error(
				CortexErrorCodes::InvalidValue,
				FString::Printf(
					TEXT("Unknown agent '%s'; supported agents: %s"),
					*AgentName,
					*SupportedAgentList(*OutTarget.NavSys)));
			return false;
		}
		OutTarget.AgentName = AgentName;
		OutTarget.NavData = OutTarget.NavSys->GetNavDataForAgentName(FName(*AgentName));
	}
	else
	{
		OutTarget.NavData = OutTarget.NavSys->GetDefaultNavDataInstance(FNavigationSystem::DontCreate);
		if (OutTarget.NavData != nullptr)
		{
			OutTarget.AgentName = OutTarget.NavData->GetConfig().Name.ToString();
		}
	}

	if (OutTarget.NavData != nullptr && !IsValid(OutTarget.NavData))
	{
		OutTarget.NavData = nullptr;
	}
	if (OutTarget.NavData != nullptr && bFilterPresent)
	{
		OutTarget.Filter = UNavigationQueryFilter::GetQueryFilter(*OutTarget.NavData, FilterClass);
	}
	return true;
}

bool FCortexNavTargetResolver::IsBuilding(UNavigationSystemV1& NavSys)
{
	return NavSys.HasDirtyAreasQueued() || NavSys.IsNavigationBuildInProgress();
}
