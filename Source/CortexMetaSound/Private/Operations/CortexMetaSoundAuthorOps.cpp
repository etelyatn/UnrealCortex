#include "Operations/CortexMetaSoundAuthorOps.h"

#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexMetaSoundErrorCodes.h"
#include "MetasoundBuilderBase.h"
#include "MetasoundBuilderSubsystem.h"
#include "MetasoundDocumentInterface.h"
#include "MetasoundEditorModule.h"
#include "MetasoundEditorSubsystem.h"
#include "MetasoundFrontendDataTypeRegistry.h"
#include "MetasoundFrontendDocumentBuilder.h"
#include "Operations/CortexMetaSoundAsset.h"
#include "Operations/CortexMetaSoundReadOps.h"
#include "Operations/CortexMetaSoundTypes.h"
#include "ScopedTransaction.h"

namespace CortexMetaSound
{
	namespace
	{
		struct FInputLiteralSpec
		{
			FName Name;
			FMetasoundFrontendLiteral Literal;
		};

		struct FNodeSpec
		{
			FNodeClassRef Class;
			FMetasoundFrontendClass FrontendClass;
			TArray<FInputLiteralSpec> Inputs;
		};

		struct FConnectionSpec
		{
			const FMetasoundFrontendNode* FromNode = nullptr;
			const FMetasoundFrontendVertex* FromVertex = nullptr;
			const FMetasoundFrontendNode* ToNode = nullptr;
			const FMetasoundFrontendVertex* ToVertex = nullptr;
		};

		struct FInputSpec
		{
			const FMetasoundFrontendNode* Node = nullptr;
			const FMetasoundFrontendVertex* Input = nullptr;
			FMetasoundFrontendLiteral Literal;
			TSharedPtr<FJsonValue> Value;
		};

		struct FGraphInputSpec
		{
			FName Name;
			FName Type;
			FMetasoundFrontendLiteral Default;
			TSharedPtr<FJsonValue> DefaultJson;
		};

		struct FGraphOutputSpec
		{
			FName Name;
			FName Type;
			FMetasoundFrontendLiteral Default;
			TSharedPtr<FJsonValue> DefaultJson;
		};

		TSharedPtr<FJsonObject> MakePageJson(const FPageRef& Page)
		{
			TSharedPtr<FJsonObject> PageJson = MakeShared<FJsonObject>();
			PageJson->SetStringField(TEXT("name"), Page.Name.ToString());
			PageJson->SetStringField(TEXT("id"), FormatPageId(Page.Id));
			return PageJson;
		}

		TSharedPtr<FJsonObject> MakeClassJson(const FNodeClassRef& Class)
		{
			TSharedPtr<FJsonObject> ClassJson = MakeShared<FJsonObject>();
			ClassJson->SetStringField(TEXT("namespace"), Class.ClassName.Namespace.ToString());
			ClassJson->SetStringField(TEXT("name"), Class.ClassName.Name.ToString());
			ClassJson->SetStringField(TEXT("variant"), Class.ClassName.Variant.ToString());
			ClassJson->SetStringField(TEXT("full_name"), Class.ClassName.ToString());
			return ClassJson;
		}

		TArray<TSharedPtr<FJsonValue>> MakeSavedPackagesJson(const TArray<FString>& SavedPackages)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(SavedPackages.Num());
			for (const FString& Package : SavedPackages)
			{
				Values.Add(MakeShared<FJsonValueString>(Package));
			}
			return Values;
		}

		void AddFingerprint(const TSharedPtr<FJsonObject>& Data, UObject* Asset)
		{
			if (const TSharedPtr<FJsonObject> Fingerprint = MakeFingerprint(Asset))
			{
				Data->SetObjectField(TEXT("fingerprint"), Fingerprint);
			}
		}

		bool ApplyMutation(
			UObject* Asset,
			const FPageRef& Page,
			bool bSave,
			const TSharedPtr<FJsonObject>& Data,
			bool& bOutSaved,
			FCortexCommandResult& OutError)
		{
			Asset->MarkPackageDirty();
			NotifyMutation(Asset);

			TArray<FString> SavedPackages;
			if (bSave && !SaveAsset(Asset, SavedPackages, OutError))
			{
				return false;
			}

			bOutSaved = SavedPackages.Num() > 0;
			Data->SetObjectField(TEXT("page"), MakePageJson(Page));
			Data->SetBoolField(TEXT("dry_run"), false);
			Data->SetArrayField(TEXT("saved_packages"), MakeSavedPackagesJson(SavedPackages));
			AddFingerprint(Data, Asset);
			return true;
		}

		bool SetBuildPage(UMetaSoundBuilderBase* Builder, const FPageRef& Page, FCortexCommandResult& OutError)
		{
			// Target by page ID: the builder is cached per asset, so it can still be on a page
			// targeted by an earlier command or by the editor. An unconditional SetBuildPageID
			// resets a stale target (including the implicit Default page).
			if (!Builder->GetBuilder().SetBuildPageID(Page.Id))
			{
				OutError = Error(
					CortexMetaSoundErrorCodes::PageNotFound,
					FString::Printf(TEXT("Could not select page '%s' on the MetaSound builder"), *Page.Name.ToString()));
				return false;
			}
			return true;
		}

		bool EnsureEditorModule(FCortexCommandResult& OutError)
		{
			if (FModuleManager::Get().LoadModule(TEXT("MetasoundEditor")) == nullptr)
			{
				OutError = Error(
					CortexErrorCodes::EditorNotAvailable,
					TEXT("The MetaSound editor module is not available"));
				return false;
			}
			return true;
		}

		bool ResolveGraphInputType(
			const FString& TypeName,
			FCortexCommandResult& OutError)
		{
			using namespace Metasound::Frontend;

			const FName Type(*TypeName);
			if (IDataTypeRegistry::Get().FindDataTypeRegistryEntry(Type) == nullptr)
			{
				OutError = InvalidValue(FString::Printf(
					TEXT("'%s' is not a registered MetaSound data type"), *TypeName));
				return false;
			}
			return true;
		}

		FCortexCommandResult ApplyPinRefusal(
			const FString& Message,
			const FString& NodeLabel,
			const FString& PinName)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("node"), NodeLabel);
			Details->SetStringField(TEXT("pin"), PinName);
			return Error(CortexMetaSoundErrorCodes::PinNotFound, Message, Details);
		}

		bool FindNodeInGraph(
			const FMetasoundFrontendGraph& Graph,
			const FGuid& NodeId,
			const FMetasoundFrontendNode*& OutNode)
		{
			OutNode = Graph.Nodes.FindByPredicate([&NodeId](const FMetasoundFrontendNode& Node)
			{
				return Node.GetID() == NodeId;
			});
			return OutNode != nullptr;
		}

		TSharedPtr<FJsonObject> MakeNodeResultJson(
			const FMetasoundFrontendGraph& Graph,
			const FMetasoundFrontendNode& Node,
			const FNodeSpec& Spec)
		{
			TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
			NodeJson->SetStringField(TEXT("id"), FormatPageId(Node.GetID()));
			NodeJson->SetStringField(TEXT("name"), Node.Name.ToString());
			NodeJson->SetObjectField(TEXT("class"), MakeClassJson(Spec.Class));

			TArray<TSharedPtr<FJsonValue>> InputValues;
			InputValues.Reserve(Spec.Inputs.Num());
			for (const FInputLiteralSpec& InputSpec : Spec.Inputs)
			{
				const FMetasoundFrontendVertex* Vertex = FindVertex(Node.Interface.Inputs, InputSpec.Name);
				TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
				InputJson->SetStringField(TEXT("name"), InputSpec.Name.ToString());
				if (Vertex != nullptr)
				{
					InputJson->SetStringField(TEXT("type"), Vertex->TypeName.ToString());
				}
				if (const TSharedPtr<FJsonValue> DefaultJson = LiteralToJson(InputSpec.Literal))
				{
					InputJson->SetField(TEXT("value"), DefaultJson);
				}
				InputValues.Add(MakeShared<FJsonValueObject>(InputJson));
			}
			NodeJson->SetArrayField(TEXT("inputs"), InputValues);
			return NodeJson;
		}

	} // namespace

	FCortexCommandResult CreateSource(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		FString FormatName;
		bool bOneShot = true;
		bool bSave = true;
		FCortexCommandResult CommandError;

		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadStringParam(Params, TEXT("format"), false, FormatName, CommandError)
			|| !ReadBoolParam(Params, TEXT("one_shot"), true, bOneShot, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), true, bSave, CommandError))
		{
			return CommandError;
		}
		EMetaSoundOutputAudioFormat Format = EMetaSoundOutputAudioFormat::Mono;
		if (FormatName.IsEmpty() || FormatName.Equals(TEXT("mono"), ESearchCase::IgnoreCase))
		{
			Format = EMetaSoundOutputAudioFormat::Mono;
		}
		else if (FormatName.Equals(TEXT("stereo"), ESearchCase::IgnoreCase))
		{
			Format = EMetaSoundOutputAudioFormat::Stereo;
		}
		else if (FormatName.Equals(TEXT("quad"), ESearchCase::IgnoreCase))
		{
			Format = EMetaSoundOutputAudioFormat::Quad;
		}
		else if (FormatName.Equals(TEXT("5.1"), ESearchCase::IgnoreCase))
		{
			Format = EMetaSoundOutputAudioFormat::FiveDotOne;
		}
		else if (FormatName.Equals(TEXT("7.1"), ESearchCase::IgnoreCase))
		{
			Format = EMetaSoundOutputAudioFormat::SevenDotOne;
		}
		else
		{
			return InvalidValue(FString::Printf(
				TEXT("Unknown format '%s'; use mono, stereo, quad, 5.1 or 7.1"), *FormatName));
		}

		FAssetPath NewPath;
		if (!ParseNewAssetPath(AssetPath, NewPath, CommandError))
		{
			return CommandError;
		}

		if (!EnsureEditorModule(CommandError))
		{
			return CommandError;
		}

		UMetaSoundBuilderSubsystem* BuilderSubsystem = UMetaSoundBuilderSubsystem::Get();
		if (BuilderSubsystem == nullptr)
		{
			return Error(CortexErrorCodes::EditorNotAvailable, TEXT("The MetaSound builder subsystem is unavailable"));
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Create MetaSound Source")));

		FMetaSoundBuilderNodeOutputHandle OnPlayHandle;
		FMetaSoundBuilderNodeInputHandle OnFinishedHandle;
		TArray<FMetaSoundBuilderNodeInputHandle> AudioOutHandles;
		EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
		UMetaSoundSourceBuilder* Builder = BuilderSubsystem->CreateSourceBuilder(
			FName(*NewPath.AssetName), OnPlayHandle, OnFinishedHandle, AudioOutHandles, Result, Format, bOneShot);
		if (Builder == nullptr || Result != EMetaSoundBuilderResult::Succeeded)
		{
			Transaction.Cancel();
			return Error(
				CortexErrorCodes::SerializationError,
				TEXT("The MetaSound source builder could not create a new source document"));
		}

		UMetaSoundEditorSubsystem& EditorSubsystem = UMetaSoundEditorSubsystem::GetChecked();
		EMetaSoundBuilderResult BuildResult = EMetaSoundBuilderResult::Failed;
		const FString Author = EditorSubsystem.GetDefaultAuthor();
		TScriptInterface<IMetaSoundDocumentInterface> Built = EditorSubsystem.BuildToAsset(
			Builder, Author, NewPath.AssetName, NewPath.PackagePath, BuildResult);
		UObject* NewAsset = Built.GetObject();
		if (NewAsset == nullptr || BuildResult != EMetaSoundBuilderResult::Succeeded)
		{
			Transaction.Cancel();
			return Error(
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Failed to build the MetaSound source asset at '%s'"), *NewPath.ObjectPath));
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(NewAsset);
		const TArray<FPageRef> Pages = DocumentInterface != nullptr
			? ListPages(DocumentInterface->GetConstDocument())
			: TArray<FPageRef>();
		if (Pages.IsEmpty())
		{
			Transaction.Cancel();
			return Error(
				CortexErrorCodes::SerializationError,
				TEXT("The created MetaSound source has no graph page"));
		}

		const FPageRef* DefaultPage = Pages.FindByPredicate([](const FPageRef& Page)
		{
			return Page.bIsDefault;
		});
		const FPageRef Page = DefaultPage != nullptr ? *DefaultPage : Pages[0];

		TArray<FString> SavedPackages;
		if (bSave && !SaveAsset(NewAsset, SavedPackages, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		NotifyMutation(NewAsset);

		TSharedPtr<FJsonObject> Data = BuildGraphDocument(NewAsset, Page);
		if (!Data.IsValid())
		{
			return Error(
				CortexErrorCodes::SerializationError,
				TEXT("The created MetaSound source document could not be read back"));
		}

		Data->SetBoolField(TEXT("created"), true);
		Data->SetArrayField(TEXT("saved_packages"), MakeSavedPackagesJson(SavedPackages));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult CreatePatch(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		bool bSave = true;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), true, bSave, CommandError))
		{
			return CommandError;
		}

		FAssetPath NewPath;
		if (!ParseNewAssetPath(AssetPath, NewPath, CommandError))
		{
			return CommandError;
		}

		if (!EnsureEditorModule(CommandError))
		{
			return CommandError;
		}

		UMetaSoundBuilderSubsystem* BuilderSubsystem = UMetaSoundBuilderSubsystem::Get();
		if (BuilderSubsystem == nullptr)
		{
			return Error(CortexErrorCodes::EditorNotAvailable, TEXT("The MetaSound builder subsystem is unavailable"));
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: Create MetaSound Patch")));

		EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
		UMetaSoundPatchBuilder* Builder = BuilderSubsystem->CreatePatchBuilder(FName(*NewPath.AssetName), Result);
		if (Builder == nullptr || Result != EMetaSoundBuilderResult::Succeeded)
		{
			Transaction.Cancel();
			return Error(
				CortexErrorCodes::SerializationError,
				TEXT("The MetaSound patch builder could not create a new patch document"));
		}

		UMetaSoundEditorSubsystem& EditorSubsystem = UMetaSoundEditorSubsystem::GetChecked();
		EMetaSoundBuilderResult BuildResult = EMetaSoundBuilderResult::Failed;
		const FString Author = EditorSubsystem.GetDefaultAuthor();
		TScriptInterface<IMetaSoundDocumentInterface> Built = EditorSubsystem.BuildToAsset(
			Builder, Author, NewPath.AssetName, NewPath.PackagePath, BuildResult);
		UObject* NewAsset = Built.GetObject();
		if (NewAsset == nullptr || BuildResult != EMetaSoundBuilderResult::Succeeded)
		{
			Transaction.Cancel();
			return Error(
				CortexErrorCodes::SerializationError,
				FString::Printf(TEXT("Failed to build the MetaSound patch asset at '%s'"), *NewPath.ObjectPath));
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(NewAsset);
		const TArray<FPageRef> Pages = DocumentInterface != nullptr
			? ListPages(DocumentInterface->GetConstDocument())
			: TArray<FPageRef>();
		if (Pages.IsEmpty())
		{
			Transaction.Cancel();
			return Error(
				CortexErrorCodes::SerializationError,
				TEXT("The created MetaSound patch has no graph page"));
		}

		const FPageRef* DefaultPage = Pages.FindByPredicate([](const FPageRef& Page)
		{
			return Page.bIsDefault;
		});
		const FPageRef Page = DefaultPage != nullptr ? *DefaultPage : Pages[0];

		TArray<FString> SavedPackages;
		if (bSave && !SaveAsset(NewAsset, SavedPackages, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		NotifyMutation(NewAsset);

		TSharedPtr<FJsonObject> Data = BuildGraphDocument(NewAsset, Page);
		if (!Data.IsValid())
		{
			return Error(
				CortexErrorCodes::SerializationError,
				TEXT("The created MetaSound patch document could not be read back"));
		}

		Data->SetBoolField(TEXT("created"), true);
		Data->SetArrayField(TEXT("saved_packages"), MakeSavedPackagesJson(SavedPackages));
		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult AddNode(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		bool bDryRun = false;
		bool bSave = false;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), false, bSave, CommandError))
		{
			return CommandError;
		}

		TArray<TSharedPtr<FJsonObject>> NodeItems;
		if (!ReadObjectArrayParam(Params, TEXT("nodes"), 200, NodeItems, CommandError))
		{
			return CommandError;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		if (!CheckFingerprint(Params, Asset, CommandError))
		{
			return CommandError;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, !bDryRun, Page, CommandError))
		{
			return CommandError;
		}

		const FMetasoundFrontendGraph* Graph = FindPageGraph(DocumentInterface->GetConstDocument(), Page.Id, CommandError);
		if (Graph == nullptr)
		{
			return CommandError;
		}

		TArray<FNodeSpec> Specs;
		Specs.Reserve(NodeItems.Num());
		for (int32 Index = 0; Index < NodeItems.Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>& Item = NodeItems[Index];

			FNodeSpec Spec;
			if (!ResolveNodeClass(Item->TryGetField(TEXT("class")), Spec.Class, Spec.FrontendClass, CommandError))
			{
				return CommandError;
			}

			if (Item->HasField(TEXT("inputs")) && !Item->HasTypedField<EJson::Object>(TEXT("inputs")))
			{
				return InvalidField(FString::Printf(TEXT("nodes item %d 'inputs' must be an object"), Index));
			}
			const TSharedPtr<FJsonObject> InputsObject = Item->HasTypedField<EJson::Object>(TEXT("inputs"))
				? Item->GetObjectField(TEXT("inputs"))
				: nullptr;
			if (InputsObject.IsValid())
			{
				const FMetasoundFrontendClassInterface& ClassInterface = Spec.FrontendClass.GetDefaultInterface();
				for (const auto& Pair : InputsObject->Values)
				{
					const FString PinName = CortexEngineCompat::JsonKeyToString(Pair.Key);
					const FName Pin(*PinName);
					const FMetasoundFrontendClassInput* ClassInput = FindClassInput(ClassInterface, Pin);
					if (ClassInput == nullptr)
					{
						TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
						Details->SetStringField(TEXT("class"), Spec.Class.ClassName.ToString());
						Details->SetStringField(TEXT("pin"), PinName);
						return Error(
							CortexMetaSoundErrorCodes::PinNotFound,
							FString::Printf(TEXT("Node class '%s' has no input pin '%s'"),
								*Spec.Class.ClassName.ToString(), *PinName),
							Details);
					}

					FMetasoundFrontendLiteral Literal;
					if (!JsonToLiteral(Pair.Value, ClassInput->TypeName, Literal, CommandError))
					{
						CommandError.ErrorDetails = MakeShared<FJsonObject>();
						CommandError.ErrorDetails->SetStringField(TEXT("class"), Spec.Class.ClassName.ToString());
						CommandError.ErrorDetails->SetStringField(TEXT("pin"), PinName);
						return CommandError;
					}

					Spec.Inputs.Add({ Pin, Literal });
				}
			}

			Specs.Add(MoveTemp(Spec));
		}

		if (bDryRun)
		{
			TArray<TSharedPtr<FJsonValue>> NodeValues;
			NodeValues.Reserve(Specs.Num());
			for (const FNodeSpec& Spec : Specs)
			{
				TSharedPtr<FJsonObject> NodeJson = MakeShared<FJsonObject>();
				NodeJson->SetObjectField(TEXT("class"), MakeClassJson(Spec.Class));
				TArray<TSharedPtr<FJsonValue>> InputValues;
				for (const FInputLiteralSpec& InputSpec : Spec.Inputs)
				{
					const FMetasoundFrontendClassInput* ClassInput = FindClassInput(
						Spec.FrontendClass.GetDefaultInterface(), InputSpec.Name);
					TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
					InputJson->SetStringField(TEXT("name"), InputSpec.Name.ToString());
					if (ClassInput != nullptr)
					{
						InputJson->SetStringField(TEXT("type"), ClassInput->TypeName.ToString());
					}
					if (const TSharedPtr<FJsonValue> ValueJson = LiteralToJson(InputSpec.Literal))
					{
						InputJson->SetField(TEXT("value"), ValueJson);
					}
					InputValues.Add(MakeShared<FJsonValueObject>(InputJson));
				}
				NodeJson->SetArrayField(TEXT("inputs"), InputValues);
				NodeValues.Add(MakeShared<FJsonValueObject>(NodeJson));
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetObjectField(TEXT("page"), MakePageJson(Page));
			Data->SetArrayField(TEXT("nodes"), NodeValues);
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetArrayField(TEXT("saved_packages"), TArray<TSharedPtr<FJsonValue>>());
			AddFingerprint(Data, Asset);
			return FCortexCommandRouter::Success(Data);
		}

		UMetaSoundBuilderBase* Builder = AcquireBuilder(Asset, CommandError);
		if (Builder == nullptr || !SetBuildPage(Builder, Page, CommandError))
		{
			return CommandError;
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: MetaSound add_node")));
		Asset->Modify();

		TArray<TSharedPtr<FJsonValue>> NodeValues;
		NodeValues.Reserve(Specs.Num());
		for (const FNodeSpec& Spec : Specs)
		{
			EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
			const FMetaSoundNodeHandle Handle = Builder->AddNodeByClassName(
				Spec.Class.ClassName, Result, Spec.Class.MajorVersion);
			if (Result != EMetaSoundBuilderResult::Succeeded || !Handle.IsSet())
			{
				Transaction.Cancel();
				return Error(
					CortexErrorCodes::ClassNotFound,
					FString::Printf(TEXT("The engine refused to add node class '%s'"),
						*Spec.Class.ClassName.ToString()));
			}

			for (const FInputLiteralSpec& InputSpec : Spec.Inputs)
			{
				EMetaSoundBuilderResult InputResult = EMetaSoundBuilderResult::Failed;
				const FMetaSoundBuilderNodeInputHandle InputHandle = Builder->FindNodeInputByName(
					Handle, InputSpec.Name, InputResult);
				if (InputResult != EMetaSoundBuilderResult::Succeeded || !InputHandle.IsSet())
				{
					Transaction.Cancel();
					return ApplyPinRefusal(
						FString::Printf(TEXT("The engine could not resolve input pin '%s' on class '%s'"),
							*InputSpec.Name.ToString(), *Spec.Class.ClassName.ToString()),
						Spec.Class.ClassName.ToString(),
						InputSpec.Name.ToString());
				}

				EMetaSoundBuilderResult DefaultResult = EMetaSoundBuilderResult::Failed;
				Builder->SetNodeInputDefault(InputHandle, InputSpec.Literal, DefaultResult);
				if (DefaultResult != EMetaSoundBuilderResult::Succeeded)
				{
					Transaction.Cancel();
					return ApplyPinRefusal(
						FString::Printf(TEXT("The engine refused the default for input pin '%s'"),
							*InputSpec.Name.ToString()),
						Spec.Class.ClassName.ToString(),
						InputSpec.Name.ToString());
				}
			}

			const FMetasoundFrontendNode* Node = nullptr;
			const FMetasoundFrontendGraph* CurrentGraph = FindPageGraph(
				DocumentInterface->GetConstDocument(), Page.Id, CommandError);
			if (CurrentGraph == nullptr || !FindNodeInGraph(*CurrentGraph, Handle.NodeID, Node))
			{
				Transaction.Cancel();
				return Error(
					CortexErrorCodes::ReadbackMismatch,
					FString::Printf(TEXT("The added node '%s' is missing from the document readback"),
						*Spec.Class.ClassName.ToString()));
			}

			NodeValues.Add(MakeShared<FJsonValueObject>(MakeNodeResultJson(*CurrentGraph, *Node, Spec)));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("nodes"), NodeValues);
		Data->SetNumberField(TEXT("changed"), Specs.Num());

		bool bSaved = false;
		if (!ApplyMutation(Asset, Page, bSave, Data, bSaved, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult Connect(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		bool bDryRun = false;
		bool bSave = false;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), false, bSave, CommandError))
		{
			return CommandError;
		}

		TArray<TSharedPtr<FJsonObject>> ConnectionItems;
		if (!ReadObjectArrayParam(Params, TEXT("connections"), 400, ConnectionItems, CommandError))
		{
			return CommandError;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		if (!CheckFingerprint(Params, Asset, CommandError))
		{
			return CommandError;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, !bDryRun, Page, CommandError))
		{
			return CommandError;
		}

		const FMetasoundFrontendGraph* Graph = FindPageGraph(DocumentInterface->GetConstDocument(), Page.Id, CommandError);
		if (Graph == nullptr)
		{
			return CommandError;
		}

		TArray<FConnectionSpec> Specs;
		Specs.Reserve(ConnectionItems.Num());
		TSet<FGuid> ClaimedInputs;
		UMetaSoundBuilderBase* Builder = AcquireBuilder(Asset, CommandError);
		if (Builder == nullptr)
		{
			return CommandError;
		}
		if (!bDryRun && !SetBuildPage(Builder, Page, CommandError))
		{
			return CommandError;
		}
		FMetaSoundFrontendDocumentBuilder* DocumentBuilder = &Builder->GetBuilder();

		for (int32 Index = 0; Index < ConnectionItems.Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>& Item = ConnectionItems[Index];
			const TSharedPtr<FJsonObject>* FromObject = nullptr;
			const TSharedPtr<FJsonObject>* ToObject = nullptr;
			if (!Item->TryGetObjectField(TEXT("from"), FromObject) || FromObject == nullptr
				|| !Item->TryGetObjectField(TEXT("to"), ToObject) || ToObject == nullptr)
			{
				return InvalidField(FString::Printf(
					TEXT("connections item %d needs 'from' and 'to' objects"), Index));
			}

			FConnectionSpec Spec;
			Spec.FromNode = ResolveNodeRef(*Graph, *FromObject, TEXT("connections[].from"), CommandError);
			if (Spec.FromNode == nullptr)
			{
				return CommandError;
			}
			Spec.ToNode = ResolveNodeRef(*Graph, *ToObject, TEXT("connections[].to"), CommandError);
			if (Spec.ToNode == nullptr)
			{
				return CommandError;
			}

			FString OutputName;
			FString InputName;
			if (!(*FromObject)->TryGetStringField(TEXT("output"), OutputName) || OutputName.IsEmpty())
			{
				return InvalidField(FString::Printf(
					TEXT("connections item %d needs 'from.output'"), Index));
			}
			if (!(*ToObject)->TryGetStringField(TEXT("input"), InputName) || InputName.IsEmpty())
			{
				return InvalidField(FString::Printf(
					TEXT("connections item %d needs 'to.input'"), Index));
			}

			Spec.FromVertex = FindVertex(Spec.FromNode->Interface.Outputs, FName(*OutputName));
			if (Spec.FromVertex == nullptr)
			{
				return ApplyPinRefusal(
					FString::Printf(TEXT("Node '%s' has no output pin '%s'"),
						*Spec.FromNode->Name.ToString(), *OutputName),
					Spec.FromNode->Name.ToString(),
					OutputName);
			}

			Spec.ToVertex = FindVertex(Spec.ToNode->Interface.Inputs, FName(*InputName));
			if (Spec.ToVertex == nullptr)
			{
				return ApplyPinRefusal(
					FString::Printf(TEXT("Node '%s' has no input pin '%s'"),
						*Spec.ToNode->Name.ToString(), *InputName),
					Spec.ToNode->Name.ToString(),
					InputName);
			}

			for (const FMetasoundFrontendEdge& Edge : Graph->Edges)
			{
				if (Edge.ToNodeID == Spec.ToNode->GetID() && Edge.ToVertexID == Spec.ToVertex->VertexID)
				{
					const FMetasoundFrontendNode* CurrentFrom = nullptr;
					FindNodeInGraph(*Graph, Edge.FromNodeID, CurrentFrom);
					TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
					Details->SetStringField(TEXT("node"), Spec.ToNode->GetID().ToString(EGuidFormats::DigitsWithHyphens));
					Details->SetStringField(TEXT("input"), InputName);
					Details->SetStringField(TEXT("connected_node"), Edge.FromNodeID.ToString(EGuidFormats::DigitsWithHyphens));
					if (CurrentFrom != nullptr)
					{
						Details->SetStringField(TEXT("connected_node_name"), CurrentFrom->Name.ToString());
					}
					return Error(
						CortexMetaSoundErrorCodes::ConnectionExists,
						FString::Printf(TEXT("Input pin '%s' on node '%s' already has an incoming connection"),
							*InputName, *Spec.ToNode->Name.ToString()),
						Details);
				}
			}

			if (ClaimedInputs.Contains(Spec.ToVertex->VertexID))
			{
				return Error(
					CortexMetaSoundErrorCodes::ConnectionExists,
					FString::Printf(TEXT("Input pin '%s' on node '%s' is connected twice in this batch"),
						*InputName, *Spec.ToNode->Name.ToString()));
			}
			ClaimedInputs.Add(Spec.ToVertex->VertexID);

			if (DocumentBuilder != nullptr)
			{
				const FMetasoundFrontendEdge NewEdge
				{
					Spec.FromNode->GetID(),
					Spec.FromVertex->VertexID,
					Spec.ToNode->GetID(),
					Spec.ToVertex->VertexID
				};
				const Metasound::Frontend::EInvalidEdgeReason Reason = DocumentBuilder->IsValidEdge(NewEdge, &Page.Id);
				if (Reason != Metasound::Frontend::EInvalidEdgeReason::None)
				{
					switch (Reason)
					{
					case Metasound::Frontend::EInvalidEdgeReason::MissingOutput:
					case Metasound::Frontend::EInvalidEdgeReason::MissingInput:
						return ApplyPinRefusal(
							TEXT("The engine reported a missing vertex for this connection"),
							Spec.ToNode->Name.ToString(),
							InputName);

					case Metasound::Frontend::EInvalidEdgeReason::MismatchedDataType:
						return Error(
							CortexMetaSoundErrorCodes::PinTypeMismatch,
							FString::Printf(TEXT("Output '%s' (%s) cannot connect to input '%s' (%s)"),
								*OutputName, *Spec.FromVertex->TypeName.ToString(),
								*InputName, *Spec.ToVertex->TypeName.ToString()));

					case Metasound::Frontend::EInvalidEdgeReason::MismatchedAccessType:
						return InvalidOperationError(FString::Printf(
							TEXT("Output '%s' and input '%s' have incompatible access types"),
							*OutputName, *InputName));

					default:
						return InvalidOperationError(FString::Printf(
							TEXT("The engine refused the connection from '%s' to '%s'"),
							*OutputName, *InputName));
					}
				}
			}

			Specs.Add(Spec);
		}

		auto MakeConnectionJson = [](const FConnectionSpec& Spec)
		{
			TSharedPtr<FJsonObject> FromJson = MakeShared<FJsonObject>();
			FromJson->SetStringField(TEXT("node"), Spec.FromNode->GetID().ToString(EGuidFormats::DigitsWithHyphens));
			FromJson->SetStringField(TEXT("output"), Spec.FromVertex->Name.ToString());

			TSharedPtr<FJsonObject> ToJson = MakeShared<FJsonObject>();
			ToJson->SetStringField(TEXT("node"), Spec.ToNode->GetID().ToString(EGuidFormats::DigitsWithHyphens));
			ToJson->SetStringField(TEXT("input"), Spec.ToVertex->Name.ToString());

			TSharedPtr<FJsonObject> ConnectionJson = MakeShared<FJsonObject>();
			ConnectionJson->SetObjectField(TEXT("from"), FromJson);
			ConnectionJson->SetObjectField(TEXT("to"), ToJson);
			return ConnectionJson;
		};

		if (bDryRun)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Specs.Num());
			for (const FConnectionSpec& Spec : Specs)
			{
				Values.Add(MakeShared<FJsonValueObject>(MakeConnectionJson(Spec)));
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetObjectField(TEXT("page"), MakePageJson(Page));
			Data->SetArrayField(TEXT("connections"), Values);
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetArrayField(TEXT("saved_packages"), TArray<TSharedPtr<FJsonValue>>());
			AddFingerprint(Data, Asset);
			return FCortexCommandRouter::Success(Data);
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: MetaSound connect")));
		Asset->Modify();

		for (const FConnectionSpec& Spec : Specs)
		{
			EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
			const FMetaSoundBuilderNodeOutputHandle OutputHandle(Spec.FromNode->GetID(), Spec.FromVertex->VertexID);
			const FMetaSoundBuilderNodeInputHandle InputHandle(Spec.ToNode->GetID(), Spec.ToVertex->VertexID);
			Builder->ConnectNodes(OutputHandle, InputHandle, Result);
			if (Result != EMetaSoundBuilderResult::Succeeded)
			{
				Transaction.Cancel();
				return InvalidOperationError(FString::Printf(
					TEXT("The engine refused the connection from '%s.%s' to '%s.%s'"),
					*Spec.FromNode->Name.ToString(), *Spec.FromVertex->Name.ToString(),
					*Spec.ToNode->Name.ToString(), *Spec.ToVertex->Name.ToString()));
			}
		}

		TArray<TSharedPtr<FJsonValue>> ConnectionValues;
		ConnectionValues.Reserve(Specs.Num());
		for (const FConnectionSpec& Spec : Specs)
		{
			ConnectionValues.Add(MakeShared<FJsonValueObject>(MakeConnectionJson(Spec)));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("connections"), ConnectionValues);
		Data->SetNumberField(TEXT("changed"), Specs.Num());

		bool bSaved = false;
		if (!ApplyMutation(Asset, Page, bSave, Data, bSaved, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult SetInput(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		bool bDryRun = false;
		bool bSave = false;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), false, bSave, CommandError))
		{
			return CommandError;
		}

		TArray<TSharedPtr<FJsonObject>> InputItems;
		if (!ReadObjectArrayParam(Params, TEXT("inputs"), 400, InputItems, CommandError))
		{
			return CommandError;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		if (!CheckFingerprint(Params, Asset, CommandError))
		{
			return CommandError;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, !bDryRun, Page, CommandError))
		{
			return CommandError;
		}

		const FMetasoundFrontendGraph* Graph = FindPageGraph(DocumentInterface->GetConstDocument(), Page.Id, CommandError);
		if (Graph == nullptr)
		{
			return CommandError;
		}

		TArray<FInputSpec> Specs;
		Specs.Reserve(InputItems.Num());
		for (int32 Index = 0; Index < InputItems.Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>& Item = InputItems[Index];

			FInputSpec Spec;
			Spec.Node = ResolveNodeRef(*Graph, Item, TEXT("inputs[]"), CommandError);
			if (Spec.Node == nullptr)
			{
				return CommandError;
			}

			FString InputName;
			if (!Item->TryGetStringField(TEXT("input"), InputName) || InputName.IsEmpty())
			{
				return InvalidField(FString::Printf(TEXT("inputs item %d needs 'input'"), Index));
			}

			Spec.Input = FindVertex(Spec.Node->Interface.Inputs, FName(*InputName));
			if (Spec.Input == nullptr)
			{
				return ApplyPinRefusal(
					FString::Printf(TEXT("Node '%s' has no input pin '%s'"),
						*Spec.Node->Name.ToString(), *InputName),
					Spec.Node->Name.ToString(),
					InputName);
			}

			const TSharedPtr<FJsonValue> Value = Item->TryGetField(TEXT("value"));
			if (!Value.IsValid())
			{
				return InvalidField(FString::Printf(TEXT("inputs item %d needs 'value'"), Index));
			}

			if (!JsonToLiteral(Value, Spec.Input->TypeName, Spec.Literal, CommandError))
			{
				CommandError.ErrorDetails = MakeShared<FJsonObject>();
				CommandError.ErrorDetails->SetStringField(TEXT("node"), Spec.Node->Name.ToString());
				CommandError.ErrorDetails->SetStringField(TEXT("pin"), InputName);
				CommandError.ErrorDetails->SetStringField(TEXT("type"), Spec.Input->TypeName.ToString());
				return CommandError;
			}

			Spec.Value = Value;
			Specs.Add(Spec);
		}

		auto MakeInputJson = [](const FInputSpec& Spec)
		{
			TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
			InputJson->SetStringField(TEXT("node"), Spec.Node->GetID().ToString(EGuidFormats::DigitsWithHyphens));
			InputJson->SetStringField(TEXT("input"), Spec.Input->Name.ToString());
			InputJson->SetStringField(TEXT("type"), Spec.Input->TypeName.ToString());
			if (Spec.Value.IsValid())
			{
				InputJson->SetField(TEXT("value"), Spec.Value);
			}
			return InputJson;
		};

		if (bDryRun)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Specs.Num());
			for (const FInputSpec& Spec : Specs)
			{
				Values.Add(MakeShared<FJsonValueObject>(MakeInputJson(Spec)));
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetObjectField(TEXT("page"), MakePageJson(Page));
			Data->SetArrayField(TEXT("inputs"), Values);
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetArrayField(TEXT("saved_packages"), TArray<TSharedPtr<FJsonValue>>());
			AddFingerprint(Data, Asset);
			return FCortexCommandRouter::Success(Data);
		}

		UMetaSoundBuilderBase* Builder = AcquireBuilder(Asset, CommandError);
		if (Builder == nullptr || !SetBuildPage(Builder, Page, CommandError))
		{
			return CommandError;
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: MetaSound set_input")));
		Asset->Modify();

		for (const FInputSpec& Spec : Specs)
		{
			EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
			const FMetaSoundBuilderNodeInputHandle InputHandle = Builder->FindNodeInputByName(
				FMetaSoundNodeHandle{ Spec.Node->GetID() }, Spec.Input->Name, Result);
			if (Result != EMetaSoundBuilderResult::Succeeded)
			{
				Transaction.Cancel();
				return ApplyPinRefusal(
					FString::Printf(TEXT("The engine could not resolve input pin '%s'"), *Spec.Input->Name.ToString()),
					Spec.Node->Name.ToString(),
					Spec.Input->Name.ToString());
			}

			EMetaSoundBuilderResult DefaultResult = EMetaSoundBuilderResult::Failed;
			Builder->SetNodeInputDefault(InputHandle, Spec.Literal, DefaultResult);
			if (DefaultResult != EMetaSoundBuilderResult::Succeeded)
			{
				Transaction.Cancel();
				return ApplyPinRefusal(
					FString::Printf(TEXT("The engine refused the default for input pin '%s'"),
						*Spec.Input->Name.ToString()),
					Spec.Node->Name.ToString(),
					Spec.Input->Name.ToString());
			}
		}

		TArray<TSharedPtr<FJsonValue>> InputValues;
		InputValues.Reserve(Specs.Num());
		for (const FInputSpec& Spec : Specs)
		{
			InputValues.Add(MakeShared<FJsonValueObject>(MakeInputJson(Spec)));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("inputs"), InputValues);
		Data->SetNumberField(TEXT("changed"), Specs.Num());

		bool bSaved = false;
		if (!ApplyMutation(Asset, Page, bSave, Data, bSaved, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult AddGraphInput(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		bool bDryRun = false;
		bool bSave = false;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), false, bSave, CommandError))
		{
			return CommandError;
		}

		TArray<TSharedPtr<FJsonObject>> InputItems;
		if (!ReadObjectArrayParam(Params, TEXT("inputs"), 100, InputItems, CommandError))
		{
			return CommandError;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		if (!CheckFingerprint(Params, Asset, CommandError))
		{
			return CommandError;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, !bDryRun, Page, CommandError))
		{
			return CommandError;
		}

		const FMetasoundFrontendClassInterface& Interface =
			DocumentInterface->GetConstDocument().RootGraph.GetDefaultInterface();

		TArray<FGraphInputSpec> Specs;
		Specs.Reserve(InputItems.Num());
		TSet<FName> ClaimedNames;
		for (int32 Index = 0; Index < InputItems.Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>& Item = InputItems[Index];

			FGraphInputSpec Spec;
			FString NameString;
			FString TypeString;
			if (!Item->TryGetStringField(TEXT("name"), NameString) || NameString.IsEmpty())
			{
				return InvalidField(FString::Printf(TEXT("inputs item %d needs 'name'"), Index));
			}
			if (!Item->TryGetStringField(TEXT("type"), TypeString) || TypeString.IsEmpty())
			{
				return InvalidField(FString::Printf(TEXT("inputs item %d needs 'type'"), Index));
			}

			Spec.Name = FName(*NameString);
			Spec.Type = FName(*TypeString);

			if (FindClassInput(Interface, Spec.Name) != nullptr || ClaimedNames.Contains(Spec.Name))
			{
				return Error(
					CortexErrorCodes::NameCollision,
					FString::Printf(TEXT("A graph input named '%s' already exists"), *NameString),
					nullptr);
			}
			ClaimedNames.Add(Spec.Name);

			if (!ResolveGraphInputType(TypeString, CommandError))
			{
				return CommandError;
			}

			const TSharedPtr<FJsonValue> Default = Item->TryGetField(TEXT("default"));
			if (!Default.IsValid())
			{
				return InvalidField(FString::Printf(TEXT("inputs item %d needs 'default' for type '%s'"),
					Index, *TypeString));
			}

			if (!JsonToLiteral(Default, Spec.Type, Spec.Default, CommandError))
			{
				CommandError.ErrorDetails = MakeShared<FJsonObject>();
				CommandError.ErrorDetails->SetStringField(TEXT("input"), NameString);
				CommandError.ErrorDetails->SetStringField(TEXT("type"), TypeString);
				return CommandError;
			}

			Spec.DefaultJson = Default;
			Specs.Add(Spec);
		}

		auto MakeInputJson = [](const FGraphInputSpec& Spec)
		{
			TSharedPtr<FJsonObject> InputJson = MakeShared<FJsonObject>();
			InputJson->SetStringField(TEXT("name"), Spec.Name.ToString());
			InputJson->SetStringField(TEXT("type"), Spec.Type.ToString());
			if (Spec.DefaultJson.IsValid())
			{
				InputJson->SetField(TEXT("default"), Spec.DefaultJson);
			}
			return InputJson;
		};

		if (bDryRun)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Specs.Num());
			for (const FGraphInputSpec& Spec : Specs)
			{
				Values.Add(MakeShared<FJsonValueObject>(MakeInputJson(Spec)));
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetObjectField(TEXT("page"), MakePageJson(Page));
			Data->SetArrayField(TEXT("inputs"), Values);
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetArrayField(TEXT("saved_packages"), TArray<TSharedPtr<FJsonValue>>());
			AddFingerprint(Data, Asset);
			return FCortexCommandRouter::Success(Data);
		}

		UMetaSoundBuilderBase* Builder = AcquireBuilder(Asset, CommandError);
		if (Builder == nullptr || !SetBuildPage(Builder, Page, CommandError))
		{
			return CommandError;
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: MetaSound add_graph_input")));
		Asset->Modify();

		for (const FGraphInputSpec& Spec : Specs)
		{
			EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
			const FMetaSoundBuilderNodeOutputHandle Handle = Builder->AddGraphInputNode(
				Spec.Name, Spec.Type, Spec.Default, Result);
			if (Result != EMetaSoundBuilderResult::Succeeded || !Handle.IsSet())
			{
				Transaction.Cancel();
				return Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("The engine refused graph input '%s' of type '%s'"),
						*Spec.Name.ToString(), *Spec.Type.ToString()));
			}
		}

		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Specs.Num());
		for (const FGraphInputSpec& Spec : Specs)
		{
			Values.Add(MakeShared<FJsonValueObject>(MakeInputJson(Spec)));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("inputs"), Values);
		Data->SetNumberField(TEXT("changed"), Specs.Num());

		bool bSaved = false;
		if (!ApplyMutation(Asset, Page, bSave, Data, bSaved, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		return FCortexCommandRouter::Success(Data);
	}

	FCortexCommandResult AddGraphOutput(const TSharedPtr<FJsonObject>& Params)
	{
		FString AssetPath;
		bool bDryRun = false;
		bool bSave = false;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadBoolParam(Params, TEXT("dry_run"), false, bDryRun, CommandError)
			|| !ReadBoolParam(Params, TEXT("save"), false, bSave, CommandError))
		{
			return CommandError;
		}

		TArray<TSharedPtr<FJsonObject>> OutputItems;
		if (!ReadObjectArrayParam(Params, TEXT("outputs"), 100, OutputItems, CommandError))
		{
			return CommandError;
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		if (!CheckFingerprint(Params, Asset, CommandError))
		{
			return CommandError;
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolvePage(DocumentInterface->GetConstDocument(), Params, !bDryRun, Page, CommandError))
		{
			return CommandError;
		}

		const FMetasoundFrontendClassInterface& Interface =
			DocumentInterface->GetConstDocument().RootGraph.GetDefaultInterface();

		TArray<FGraphOutputSpec> Specs;
		Specs.Reserve(OutputItems.Num());
		TSet<FName> ClaimedNames;
		for (int32 Index = 0; Index < OutputItems.Num(); ++Index)
		{
			const TSharedPtr<FJsonObject>& Item = OutputItems[Index];

			FGraphOutputSpec Spec;
			FString NameString;
			FString TypeString;
			if (!Item->TryGetStringField(TEXT("name"), NameString) || NameString.IsEmpty())
			{
				return InvalidField(FString::Printf(TEXT("outputs item %d needs 'name'"), Index));
			}
			if (!Item->TryGetStringField(TEXT("type"), TypeString) || TypeString.IsEmpty())
			{
				return InvalidField(FString::Printf(TEXT("outputs item %d needs 'type'"), Index));
			}

			Spec.Name = FName(*NameString);
			Spec.Type = FName(*TypeString);

			if (FindClassOutput(Interface, Spec.Name) != nullptr || ClaimedNames.Contains(Spec.Name))
			{
				return Error(
					CortexErrorCodes::NameCollision,
					FString::Printf(TEXT("A graph output named '%s' already exists"), *NameString),
					nullptr);
			}
			ClaimedNames.Add(Spec.Name);

			if (!ResolveGraphInputType(TypeString, CommandError))
			{
				return CommandError;
			}

			bool bDefaultOk = true;
			FMetasoundFrontendLiteral Default;
			if (Item->TryGetField(TEXT("default")).IsValid())
			{
				bDefaultOk = JsonToLiteral(Item->TryGetField(TEXT("default")), Spec.Type, Default, CommandError);
			}
			if (!bDefaultOk)
			{
				CommandError.ErrorDetails = MakeShared<FJsonObject>();
				CommandError.ErrorDetails->SetStringField(TEXT("output"), NameString);
				CommandError.ErrorDetails->SetStringField(TEXT("type"), TypeString);
				return CommandError;
			}

			Spec.Default = Default;
			Spec.DefaultJson = Item->TryGetField(TEXT("default"));
			Specs.Add(Spec);
		}

		auto MakeOutputJson = [](const FGraphOutputSpec& Spec)
		{
			TSharedPtr<FJsonObject> OutputJson = MakeShared<FJsonObject>();
			OutputJson->SetStringField(TEXT("name"), Spec.Name.ToString());
			OutputJson->SetStringField(TEXT("type"), Spec.Type.ToString());
			if (Spec.DefaultJson.IsValid())
			{
				OutputJson->SetField(TEXT("default"), Spec.DefaultJson);
			}
			return OutputJson;
		};

		if (bDryRun)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Specs.Num());
			for (const FGraphOutputSpec& Spec : Specs)
			{
				Values.Add(MakeShared<FJsonValueObject>(MakeOutputJson(Spec)));
			}

			TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
			Data->SetObjectField(TEXT("page"), MakePageJson(Page));
			Data->SetArrayField(TEXT("outputs"), Values);
			Data->SetBoolField(TEXT("dry_run"), true);
			Data->SetNumberField(TEXT("changed"), 0);
			Data->SetArrayField(TEXT("saved_packages"), TArray<TSharedPtr<FJsonValue>>());
			AddFingerprint(Data, Asset);
			return FCortexCommandRouter::Success(Data);
		}

		UMetaSoundBuilderBase* Builder = AcquireBuilder(Asset, CommandError);
		if (Builder == nullptr || !SetBuildPage(Builder, Page, CommandError))
		{
			return CommandError;
		}

		FScopedTransaction Transaction(FText::FromString(TEXT("Cortex: MetaSound add_graph_output")));
		Asset->Modify();

		for (const FGraphOutputSpec& Spec : Specs)
		{
			EMetaSoundBuilderResult Result = EMetaSoundBuilderResult::Failed;
			const FMetaSoundBuilderNodeInputHandle Handle = Builder->AddGraphOutputNode(
				Spec.Name, Spec.Type, Spec.Default, Result);
			if (Result != EMetaSoundBuilderResult::Succeeded || !Handle.IsSet())
			{
				Transaction.Cancel();
				return Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("The engine refused graph output '%s' of type '%s'"),
						*Spec.Name.ToString(), *Spec.Type.ToString()));
			}
		}

		TArray<TSharedPtr<FJsonValue>> Values;
		Values.Reserve(Specs.Num());
		for (const FGraphOutputSpec& Spec : Specs)
		{
			Values.Add(MakeShared<FJsonValueObject>(MakeOutputJson(Spec)));
		}

		TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
		Data->SetArrayField(TEXT("outputs"), Values);
		Data->SetNumberField(TEXT("changed"), Specs.Num());

		bool bSaved = false;
		if (!ApplyMutation(Asset, Page, bSave, Data, bSaved, CommandError))
		{
			Transaction.Cancel();
			return CommandError;
		}

		return FCortexCommandRouter::Success(Data);
	}
} // namespace CortexMetaSound
