#pragma once

#include "CoreMinimal.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Bool.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Object.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Vector.h"
#include "BehaviorTree/BlackboardData.h"
#include "CortexAICommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "EnvironmentQuery/EnvQuery.h"
#include "GameFramework/Actor.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "PackageTools.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

namespace CortexAITest
{
	inline TSharedPtr<FJsonObject> Params()
	{
		return MakeShared<FJsonObject>();
	}

	inline TSharedPtr<FJsonObject> AssetParams(const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Result = Params();
		Result->SetStringField(TEXT("asset_path"), AssetPath);
		return Result;
	}

	inline FString String(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	inline bool Bool(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		bool bValue = false;
		return Object.IsValid() && Object->TryGetBoolField(Field, bValue) && bValue;
	}

	inline int32 Int(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		int32 Value = -1;
		if (Object.IsValid())
		{
			Object->TryGetNumberField(Field, Value);
		}
		return Value;
	}

	inline TSharedPtr<FJsonObject> Object(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Field)
	{
		const TSharedPtr<FJsonObject>* Value = nullptr;
		return Parent.IsValid() && Parent->TryGetObjectField(Field, Value) && Value ? *Value : nullptr;
	}

	inline TArray<TSharedPtr<FJsonObject>> Objects(const TSharedPtr<FJsonObject>& Parent, const TCHAR* Field)
	{
		TArray<TSharedPtr<FJsonObject>> Result;
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (Parent.IsValid() && Parent->TryGetArrayField(Field, Values) && Values)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Values)
			{
				Result.Add(Value->AsObject());
			}
		}
		return Result;
	}

	inline TSharedPtr<FJsonObject> FindByName(const TArray<TSharedPtr<FJsonObject>>& Entries, const FString& Name)
	{
		for (const TSharedPtr<FJsonObject>& Entry : Entries)
		{
			if (String(Entry, TEXT("name")) == Name)
			{
				return Entry;
			}
		}
		return nullptr;
	}

	/** Router plus the temporary assets one test created; everything is garbage-marked on exit. */
	class FFixture
	{
	public:
		FFixture()
			: Root(FString::Printf(TEXT("/Game/Temp/CortexAITest_%s"), *FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)))
		{
			Router.RegisterDomain(TEXT("ai"), TEXT("Cortex AI"), TEXT("1.0.0"), MakeShared<FCortexAICommandHandler>());
		}

		~FFixture()
		{
			if (GEditor)
			{
				// Drop undo references before the assets are marked as garbage.
				GEditor->ResetTransaction(NSLOCTEXT("CortexAITest", "Reset", "Cortex AI test cleanup"));
			}
			for (const FString& Path : Paths)
			{
				if (UPackage* Package = FindPackage(nullptr, *FPackageName::ObjectPathToPackageName(Path)))
				{
					Package->SetDirtyFlag(false);
					ForEachObjectWithPackage(Package, [](UObject* Inner)
					{
						Inner->ClearFlags(RF_Public | RF_Standalone);
						Inner->MarkAsGarbage();
						return true;
					});
				}
			}
		}

		FCortexCommandResult Run(const TCHAR* Command, const TSharedPtr<FJsonObject>& CommandParams)
		{
			return Router.Execute(FString::Printf(TEXT("ai.%s"), Command), CommandParams);
		}

		template <typename T>
		T* NewAsset(const TCHAR* Name)
		{
			const FString PackageName = Root / Name;
			UPackage* Package = CreatePackage(*PackageName);
			T* Asset = NewObject<T>(Package, FName(Name), RF_Public | RF_Standalone | RF_Transactional);
			Paths.Add(Asset->GetPathName());
			FAssetRegistryModule::AssetCreated(Asset);
			return Asset;
		}

		void Track(const UObject* Asset)
		{
			Paths.Add(Asset->GetPathName());
		}

		template <typename T>
		static T* AddKey(UBlackboardData* Blackboard, const TCHAR* Name)
		{
			FBlackboardEntry& Entry = Blackboard->Keys.AddDefaulted_GetRef();
			Entry.EntryName = Name;
			T* KeyType = NewObject<T>(Blackboard);
			Entry.KeyType = KeyType;
			Blackboard->UpdateKeyIDs();
			return KeyType;
		}

		static void AddActorKey(UBlackboardData* Blackboard, const TCHAR* Name)
		{
			AddKey<UBlackboardKeyType_Object>(Blackboard, Name)->BaseClass = AActor::StaticClass();
		}

		/** Fingerprint of a tree, blackboard or query as a caller would obtain it. */
		TSharedPtr<FJsonObject> Fingerprint(const UObject* Asset)
		{
			const TCHAR* Command = Asset->IsA<UBlackboardData>() ? TEXT("get_blackboard")
				: Asset->IsA<UEnvQuery>() ? TEXT("get_query") : TEXT("get_tree");
			const FCortexCommandResult Result = Run(Command, AssetParams(Asset->GetPathName()));
			return Object(Result.Data, TEXT("fingerprint"));
		}

		/** Params for a write against Asset with its current fingerprint. */
		TSharedPtr<FJsonObject> WriteParams(const UObject* Asset)
		{
			TSharedPtr<FJsonObject> Result = AssetParams(Asset->GetPathName());
			Result->SetObjectField(TEXT("expected_fingerprint"), Fingerprint(Asset));
			return Result;
		}

		static bool Save(UObject* Asset)
		{
			UPackage* Package = Asset->GetOutermost();
			FSavePackageArgs Args;
			Args.TopLevelFlags = RF_Public | RF_Standalone;
			Args.SaveFlags = SAVE_NoError;
			return UPackage::SavePackage(
				Package,
				Asset,
				*FPackageName::LongPackageNameToFilename(Package->GetName(), FPackageName::GetAssetPackageExtension()),
				Args);
		}

		static bool Unload(const TArray<FString>& PackageNames)
		{
			TArray<UPackage*> Packages;
			for (const FString& PackageName : PackageNames)
			{
				if (UPackage* Package = FindPackage(nullptr, *PackageName))
				{
					Packages.Add(Package);
				}
			}
			if (GEditor)
			{
				GEditor->ResetTransaction(NSLOCTEXT("CortexAITest", "Unload", "Cortex AI test unload"));
			}
			return UPackageTools::UnloadPackages(Packages);
		}

		const FString Root;
		FCortexCommandRouter Router;

	private:
		TArray<FString> Paths;
	};
}

#endif // WITH_DEV_AUTOMATION_TESTS
