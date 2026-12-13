#pragma once

#include "AssetRegistry/AssetRegistryModule.h"
#include "CoreMinimal.h"
#include "CortexMetaSoundCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace CortexMetaSoundTest
{
	inline FString MakeFolder()
	{
		return FString::Printf(TEXT("/Game/Temp/CortexMetaSound_%s"),
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(12));
	}

	inline FString MakeAssetPath(const TCHAR* Name)
	{
		return FString::Printf(TEXT("%s/%s"), *MakeFolder(), Name);
	}

	inline TSharedPtr<FJsonObject> Params()
	{
		return MakeShared<FJsonObject>();
	}

	inline TSharedPtr<FJsonObject> ParamsWithPath(const FString& AssetPath)
	{
		TSharedPtr<FJsonObject> Result = Params();
		Result->SetStringField(TEXT("asset_path"), AssetPath);
		return Result;
	}

	inline void WithFingerprint(
		const TSharedPtr<FJsonObject>& InParams,
		const TSharedPtr<FJsonObject>& Fingerprint)
	{
		InParams->SetObjectField(TEXT("expected_fingerprint"), Fingerprint);
	}

	inline FCortexCommandResult Run(
		FCortexMetaSoundCommandHandler& Handler,
		const TCHAR* Command,
		const TSharedPtr<FJsonObject>& InParams)
	{
		return Handler.Execute(Command, InParams, nullptr);
	}

	inline TSharedPtr<FJsonObject> FingerprintOf(const TSharedPtr<FJsonObject>& Data)
	{
		if (!Data.IsValid())
		{
			return nullptr;
		}
		const TSharedPtr<FJsonObject>* Fingerprint = nullptr;
		if (Data->TryGetObjectField(TEXT("fingerprint"), Fingerprint) && Fingerprint != nullptr)
		{
			return *Fingerprint;
		}
		if (Data->TryGetObjectField(TEXT("current_fingerprint"), Fingerprint) && Fingerprint != nullptr)
		{
			return *Fingerprint;
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> ReadGraph(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* Page = nullptr)
	{
		TSharedPtr<FJsonObject> ReadParams = ParamsWithPath(AssetPath);
		if (Page != nullptr)
		{
			ReadParams->SetStringField(TEXT("page"), Page);
		}
		const FCortexCommandResult Result = Run(Handler, TEXT("get_graph"), ReadParams);
		Test.TestTrue(*FString::Printf(TEXT("get_graph succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> CreateSource(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* Format = TEXT("mono"),
		bool bOneShot = true,
		bool bSave = false)
	{
		TSharedPtr<FJsonObject> CreateParams = ParamsWithPath(AssetPath);
		CreateParams->SetStringField(TEXT("format"), Format);
		CreateParams->SetBoolField(TEXT("one_shot"), bOneShot);
		CreateParams->SetBoolField(TEXT("save"), bSave);
		const FCortexCommandResult Result = Run(Handler, TEXT("create_source"), CreateParams);
		Test.TestTrue(*FString::Printf(TEXT("create_source succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> CreatePatch(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		bool bSave = false)
	{
		TSharedPtr<FJsonObject> CreateParams = ParamsWithPath(AssetPath);
		CreateParams->SetBoolField(TEXT("save"), bSave);
		const FCortexCommandResult Result = Run(Handler, TEXT("create_patch"), CreateParams);
		Test.TestTrue(*FString::Printf(TEXT("create_patch succeeds for %s: %s"), *AssetPath, *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> AddGraphInput(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		const TArray<TSharedPtr<FJsonValue>>& Inputs)
	{
		TSharedPtr<FJsonObject> Data = ReadGraph(Test, Handler, AssetPath);
		if (!Data.IsValid())
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> AddParams = ParamsWithPath(AssetPath);
		AddParams->SetArrayField(TEXT("inputs"), Inputs);
		WithFingerprint(AddParams, FingerprintOf(Data));
		const FCortexCommandResult Result = Run(Handler, TEXT("add_graph_input"), AddParams);
		Test.TestTrue(*FString::Printf(TEXT("add_graph_input succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> MakeFloatInputJson(const TCHAR* Name, double Default)
	{
		TSharedPtr<FJsonObject> Input = MakeShared<FJsonObject>();
		Input->SetStringField(TEXT("name"), Name);
		Input->SetStringField(TEXT("type"), TEXT("Float"));
		Input->SetNumberField(TEXT("default"), Default);
		return Input;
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

	inline TSharedPtr<FJsonObject> FindNodeByClassFullName(
		const TSharedPtr<FJsonObject>& Data,
		const FString& FullName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = ArrayField(Data, TEXT("nodes"));
		if (Nodes == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* Class = nullptr;
			FString Candidate;
			if (Node.IsValid()
				&& Node->TryGetObjectField(TEXT("class"), Class)
				&& Class != nullptr
				&& (*Class)->TryGetStringField(TEXT("full_name"), Candidate)
				&& Candidate == FullName)
			{
				return Node;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> FindNodeByClassType(
		const TSharedPtr<FJsonObject>& Data,
		const FString& Type)
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = ArrayField(Data, TEXT("nodes"));
		if (Nodes == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			const TSharedPtr<FJsonObject>* Class = nullptr;
			FString Candidate;
			if (Node.IsValid()
				&& Node->TryGetObjectField(TEXT("class"), Class)
				&& Class != nullptr
				&& (*Class)->TryGetStringField(TEXT("type"), Candidate)
				&& Candidate == Type)
			{
				return Node;
			}
		}
		return nullptr;
	}

	inline TSharedPtr<FJsonObject> FindPin(
		const TSharedPtr<FJsonObject>& Node,
		const TCHAR* ArrayName,
		const FString& PinName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Pins = ArrayField(Node, ArrayName);
		if (Pins == nullptr)
		{
			return nullptr;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Pins)
		{
			const TSharedPtr<FJsonObject> Pin = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Name;
			if (Pin.IsValid() && Pin->TryGetStringField(TEXT("name"), Name) && Name == PinName)
			{
				return Pin;
			}
		}
		return nullptr;
	}

	inline bool HasNodeNameContaining(
		const TSharedPtr<FJsonObject>& Data,
		const FString& Fragment)
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = ArrayField(Data, TEXT("nodes"));
		if (Nodes == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			FString Name;
			if (Node.IsValid() && Node->TryGetStringField(TEXT("name"), Name) && Name.Contains(Fragment))
			{
				return true;
			}
		}
		return false;
	}

	inline FString FirstInputPinName(const TSharedPtr<FJsonObject>& Node)
	{
		const TArray<TSharedPtr<FJsonValue>>* Inputs = ArrayField(Node, TEXT("inputs"));
		FString Name;
		if (Inputs != nullptr && Inputs->Num() > 0)
		{
			const TSharedPtr<FJsonObject> Pin = (*Inputs)[0]->AsObject();
			if (Pin.IsValid())
			{
				Pin->TryGetStringField(TEXT("name"), Name);
			}
		}
		return Name;
	}

	inline bool HasPinOnAnyNode(
		const TSharedPtr<FJsonObject>& Data,
		const TCHAR* ArrayName,
		const FString& PinName)
	{
		const TArray<TSharedPtr<FJsonValue>>* Nodes = ArrayField(Data, TEXT("nodes"));
		if (Nodes == nullptr)
		{
			return false;
		}

		for (const TSharedPtr<FJsonValue>& Value : *Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value.IsValid() ? Value->AsObject() : nullptr;
			if (FindPin(Node, ArrayName, PinName).IsValid())
			{
				return true;
			}
		}
		return false;
	}

	inline FString NodeString(const TSharedPtr<FJsonObject>& Node, const TCHAR* Field)
	{
		FString Value;
		if (Node.IsValid())
		{
			Node->TryGetStringField(Field, Value);
		}
		return Value;
	}

	inline TSharedPtr<FJsonObject> AddNodeByClass(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		const TCHAR* ClassName,
		const TSharedPtr<FJsonObject>& Inputs = nullptr)
	{
		const TSharedPtr<FJsonObject> Data = ReadGraph(Test, Handler, AssetPath);
		if (!Data.IsValid())
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> Spec = MakeShared<FJsonObject>();
		Spec->SetStringField(TEXT("class"), ClassName);
		if (Inputs.IsValid())
		{
			Spec->SetObjectField(TEXT("inputs"), Inputs);
		}

		TSharedPtr<FJsonObject> AddParams = ParamsWithPath(AssetPath);
		AddParams->SetArrayField(TEXT("nodes"), { MakeShared<FJsonValueObject>(Spec) });
		WithFingerprint(AddParams, FingerprintOf(Data));
		const FCortexCommandResult Result = Run(Handler, TEXT("add_node"), AddParams);
		Test.TestTrue(*FString::Printf(TEXT("add_node succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> ConnectPins(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		const FString& FromNodeId,
		const TCHAR* OutputName,
		const FString& ToNodeId,
		const TCHAR* InputName)
	{
		const TSharedPtr<FJsonObject> Data = ReadGraph(Test, Handler, AssetPath);
		if (!Data.IsValid())
		{
			return nullptr;
		}

		TSharedPtr<FJsonObject> FromJson = MakeShared<FJsonObject>();
		FromJson->SetStringField(TEXT("node"), FromNodeId);
		FromJson->SetStringField(TEXT("output"), OutputName);
		TSharedPtr<FJsonObject> ToJson = MakeShared<FJsonObject>();
		ToJson->SetStringField(TEXT("node"), ToNodeId);
		ToJson->SetStringField(TEXT("input"), InputName);
		TSharedPtr<FJsonObject> Connection = MakeShared<FJsonObject>();
		Connection->SetObjectField(TEXT("from"), FromJson);
		Connection->SetObjectField(TEXT("to"), ToJson);

		TSharedPtr<FJsonObject> ConnectParams = ParamsWithPath(AssetPath);
		ConnectParams->SetArrayField(TEXT("connections"), { MakeShared<FJsonValueObject>(Connection) });
		WithFingerprint(ConnectParams, FingerprintOf(Data));
		const FCortexCommandResult Result = Run(Handler, TEXT("connect"), ConnectParams);
		Test.TestTrue(*FString::Printf(TEXT("connect succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	inline TSharedPtr<FJsonObject> Compile(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath,
		int32 DiagnosticLimit = 200)
	{
		TSharedPtr<FJsonObject> CompileParams = ParamsWithPath(AssetPath);
		CompileParams->SetNumberField(TEXT("diagnostic_limit"), DiagnosticLimit);
		const FCortexCommandResult Result = Run(Handler, TEXT("compile"), CompileParams);
		Test.TestTrue(*FString::Printf(TEXT("compile succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
		return Result.bSuccess ? Result.Data : nullptr;
	}

	/** Builds the acceptance source graph: Frequency input, sine node, sine Audio -> Audio:0. */
	inline bool BuildSineSource(
		FAutomationTestBase& Test,
		FCortexMetaSoundCommandHandler& Handler,
		const FString& AssetPath)
	{
		const TSharedPtr<FJsonObject> InputJson = MakeFloatInputJson(TEXT("Frequency"), 440.0);
		if (!AddGraphInput(Test, Handler, AssetPath, { MakeShared<FJsonValueObject>(InputJson) }))
		{
			return false;
		}

		TSharedPtr<FJsonObject> SineInputs = MakeShared<FJsonObject>();
		SineInputs->SetNumberField(TEXT("Frequency"), 220.0);
		if (!AddNodeByClass(Test, Handler, AssetPath, TEXT("UE.Sine.Audio"), SineInputs))
		{
			return false;
		}

		const TSharedPtr<FJsonObject> Data = ReadGraph(Test, Handler, AssetPath);
		const TSharedPtr<FJsonObject> SineNode = FindNodeByClassFullName(Data, TEXT("UE.Sine.Audio"));
		const TSharedPtr<FJsonObject> OutputNode = FindNodeByClassType(Data, TEXT("Output"));
		if (SineNode == nullptr || OutputNode == nullptr)
		{
			Test.AddError(TEXT("Sine or output node missing from the graph"));
			return false;
		}

		const FString TargetInput = FirstInputPinName(OutputNode);
		if (TargetInput.IsEmpty())
		{
			Test.AddError(TEXT("The output node has no input pin"));
			return false;
		}

		return ConnectPins(Test, Handler, AssetPath,
			NodeString(SineNode, TEXT("id")), TEXT("Audio"),
			NodeString(OutputNode, TEXT("id")), *TargetInput) != nullptr;
	}

	inline FString Serialize(const TSharedPtr<FJsonObject>& Object)
	{
		FString Output;
		TSharedRef<TJsonWriter<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>> Writer =
			TJsonWriterFactory<TCHAR, TCondensedJsonPrintPolicy<TCHAR>>::Create(&Output);
		FJsonSerializer::Serialize(Object.ToSharedRef(), Writer);
		return Output;
	}

	inline void DeleteAsset(const FString& AssetPath)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(AssetPath);
		if (PackageName.IsEmpty())
		{
			return;
		}

		UObject* Asset = FindObject<UObject>(nullptr, *AssetPath);
		if (Asset == nullptr && FPackageName::DoesPackageExist(PackageName))
		{
			Asset = LoadObject<UObject>(nullptr, *AssetPath);
		}

		if (Asset != nullptr)
		{
			FAssetRegistryModule::AssetDeleted(Asset);
			Asset->MarkAsGarbage();
		}
		if (UPackage* Package = FindPackage(nullptr, *PackageName))
		{
			Package->MarkAsGarbage();
		}

		const FString Filename = FPackageName::LongPackageNameToFilename(
			PackageName, FPackageName::GetAssetPackageExtension());
		IFileManager::Get().Delete(*Filename, false, true, true);
	}
} // namespace CortexMetaSoundTest
