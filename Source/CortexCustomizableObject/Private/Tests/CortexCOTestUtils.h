#pragma once

#include "AssetRegistry/AssetRegistryModule.h"
#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTypes.h"
#include "DirectoryWatcherModule.h"
#include "IDirectoryWatcher.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraph.h"
#include "EdGraph/EdGraphNode.h"
#include "Factories/Factory.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Modules/ModuleManager.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCOE/CustomizableObjectFactory.h"
#include "Operations/CortexCOAsset.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UnrealType.h"

namespace CortexCOTest
{
	inline FString MakeFolder()
	{
		return FString::Printf(TEXT("/Game/Temp/CortexCustomizableObjectTest_%s"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(12));
	}

	inline TSharedPtr<FJsonObject> MakeJson()
	{
		return MakeShared<FJsonObject>();
	}

	inline FCortexCommandResult Run(
		FCortexCustomizableObjectCommandHandler& Handler,
		const TCHAR* Command,
		const TSharedPtr<FJsonObject>& Params)
	{
		return Handler.Execute(Command, Params, nullptr);
	}

	inline FString Serialize(const TSharedPtr<FJsonObject>& Object)
	{
		if (!Object.IsValid())
		{
			return TEXT("<null>");
		}
		FString Output;
		TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Output);
		FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
		return Output;
	}

	struct FScope
	{
		FString Folder;
		TArray<TStrongObjectPtr<UObject>> Objects;
		TArray<FString> ExtraPackages;

		explicit FScope(FString InFolder)
			: Folder(MoveTemp(InFolder))
		{
		}

		~FScope()
		{
			Cleanup();
		}

		void Track(UObject* Object)
		{
			if (Object != nullptr)
			{
				Objects.Emplace(Object);
			}
		}

		void TrackPackage(const FString& PackageName)
		{
			ExtraPackages.AddUnique(PackageName);
		}

		void Cleanup()
		{
			TSet<FString> Packages;
			for (TStrongObjectPtr<UObject>& Ptr : Objects)
			{
				if (UObject* Object = Ptr.Get())
				{
					Packages.Add(Object->GetOutermost()->GetName());
					FAssetRegistryModule::AssetDeleted(Object);
					Object->MarkAsGarbage();
				}
			}
			for (const FString& PackageName : ExtraPackages)
			{
				Packages.Add(PackageName);
			}
			for (const FString& PackageName : Packages)
			{
				if (UPackage* Package = FindPackage(nullptr, *PackageName))
				{
					Package->MarkAsGarbage();
				}
			}
			Objects.Reset();
			ExtraPackages.Reset();
			if (!Folder.IsEmpty())
			{
				const FString Directory = FPackageName::LongPackageNameToFilename(Folder, TEXT(""));
				if (!Directory.IsEmpty())
				{
					// Baked packages may have been saved just now: deliver their directory-watcher events while
					// the files exist, or the asset registry later warns that it cannot open them.
					FModuleManager::LoadModuleChecked<FDirectoryWatcherModule>(TEXT("DirectoryWatcher")).Get()->Tick(0.f);
					IAssetRegistry::GetChecked().WaitForCompletion();
					IFileManager::Get().DeleteDirectory(*Directory, false, true);
				}
				Folder.Reset();
			}
		}
	};

	inline UCustomizableObject* CreateCustomizableObject(
		FScope& Scope,
		const FString& Folder,
		const FString& Name)
	{
		const FString PackagePath = FString::Printf(TEXT("%s/%s"), *Folder, *Name);
		UPackage* Package = CreatePackage(*PackagePath);
		UFactory* Factory = NewObject<UFactory>(GetTransientPackage(), UCustomizableObjectFactory::StaticClass(), NAME_None, RF_Transient);
		if (Factory == nullptr)
		{
			return nullptr;
		}
		UCustomizableObject* Object = Cast<UCustomizableObject>(Factory->FactoryCreateNew(
			UCustomizableObject::StaticClass(), Package, FName(*Name), RF_Public | RF_Standalone, nullptr, nullptr));
		if (Object != nullptr)
		{
			FAssetRegistryModule::AssetCreated(Object);
			Package->MarkPackageDirty();
			Scope.Track(Object);
		}
		return Object;
	}

	inline UCustomizableObjectInstance* CreateInstance(
		FScope& Scope,
		UCustomizableObject* Object,
		const FString& Folder,
		const FString& Name)
	{
		if (Object == nullptr)
		{
			return nullptr;
		}
		const FString PackagePath = FString::Printf(TEXT("%s/%s"), *Folder, *Name);
		UPackage* Package = CreatePackage(*PackagePath);
		UCustomizableObjectInstance* Instance = NewObject<UCustomizableObjectInstance>(
			Package, FName(*Name), RF_Public | RF_Standalone);
		if (Instance != nullptr)
		{
			Instance->SetObject(Object);
			FAssetRegistryModule::AssetCreated(Instance);
			Scope.Track(Instance);
		}
		return Instance;
	}

	inline bool SetParentObjectViaReflection(UCustomizableObject* Child, UCustomizableObject* Parent)
	{
		if (Child == nullptr || Parent == nullptr)
		{
			return false;
		}
		UEdGraphNode* BaseNode = CortexCO::FindBaseObjectNode(Child);
		if (BaseNode == nullptr)
		{
			return false;
		}
		FObjectProperty* ParentProperty = FindFProperty<FObjectProperty>(BaseNode->GetClass(), TEXT("ParentObject"));
		if (ParentProperty == nullptr || !ParentProperty->PropertyClass->IsChildOf(UCustomizableObject::StaticClass()))
		{
			return false;
		}
		ParentProperty->SetObjectPropertyValue_InContainer(BaseNode, Parent);
		return true;
	}

	inline TSharedPtr<FJsonObject> FindGroup(
		const TSharedPtr<FJsonObject>& GraphData,
		const FString& GroupName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Groups = nullptr;
		if (!GraphData.IsValid() || !GraphData->TryGetArrayField(TEXT("groups"), Groups) || Groups == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Groups)
		{
			const TSharedPtr<FJsonObject> Group = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Name;
			if (Group.IsValid() && Group->TryGetStringField(TEXT("name"), Name) && Name == GroupName)
			{
				return Group;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> ReadGraph(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Result = Run(Handler, TEXT("get_graph"), Params);
		Test.TestTrue(*FString::Printf(TEXT("get_graph succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> FingerprintOf(const TSharedPtr<FJsonObject>& GraphData)
	{
		const TSharedPtr<FJsonObject>* Fingerprint = nullptr;
		if (GraphData.IsValid() && GraphData->TryGetObjectField(TEXT("fingerprint"), Fingerprint) && Fingerprint != nullptr)
		{
			return *Fingerprint;
		}
		return nullptr;
	}

	inline const TArray<TSharedPtr<FJsonValue>>* ArrayField(const TSharedPtr<FJsonObject>& Data, const TCHAR* Field)
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Data.IsValid() || !Data->TryGetArrayField(Field, Values))
		{
			return nullptr;
		}
		return Values;
	}

	inline TSharedPtr<FJsonObject> FindNodeByClass(
		const TSharedPtr<FJsonObject>& GraphData,
		const FString& ClassSubstring,
		bool bBase = false)
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = ArrayField(GraphData, TEXT("nodes"));
		if (Nodes == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			FString ClassName;
			bool bIsBase = false;
			if (!Node.IsValid() || !Node->TryGetStringField(TEXT("class"), ClassName))
			{
				continue;
			}
			Node->TryGetBoolField(TEXT("is_base"), bIsBase);
			if (bBase != bIsBase)
			{
				continue;
			}
			if (ClassName.Contains(ClassSubstring))
			{
				return Node;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> FindNodeByName(
		const TSharedPtr<FJsonObject>& GraphData,
		const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = ArrayField(GraphData, TEXT("nodes"));
		if (Nodes == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Candidate;
			if (Node.IsValid() && Node->TryGetStringField(TEXT("name"), Candidate) && Candidate == Name)
			{
				return Node;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> FindPin(
		const TSharedPtr<FJsonObject>& Node,
		const TCHAR* Direction,
		const FString& Category,
		bool bRequireNotHidden = false)
	{
		if (!Node.IsValid())
		{
			return nullptr;
		}
		const TArray<TSharedPtr<FJsonValue>>* Pins = ArrayField(Node, TEXT("pins"));
		if (Pins == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Pins)
		{
			const TSharedPtr<FJsonObject> Pin = Value.IsValid() ? Value->AsObject() : nullptr;
			FString PinDirection;
			FString PinCategory;
			bool bHidden = false;
			if (!Pin.IsValid()
				|| !Pin->TryGetStringField(TEXT("direction"), PinDirection)
				|| !Pin->TryGetStringField(TEXT("category"), PinCategory))
			{
				continue;
			}
			Pin->TryGetBoolField(TEXT("hidden"), bHidden);
			if (PinDirection == Direction && PinCategory == Category && (!bRequireNotHidden || !bHidden))
			{
				return Pin;
			}
		}
		return nullptr;
	}

	inline FString PinAddress(const TSharedPtr<FJsonObject>& Pin)
	{
		FString Address;
		if (Pin.IsValid())
		{
			Pin->TryGetStringField(TEXT("address"), Address);
		}
		return Address;
	}

	inline FString NodeName(const TSharedPtr<FJsonObject>& Node)
	{
		FString Name;
		if (Node.IsValid())
		{
			Node->TryGetStringField(TEXT("name"), Name);
		}
		return Name;
	}

	inline bool SetNodeProps(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const FString& NodeNameValue,
		const TSharedPtr<FJsonObject>& Props,
		const TSharedPtr<FJsonObject>& PinNames,
		const TSharedPtr<FJsonObject>& ExpectedFingerprint = nullptr)
	{
		TSharedPtr<FJsonObject> Fingerprint = ExpectedFingerprint;
		if (!Fingerprint.IsValid())
		{
			Fingerprint = FingerprintOf(ReadGraph(Test, Handler, AssetPath));
		}
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node"), NodeNameValue);
		if (Fingerprint.IsValid())
		{
			Params->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
		}
		if (Props.IsValid())
		{
			Params->SetObjectField(TEXT("props"), Props);
		}
		if (PinNames.IsValid())
		{
			Params->SetObjectField(TEXT("pin_names"), PinNames);
		}
		const FCortexCommandResult Result = Run(Handler, TEXT("set_node_props"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("set_node_props failed for %s: [%s] %s"),
				*NodeNameValue, *Result.ErrorCode, *Result.ErrorMessage));
			return false;
		}
		return true;
	}

	inline FString AddNode(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* ClassName,
		const FString& GroupNodeName = FString(),
		const TSharedPtr<FJsonObject>& Props = nullptr,
		const TSharedPtr<FJsonObject>& PinNames = nullptr)
	{
		const TSharedPtr<FJsonObject> Graph = ReadGraph(Test, Handler, AssetPath);
		if (!Graph.IsValid())
		{
			return FString();
		}
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("class"), ClassName);
		Params->SetObjectField(TEXT("expected_fingerprint"), FingerprintOf(Graph));
		if (!GroupNodeName.IsEmpty())
		{
			Params->SetStringField(TEXT("group"), GroupNodeName);
		}
		const FCortexCommandResult Result = Run(Handler, TEXT("add_node"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("add_node(%s) failed: [%s] %s"),
				ClassName, *Result.ErrorCode, *Result.ErrorMessage));
			return FString();
		}
		const TSharedPtr<FJsonObject>* NodeObj = nullptr;
		TSharedPtr<FJsonObject> Node;
		if (Result.Data.IsValid() && Result.Data->TryGetObjectField(TEXT("node"), NodeObj) && NodeObj != nullptr)
		{
			Node = *NodeObj;
		}
		const FString NewNodeName = NodeName(Node);
		if (NewNodeName.IsEmpty())
		{
			Test.AddError(FString::Printf(TEXT("add_node(%s) returned no node name"), ClassName));
			return FString();
		}
		if (Props.IsValid() || PinNames.IsValid())
		{
			TSharedPtr<FJsonObject> AddFingerprint;
			const TSharedPtr<FJsonObject>* FingerprintObj = nullptr;
			if (Result.Data.IsValid() && Result.Data->TryGetObjectField(TEXT("fingerprint"), FingerprintObj) && FingerprintObj != nullptr)
			{
				AddFingerprint = *FingerprintObj;
			}
			if (!SetNodeProps(Test, Handler, AssetPath, NewNodeName, Props, PinNames, AddFingerprint))
			{
				return FString();
			}
		}
		return NewNodeName;
	}

	inline bool LinkPins(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const FString& FromAddress,
		const FString& ToAddress)
	{
		const TSharedPtr<FJsonObject> Graph = ReadGraph(Test, Handler, AssetPath);
		if (!Graph.IsValid())
		{
			return false;
		}
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("from"), FromAddress);
		Params->SetStringField(TEXT("to"), ToAddress);
		Params->SetObjectField(TEXT("expected_fingerprint"), FingerprintOf(Graph));
		const FCortexCommandResult Result = Run(Handler, TEXT("link"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("link %s -> %s failed: [%s] %s"),
				*FromAddress, *ToAddress, *Result.ErrorCode, *Result.ErrorMessage));
			return false;
		}
		return true;
	}

	inline bool LinkByCategory(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const FString& FromNodeName,
		const FString& FromCategory,
		const FString& ToNodeName,
		const FString& ToCategory)
	{
		const TSharedPtr<FJsonObject> Graph = ReadGraph(Test, Handler, AssetPath);
		const TSharedPtr<FJsonObject> FromNode = FindNodeByName(Graph, FromNodeName);
		const TSharedPtr<FJsonObject> ToNode = FindNodeByName(Graph, ToNodeName);
		const TSharedPtr<FJsonObject> FromPin = FindPin(FromNode, TEXT("output"), FromCategory);
		const TSharedPtr<FJsonObject> ToPin = FindPin(ToNode, TEXT("input"), ToCategory);
		if (!FromPin.IsValid() || !ToPin.IsValid())
		{
			Test.AddError(FString::Printf(TEXT("link category lookup failed: %s.%s (%d) -> %s.%s (%d)"),
				*FromNodeName, *FromCategory, FromPin.IsValid() ? 1 : 0,
				*ToNodeName, *ToCategory, ToPin.IsValid() ? 1 : 0));
			return false;
		}
		return LinkPins(Test, Handler, AssetPath, PinAddress(FromPin), PinAddress(ToPin));
	}

	inline TSharedPtr<FJsonObject> MakePinNames(const FString& Name)
	{
		TSharedPtr<FJsonObject> Names = MakeJson();
		Names->SetStringField(TEXT("Name"), Name);
		return Names;
	}

	inline bool BuildCharacterFixture(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath)
	{
		const TSharedPtr<FJsonObject> InitialGraph = ReadGraph(Test, Handler, AssetPath);
		const TSharedPtr<FJsonObject> BaseNode = FindNodeByClass(InitialGraph, TEXT("CustomizableObjectNodeObject"), true);
		const FString BaseName = NodeName(BaseNode);
		if (BaseName.IsEmpty())
		{
			Test.AddError(TEXT("Base Object node not found"));
			return false;
		}
		if (!SetNodeProps(Test, Handler, AssetPath, BaseName, nullptr, MakePinNames(TEXT("Character"))))
		{
			return false;
		}

		const FString MannyMesh = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");

		// Component node.
		const FString BodyName = AddNode(Test, Handler, AssetPath, TEXT("CONodeComponentSkeletalMesh"));
		if (BodyName.IsEmpty())
		{
			return false;
		}
		TSharedPtr<FJsonObject> BodyProps = MakeJson();
		BodyProps->SetStringField(TEXT("ReferenceSkeletalMesh"), MannyMesh);
		if (!SetNodeProps(Test, Handler, AssetPath, BodyName, BodyProps, MakePinNames(TEXT("Body"))))
		{
			return false;
		}
		if (!LinkByCategory(Test, Handler, AssetPath, BodyName, TEXT("component"), BaseName, TEXT("component")))
		{
			return false;
		}

		// Mesh object make node.
		const FString MakeName = AddNode(Test, Handler, AssetPath, TEXT("CONodeSkeletalMeshObjectMake"), FString(), nullptr, MakePinNames(TEXT("Body")));
		if (MakeName.IsEmpty())
		{
			return false;
		}
		if (!LinkByCategory(Test, Handler, AssetPath, MakeName, TEXT("passThroughSkeletalMesh"), BodyName, TEXT("passThroughSkeletalMesh")))
		{
			return false;
		}

		// Skeletal mesh parameter node.
		const FString ParamName = AddNode(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeSkeletalMeshParameter"));
		if (ParamName.IsEmpty())
		{
			return false;
		}
		TSharedPtr<FJsonObject> ParamProps = MakeJson();
		ParamProps->SetStringField(TEXT("DefaultValue"), MannyMesh);
		ParamProps->SetStringField(TEXT("ReferenceValue"), MannyMesh);
		if (!SetNodeProps(Test, Handler, AssetPath, ParamName, ParamProps, MakePinNames(TEXT("BodyMesh"))))
		{
			return false;
		}
		if (!LinkByCategory(Test, Handler, AssetPath, ParamName, TEXT("skeletalMesh"), MakeName, TEXT("skeletalMesh")))
		{
			return false;
		}

		// Outfit group.
		TSharedPtr<FJsonObject> OneProps = MakeJson();
		OneProps->SetStringField(TEXT("GroupType"), TEXT("COGT_ONE"));
		const FString OutfitName = AddNode(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectGroup"), FString(), OneProps, MakePinNames(TEXT("Outfit")));
		if (OutfitName.IsEmpty())
		{
			return false;
		}
		if (!LinkByCategory(Test, Handler, AssetPath, OutfitName, TEXT("object"), BaseName, TEXT("object")))
		{
			return false;
		}
		const FString CasualName = AddNode(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"), OutfitName, nullptr, MakePinNames(TEXT("Casual")));
		const FString FormalName = AddNode(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"), OutfitName, nullptr, MakePinNames(TEXT("Formal")));
		if (CasualName.IsEmpty() || FormalName.IsEmpty())
		{
			return false;
		}

		// Extras group (toggle).
		TSharedPtr<FJsonObject> ToggleProps = MakeJson();
		ToggleProps->SetStringField(TEXT("GroupType"), TEXT("COGT_TOGGLE"));
		const FString ExtrasName = AddNode(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectGroup"), FString(), ToggleProps, MakePinNames(TEXT("Extras")));
		if (ExtrasName.IsEmpty())
		{
			return false;
		}
		if (!LinkByCategory(Test, Handler, AssetPath, ExtrasName, TEXT("object"), BaseName, TEXT("object")))
		{
			return false;
		}
		const FString HatName = AddNode(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeObjectChild"), ExtrasName, nullptr, MakePinNames(TEXT("Hat")));
		if (HatName.IsEmpty())
		{
			return false;
		}

		// States: an unforced default state (index 0) plus a state with a forced Outfit value.
		TSharedPtr<FJsonObject> DefaultStateObj = MakeJson();
		DefaultStateObj->SetStringField(TEXT("Name"), TEXT("Default"));
		DefaultStateObj->SetArrayField(TEXT("RuntimeParameters"), {});
		DefaultStateObj->SetObjectField(TEXT("ForcedParameterValues"), MakeJson());
		TSharedPtr<FJsonObject> Forced = MakeJson();
		Forced->SetStringField(TEXT("Outfit"), TEXT("Formal"));
		TSharedPtr<FJsonObject> StateObj = MakeJson();
		StateObj->SetStringField(TEXT("Name"), TEXT("FormalState"));
		StateObj->SetArrayField(TEXT("RuntimeParameters"), {});
		StateObj->SetObjectField(TEXT("ForcedParameterValues"), Forced);
		TArray<TSharedPtr<FJsonValue>> States;
		States.Add(MakeShared<FJsonValueObject>(DefaultStateObj));
		States.Add(MakeShared<FJsonValueObject>(StateObj));
		TSharedPtr<FJsonObject> StateProps = MakeJson();
		StateProps->SetArrayField(TEXT("States"), States);
		if (!SetNodeProps(Test, Handler, AssetPath, BaseName, StateProps, nullptr))
		{
			return false;
		}
		return true;
	}

	inline TSharedPtr<FJsonObject> StartCompile(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Result = Run(Handler, TEXT("compile"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("compile failed: [%s] %s"), *Result.ErrorCode, *Result.ErrorMessage));
			return nullptr;
		}
		return Result.Data;
	}

	inline TSharedPtr<FJsonObject> GetJob(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& JobId)
	{
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("job_id"), JobId);
		const FCortexCommandResult Result = Run(Handler, TEXT("get_job"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("get_job(%s) failed: [%s] %s"), *JobId, *Result.ErrorCode, *Result.ErrorMessage));
			return nullptr;
		}
		return Result.Data;
	}

	using FJobDoneCallback = TFunction<void(const TSharedPtr<FJsonObject>& JobSummary)>;

	class FCOJobWaitCommand : public IAutomationLatentCommand
	{
	public:
		FAutomationTestBase* Test;
		TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler;
		FString JobId;
		double DeadlineSeconds;
		FJobDoneCallback OnDone;

		FCOJobWaitCommand(
			FAutomationTestBase* InTest,
			TSharedPtr<FCortexCustomizableObjectCommandHandler> InHandler,
			FString InJobId,
			double InTimeoutSeconds,
			FJobDoneCallback InCallback)
			: Test(InTest)
			, Handler(MoveTemp(InHandler))
			, JobId(MoveTemp(InJobId))
			, DeadlineSeconds(FPlatformTime::Seconds() + InTimeoutSeconds)
			, OnDone(MoveTemp(InCallback))
		{
		}

		bool Update() override
		{
			const TSharedPtr<FJsonObject> Summary = GetJob(*Test, *Handler, JobId);
			if (!Summary.IsValid())
			{
				return true;
			}
			FString Status;
			Summary->TryGetStringField(TEXT("status"), Status);
			const bool bTerminal = Status == TEXT("succeeded") || Status == TEXT("failed");
			const bool bTimedOut = FPlatformTime::Seconds() > DeadlineSeconds;
			if (!bTerminal && !bTimedOut)
			{
				return false;
			}
			if (bTimedOut && !bTerminal)
			{
				Test->AddError(FString::Printf(TEXT("Timed out waiting for job %s (status=%s)"), *JobId, *Status));
			}
			OnDone(Summary);
			return true;
		}
	};

	inline void AddJobWait(
		FAutomationTestBase& Test,
		const TSharedPtr<FCortexCustomizableObjectCommandHandler>& Handler,
		const FString& JobId,
		double TimeoutSeconds,
		FJobDoneCallback Callback)
	{
		Test.AddCommand(new FCOJobWaitCommand(&Test, Handler, JobId, TimeoutSeconds, MoveTemp(Callback)));
	}

	class FCortexCOConditionWaitCommand : public IAutomationLatentCommand
	{
	public:
		FAutomationTestBase* Test;
		FString Label;
		double DeadlineSeconds;
		TFunction<bool()> Condition;
		TFunction<void()> OnDone;

		FCortexCOConditionWaitCommand(
			FAutomationTestBase* InTest,
			FString InLabel,
			double InTimeoutSeconds,
			TFunction<bool()> InCondition,
			TFunction<void()> InOnDone)
			: Test(InTest)
			, Label(MoveTemp(InLabel))
			, DeadlineSeconds(FPlatformTime::Seconds() + InTimeoutSeconds)
			, Condition(MoveTemp(InCondition))
			, OnDone(MoveTemp(InOnDone))
		{
		}

		bool Update() override
		{
			const bool bDone = Condition ? Condition() : true;
			const bool bTimedOut = !bDone && FPlatformTime::Seconds() > DeadlineSeconds;
			if (!bDone && !bTimedOut)
			{
				return false;
			}
			if (bTimedOut)
			{
				Test->AddError(FString::Printf(TEXT("Timed out waiting for %s"), *Label));
			}
			OnDone();
			return true;
		}
	};

	inline void AddConditionWait(
		FAutomationTestBase& Test,
		const FString& Label,
		double TimeoutSeconds,
		TFunction<bool()> Condition,
		TFunction<void()> OnDone)
	{
		Test.AddCommand(new FCortexCOConditionWaitCommand(
			&Test,
			Label,
			TimeoutSeconds,
			MoveTemp(Condition),
			MoveTemp(OnDone)));
	}

	inline TSharedPtr<FJsonObject> GetJobField(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& JobId,
		const TCHAR* Field)
	{
		TSharedPtr<FJsonObject> Params = MakeJson();
		Params->SetStringField(TEXT("job_id"), JobId);
		Params->SetStringField(TEXT("field"), Field);
		const FCortexCommandResult Result = Run(Handler, TEXT("get_job"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("get_job field %s failed: [%s] %s"), Field, *Result.ErrorCode, *Result.ErrorMessage));
			return nullptr;
		}
		return Result.Data;
	}

	inline TSharedPtr<FJsonObject> GetInstanceData(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& InstancePath,
		const TSharedPtr<FJsonObject>& ExtraParams = nullptr)
	{
		TSharedPtr<FJsonObject> Params = ExtraParams.IsValid() ? MakeShared<FJsonObject>(*ExtraParams) : MakeJson();
		Params->SetStringField(TEXT("asset_path"), InstancePath);
		const FCortexCommandResult Result = Run(Handler, TEXT("get_instance"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("get_instance([%s]) failed: [%s] %s"), *InstancePath, *Result.ErrorCode, *Result.ErrorMessage));
			return nullptr;
		}
		return Result.Data;
	}

	inline TSharedPtr<FJsonObject> FindParameter(
		const TSharedPtr<FJsonObject>& InstanceData,
		const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Parameters = ArrayField(InstanceData, TEXT("parameters"));
		if (Parameters == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Parameters)
		{
			const TSharedPtr<FJsonObject> Param = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Candidate;
			if (Param.IsValid() && Param->TryGetStringField(TEXT("name"), Candidate) && Candidate == Name)
			{
				return Param;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> FindApplied(
		const TSharedPtr<FJsonObject>& Data,
		const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Applied = ArrayField(Data, TEXT("applied"));
		if (Applied == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Applied)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Candidate;
			if (Entry.IsValid() && Entry->TryGetStringField(TEXT("name"), Candidate) && Candidate == Name)
			{
				return Entry;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> FindIgnored(
		const TSharedPtr<FJsonObject>& Data,
		const FString& Name)
	{
		const TArray<TSharedPtr<FJsonValue>>* Ignored = ArrayField(Data, TEXT("ignored"));
		if (Ignored == nullptr)
		{
			return nullptr;
		}
		for (const TSharedPtr<FJsonValue>& Value : *Ignored)
		{
			const TSharedPtr<FJsonObject> Entry = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Candidate;
			if (Entry.IsValid() && Entry->TryGetStringField(TEXT("name"), Candidate) && Candidate == Name)
			{
				return Entry;
			}
		}
		return nullptr;
	}
}
