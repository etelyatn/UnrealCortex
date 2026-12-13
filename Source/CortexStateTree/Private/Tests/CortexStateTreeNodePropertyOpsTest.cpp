#include "Misc/AutomationTest.h"
#include "CortexSTCompat.h"
#include "CortexSTNodeLocator.h"
#include "CortexSTTypes.h"
#include "CortexStateTreeCommandHandler.h"
#include "CortexStateTreeMigrationFixture.h"
#include "Dom/JsonValue.h"
#include "Operations/CortexSTNodePropertyOps.h"
#include <initializer_list>
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Editor/Transactor.h"
#include "Engine/Blueprint.h"
#include "HAL/FileManager.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/PackageName.h"
#include "PackageTools.h"
#include "StateTree.h"
#include "StateTreeEditorData.h"
#include "StateTreeEditorNode.h"
#include "StateTreeState.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

#if CORTEXST_HAS_NODE_BINDINGS
namespace
{
using CortexSTTest::FMigrationFixture;

TSharedPtr<FJsonObject> NodePropParams(FMigrationFixture& Fixture, const FGuid& NodeId)
{
	TSharedPtr<FJsonObject> Params = Fixture.MutationParams();
	Params->SetStringField(TEXT("node_id"), NodeId.ToString(EGuidFormats::DigitsWithHyphens));
	Params->SetObjectField(TEXT("properties"), MakeShared<FJsonObject>());
	return Params;
}

TSharedPtr<FJsonObject> NodePropProps(const TSharedPtr<FJsonObject>& Params)
{
	return Params->GetObjectField(TEXT("properties"));
}

const TSharedPtr<FJsonObject>* NodePropRow(const TSharedPtr<FJsonObject>& Data, const TCHAR* Path)
{
	const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
	if (!Data.IsValid() || !Data->TryGetArrayField(TEXT("properties"), Rows) || Rows == nullptr)
	{
		return nullptr;
	}
	for (const TSharedPtr<FJsonValue>& Row : *Rows)
	{
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (Row.IsValid() && Row->TryGetObject(Object) && Object != nullptr && (*Object).IsValid())
		{
			FString RowPath;
			if ((*Object)->TryGetStringField(TEXT("property_path"), RowPath) && RowPath == Path)
			{
				return Object;
			}
		}
	}
	return nullptr;
}

TSharedPtr<FJsonObject> NodePropBindingSnapshot(FMigrationFixture& Fixture)
{
	TSharedPtr<FJsonObject> Content = MakeShared<FJsonObject>();
	const FCortexCommandResult Result = Fixture.Run(TEXT("get_node_bindings"), Fixture.BaseParams());
	if (Result.Data.IsValid())
	{
		Content->SetField(TEXT("nodes"), Result.Data->TryGetField(TEXT("nodes")));
		Content->SetField(TEXT("whole_tree_binding_count"), Result.Data->TryGetField(TEXT("whole_tree_binding_count")));
	}
	return Content;
}

bool NodePropJsonEquals(const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B)
{
	return A.IsValid() && B.IsValid()
		&& FJsonValue::CompareEqual(*MakeShared<FJsonValueObject>(A), *MakeShared<FJsonValueObject>(B));
}

bool NodePropFingerprintDiffers(const TSharedPtr<FJsonObject>& Before, const TSharedPtr<FJsonObject>& After)
{
	return Before.IsValid() && After.IsValid()
		&& Before->GetNumberField(TEXT("editor_content_hash")) != After->GetNumberField(TEXT("editor_content_hash"));
}

const UStruct* NodePropInstanceStruct(const FStateTreeEditorNode& Node, const void*& OutContainer)
{
	if (Node.InstanceObject != nullptr)
	{
		OutContainer = Node.InstanceObject;
		return Node.InstanceObject->GetClass();
	}
	OutContainer = Node.Instance.GetMemory();
	return Node.Instance.GetScriptStruct();
}

FString NodePropString(const FStateTreeEditorNode& Node, const TCHAR* Name)
{
	const void* Container = nullptr;
	const UStruct* Struct = NodePropInstanceStruct(Node, Container);
	const FStrProperty* Property = Struct != nullptr ? CastField<FStrProperty>(Struct->FindPropertyByName(Name)) : nullptr;
	if (Property == nullptr || Container == nullptr)
	{
		return FString();
	}
	return Property->GetPropertyValue(Property->ContainerPtrToValuePtr<void>(Container));
}

int32 NodePropInt(const FStateTreeEditorNode& Node, const TCHAR* Name, int32 Fallback = MIN_int32)
{
	const void* Container = nullptr;
	const UStruct* Struct = NodePropInstanceStruct(Node, Container);
	const FIntProperty* Property = Struct != nullptr ? CastField<FIntProperty>(Struct->FindPropertyByName(Name)) : nullptr;
	if (Property == nullptr || Container == nullptr)
	{
		return Fallback;
	}
	return Property->GetPropertyValue(Property->ContainerPtrToValuePtr<void>(Container));
}

int32 NodePropUndoLength()
{
	return GEditor != nullptr && GEditor->Trans != nullptr ? GEditor->Trans->GetQueueLength() : 0;
}

struct FNodePropTitleVariable
{
	CortexSTTest::FBlueprintVariable Variable;
	FNodePropTitleVariable()
	{
		Variable.Name = FName(TEXT("Title"));
		Variable.PinCategory = UEdGraphSchema_K2::PC_Text;
		Variable.bInstanceEditable = true;
	}
};

struct FNodePropFaultScope
{
	explicit FNodePropFaultScope(const std::initializer_list<FCortexSTNodePropertyOps::EFaultPoint> Points)
	{
		for (const FCortexSTNodePropertyOps::EFaultPoint Point : Points)
		{
			FCortexSTNodePropertyOps::SetFaultPointForTesting(Point);
		}
	}

	~FNodePropFaultScope()
	{
		FCortexSTNodePropertyOps::ClearFaultPointForTesting();
	}
};

bool NodePropSeedTitle(const CortexSTTest::FMigrationFixture& Fixture)
{
	FStateTreeEditorNode* Node = Fixture.NodePtr(Fixture.BpTaskId);
	return Node != nullptr && CortexSTTest::SetInstanceValueText(*Node, TEXT("Title"),
		TEXT("NSLOCTEXT(\"CortexTest\", \"Title\", \"Original\")"));
}

bool NodePropSaveAsset(UObject* Asset)
{
	if (Asset == nullptr)
	{
		return false;
	}
	UPackage* Package = Asset->GetOutermost();
	FString Filename;
	if (!FPackageName::TryConvertLongPackageNameToFilename(
		Package->GetName(), Filename, FPackageName::GetAssetPackageExtension()))
	{
		return false;
	}
	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	return UPackage::SavePackage(Package, Asset, *Filename, SaveArgs);
}

void NodePropDeleteSavedAsset(const FString& AssetPath)
{
	FString Filename;
	if (FPackageName::TryConvertLongPackageNameToFilename(
		FPackageName::ObjectPathToPackageName(AssetPath), Filename, FPackageName::GetAssetPackageExtension()))
	{
		IFileManager::Get().Delete(*Filename, false, true);
		FAssetRegistryModule::GetRegistry().ScanModifiedAssetFiles({ Filename });
	}
}
}
#endif

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexStateTreeNodePropertiesTest,
	"Cortex.StateTree.NodeProperties",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexStateTreeNodePropertiesTest::RunTest(const FString& Parameters)
{
#if !CORTEXST_HAS_NODE_BINDINGS
	return true;
#else
	using CortexSTTest::FMigrationFixture;
	using CortexSTTest::FBlueprintVariable;

	// ── (a) A Blueprint task instance value is written, read back and undone as one step ──
	{
		FMigrationFixture Fixture;
		const FBlueprintVariable TitleVariable = FNodePropTitleVariable().Variable;
		if (!Fixture.Build(*this, /*bCompile=*/true, { TitleVariable })
			|| !TestTrue(TEXT("the Title text default is seeded"), NodePropSeedTitle(Fixture)))
		{
			return false;
		}
		FStateTreeEditorNode* BpNode = Fixture.NodePtr(Fixture.BpTaskId);
		if (!TestNotNull(TEXT("the Blueprint task node exists"), BpNode))
		{
			return false;
		}
		const FString TitleBefore = CortexSTTest::GetInstanceValueText(*BpNode, TEXT("Title"));
		const TSharedPtr<FJsonObject> BindingsBefore = NodePropBindingSnapshot(Fixture);
		const TSharedPtr<FJsonObject> FingerprintBefore = CortexST::MakeFingerprint(Fixture.Context.StateTree);
		const int32 UndoBefore = NodePropUndoLength();

		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("Patched"));
		NodePropProps(Params)->SetNumberField(TEXT("Count"), 7);
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);

		if (!TestTrue(TEXT("node properties are set"), Result.bSuccess) || !TestTrue(TEXT("the result has data"), Result.Data.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("instance kind"), Result.Data->GetStringField(TEXT("instance_kind")), FString(TEXT("object")));
		TestTrue(TEXT("the edit is applied"), Result.Data->GetBoolField(TEXT("applied")));
		TestFalse(TEXT("the edit is not a dry run"), Result.Data->GetBoolField(TEXT("dry_run")));
		TestEqual(TEXT("two properties changed"), static_cast<int32>(Result.Data->GetNumberField(TEXT("changed_count"))), 2);
		TestEqual(TEXT("the live Label is the new value"), NodePropString(*BpNode, TEXT("Label")), FString(TEXT("Patched")));
		TestEqual(TEXT("the live Count is the new value"), NodePropInt(*BpNode, TEXT("Count")), 7);
		TestEqual(TEXT("the unrelated Title text keeps its localization identity"),
			CortexSTTest::GetInstanceValueText(*BpNode, TEXT("Title")), TitleBefore);
		TestTrue(TEXT("the unrelated Title identity is the NSLOCTEXT form"), TitleBefore.Contains(TEXT("NSLOCTEXT")));

		const TSharedPtr<FJsonObject>* LabelRow = NodePropRow(Result.Data, TEXT("Label"));
		TestNotNull(TEXT("the Label row is reported"), LabelRow);
		if (LabelRow != nullptr)
		{
			TestEqual(TEXT("the Label old value"), (*LabelRow)->GetStringField(TEXT("old_text")), FString());
			TestEqual(TEXT("the Label new value"), (*LabelRow)->GetStringField(TEXT("new_text")), FString(TEXT("Patched")));
		}

		TestTrue(TEXT("the binding report is unchanged"), NodePropJsonEquals(BindingsBefore, NodePropBindingSnapshot(Fixture)));
		TestTrue(TEXT("the fingerprint moves"),
			NodePropFingerprintDiffers(FingerprintBefore, CortexST::MakeFingerprint(Fixture.Context.StateTree)));
		TestEqual(TEXT("one undo entry is added"), NodePropUndoLength(), UndoBefore + 1);

		TestTrue(TEXT("undo succeeds"), GEditor->UndoTransaction());
		TestEqual(TEXT("undo restores Label"), NodePropString(*BpNode, TEXT("Label")), FString());
		TestEqual(TEXT("undo restores Count"), NodePropInt(*BpNode, TEXT("Count")), 0);
		TestTrue(TEXT("redo succeeds"), GEditor->RedoTransaction());
		TestEqual(TEXT("redo reapplies Label"), NodePropString(*BpNode, TEXT("Label")), FString(TEXT("Patched")));
		TestEqual(TEXT("redo reapplies Count"), NodePropInt(*BpNode, TEXT("Count")), 7);
	}

	// ── (b) A dry run reports the change without mutating, dirtying or transacting ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		UPackage* Package = Fixture.Context.StateTree->GetOutermost();
		Package->SetDirtyFlag(false);
		if (!TestFalse(TEXT("the fixture starts clean"), Package->IsDirty()))
		{
			return false;
		}

		FStateTreeEditorNode* BpNode = Fixture.NodePtr(Fixture.BpTaskId);
		const TSharedPtr<FJsonObject> FingerprintBefore = CortexST::MakeFingerprint(Fixture.Context.StateTree);
		const int32 UndoBefore = NodePropUndoLength();

		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		Params->SetBoolField(TEXT("dry_run"), true);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("Dry"));
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);

		if (!TestTrue(TEXT("the dry run succeeds"), Result.bSuccess) || !TestTrue(TEXT("the dry run has data"), Result.Data.IsValid()))
		{
			return false;
		}
		TestTrue(TEXT("the dry run is flagged"), Result.Data->GetBoolField(TEXT("dry_run")));
		TestFalse(TEXT("the dry run applies nothing"), Result.Data->GetBoolField(TEXT("applied")));
		TestEqual(TEXT("the live value is untouched"), NodePropString(*BpNode, TEXT("Label")), FString());
		TestFalse(TEXT("the package stays clean"), Package->IsDirty());
		TestEqual(TEXT("no undo entry is added"), NodePropUndoLength(), UndoBefore);
		TestFalse(TEXT("the fingerprint does not move"),
			NodePropFingerprintDiffers(FingerprintBefore, CortexST::MakeFingerprint(Fixture.Context.StateTree)));
		const TSharedPtr<FJsonObject>* LabelRow = NodePropRow(Result.Data, TEXT("Label"));
		TestNotNull(TEXT("the dry run reports the Label row"), LabelRow);
		if (LabelRow != nullptr)
		{
			TestEqual(TEXT("the dry run reports the new text"), (*LabelRow)->GetStringField(TEXT("new_text")), FString(TEXT("Dry")));
		}
	}

	// ── (c) A stale fingerprint refuses before changing anything ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		FStateTreeEditorNode* BpNode = Fixture.NodePtr(Fixture.BpTaskId);
		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("Stale"));

		TSharedPtr<FJsonObject> Rename = Fixture.MutationParams();
		Rename->SetStringField(TEXT("state_id"), Fixture.StateAId.ToString(EGuidFormats::DigitsWithHyphens));
		Rename->SetStringField(TEXT("name"), TEXT("A_Renamed"));
		if (!TestTrue(TEXT("the fixture changes after the fingerprint is captured"), Fixture.Run(TEXT("rename_state"), Rename).bSuccess))
		{
			return false;
		}

		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
		TestFalse(TEXT("a stale fingerprint refuses"), Result.bSuccess);
		TestEqual(TEXT("a stale fingerprint code"), Result.ErrorCode, CortexErrorCodes::StalePrecondition);
		TestEqual(TEXT("a stale fingerprint leaves the value"), NodePropString(*BpNode, TEXT("Label")), FString());
	}

	// ── (d) Staging is atomic and unsupported or uneditable properties are named ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true, {
			FBlueprintVariable{ FName(TEXT("TargetActor")), UEdGraphSchema_K2::PC_Object, FString(), FString(),
				true, AActor::StaticClass() } }))
		{
			return false;
		}
		FStateTreeEditorNode* BpNode = Fixture.NodePtr(Fixture.BpTaskId);
		const int32 UndoBefore = NodePropUndoLength();

		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetNumberField(TEXT("Count"), 99);
			NodePropProps(Params)->SetNumberField(TEXT("Label"), 123);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("one invalid value refuses the patch"), Result.bSuccess);
			TestEqual(TEXT("the first failing code is used"), Result.ErrorCode, CortexErrorCodes::InvalidPropertyValue);
			TestEqual(TEXT("the valid sibling is not applied"), NodePropInt(*BpNode, TEXT("Count")), 0);
			const TArray<TSharedPtr<FJsonValue>>* Failures = nullptr;
			TestTrue(TEXT("the failures are listed"),
				Result.ErrorDetails.IsValid() && Result.ErrorDetails->TryGetArrayField(TEXT("failures"), Failures) && Failures != nullptr);
			TestEqual(TEXT("only the invalid property is refused"), Failures != nullptr ? Failures->Num() : 0, 1);
		}
		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetNumberField(TEXT("Nope"), 1);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("an unknown property refuses"), Result.bSuccess);
			TestEqual(TEXT("an unknown property code"), Result.ErrorCode, CortexErrorCodes::PropertyNotFound);
		}
		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetNumberField(TEXT("Offset["), 1);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("an indexed path refuses"), Result.bSuccess);
			TestEqual(TEXT("an indexed path code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
		}
		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetStringField(TEXT("Internal"), TEXT("nope"));
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a Blueprint-only member refuses"), Result.bSuccess);
			TestEqual(TEXT("a Blueprint-only member code"), Result.ErrorCode, CortexErrorCodes::PropertyNotEditable);
			TestEqual(TEXT("a Blueprint-only member is written by nobody"), NodePropString(*BpNode, TEXT("Internal")), FString());
		}
		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetStringField(TEXT("TargetActor"), FString());
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("an object reference refuses"), Result.bSuccess);
			TestEqual(TEXT("an object reference code"), Result.ErrorCode, CortexErrorCodes::UnsupportedType);
		}
		TestEqual(TEXT("no refused patch adds an undo entry"), NodePropUndoLength(), UndoBefore);

		TSharedPtr<FJsonObject> Missing = Fixture.BaseParams();
		Missing->SetStringField(TEXT("node_id"), Fixture.BpTaskId.ToString(EGuidFormats::DigitsWithHyphens));
		Missing->SetObjectField(TEXT("properties"), MakeShared<FJsonObject>());
		Missing->GetObjectField(TEXT("properties"))->SetNumberField(TEXT("Count"), 1);
		const FCortexCommandResult NoFingerprint = Fixture.Run(TEXT("set_node_properties"), Missing);
		TestFalse(TEXT("a missing fingerprint refuses"), NoFingerprint.bSuccess);
		TestEqual(TEXT("a missing fingerprint code"), NoFingerprint.ErrorCode, CortexErrorCodes::StalePrecondition);
	}

	// ── (e) Native struct instance data supports nested structs and arrays ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		FStateTreeEditorNode* NativeNode = Fixture.NodePtr(Fixture.NativeAId);
		if (!TestNotNull(TEXT("the native task node exists"), NativeNode))
		{
			return false;
		}
		const TSharedPtr<FJsonObject> BindingsBefore = NodePropBindingSnapshot(Fixture);

		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.NativeAId);
		NodePropProps(Params)->SetNumberField(TEXT("Count"), 42);
		NodePropProps(Params)->SetNumberField(TEXT("Offset.X"), 12.5);
		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Add(MakeShared<FJsonValueNumber>(1));
		Values.Add(MakeShared<FJsonValueNumber>(2));
		Values.Add(MakeShared<FJsonValueNumber>(3));
		NodePropProps(Params)->SetArrayField(TEXT("Values"), Values);
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);

		if (!TestTrue(TEXT("native struct values are set"), Result.bSuccess) || !TestTrue(TEXT("the native result has data"), Result.Data.IsValid()))
		{
			return false;
		}
		TestEqual(TEXT("the native instance kind"), Result.Data->GetStringField(TEXT("instance_kind")), FString(TEXT("struct")));
		FCortexSTTestNativeTaskInstanceData& Data = NativeNode->Instance.GetMutable<FCortexSTTestNativeTaskInstanceData>();
		TestEqual(TEXT("the native Count is set"), Data.Count, 42);
		TestEqual(TEXT("the nested struct leaf is set"), Data.Offset.X, 12.5);
		TestEqual(TEXT("the array is set"), Data.Values.Num(), 3);
		TestTrue(TEXT("the array element is set"), Data.Values.Num() == 3 && Data.Values[1] == 2);
		TestTrue(TEXT("the binding report is unchanged"), NodePropJsonEquals(BindingsBefore, NodePropBindingSnapshot(Fixture)));
	}

	// ── (f) compile:true reports structured compile success ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		Params->SetBoolField(TEXT("compile"), true);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("Compiled"));
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
		if (!TestTrue(TEXT("a compiling edit succeeds"), Result.bSuccess) || !TestTrue(TEXT("the compile result has data"), Result.Data.IsValid()))
		{
			return false;
		}
		const TSharedPtr<FJsonObject>* Compile = nullptr;
		TestTrue(TEXT("the compile block is present"),
			Result.Data->TryGetObjectField(TEXT("compile"), Compile) && Compile != nullptr);
		if (Compile != nullptr)
		{
			TestEqual(TEXT("the compile status"), (*Compile)->GetStringField(TEXT("status")), FString(TEXT("success")));
			TestEqual(TEXT("the compile error count"), static_cast<int32>((*Compile)->GetNumberField(TEXT("error_count"))), 0);
		}
	}

	// ── (g) save:true persists the instance value across an unload/reload ──
	{
		FMigrationFixture Fixture;
		const FBlueprintVariable TitleVariable = FNodePropTitleVariable().Variable;
		if (!Fixture.Build(*this, /*bCompile=*/true, { TitleVariable })
			|| !TestTrue(TEXT("the saved fixture Title is seeded"), NodePropSeedTitle(Fixture)))
		{
			return false;
		}
		const FString TitleBefore = CortexSTTest::GetInstanceValueText(*Fixture.NodePtr(Fixture.BpTaskId), TEXT("Title"));
		const FString BlueprintAssetPath = Fixture.Folder / TEXT("BP_T");
		if (!TestTrue(TEXT("the Blueprint task package is saved"), NodePropSaveAsset(Fixture.TaskBlueprint)))
		{
			return false;
		}
		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		Params->SetBoolField(TEXT("save"), true);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("Persisted"));
		if (!TestTrue(TEXT("a saved edit succeeds"), Fixture.Run(TEXT("set_node_properties"), Params).bSuccess))
		{
			return false;
		}
		UPackage* Package = Fixture.Context.StateTree->GetOutermost();
		UPackage* BlueprintPackage = Fixture.TaskBlueprint->GetOutermost();
		TestFalse(TEXT("a saved edit clears the dirty flag"), Package->IsDirty());

		TArray<UPackage*> ToUnload = { Package, BlueprintPackage };
		FText UnloadError;
		if (!TestTrue(TEXT("the StateTree and Blueprint packages unload"),
			UPackageTools::UnloadPackages(ToUnload, UnloadError, /*bUnloadDependentPackages=*/false)))
		{
			return false;
		}

		UStateTree* Reloaded = LoadObject<UStateTree>(nullptr, *Fixture.AssetPath);
		if (!TestNotNull(TEXT("the StateTree reloads"), Reloaded))
		{
			return false;
		}
		FCortexSTAssetContext ReloadedContext;
		FCortexCommandResult LoadError;
		if (!TestTrue(TEXT("the reloaded asset resolves"), CortexST::LoadAssetContext(Fixture.AssetPath, ReloadedContext, LoadError)))
		{
			return false;
		}
		FCortexSTNodeLocation ReloadedNode;
		if (!TestTrue(TEXT("the reloaded node is found"),
			CortexST::FindEditorNode(ReloadedContext, Fixture.BpTaskId, ReloadedNode) && ReloadedNode.Node != nullptr))
		{
			return false;
		}
		TestEqual(TEXT("the saved value survives reload"), NodePropString(*ReloadedNode.Node, TEXT("Label")), FString(TEXT("Persisted")));
		TestEqual(TEXT("the saved localization identity survives reload"),
			CortexSTTest::GetInstanceValueText(*ReloadedNode.Node, TEXT("Title")), TitleBefore);

		TArray<UPackage*> ReloadedUnload = { Reloaded->GetOutermost() };
		if (UPackage* ReloadedBlueprint = FindPackage(nullptr,
			*FPackageName::ObjectPathToPackageName(BlueprintAssetPath)))
		{
			ReloadedUnload.Add(ReloadedBlueprint);
		}
		UPackageTools::UnloadPackages(ReloadedUnload, UnloadError, /*bUnloadDependentPackages=*/false);
		NodePropDeleteSavedAsset(Fixture.AssetPath);
		NodePropDeleteSavedAsset(BlueprintAssetPath);
		Fixture.bAssetRetiredByTest = true;
		Fixture.TaskBlueprint = nullptr;
	}

	// ── (h) Refusals for the addressing and aggregate cases ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		const int32 UndoBefore = NodePropUndoLength();

		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			Params->SetObjectField(TEXT("properties"), MakeShared<FJsonObject>());
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("an empty properties object refuses"), Result.bSuccess);
			TestEqual(TEXT("an empty properties object code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
		}
		{
			const FGuid Unknown = FGuid::NewGuid();
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Unknown);
			NodePropProps(Params)->SetNumberField(TEXT("Count"), 1);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("an unknown node refuses"), Result.bSuccess);
			TestEqual(TEXT("an unknown node code"), Result.ErrorCode, CortexErrorCodes::NodeNotFound);
		}
		{
			FStateTreeEditorNode& EmptyNode = Fixture.StateA()->Tasks.AddDefaulted_GetRef();
			EmptyNode.ID = FGuid::NewGuid();
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, EmptyNode.ID);
			NodePropProps(Params)->SetNumberField(TEXT("Count"), 1);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a node without instance data refuses"), Result.bSuccess);
			TestEqual(TEXT("a node without instance data code"), Result.ErrorCode, CortexErrorCodes::InvalidOperation);
			Fixture.StateA()->Tasks.Pop();
		}
		{
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetStringField(TEXT("Count"), TEXT("not a number"));
			NodePropProps(Params)->SetNumberField(TEXT("Nope"), 1);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a multi-failure patch refuses"), Result.bSuccess);
			TestEqual(TEXT("the alphabetically first failure code is used"), Result.ErrorCode,
				CortexErrorCodes::InvalidPropertyValue);
			const TArray<TSharedPtr<FJsonValue>>* Failures = nullptr;
			TestTrue(TEXT("every failure is listed"),
				Result.ErrorDetails.IsValid() && Result.ErrorDetails->TryGetArrayField(TEXT("failures"), Failures)
				&& Failures != nullptr);
			TestEqual(TEXT("both failures are listed"), Failures != nullptr ? Failures->Num() : 0, 2);
			if (Failures != nullptr && Failures->Num() == 2)
			{
				TestEqual(TEXT("the first failure is the alphabetically first path"),
					(*Failures)[0]->AsObject()->GetStringField(TEXT("property_path")), FString(TEXT("Count")));
			}
			TestEqual(TEXT("the parallel value is not written"), NodePropInt(*Fixture.NodePtr(Fixture.BpTaskId), TEXT("Count")), 0);
		}
		{
			FStateTreeEditorNode* NativeNode = Fixture.NodePtr(Fixture.NativeAId);
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.NativeAId);
			TSharedPtr<FJsonObject> Offset = MakeShared<FJsonObject>();
			Offset->SetNumberField(TEXT("X"), 1.0);
			Offset->SetNumberField(TEXT("Y"), 2.0);
			Offset->SetNumberField(TEXT("Z"), 3.0);
			NodePropProps(Params)->SetObjectField(TEXT("Offset"), Offset);
			NodePropProps(Params)->SetNumberField(TEXT("Offset.X"), 5.0);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("overlapping paths refuse"), Result.bSuccess);
			TestEqual(TEXT("overlapping paths code"), Result.ErrorCode, CortexErrorCodes::InvalidField);
			TestEqual(TEXT("an overlapping patch writes nothing"),
				NativeNode->Instance.GetMutable<FCortexSTTestNativeTaskInstanceData>().Offset.Y, 0.0);
		}
		{
			FStateTreeEditorNode& HookNode = Fixture.StateA()->AddTask<FCortexSTTestHookTask>();
			HookNode.SetNodeName(TEXT("Hook"));
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, HookNode.ID);
			NodePropProps(Params)->SetNumberField(TEXT("UnsignedValue"), 1);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a numeric type the importer cannot write refuses"), Result.bSuccess);
			TestEqual(TEXT("an unsupported numeric type code"), Result.ErrorCode, CortexErrorCodes::UnsupportedType);
			Fixture.StateA()->Tasks.Pop();
		}
		TestEqual(TEXT("no addressing refusal adds an undo entry"), NodePropUndoLength(), UndoBefore);
	}

	// ── (i) Repeating an applied patch is a no-op, not a new transaction ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		FStateTreeEditorNode* BpNode = Fixture.NodePtr(Fixture.BpTaskId);
		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("Same"));
		if (!TestTrue(TEXT("the first patch applies"), Fixture.Run(TEXT("set_node_properties"), Params).bSuccess))
		{
			return false;
		}
		UPackage* Package = Fixture.Context.StateTree->GetOutermost();
		Package->SetDirtyFlag(false);
		const int32 UndoBefore = NodePropUndoLength();
		const TSharedPtr<FJsonObject> FingerprintBefore = CortexST::MakeFingerprint(Fixture.Context.StateTree);

		TSharedPtr<FJsonObject> Repeat = NodePropParams(Fixture, Fixture.BpTaskId);
		NodePropProps(Repeat)->SetStringField(TEXT("Label"), TEXT("Same"));
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Repeat);
		if (!TestTrue(TEXT("a repeated patch succeeds"), Result.bSuccess) || !TestTrue(TEXT("the repeat has data"), Result.Data.IsValid()))
		{
			return false;
		}
		TestFalse(TEXT("a repeat reports no application"), Result.Data->GetBoolField(TEXT("applied")));
		TestEqual(TEXT("a repeat changes nothing"), static_cast<int32>(Result.Data->GetNumberField(TEXT("changed_count"))), 0);
		TestEqual(TEXT("a repeat adds no undo entry"), NodePropUndoLength(), UndoBefore);
		TestFalse(TEXT("a repeat does not dirty the package"), Package->IsDirty());
		TestFalse(TEXT("a repeat does not move the fingerprint"),
			NodePropFingerprintDiffers(FingerprintBefore, CortexST::MakeFingerprint(Fixture.Context.StateTree)));
		TestEqual(TEXT("a repeat keeps the value"), NodePropString(*BpNode, TEXT("Label")), FString(TEXT("Same")));
	}

	// ── (j) The engine's node reaction hook runs for the apply and again for a restore ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		FStateTreeEditorNode& HookNode = Fixture.StateA()->AddTask<FCortexSTTestHookTask>();
		HookNode.SetNodeName(TEXT("Hook"));
		const FGuid HookId = HookNode.ID;

		CortexSTTest::ResetHookRecord();
		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, HookId);
		NodePropProps(Params)->SetNumberField(TEXT("Watched"), 5);
		if (!TestTrue(TEXT("the hook task value is set"), Fixture.Run(TEXT("set_node_properties"), Params).bSuccess))
		{
			return false;
		}
		const CortexSTTest::FCortexSTTestHookRecord& Applied = CortexSTTest::GetHookRecord();
		TestEqual(TEXT("the hook runs once for the apply"), Applied.ActiveProperties.Num(), 1);
		TestTrue(TEXT("the hook sees the changed leaf"),
			Applied.ActiveProperties.Num() == 1 && Applied.ActiveProperties[0] == FName(TEXT("Watched")));
		TestTrue(TEXT("the hook observes the applied value"),
			Applied.ObservedWatched.Num() == 1 && Applied.ObservedWatched[0] == 5);

		CortexSTTest::ResetHookRecord();
		{
			FNodePropFaultScope Faults{ FCortexSTNodePropertyOps::EFaultPoint::Readback };
			TSharedPtr<FJsonObject> Failing = NodePropParams(Fixture, HookId);
			NodePropProps(Failing)->SetNumberField(TEXT("Watched"), 6);
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Failing);
			TestFalse(TEXT("the hooked readback failure refuses"), Result.bSuccess);
			TestTrue(TEXT("the hooked readback failure restores"),
				Result.ErrorDetails.IsValid() && Result.ErrorDetails->GetBoolField(TEXT("content_restored")));
		}
		const CortexSTTest::FCortexSTTestHookRecord& Restored = CortexSTTest::GetHookRecord();
		TestEqual(TEXT("the hook runs for the apply and the restore"), Restored.ObservedWatched.Num(), 2);
		TestTrue(TEXT("the apply hook saw the new value"),
			Restored.ObservedWatched.Num() == 2 && Restored.ObservedWatched[0] == 6);
		TestTrue(TEXT("the restore hook saw the old value"),
			Restored.ObservedWatched.Num() == 2 && Restored.ObservedWatched[1] == 5);
	}

	// ── (i) Every post-apply failure restores the previous values and names its phase ──
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		FStateTreeEditorNode* BpNode = Fixture.NodePtr(Fixture.BpTaskId);
		UPackage* Package = Fixture.Context.StateTree->GetOutermost();
		const bool bWasDirty = Package->IsDirty();
		{
			FNodePropFaultScope Faults{ FCortexSTNodePropertyOps::EFaultPoint::Compile };
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			Params->SetBoolField(TEXT("compile"), true);
			NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("FaultCompile"));
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a compile failure refuses"), Result.bSuccess);
			TestEqual(TEXT("a compile failure code"), Result.ErrorCode, CortexErrorCodes::CompileFailed);
			if (Result.ErrorDetails.IsValid())
			{
				TestEqual(TEXT("the compile phase is named"),
					Result.ErrorDetails->GetStringField(TEXT("failed_phase")), FString(TEXT("compile")));
				TestEqual(TEXT("the compile rollback is restored"),
					Result.ErrorDetails->GetStringField(TEXT("rollback_status")), FString(TEXT("restored")));
				TestTrue(TEXT("the compile rollback is content-verified"),
					Result.ErrorDetails->GetBoolField(TEXT("content_restored")));
				TestEqual(TEXT("the recovery compile succeeds"),
					Result.ErrorDetails->GetStringField(TEXT("recovery_compile")), FString(TEXT("succeeded")));
			}
			TestEqual(TEXT("a compile failure restores Label"), NodePropString(*BpNode, TEXT("Label")), FString());
			TestEqual(TEXT("a compile failure restores the dirty flag"), Package->IsDirty(), bWasDirty);
		}
		{
			FNodePropFaultScope Faults{ FCortexSTNodePropertyOps::EFaultPoint::Readback };
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("FaultReadback"));
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a readback failure refuses"), Result.bSuccess);
			TestEqual(TEXT("a readback failure code"), Result.ErrorCode, CortexErrorCodes::VerificationFailed);
			if (Result.ErrorDetails.IsValid())
			{
				TestEqual(TEXT("the readback phase is named"),
					Result.ErrorDetails->GetStringField(TEXT("failed_phase")), FString(TEXT("readback")));
				TestEqual(TEXT("the readback rollback is restored"),
					Result.ErrorDetails->GetStringField(TEXT("rollback_status")), FString(TEXT("restored")));
				TestEqual(TEXT("a value-only failure needs no recovery compile"),
					Result.ErrorDetails->GetStringField(TEXT("recovery_compile")), FString(TEXT("not_needed")));
				TestTrue(TEXT("a restore refreshes the validation payload"),
					Result.ErrorDetails->HasTypedField<EJson::Object>(TEXT("validation")));
			}
			TestEqual(TEXT("a readback failure restores Label"), NodePropString(*BpNode, TEXT("Label")), FString());
		}
		{
			FNodePropFaultScope Faults{ FCortexSTNodePropertyOps::EFaultPoint::Save };
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			Params->SetBoolField(TEXT("save"), true);
			NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("FaultSave"));
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("a save failure refuses"), Result.bSuccess);
			TestEqual(TEXT("a save failure code"), Result.ErrorCode, CortexErrorCodes::SaveFailed);
			if (Result.ErrorDetails.IsValid())
			{
				TestEqual(TEXT("the save phase is named"),
					Result.ErrorDetails->GetStringField(TEXT("failed_phase")), FString(TEXT("save")));
				TestEqual(TEXT("the save rollback is restored"),
					Result.ErrorDetails->GetStringField(TEXT("rollback_status")), FString(TEXT("restored")));
			}
			TestEqual(TEXT("a save failure restores Label"), NodePropString(*BpNode, TEXT("Label")), FString());
		}
		{
			FNodePropFaultScope Faults{ FCortexSTNodePropertyOps::EFaultPoint::Readback,
				FCortexSTNodePropertyOps::EFaultPoint::SkipRestore };
			TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("FaultUnrestored"));
			const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
			TestFalse(TEXT("an unrestorable readback failure refuses"), Result.bSuccess);
			TestEqual(TEXT("an unrestorable readback failure code"), Result.ErrorCode,
				CortexErrorCodes::VerificationFailed);
			if (Result.ErrorDetails.IsValid())
			{
				TestEqual(TEXT("an unrestorable failure is not restored"),
					Result.ErrorDetails->GetStringField(TEXT("rollback_status")), FString(TEXT("verification_failed")));
				TestTrue(TEXT("an unrestorable failure blocks the asset"),
					Result.ErrorDetails->GetBoolField(TEXT("asset_blocked")));
			}
			TSharedPtr<FJsonObject> FollowUp = NodePropParams(Fixture, Fixture.BpTaskId);
			NodePropProps(FollowUp)->SetNumberField(TEXT("Count"), 1);
			const FCortexCommandResult Blocked = Fixture.Run(TEXT("set_node_properties"), FollowUp);
			TestFalse(TEXT("a blocked asset refuses later mutations"), Blocked.bSuccess);
			TestEqual(TEXT("a blocked asset answers INVALID_OPERATION"), Blocked.ErrorCode,
				CortexErrorCodes::InvalidOperation);
		}
	}
	{
		FMigrationFixture Fixture;
		if (!Fixture.Build(*this, /*bCompile=*/true))
		{
			return false;
		}
		FNodePropFaultScope Faults{ FCortexSTNodePropertyOps::EFaultPoint::Readback,
			FCortexSTNodePropertyOps::EFaultPoint::AfterRestore };
		TSharedPtr<FJsonObject> Params = NodePropParams(Fixture, Fixture.BpTaskId);
		NodePropProps(Params)->SetStringField(TEXT("Label"), TEXT("FaultAfterRestore"));
		const FCortexCommandResult Result = Fixture.Run(TEXT("set_node_properties"), Params);
		TestFalse(TEXT("an unverified restore refuses"), Result.bSuccess);
		TestEqual(TEXT("an unverified restore code"), Result.ErrorCode, CortexErrorCodes::VerificationFailed);
		if (Result.ErrorDetails.IsValid())
		{
			TestEqual(TEXT("an unverified restore is reported"),
				Result.ErrorDetails->GetStringField(TEXT("rollback_status")), FString(TEXT("verification_failed")));
			TestTrue(TEXT("an unverified restore blocks the asset"),
				Result.ErrorDetails->GetBoolField(TEXT("asset_blocked")));
		}
	}

	return true;
#endif
}
