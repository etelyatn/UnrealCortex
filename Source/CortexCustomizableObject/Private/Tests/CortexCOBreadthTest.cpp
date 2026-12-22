#include "Misc/AutomationTest.h"

#include "CortexCustomizableObjectCommandHandler.h"
#include "CortexCustomizableObjectErrorCodes.h"
#include "CortexTypes.h"
#include "Editor.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCO/CustomizableObjectPrivate.h"
#include "Tests/CortexCOTestUtils.h"

namespace
{
	struct FCortexCOBreadthContext
	{
		TSharedPtr<CortexCOTest::FScope> Scope;
		TSharedPtr<FCortexCustomizableObjectCommandHandler> Handler;
		FString Folder;
		FString ObjectPath;
		FString InstancePath;
		UCustomizableObject* Object = nullptr;
		UCustomizableObjectInstance* Instance = nullptr;
	};

	FString CortexCOBreadthString(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		FString Value;
		if (Object.IsValid())
		{
			Object->TryGetStringField(Field, Value);
		}
		return Value;
	}

	/** add_node through the node_type surface; the id of a class with a single menu entry is its short name. */
	FString CortexCOAddByNodeType(
		FAutomationTestBase& Test,
		FCortexCustomizableObjectCommandHandler& Handler,
		const FString& AssetPath,
		const FString& NodeType,
		const FString& GroupNodeName = FString(),
		const TSharedPtr<FJsonObject>& Props = nullptr,
		const TSharedPtr<FJsonObject>& PinNames = nullptr)
	{
		const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(Test, Handler, AssetPath);
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		Params->SetStringField(TEXT("node_type"), NodeType);
		Params->SetObjectField(TEXT("expected_fingerprint"), CortexCOTest::FingerprintOf(Graph));
		if (!GroupNodeName.IsEmpty())
		{
			Params->SetStringField(TEXT("group"), GroupNodeName);
		}
		const FCortexCommandResult Result = CortexCOTest::Run(Handler, TEXT("add_node"), Params);
		if (!Result.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("add_node(node_type=%s) failed: [%s] %s"), *NodeType, *Result.ErrorCode, *Result.ErrorMessage));
			return FString();
		}
		const TSharedPtr<FJsonObject>* NodeObj = nullptr;
		Result.Data->TryGetObjectField(TEXT("node"), NodeObj);
		const FString NodeName = CortexCOTest::NodeName(NodeObj != nullptr ? *NodeObj : nullptr);
		const TSharedPtr<FJsonObject>* FingerprintObj = nullptr;
		Result.Data->TryGetObjectField(TEXT("fingerprint"), FingerprintObj);
		if (!NodeName.IsEmpty() && (Props.IsValid() || PinNames.IsValid()))
		{
			CortexCOTest::SetNodeProps(Test, Handler, AssetPath, NodeName, Props, PinNames,
				FingerprintObj != nullptr ? *FingerprintObj : nullptr);
		}
		return NodeName;
	}

	/**
	 * Empty project -> graph authored only through create_object + node_type: base Object, Body component,
	 * SkeletalMesh parameter -> TransformWithBone (Transform parameter) -> Object Make, plus two states and one
	 * configured (Switch) node discovered through list_node_types.
	 */
	bool CortexCOBuildBreadthFixture(FAutomationTestBase& Test, FCortexCOBreadthContext& Context)
	{
		FCortexCustomizableObjectCommandHandler& Handler = *Context.Handler;
		const FString AssetPath = Context.ObjectPath;
		const FString MannyMesh = TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple");

		TSharedPtr<FJsonObject> Create = CortexCOTest::MakeJson();
		Create->SetStringField(TEXT("asset_path"), AssetPath);
		Create->SetStringField(TEXT("root_object_name"), TEXT("Hero"));
		const FCortexCommandResult Created = CortexCOTest::Run(Handler, TEXT("create_object"), Create);
		if (!Created.bSuccess)
		{
			Test.AddError(FString::Printf(TEXT("create_object failed: [%s] %s"), *Created.ErrorCode, *Created.ErrorMessage));
			return false;
		}
		Context.Object = Cast<UCustomizableObject>(
			StaticFindObject(UCustomizableObject::StaticClass(), nullptr, *CortexCOBreadthString(Created.Data, TEXT("object_path"))));
		Context.Scope->Track(Context.Object);

		const TSharedPtr<FJsonObject> Graph = CortexCOTest::ReadGraph(Test, Handler, AssetPath);
		const FString BaseName = CortexCOTest::NodeName(CortexCOTest::FindNodeByClass(Graph, TEXT("CustomizableObjectNodeObject"), true));
		if (BaseName.IsEmpty())
		{
			Test.AddError(TEXT("created object has no base node"));
			return false;
		}

		TSharedPtr<FJsonObject> BodyProps = CortexCOTest::MakeJson();
		BodyProps->SetStringField(TEXT("ReferenceSkeletalMesh"), MannyMesh);
		const FString Body = CortexCOAddByNodeType(Test, Handler, AssetPath, TEXT("CONodeComponentSkeletalMesh"),
			FString(), BodyProps, CortexCOTest::MakePinNames(TEXT("Body")));
		const FString Make = CortexCOAddByNodeType(Test, Handler, AssetPath, TEXT("CONodeSkeletalMeshObjectMake"),
			FString(), nullptr, CortexCOTest::MakePinNames(TEXT("Body")));
		TSharedPtr<FJsonObject> MeshParamProps = CortexCOTest::MakeJson();
		MeshParamProps->SetStringField(TEXT("DefaultValue"), MannyMesh);
		MeshParamProps->SetStringField(TEXT("ReferenceValue"), MannyMesh);
		const FString MeshParam = CortexCOAddByNodeType(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeSkeletalMeshParameter"),
			FString(), MeshParamProps, CortexCOTest::MakePinNames(TEXT("BodyMesh")));
		TSharedPtr<FJsonObject> BoneProps = CortexCOTest::MakeJson();
		BoneProps->SetStringField(TEXT("BoneName"), TEXT("pelvis"));
		const FString Bone = CortexCOAddByNodeType(Test, Handler, AssetPath, TEXT("CONodeSkeletalMeshTransformWithBone"), FString(), BoneProps);
		const FString XformParam = CortexCOAddByNodeType(Test, Handler, AssetPath, TEXT("CustomizableObjectNodeTransformParameter"),
			FString(), nullptr, CortexCOTest::MakePinNames(TEXT("BodyXform")));
		if (Body.IsEmpty() || Make.IsEmpty() || MeshParam.IsEmpty() || Bone.IsEmpty() || XformParam.IsEmpty())
		{
			return false;
		}

		// Component -> base, Make -> component, mesh parameter -> bone transform -> Make, transform parameter -> bone transform.
		if (!CortexCOTest::LinkByCategory(Test, Handler, AssetPath, Body, TEXT("component"), BaseName, TEXT("component"))
			|| !CortexCOTest::LinkByCategory(Test, Handler, AssetPath, Make, TEXT("passThroughSkeletalMesh"), Body, TEXT("passThroughSkeletalMesh"))
			|| !CortexCOTest::LinkByCategory(Test, Handler, AssetPath, MeshParam, TEXT("skeletalMesh"), Bone, TEXT("skeletalMesh"))
			|| !CortexCOTest::LinkByCategory(Test, Handler, AssetPath, Bone, TEXT("skeletalMesh"), Make, TEXT("skeletalMesh"))
			|| !CortexCOTest::LinkByCategory(Test, Handler, AssetPath, XformParam, TEXT("transform"), Bone, TEXT("transform")))
		{
			return false;
		}

		// The configured class that used to be refused: discoverable and addable by node_type (left unlinked).
		TSharedPtr<FJsonObject> Search = CortexCOTest::MakeJson();
		Search->SetStringField(TEXT("search"), TEXT("CONodeSwitch"));
		Search->SetNumberField(TEXT("limit"), 200);
		TSharedPtr<FJsonObject> ListParams = MakeShared<FJsonObject>(*Search);
		ListParams->SetStringField(TEXT("asset_path"), AssetPath);
		const FCortexCommandResult Types = CortexCOTest::Run(Handler, TEXT("list_node_types"), ListParams);
		const TArray<TSharedPtr<FJsonValue>>* Entries = Types.bSuccess ? CortexCOTest::ArrayField(Types.Data, TEXT("node_types")) : nullptr;
		FString SwitchType;
		if (Entries != nullptr)
		{
			for (const TSharedPtr<FJsonValue>& Value : *Entries)
			{
				const TSharedPtr<FJsonObject> Entry = Value->AsObject();
				if (CortexCOBreadthString(Entry, TEXT("class")) == TEXT("CONodeSwitch") && Entry->GetBoolField(TEXT("instantiable")))
				{
					SwitchType = CortexCOBreadthString(Entry, TEXT("node_type"));
					break;
				}
			}
		}
		if (SwitchType.IsEmpty() || CortexCOAddByNodeType(Test, Handler, AssetPath, SwitchType).IsEmpty())
		{
			Test.AddError(TEXT("a configured Switch node type was not discoverable and addable"));
			return false;
		}

		// States: default + AltState.
		TSharedPtr<FJsonObject> DefaultState = CortexCOTest::MakeJson();
		DefaultState->SetStringField(TEXT("Name"), TEXT("Default"));
		DefaultState->SetArrayField(TEXT("RuntimeParameters"), {});
		DefaultState->SetObjectField(TEXT("ForcedParameterValues"), CortexCOTest::MakeJson());
		TSharedPtr<FJsonObject> AltState = CortexCOTest::MakeJson();
		AltState->SetStringField(TEXT("Name"), TEXT("AltState"));
		AltState->SetArrayField(TEXT("RuntimeParameters"), {});
		AltState->SetObjectField(TEXT("ForcedParameterValues"), CortexCOTest::MakeJson());
		TArray<TSharedPtr<FJsonValue>> States;
		States.Add(MakeShared<FJsonValueObject>(DefaultState));
		States.Add(MakeShared<FJsonValueObject>(AltState));
		TSharedPtr<FJsonObject> StateProps = CortexCOTest::MakeJson();
		StateProps->SetArrayField(TEXT("States"), States);
		return CortexCOTest::SetNodeProps(Test, Handler, AssetPath, BaseName, StateProps, nullptr);
	}

	TSharedPtr<FJsonObject> CortexCOTransformJson(
		const FVector& Location,
		const FRotator& Rotation,
		const FVector& Scale)
	{
		TSharedPtr<FJsonObject> Obj = CortexCOTest::MakeJson();
		Obj->SetArrayField(TEXT("location"), {
			MakeShared<FJsonValueNumber>(Location.X), MakeShared<FJsonValueNumber>(Location.Y), MakeShared<FJsonValueNumber>(Location.Z) });
		Obj->SetArrayField(TEXT("rotation"), {
			MakeShared<FJsonValueNumber>(Rotation.Pitch), MakeShared<FJsonValueNumber>(Rotation.Yaw), MakeShared<FJsonValueNumber>(Rotation.Roll) });
		Obj->SetArrayField(TEXT("scale"), {
			MakeShared<FJsonValueNumber>(Scale.X), MakeShared<FJsonValueNumber>(Scale.Y), MakeShared<FJsonValueNumber>(Scale.Z) });
		return Obj;
	}

	bool CortexCOTransformJsonMatches(const TSharedPtr<FJsonObject>& Actual, const TSharedPtr<FJsonObject>& Expected)
	{
		auto ReadVector = [](const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, FVector& Out)
		{
			const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
			if (!Object.IsValid() || !Object->TryGetArrayField(Field, Values) || Values == nullptr || Values->Num() != 3)
			{
				return false;
			}
			Out = FVector((*Values)[0]->AsNumber(), (*Values)[1]->AsNumber(), (*Values)[2]->AsNumber());
			return true;
		};
		FVector ActualLocation, ExpectedLocation, ActualScale, ExpectedScale, ActualRotation, ExpectedRotation;
		if (!ReadVector(Actual, TEXT("location"), ActualLocation) || !ReadVector(Expected, TEXT("location"), ExpectedLocation)
			|| !ReadVector(Actual, TEXT("scale"), ActualScale) || !ReadVector(Expected, TEXT("scale"), ExpectedScale)
			|| !ReadVector(Actual, TEXT("rotation"), ActualRotation) || !ReadVector(Expected, TEXT("rotation"), ExpectedRotation))
		{
			return false;
		}
		const FQuat ActualQuat = FRotator(ActualRotation.X, ActualRotation.Y, ActualRotation.Z).Quaternion();
		const FQuat ExpectedQuat = FRotator(ExpectedRotation.X, ExpectedRotation.Y, ExpectedRotation.Z).Quaternion();
		return ActualLocation.Equals(ExpectedLocation, 1e-3) && ActualScale.Equals(ExpectedScale, 1e-3)
			&& ActualQuat.Equals(ExpectedQuat, 1e-4f);
	}

	TSharedPtr<FJsonObject> CortexCOSetParameterRequest(
		const FString& InstancePath,
		const FString& Name,
		const TSharedPtr<FJsonValue>& Value)
	{
		TSharedPtr<FJsonObject> Params = CortexCOTest::MakeJson();
		Params->SetStringField(TEXT("instance"), InstancePath);
		Params->SetStringField(TEXT("name"), Name);
		Params->SetField(TEXT("value"), Value);
		return Params;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOBreadthEndToEndTest,
	"Cortex.CustomizableObject.Breadth.EmptyProjectEndToEnd",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOBreadthEndToEndTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TSharedPtr<FCortexCOBreadthContext> Context = MakeShared<FCortexCOBreadthContext>();
	Context->Folder = CortexCOTest::MakeFolder();
	Context->Scope = MakeShared<CortexCOTest::FScope>(Context->Folder);
	Context->Handler = MakeShared<FCortexCustomizableObjectCommandHandler>();
	Context->ObjectPath = Context->Folder / TEXT("CO_Hero");
	Context->InstancePath = Context->Folder / TEXT("Inst_Hero");
	if (!CortexCOBuildBreadthFixture(*this, *Context))
	{
		return false;
	}

	// compile with non-default options: the applied options are reported on the start response and in the job result.
	TSharedPtr<FJsonObject> CompileOptions = CortexCOTest::MakeJson();
	CompileOptions->SetNumberField(TEXT("optimization_level"), 0);
	CompileOptions->SetStringField(TEXT("texture_compression"), TEXT("none"));
	CompileOptions->SetNumberField(TEXT("min_disk_mips"), 3);
	CompileOptions->SetNumberField(TEXT("embedded_data_bytes_limit"), 2048);
	TSharedPtr<FJsonObject> CompileParams = CortexCOTest::MakeJson();
	CompileParams->SetStringField(TEXT("asset_path"), Context->ObjectPath);
	CompileParams->SetObjectField(TEXT("options"), CompileOptions);
	const FCortexCommandResult Compile = CortexCOTest::Run(*Context->Handler, TEXT("compile"), CompileParams);
	if (!TestTrue(*FString::Printf(TEXT("compile starts: %s"), *Compile.ErrorMessage), Compile.bSuccess))
	{
		return false;
	}
	const TSharedPtr<FJsonObject>* StartOptions = nullptr;
	if (TestTrue(TEXT("compile response reports compile_options"),
		Compile.Data->TryGetObjectField(TEXT("compile_options"), StartOptions) && StartOptions != nullptr))
	{
		TestEqual(TEXT("optimization_level applied"), static_cast<int32>((*StartOptions)->GetNumberField(TEXT("optimization_level"))), 0);
		TestEqual(TEXT("texture_compression applied"), CortexCOBreadthString(*StartOptions, TEXT("texture_compression")), FString(TEXT("none")));
		TestEqual(TEXT("min_disk_mips applied"), static_cast<int32>((*StartOptions)->GetNumberField(TEXT("min_disk_mips"))), 3);
		TestEqual(TEXT("embedded_data_bytes_limit applied"), static_cast<int32>((*StartOptions)->GetNumberField(TEXT("embedded_data_bytes_limit"))), 2048);
	}
	const FString CompileJobId = CortexCOBreadthString(Compile.Data, TEXT("job_id"));

	CortexCOTest::AddJobWait(*this, Context->Handler, CompileJobId, 300.0,
		[this, Context](const TSharedPtr<FJsonObject>& Summary)
		{
			FCortexCustomizableObjectCommandHandler& Handler = *Context->Handler;
			if (!TestEqual(TEXT("compile succeeds"), CortexCOBreadthString(Summary, TEXT("status")), FString(TEXT("succeeded"))))
			{
				AddError(CortexCOTest::Serialize(Summary));
				return;
			}
			// The job's compile_options are Cortex's own record; the compiled model proves the compiler received them
			// (a default compile has full optimization and streaming enabled).
			const UModelResources* Resources = Context->Object->GetPrivate() != nullptr ? Context->Object->GetPrivate()->GetModelResources() : nullptr;
			if (TestNotNull(TEXT("the compile produced model resources"), Resources))
			{
				TestFalse(TEXT("optimization_level 0 reached the compiler"), Resources->bIsCompiledWithOptimization);
				TestTrue(TEXT("optimization_level 0 disables texture streaming in the compiled model"), Resources->bIsTextureStreamingDisabled);
			}
			const TSharedPtr<FJsonObject>* Result = nullptr;
			if (TestTrue(TEXT("compile job has a result"), Summary->TryGetObjectField(TEXT("result"), Result) && Result != nullptr))
			{
				const TSharedPtr<FJsonObject>* JobOptions = nullptr;
				if (TestTrue(TEXT("job result reports compile_options"),
					(*Result)->TryGetObjectField(TEXT("compile_options"), JobOptions) && JobOptions != nullptr))
				{
					TestEqual(TEXT("job optimization_level"), static_cast<int32>((*JobOptions)->GetNumberField(TEXT("optimization_level"))), 0);
					TestEqual(TEXT("job texture_compression"), CortexCOBreadthString(*JobOptions, TEXT("texture_compression")), FString(TEXT("none")));
					TestEqual(TEXT("job min_disk_mips"), static_cast<int32>((*JobOptions)->GetNumberField(TEXT("min_disk_mips"))), 3);
				}
			}

			// Object-level parameter listing works before any instance exists.
			TSharedPtr<FJsonObject> ListParams = CortexCOTest::MakeJson();
			ListParams->SetStringField(TEXT("asset_path"), Context->ObjectPath);
			const FCortexCommandResult Listed = CortexCOTest::Run(Handler, TEXT("list_parameters"), ListParams);
			if (TestTrue(*FString::Printf(TEXT("list_parameters succeeds: %s"), *Listed.ErrorMessage), Listed.bSuccess))
			{
				const TSharedPtr<FJsonObject> Mesh = CortexCOTest::FindParameter(Listed.Data, TEXT("BodyMesh"));
				const TSharedPtr<FJsonObject> Xform = CortexCOTest::FindParameter(Listed.Data, TEXT("BodyXform"));
				if (TestNotNull(TEXT("BodyMesh is listed"), Mesh.Get()))
				{
					TestEqual(TEXT("BodyMesh type"), CortexCOBreadthString(Mesh, TEXT("type")), FString(TEXT("skeletal_mesh")));
					TestFalse(TEXT("object-level rows carry no instance value"), Mesh->HasField(TEXT("value")));
				}
				if (TestNotNull(TEXT("BodyXform is listed"), Xform.Get()))
				{
					TestEqual(TEXT("BodyXform type"), CortexCOBreadthString(Xform, TEXT("type")), FString(TEXT("transform")));
					TestTrue(TEXT("transform default is reported"), Xform->HasField(TEXT("default")));
				}
			}
			TSharedPtr<FJsonObject> OneParam = MakeShared<FJsonObject>(*ListParams);
			OneParam->SetStringField(TEXT("parameter"), TEXT("BodyXform"));
			const FCortexCommandResult One = CortexCOTest::Run(Handler, TEXT("list_parameters"), OneParam);
			TestTrue(TEXT("single-parameter selection returns one row"),
				One.bSuccess && CortexCOTest::ArrayField(One.Data, TEXT("parameters")) != nullptr
				&& CortexCOTest::ArrayField(One.Data, TEXT("parameters"))->Num() == 1);
			OneParam->SetStringField(TEXT("parameter"), TEXT("Nope"));
			TestEqual(TEXT("unknown parameter is PARAMETER_NOT_FOUND"),
				CortexCOTest::Run(Handler, TEXT("list_parameters"), OneParam).ErrorCode, CortexErrorCodes::ParameterNotFound);

			// create_instance on the compiled object: parameters resolve immediately.
			TSharedPtr<FJsonObject> InstanceParams = CortexCOTest::MakeJson();
			InstanceParams->SetStringField(TEXT("asset_path"), Context->InstancePath);
			InstanceParams->SetStringField(TEXT("customizable_object"), Context->ObjectPath);
			const FCortexCommandResult CreatedInstance = CortexCOTest::Run(Handler, TEXT("create_instance"), InstanceParams);
			if (!TestTrue(*FString::Printf(TEXT("create_instance succeeds: %s"), *CreatedInstance.ErrorMessage), CreatedInstance.bSuccess))
			{
				return;
			}
			TestTrue(TEXT("create_instance reports the object compiled"), CreatedInstance.Data->GetBoolField(TEXT("compiled")));
			Context->Instance = Cast<UCustomizableObjectInstance>(StaticFindObject(
				UCustomizableObjectInstance::StaticClass(), nullptr, *CortexCOBreadthString(CreatedInstance.Data, TEXT("object_path"))));
			Context->Scope->Track(Context->Instance);

			const TSharedPtr<FJsonObject> InstanceData = CortexCOTest::GetInstanceData(*this, Handler, Context->InstancePath);
			const TSharedPtr<FJsonObject> XformRow = CortexCOTest::FindParameter(InstanceData, TEXT("BodyXform"));
			if (!TestNotNull(TEXT("get_instance lists the transform parameter"), XformRow.Get())
				|| !TestNotNull(TEXT("get_instance lists the mesh parameter"), CortexCOTest::FindParameter(InstanceData, TEXT("BodyMesh")).Get()))
			{
				return;
			}

			// Transform write with readback.
			const TSharedPtr<FJsonObject> Wanted = CortexCOTransformJson(FVector(10, 20, 30), FRotator(5, 90, 15), FVector(1, 1, 2));
			const FCortexCommandResult SetXform = CortexCOTest::Run(Handler, TEXT("set_parameter"),
				CortexCOSetParameterRequest(Context->InstancePath, TEXT("BodyXform"), MakeShared<FJsonValueObject>(Wanted)));
			if (TestTrue(*FString::Printf(TEXT("transform set_parameter succeeds: %s"), *SetXform.ErrorMessage), SetXform.bSuccess))
			{
				const TSharedPtr<FJsonObject>* Readback = nullptr;
				const TSharedPtr<FJsonValue> ValueField = SetXform.Data->TryGetField(TEXT("value"));
				TestTrue(TEXT("set_parameter returns the readback transform"),
					ValueField.IsValid() && ValueField->TryGetObject(Readback) && Readback != nullptr
					&& CortexCOTransformJsonMatches(*Readback, Wanted));
				TestEqual(TEXT("type reported"), CortexCOBreadthString(SetXform.Data, TEXT("type")), FString(TEXT("transform")));
			}
			const TSharedPtr<FJsonObject> AfterSet = CortexCOTest::FindParameter(
				CortexCOTest::GetInstanceData(*this, Handler, Context->InstancePath), TEXT("BodyXform"));
			const TSharedPtr<FJsonObject>* StoredValue = nullptr;
			TestTrue(TEXT("get_instance reads the written transform back"),
				AfterSet.IsValid() && AfterSet->TryGetObjectField(TEXT("value"), StoredValue) && StoredValue != nullptr
				&& CortexCOTransformJsonMatches(*StoredValue, Wanted));

			// Undo restores the previous transform.
			TestTrue(TEXT("undo succeeds"), GEditor != nullptr && GEditor->UndoTransaction());
			const TSharedPtr<FJsonObject> AfterUndo = CortexCOTest::FindParameter(
				CortexCOTest::GetInstanceData(*this, Handler, Context->InstancePath), TEXT("BodyXform"));
			const TSharedPtr<FJsonObject>* UndoValue = nullptr;
			TestTrue(TEXT("undo restores the identity transform"),
				AfterUndo.IsValid() && AfterUndo->TryGetObjectField(TEXT("value"), UndoValue) && UndoValue != nullptr
				&& CortexCOTransformJsonMatches(*UndoValue, CortexCOTransformJson(FVector::ZeroVector, FRotator::ZeroRotator, FVector::OneVector)));

			// Malformed transforms are refused with explicit reasons and nothing is written.
			TSharedPtr<FJsonObject> MissingScale = CortexCOTest::MakeJson();
			MissingScale->SetArrayField(TEXT("location"), { MakeShared<FJsonValueNumber>(1), MakeShared<FJsonValueNumber>(2), MakeShared<FJsonValueNumber>(3) });
			MissingScale->SetArrayField(TEXT("rotation"), { MakeShared<FJsonValueNumber>(0), MakeShared<FJsonValueNumber>(0), MakeShared<FJsonValueNumber>(0) });
			const FCortexCommandResult MissingScaleResult = CortexCOTest::Run(Handler, TEXT("set_parameter"),
				CortexCOSetParameterRequest(Context->InstancePath, TEXT("BodyXform"), MakeShared<FJsonValueObject>(MissingScale)));
			TestEqual(TEXT("transform without scale is INVALID_VALUE"), MissingScaleResult.ErrorCode, CortexErrorCodes::InvalidValue);
			TSharedPtr<FJsonObject> ShortVector = CortexCOTransformJson(FVector::ZeroVector, FRotator::ZeroRotator, FVector::OneVector);
			ShortVector->SetArrayField(TEXT("location"), { MakeShared<FJsonValueNumber>(1), MakeShared<FJsonValueNumber>(2) });
			TestEqual(TEXT("two-component location is INVALID_VALUE"),
				CortexCOTest::Run(Handler, TEXT("set_parameter"),
					CortexCOSetParameterRequest(Context->InstancePath, TEXT("BodyXform"), MakeShared<FJsonValueObject>(ShortVector))).ErrorCode,
				CortexErrorCodes::InvalidValue);
			TestEqual(TEXT("string transform is INVALID_VALUE"),
				CortexCOTest::Run(Handler, TEXT("set_parameter"),
					CortexCOSetParameterRequest(Context->InstancePath, TEXT("BodyXform"), MakeShared<FJsonValueString>(TEXT("1,2,3")))).ErrorCode,
				CortexErrorCodes::InvalidValue);

			// update_instance applies a transform through the same validator and the update job succeeds.
			const TSharedPtr<FJsonObject> UpdateXform = CortexCOTransformJson(FVector(1, 2, 3), FRotator(0, 45, 0), FVector(2, 2, 2));
			TSharedPtr<FJsonObject> UpdateMap = CortexCOTest::MakeJson();
			UpdateMap->SetObjectField(TEXT("BodyXform"), UpdateXform);
			TSharedPtr<FJsonObject> UpdateParams = CortexCOTest::MakeJson();
			UpdateParams->SetStringField(TEXT("instance"), Context->InstancePath);
			UpdateParams->SetObjectField(TEXT("parameters"), UpdateMap);
			const FCortexCommandResult Update = CortexCOTest::Run(Handler, TEXT("update_instance"), UpdateParams);
			if (!TestTrue(*FString::Printf(TEXT("update_instance with a transform starts: %s"), *Update.ErrorMessage), Update.bSuccess))
			{
				return;
			}
			CortexCOTest::AddJobWait(*this, Context->Handler, CortexCOBreadthString(Update.Data, TEXT("job_id")), 300.0,
				[this, Context, UpdateXform](const TSharedPtr<FJsonObject>& UpdateSummary)
				{
					FCortexCustomizableObjectCommandHandler& Handler = *Context->Handler;
					if (!TestEqual(TEXT("update succeeds"), CortexCOBreadthString(UpdateSummary, TEXT("status")), FString(TEXT("succeeded"))))
					{
						AddError(CortexCOTest::Serialize(UpdateSummary));
						return;
					}
					const TSharedPtr<FJsonObject> Row = CortexCOTest::FindParameter(
						CortexCOTest::GetInstanceData(*this, Handler, Context->InstancePath), TEXT("BodyXform"));
					const TSharedPtr<FJsonObject>* Stored = nullptr;
					TestTrue(TEXT("stored transform equals the updated transform"),
						Row.IsValid() && Row->TryGetObjectField(TEXT("value"), Stored) && Stored != nullptr
						&& CortexCOTransformJsonMatches(*Stored, UpdateXform));

					// set_instance_state: validated against compiled states, read back.
					TSharedPtr<FJsonObject> StateParams = CortexCOTest::MakeJson();
					StateParams->SetStringField(TEXT("instance"), Context->InstancePath);
					StateParams->SetStringField(TEXT("state"), TEXT("Missing"));
					const FCortexCommandResult BadState = CortexCOTest::Run(Handler, TEXT("set_instance_state"), StateParams);
					TestEqual(TEXT("unknown state is INVALID_VALUE"), BadState.ErrorCode, CortexErrorCodes::InvalidValue);
					const TArray<TSharedPtr<FJsonValue>>* Allowed = CortexCOTest::ArrayField(BadState.ErrorDetails, TEXT("allowed"));
					TestTrue(TEXT("refusal lists the compiled states"), Allowed != nullptr && Allowed->Num() == 2);

					StateParams->SetStringField(TEXT("state"), TEXT("AltState"));
					const FCortexCommandResult SetState = CortexCOTest::Run(Handler, TEXT("set_instance_state"), StateParams);
					if (TestTrue(*FString::Printf(TEXT("set_instance_state succeeds: %s"), *SetState.ErrorMessage), SetState.bSuccess))
					{
						TestEqual(TEXT("previous state reported"), CortexCOBreadthString(SetState.Data, TEXT("previous")), FString(TEXT("Default")));
						TestEqual(TEXT("state readback"), CortexCOBreadthString(SetState.Data, TEXT("state")), FString(TEXT("AltState")));
						TestTrue(TEXT("set_instance_state reports needs_update"), SetState.Data->GetBoolField(TEXT("needs_update")));
					}
					const TSharedPtr<FJsonObject> StateRead = CortexCOTest::GetInstanceData(*this, Handler, Context->InstancePath);
					const TSharedPtr<FJsonObject>* StateObject = nullptr;
					TestTrue(TEXT("get_instance reports the forced state"),
						StateRead.IsValid() && StateRead->TryGetObjectField(TEXT("state"), StateObject) && StateObject != nullptr
						&& CortexCOBreadthString(*StateObject, TEXT("current")) == TEXT("AltState"));
					TestTrue(TEXT("undo reverts the state"), GEditor != nullptr && GEditor->UndoTransaction());
					const TSharedPtr<FJsonObject> StateUndone = CortexCOTest::GetInstanceData(*this, Handler, Context->InstancePath);
					const TSharedPtr<FJsonObject>* UndoneState = nullptr;
					TestTrue(TEXT("undo restores the Default state"),
						StateUndone.IsValid() && StateUndone->TryGetObjectField(TEXT("state"), UndoneState) && UndoneState != nullptr
						&& CortexCOBreadthString(*UndoneState, TEXT("current")) == TEXT("Default"));
				});
		});
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOBreadthUncompiledRefusalsTest,
	"Cortex.CustomizableObject.Breadth.UncompiledRefusalsAndUnsupportedTypes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOBreadthUncompiledRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	const FString Folder = CortexCOTest::MakeFolder();
	CortexCOTest::FScope Scope(Folder);
	FCortexCustomizableObjectCommandHandler Handler;
	UCustomizableObject* Object = CortexCOTest::CreateCustomizableObject(Scope, Folder, TEXT("CO_Uncompiled"));
	if (!TestNotNull(TEXT("object is created"), Object))
	{
		return false;
	}
	CortexCOTest::CreateInstance(Scope, Object, Folder, TEXT("Inst_Uncompiled"));
	const FString ObjectPath = Folder / TEXT("CO_Uncompiled");
	const FString InstancePath = Folder / TEXT("Inst_Uncompiled");

	TSharedPtr<FJsonObject> ListParams = CortexCOTest::MakeJson();
	ListParams->SetStringField(TEXT("asset_path"), ObjectPath);
	TestEqual(TEXT("list_parameters on an uncompiled object is OBJECT_NOT_COMPILED"),
		CortexCOTest::Run(Handler, TEXT("list_parameters"), ListParams).ErrorCode, CortexCustomizableObjectErrorCodes::ObjectNotCompiled);

	TSharedPtr<FJsonObject> StateParams = CortexCOTest::MakeJson();
	StateParams->SetStringField(TEXT("instance"), InstancePath);
	StateParams->SetStringField(TEXT("state"), TEXT("Default"));
	TestEqual(TEXT("set_instance_state on an uncompiled object is OBJECT_NOT_COMPILED"),
		CortexCOTest::Run(Handler, TEXT("set_instance_state"), StateParams).ErrorCode, CortexCustomizableObjectErrorCodes::ObjectNotCompiled);
	StateParams->SetStringField(TEXT("state"), TEXT(""));
	TestEqual(TEXT("empty state is INVALID_FIELD"),
		CortexCOTest::Run(Handler, TEXT("set_instance_state"), StateParams).ErrorCode, CortexErrorCodes::InvalidField);
	TSharedPtr<FJsonObject> MissingInstance = CortexCOTest::MakeJson();
	MissingInstance->SetStringField(TEXT("instance"), Folder / TEXT("Nope"));
	MissingInstance->SetStringField(TEXT("state"), TEXT("Default"));
	TestEqual(TEXT("unknown instance is INSTANCE_NOT_FOUND"),
		CortexCOTest::Run(Handler, TEXT("set_instance_state"), MissingInstance).ErrorCode, CortexErrorCodes::InstanceNotFound);

	const FCortexCommandResult TransformUncompiled = CortexCOTest::Run(Handler, TEXT("set_parameter"),
		CortexCOSetParameterRequest(InstancePath, TEXT("Any"),
			MakeShared<FJsonValueObject>(CortexCOTransformJson(FVector::ZeroVector, FRotator::ZeroRotator, FVector::OneVector))));
	TestEqual(TEXT("transform write on an uncompiled object is OBJECT_NOT_COMPILED"),
		TransformUncompiled.ErrorCode, CortexCustomizableObjectErrorCodes::ObjectNotCompiled);
	return true;
}
