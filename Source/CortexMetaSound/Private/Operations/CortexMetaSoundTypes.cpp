#include "Operations/CortexMetaSoundTypes.h"

#include "CortexCommandRouter.h"
#include "CortexMetaSoundErrorCodes.h"
#include "MetasoundFrontendDataTypeRegistry.h"
#include "MetasoundFrontendNodeClassRegistry.h"
#include "MetasoundFrontendSearchEngine.h"
#include "Metasound.h"
#include "MetasoundSettings.h"
#include "MetasoundSource.h"
#include "Misc/Crc.h"

namespace CortexMetaSound
{
	FCortexCommandResult Error(
		const FString& Code,
		const FString& Message,
		TSharedPtr<FJsonObject> Details)
	{
		return FCortexCommandRouter::Error(Code, Message, MoveTemp(Details));
	}

	FCortexCommandResult InvalidField(const FString& Message, TSharedPtr<FJsonObject> Details)
	{
		return Error(CortexErrorCodes::InvalidField, Message, MoveTemp(Details));
	}

	FCortexCommandResult InvalidValue(const FString& Message, TSharedPtr<FJsonObject> Details)
	{
		return Error(CortexErrorCodes::InvalidValue, Message, MoveTemp(Details));
	}

	FCortexCommandResult InvalidOperationError(const FString& Message, TSharedPtr<FJsonObject> Details)
	{
		return Error(CortexErrorCodes::InvalidOperation, Message, MoveTemp(Details));
	}

	namespace
	{
		TSharedPtr<FJsonObject> MakePagesDetails(const TArray<FPageRef>& Pages)
		{
			TArray<TSharedPtr<FJsonValue>> PageValues;
			PageValues.Reserve(Pages.Num());
			for (const FPageRef& Page : Pages)
			{
				TSharedPtr<FJsonObject> PageJson = MakeShared<FJsonObject>();
				PageJson->SetStringField(TEXT("name"), Page.Name.ToString());
				PageJson->SetStringField(TEXT("id"), Page.Id.ToString(EGuidFormats::DigitsWithHyphens));
				PageJson->SetBoolField(TEXT("is_default"), Page.bIsDefault);
				PageValues.Add(MakeShared<FJsonValueObject>(PageJson));
			}

			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("pages"), PageValues);
			return Details;
		}

		FString FullName(const FMetasoundFrontendClassName& ClassName)
		{
			return ClassName.ToString();
		}

		TSharedPtr<FJsonObject> MakeCandidatesDetails(const TArray<FString>& Candidates)
		{
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Candidates.Num());
			for (const FString& Candidate : Candidates)
			{
				Values.Add(MakeShared<FJsonValueString>(Candidate));
			}

			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("candidates"), Values);
			return Details;
		}

		bool ResolveRegisteredClass(
			const FMetasoundFrontendClassName& ClassName,
			int32 MajorVersion,
			FNodeClassRef& OutClass,
			FMetasoundFrontendClass& OutFrontendClass,
			FCortexCommandResult& OutError)
		{
			using namespace Metasound::Frontend;

			FMetaSoundClassInfo Info;
			if (!ISearchEngine::Get().FindRegisteredClass(ClassName, MajorVersion, Info))
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("class"), FullName(ClassName));
				Details->SetNumberField(TEXT("major_version"), MajorVersion);
				OutError = Error(
					CortexErrorCodes::ClassNotFound,
					FString::Printf(TEXT("No registered MetaSound node class named '%s' (major version %d)"),
						*FullName(ClassName), MajorVersion),
					Details);
				return false;
			}

			if (!EnumHasAnyFlags(Info.AccessFlags, EMetasoundFrontendClassAccessFlags::Referenceable))
			{
				OutError = Error(
					CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("MetaSound node class '%s' is not referenceable"), *FullName(ClassName)));
				return false;
			}

			if (!INodeClassRegistry::GetChecked().FindFrontendClassFromRegistered(
				Info.ToRegistryKey(), OutFrontendClass))
			{
				OutError = Error(
					CortexErrorCodes::ClassNotFound,
					FString::Printf(TEXT("MetaSound node class '%s' is registered but has no frontend class"),
						*FullName(ClassName)));
				return false;
			}

			OutClass.ClassName = ClassName;
			OutClass.MajorVersion = MajorVersion;
			return true;
		}

		void AppendLine(FString& Text, const FString& Line)
		{
			Text += Line;
			Text += TEXT("\n");
		}

		FString AccessTypeLabel(EMetasoundFrontendVertexAccessType AccessType)
		{
			switch (AccessType)
			{
			case EMetasoundFrontendVertexAccessType::Value:
				return TEXT("value");

			case EMetasoundFrontendVertexAccessType::Reference:
				return TEXT("reference");

			default:
				return TEXT("unset");
			}
		}
	} // namespace

	bool ReadStringParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bRequired,
		FString& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue.Reset();
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			if (bRequired)
			{
				OutError = InvalidField(FString::Printf(TEXT("Missing required parameter '%s'"), Field));
				return false;
			}
			return true;
		}

		if (!Params->TryGetStringField(Field, OutValue) || OutValue.IsEmpty())
		{
			OutError = InvalidField(FString::Printf(TEXT("Parameter '%s' must be a non-empty string"), Field));
			return false;
		}

		return true;
	}

	bool ReadBoolParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		bool bDefault,
		bool& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = bDefault;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}

		if (!Params->TryGetBoolField(Field, OutValue))
		{
			OutError = InvalidField(FString::Printf(TEXT("Parameter '%s' must be a boolean"), Field));
			return false;
		}

		return true;
	}

	bool ReadNumberParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		double Default,
		double Min,
		double Max,
		double& OutValue,
		FCortexCommandResult& OutError)
	{
		OutValue = Default;
		if (!Params.IsValid() || !Params->HasField(Field))
		{
			return true;
		}

		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		if (!Value.IsValid() || Value->Type != EJson::Number)
		{
			OutError = InvalidField(FString::Printf(TEXT("Parameter '%s' must be a number"), Field));
			return false;
		}

		const double Number = Value->AsNumber();
		if (!FMath::IsFinite(Number) || Number < Min || Number > Max)
		{
			OutError = InvalidValue(FString::Printf(
				TEXT("Parameter '%s' must be between %g and %g"), Field, Min, Max));
			return false;
		}

		OutValue = Number;
		return true;
	}

	bool ReadObjectArrayParam(
		const TSharedPtr<FJsonObject>& Params,
		const TCHAR* Field,
		int32 MaxItems,
		TArray<TSharedPtr<FJsonObject>>& OutItems,
		FCortexCommandResult& OutError)
	{
		OutItems.Reset();

		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Params.IsValid()
			|| !Params->TryGetArrayField(Field, Values)
			|| Values == nullptr)
		{
			OutError = InvalidField(FString::Printf(TEXT("Parameter '%s' must be a non-empty array"), Field));
			return false;
		}

		if (Values->Num() == 0)
		{
			OutError = InvalidField(FString::Printf(TEXT("Parameter '%s' must not be empty"), Field));
			return false;
		}

		if (Values->Num() > MaxItems)
		{
			OutError = Error(
				CortexErrorCodes::LimitExceeded,
				FString::Printf(TEXT("Parameter '%s' accepts at most %d items; %d were supplied"),
					Field, MaxItems, Values->Num()));
			return false;
		}

		OutItems.Reserve(Values->Num());
		for (int32 Index = 0; Index < Values->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& Value = (*Values)[Index];
			const TSharedPtr<FJsonObject> Item = Value.IsValid() ? Value->AsObject() : nullptr;
			if (!Item.IsValid())
			{
				OutError = InvalidField(FString::Printf(
					TEXT("Parameter '%s' item %d must be an object"), Field, Index));
				return false;
			}
			OutItems.Add(Item);
		}

		return true;
	}

	TArray<FPageRef> ListPages(const FMetasoundFrontendDocument& Document)
	{
		TArray<FPageRef> Pages;
		const TArray<FMetasoundFrontendGraph>& Graphs = Document.RootGraph.GetConstGraphPages();
		Pages.Reserve(Graphs.Num());
		for (const FMetasoundFrontendGraph& Graph : Graphs)
		{
			FPageRef Page;
			Page.Id = Graph.PageID;
			Page.Name = UMetaSoundSettings::GetPageName(Graph.PageID);
			Page.bIsDefault = Graph.PageID == Metasound::Frontend::DefaultPageID;
			Pages.Add(Page);
		}
		return Pages;
	}

	bool ResolvePage(
		const FMetasoundFrontendDocument& Document,
		const TSharedPtr<FJsonObject>& Params,
		bool bForWrite,
		FPageRef& OutPage,
		FCortexCommandResult& OutError)
	{
		const TArray<FPageRef> Pages = ListPages(Document);
		if (Pages.IsEmpty())
		{
			OutError = Error(CortexMetaSoundErrorCodes::PageNotFound, TEXT("The MetaSound document has no graph pages"));
			return false;
		}

		FString RequestedPage;
		if (!ReadStringParam(Params, TEXT("page"), false, RequestedPage, OutError))
		{
			return false;
		}

		const FPageRef* Selected = nullptr;
		if (RequestedPage.IsEmpty())
		{
			if (Pages.Num() != 1)
			{
				OutError = Error(
					CortexMetaSoundErrorCodes::PageRequired,
					FString::Printf(TEXT("This MetaSound has %d pages; pass 'page' naming one of them"), Pages.Num()),
					MakePagesDetails(Pages));
				return false;
			}
			Selected = &Pages[0];
		}
		else
		{
			FGuid RequestedId;
			if (FGuid::Parse(RequestedPage, RequestedId))
			{
				Selected = Pages.FindByPredicate([&RequestedId](const FPageRef& Page)
				{
					return Page.Id == RequestedId;
				});
			}

			if (Selected == nullptr)
			{
				Selected = Pages.FindByPredicate([&RequestedPage](const FPageRef& Page)
				{
					return Page.Name.ToString().Equals(RequestedPage, ESearchCase::IgnoreCase);
				});
			}

			if (Selected == nullptr)
			{
				OutError = Error(
					CortexMetaSoundErrorCodes::PageNotFound,
					FString::Printf(TEXT("No page named or identified by '%s' exists in this MetaSound"), *RequestedPage),
					MakePagesDetails(Pages));
				return false;
			}
		}

		if (bForWrite)
		{
			const UMetaSoundSettings* Settings = GetDefault<UMetaSoundSettings>();
			if (Settings == nullptr || Settings->FindPageSettings(Selected->Id) == nullptr)
			{
				OutError = Error(
					CortexMetaSoundErrorCodes::PageNotFound,
					FString::Printf(
						TEXT("Page '%s' is not registered with the MetaSound page settings and cannot be edited"),
						*Selected->Name.ToString()),
					MakePagesDetails(Pages));
				return false;
			}
		}

		OutPage = *Selected;
		return true;
	}

	const FMetasoundFrontendGraph* FindPageGraph(
		const FMetasoundFrontendDocument& Document,
		const FGuid& PageId,
		FCortexCommandResult& OutError)
	{
		const FMetasoundFrontendGraph* Graph = Document.RootGraph.FindConstGraph(PageId);
		if (Graph == nullptr)
		{
			OutError = Error(
				CortexMetaSoundErrorCodes::PageNotFound,
				FString::Printf(TEXT("The MetaSound document has no graph for page %s"),
					*FormatPageId(PageId)));
			return nullptr;
		}
		return Graph;
	}

	const FMetasoundFrontendClass* FindDependency(const FMetasoundFrontendDocument& Document, const FGuid& ClassId)
	{
		for (const FMetasoundFrontendClass& Dependency : Document.Dependencies)
		{
			if (Dependency.ID == ClassId)
			{
				return &Dependency;
			}
		}
		return nullptr;
	}

	const FMetasoundFrontendClassInput* FindClassInput(
		const FMetasoundFrontendClassInterface& Interface,
		FName Name)
	{
		return Interface.Inputs.FindByPredicate([Name](const FMetasoundFrontendClassInput& Input)
		{
			return Input.Name == Name;
		});
	}

	const FMetasoundFrontendClassOutput* FindClassOutput(
		const FMetasoundFrontendClassInterface& Interface,
		FName Name)
	{
		return Interface.Outputs.FindByPredicate([Name](const FMetasoundFrontendClassOutput& Output)
		{
			return Output.Name == Name;
		});
	}

	const FMetasoundFrontendVertex* FindVertex(
		const TArray<FMetasoundFrontendVertex>& Vertices,
		FName Name)
	{
		return Vertices.FindByPredicate([Name](const FMetasoundFrontendVertex& Vertex)
		{
			return Vertex.Name == Name;
		});
	}

	bool ResolveNodeClass(
		const TSharedPtr<FJsonValue>& ClassValue,
		FNodeClassRef& OutClass,
		FMetasoundFrontendClass& OutFrontendClass,
		FCortexCommandResult& OutError)
	{
		using namespace Metasound::Frontend;

		FMetasoundFrontendClassName ClassName;
		int32 MajorVersion = 1;
		bool bBareName = false;

		if (!ClassValue.IsValid())
		{
			OutError = InvalidField(TEXT("Each node needs a 'class' string or object"));
			return false;
		}

		if (ClassValue->Type == EJson::String)
		{
			const FString ClassString = ClassValue->AsString();
			if (ClassString.IsEmpty())
			{
				OutError = InvalidField(TEXT("Node 'class' must not be empty"));
				return false;
			}

			if (ClassString.Contains(TEXT(".")))
			{
				if (!FMetasoundFrontendClassName::Parse(ClassString, ClassName) || !ClassName.IsValid())
				{
					OutError = InvalidField(FString::Printf(
						TEXT("Node class '%s' is not a valid Namespace.Name[.Variant] name"), *ClassString));
					return false;
				}
			}
			else
			{
				ClassName.Name = FName(*ClassString);
				bBareName = true;
			}
		}
		else if (ClassValue->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> ClassObject = ClassValue->AsObject();
			FString Name;
			if (!ClassObject.IsValid() || !ClassObject->TryGetStringField(TEXT("name"), Name) || Name.IsEmpty())
			{
				OutError = InvalidField(TEXT("Node 'class.name' is required when 'class' is an object"));
				return false;
			}

			ClassName.Name = FName(*Name);

			FString Namespace;
			if (ClassObject->TryGetStringField(TEXT("namespace"), Namespace) && !Namespace.IsEmpty())
			{
				ClassName.Namespace = FName(*Namespace);
			}
			else
			{
				bBareName = true;
			}

			FString Variant;
			if (ClassObject->TryGetStringField(TEXT("variant"), Variant) && !Variant.IsEmpty())
			{
				ClassName.Variant = FName(*Variant);
			}

			if (ClassObject->HasField(TEXT("major_version")))
			{
				int32 Value = 0;
				if (!ClassObject->TryGetNumberField(TEXT("major_version"), Value) || Value < 1)
				{
					OutError = InvalidField(TEXT("Node 'class.major_version' must be a positive integer"));
					return false;
				}
				MajorVersion = Value;
			}
		}
		else
		{
			OutError = InvalidField(TEXT("Node 'class' must be a string or an object"));
			return false;
		}

		if (bBareName)
		{
			TArray<FMetaSoundClassInfo> AllClasses = ISearchEngine::Get().FindAllClasses(
				ISearchEngine::EResultVersion::All);

			TMap<FString, FMetaSoundClassInfo> ByFullName;
			for (const FMetaSoundClassInfo& Info : AllClasses)
			{
				if (!Info.ClassName.Name.ToString().Equals(ClassName.Name.ToString(), ESearchCase::IgnoreCase))
				{
					continue;
				}
				if (!ClassName.Variant.IsNone() && Info.ClassName.Variant != ClassName.Variant)
				{
					continue;
				}

				const FString Key = Info.ClassName.ToString();
				FMetaSoundClassInfo* Existing = ByFullName.Find(Key);
				if (Existing == nullptr || Info.Version > Existing->Version)
				{
					ByFullName.Add(Key, Info);
				}
			}

			if (ByFullName.Num() == 0)
			{
				TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
				Details->SetStringField(TEXT("class"), ClassName.Name.ToString());
				OutError = Error(
					CortexErrorCodes::ClassNotFound,
					FString::Printf(TEXT("No registered MetaSound node class is named '%s'"),
						*ClassName.Name.ToString()),
					Details);
				return false;
			}

			if (ByFullName.Num() > 1)
			{
				TArray<FString> Candidates;
				Candidates.Reserve(ByFullName.Num());
				for (const TPair<FString, FMetaSoundClassInfo>& Pair : ByFullName)
				{
					Candidates.Add(Pair.Key);
				}
				Candidates.Sort();

				OutError = Error(
					CortexErrorCodes::AmbiguousClass,
					FString::Printf(TEXT("Node class name '%s' matches %d classes; use a full Namespace.Name.Variant name"),
						*ClassName.Name.ToString(), Candidates.Num()),
					MakeCandidatesDetails(Candidates));
				return false;
			}

			const FMetaSoundClassInfo& Match = ByFullName.CreateConstIterator().Value();
			ClassName = Match.ClassName;
			MajorVersion = Match.Version.Major;
		}

		return ResolveRegisteredClass(ClassName, MajorVersion, OutClass, OutFrontendClass, OutError);
	}

	bool JsonToLiteral(
		const TSharedPtr<FJsonValue>& Value,
		FName DataType,
		FMetasoundFrontendLiteral& OutLiteral,
		FCortexCommandResult& OutError)
	{
		using namespace Metasound::Frontend;

		OutLiteral.Clear();

		const IDataTypeRegistryEntry* Entry = IDataTypeRegistry::Get().FindDataTypeRegistryEntry(DataType);
		if (Entry == nullptr)
		{
			OutError = Error(
				CortexMetaSoundErrorCodes::UnsupportedLiteralType,
				FString::Printf(TEXT("'%s' is not a registered MetaSound data type"), *DataType.ToString()));
			return false;
		}

		const FDataTypeRegistryInfo& Info = Entry->GetDataTypeInfo();

		if (!Value.IsValid())
		{
			OutError = InvalidValue(FString::Printf(TEXT("A literal value is required for type '%s'"),
				*DataType.ToString()));
			return false;
		}

		switch (Value->Type)
		{
		case EJson::Boolean:
		{
			if (!Info.bIsBoolParsable)
			{
				break;
			}
			OutLiteral.Set(Value->AsBool());
			return true;
		}

		case EJson::Number:
		{
			const double Number = Value->AsNumber();
			const bool bIntegral = FMath::IsFinite(Number)
				&& Number >= static_cast<double>(TNumericLimits<int32>::Min())
				&& Number <= static_cast<double>(TNumericLimits<int32>::Max())
				&& FMath::FloorToDouble(Number) == Number;

			if (Info.PreferredLiteralType == Metasound::ELiteralType::Integer && bIntegral && Info.bIsIntParsable)
			{
				OutLiteral.Set(static_cast<int32>(Number));
				return true;
			}

			if (Info.PreferredLiteralType == Metasound::ELiteralType::Float && Info.bIsFloatParsable)
			{
				OutLiteral.Set(static_cast<float>(Number));
				return true;
			}

			if (bIntegral && Info.bIsIntParsable)
			{
				OutLiteral.Set(static_cast<int32>(Number));
				return true;
			}

			if (Info.bIsFloatParsable)
			{
				OutLiteral.Set(static_cast<float>(Number));
				return true;
			}

			break;
		}

		case EJson::String:
		{
			if (!Info.bIsStringParsable)
			{
				break;
			}
			OutLiteral.Set(Value->AsString());
			return true;
		}

		default:
			break;
		}

		OutError = Error(
			CortexMetaSoundErrorCodes::UnsupportedLiteralType,
			FString::Printf(
				TEXT("The value is not a supported literal for MetaSound type '%s'; use a boolean, number or string"),
				*DataType.ToString()),
			nullptr);
		return false;
	}

	TSharedPtr<FJsonValue> LiteralToJson(const FMetasoundFrontendLiteral& Literal)
	{
		switch (Literal.GetType())
		{
		case EMetasoundFrontendLiteralType::Boolean:
		{
			bool Value = false;
			if (!Literal.TryGet(Value))
			{
				return nullptr;
			}
			return MakeShared<FJsonValueBoolean>(Value);
		}

		case EMetasoundFrontendLiteralType::Integer:
		{
			int32 Value = 0;
			if (!Literal.TryGet(Value))
			{
				return nullptr;
			}
			return MakeShared<FJsonValueNumber>(static_cast<double>(Value));
		}

		case EMetasoundFrontendLiteralType::Float:
		{
			float Value = 0.0f;
			if (!Literal.TryGet(Value))
			{
				return nullptr;
			}
			return MakeShared<FJsonValueNumber>(static_cast<double>(Value));
		}

		case EMetasoundFrontendLiteralType::String:
		{
			FString Value;
			if (!Literal.TryGet(Value))
			{
				return nullptr;
			}
			return MakeShared<FJsonValueString>(Value);
		}

		case EMetasoundFrontendLiteralType::NoneArray:
		{
			const int32 Count = Literal.GetArrayNum();
			TArray<TSharedPtr<FJsonValue>> Values;
			Values.Reserve(Count);
			for (int32 Index = 0; Index < Count; ++Index)
			{
				Values.Add(MakeShared<FJsonValueNull>());
			}
			return MakeShared<FJsonValueArray>(Values);
		}

		case EMetasoundFrontendLiteralType::BooleanArray:
		{
			TArray<bool> Values;
			if (!Literal.TryGet(Values))
			{
				return nullptr;
			}
			TArray<TSharedPtr<FJsonValue>> JsonValues;
			JsonValues.Reserve(Values.Num());
			for (const bool Value : Values)
			{
				JsonValues.Add(MakeShared<FJsonValueBoolean>(Value));
			}
			return MakeShared<FJsonValueArray>(JsonValues);
		}

		case EMetasoundFrontendLiteralType::IntegerArray:
		{
			TArray<int32> Values;
			if (!Literal.TryGet(Values))
			{
				return nullptr;
			}
			TArray<TSharedPtr<FJsonValue>> JsonValues;
			JsonValues.Reserve(Values.Num());
			for (const int32 Value : Values)
			{
				JsonValues.Add(MakeShared<FJsonValueNumber>(static_cast<double>(Value)));
			}
			return MakeShared<FJsonValueArray>(JsonValues);
		}

		case EMetasoundFrontendLiteralType::FloatArray:
		{
			TArray<float> Values;
			if (!Literal.TryGet(Values))
			{
				return nullptr;
			}
			TArray<TSharedPtr<FJsonValue>> JsonValues;
			JsonValues.Reserve(Values.Num());
			for (const float Value : Values)
			{
				JsonValues.Add(MakeShared<FJsonValueNumber>(static_cast<double>(Value)));
			}
			return MakeShared<FJsonValueArray>(JsonValues);
		}

		case EMetasoundFrontendLiteralType::StringArray:
		{
			TArray<FString> Values;
			if (!Literal.TryGet(Values))
			{
				return nullptr;
			}
			TArray<TSharedPtr<FJsonValue>> JsonValues;
			JsonValues.Reserve(Values.Num());
			for (const FString& Value : Values)
			{
				JsonValues.Add(MakeShared<FJsonValueString>(Value));
			}
			return MakeShared<FJsonValueArray>(JsonValues);
		}

		default:
			return nullptr;
		}
	}

	FMetasoundFrontendLiteral ResolveInputDefault(
		const FMetasoundFrontendNode& Node,
		const FMetasoundFrontendVertex& Input,
		const FMetasoundFrontendClass* Class,
		const FGuid& PageId)
	{
		const FMetasoundFrontendVertexLiteral* NodeLiteral = Node.InputLiterals.FindByPredicate(
			[&Input](const FMetasoundFrontendVertexLiteral& Literal)
			{
				return Literal.VertexID == Input.VertexID;
			});
		if (NodeLiteral != nullptr && NodeLiteral->Value.IsValid())
		{
			return NodeLiteral->Value;
		}

		if (Class != nullptr)
		{
			const FMetasoundFrontendClassInterface& Interface = Class->GetDefaultInterface();
			if (const FMetasoundFrontendClassInput* ClassInput = FindClassInput(Interface, Input.Name))
			{
				if (const FMetasoundFrontendLiteral* PageDefault = ClassInput->FindConstDefault(PageId))
				{
					return *PageDefault;
				}

				const TArray<FMetasoundFrontendClassInputDefault>& Defaults = ClassInput->GetDefaults();
				if (Defaults.Num() > 0)
				{
					return Defaults[0].Literal;
				}
			}
		}

		return MakeTypeDefaultLiteral(Input.TypeName);
	}

	FMetasoundFrontendLiteral MakeTypeDefaultLiteral(FName DataType)
	{
		using namespace Metasound::Frontend;

		if (const IDataTypeRegistryEntry* Entry = IDataTypeRegistry::Get().FindDataTypeRegistryEntry(DataType))
		{
			return FMetasoundFrontendLiteral(IDataTypeRegistry::Get().CreateDefaultLiteral(DataType));
		}
		return FMetasoundFrontendLiteral::GetInvalid();
	}

	FString AssetClassName(const UObject* Asset)
	{
		return Asset != nullptr ? Asset->GetClass()->GetName() : FString();
	}

	FString FormatPageId(const FGuid& PageId)
	{
		return PageId.ToString(EGuidFormats::DigitsWithHyphens);
	}

	FString FormatClassName(const FMetasoundFrontendClassName& ClassName)
	{
		return ClassName.ToString();
	}

	bool IsSourceAsset(const UObject* Asset)
	{
		return Asset != nullptr && Asset->IsA<UMetaSoundSource>();
	}

	bool IsPatchAsset(const UObject* Asset)
	{
		return Asset != nullptr && Asset->IsA<UMetaSoundPatch>();
	}

	uint32 ComputeDocumentCrc(const FMetasoundFrontendDocument& Document)
	{
		FString Text;
		Text.Reserve(4096);

		TArray<FString> Interfaces;
		Interfaces.Reserve(Document.Interfaces.Num());
		for (const FMetasoundFrontendVersion& Interface : Document.Interfaces)
		{
			Interfaces.Add(FString::Printf(TEXT("%s:%d.%d"),
				*Interface.Name.ToString(), Interface.Number.Major, Interface.Number.Minor));
		}
		Interfaces.Sort();
		for (const FString& Interface : Interfaces)
		{
			AppendLine(Text, FString::Printf(TEXT("I|%s"), *Interface));
		}

		for (const FMetasoundFrontendGraph& Graph : Document.RootGraph.GetConstGraphPages())
		{
			AppendLine(Text, FString::Printf(TEXT("P|%s"), *Graph.PageID.ToString(EGuidFormats::DigitsWithHyphens)));

			for (const FMetasoundFrontendNode& Node : Graph.Nodes)
			{
				AppendLine(Text, FString::Printf(TEXT("N|%s|%s|%s"),
					*Node.GetID().ToString(EGuidFormats::DigitsWithHyphens),
					*Node.ClassID.ToString(EGuidFormats::DigitsWithHyphens),
					*Node.Name.ToString()));

				for (const FMetasoundFrontendVertex& Input : Node.Interface.Inputs)
				{
					AppendLine(Text, FString::Printf(TEXT("NI|%s|%s|%s"),
						*Input.VertexID.ToString(EGuidFormats::DigitsWithHyphens),
						*Input.Name.ToString(),
						*Input.TypeName.ToString()));
				}

				for (const FMetasoundFrontendVertex& Output : Node.Interface.Outputs)
				{
					AppendLine(Text, FString::Printf(TEXT("NO|%s|%s|%s"),
						*Output.VertexID.ToString(EGuidFormats::DigitsWithHyphens),
						*Output.Name.ToString(),
						*Output.TypeName.ToString()));
				}

				for (const FMetasoundFrontendVertexLiteral& Literal : Node.InputLiterals)
				{
					AppendLine(Text, FString::Printf(TEXT("NL|%s|%s"),
						*Literal.VertexID.ToString(EGuidFormats::DigitsWithHyphens),
						*Literal.Value.ToString()));
				}
			}

			for (const FMetasoundFrontendEdge& Edge : Graph.Edges)
			{
				AppendLine(Text, FString::Printf(TEXT("E|%s|%s|%s|%s"),
					*Edge.FromNodeID.ToString(EGuidFormats::DigitsWithHyphens),
					*Edge.FromVertexID.ToString(EGuidFormats::DigitsWithHyphens),
					*Edge.ToNodeID.ToString(EGuidFormats::DigitsWithHyphens),
					*Edge.ToVertexID.ToString(EGuidFormats::DigitsWithHyphens)));
			}

			for (const FMetasoundFrontendVariable& Variable : Graph.Variables)
			{
				AppendLine(Text, FString::Printf(TEXT("V|%s|%s|%s"),
					*Variable.Name.ToString(),
					*Variable.TypeName.ToString(),
					*Variable.Literal.ToString()));
			}
		}

		const FMetasoundFrontendClassInterface& Interface = Document.RootGraph.GetDefaultInterface();
		for (const FMetasoundFrontendClassInput& Input : Interface.Inputs)
		{
			AppendLine(Text, FString::Printf(TEXT("CI|%s|%s|%s|%s"),
				*Input.Name.ToString(),
				*Input.TypeName.ToString(),
				*AccessTypeLabel(Input.AccessType),
				*Input.VertexID.ToString(EGuidFormats::DigitsWithHyphens)));
			for (const FMetasoundFrontendClassInputDefault& Default : Input.GetDefaults())
			{
				AppendLine(Text, FString::Printf(TEXT("CID|%s|%s"),
					*Default.PageID.ToString(EGuidFormats::DigitsWithHyphens),
					*Default.Literal.ToString()));
			}
		}

		for (const FMetasoundFrontendClassOutput& Output : Interface.Outputs)
		{
			AppendLine(Text, FString::Printf(TEXT("CO|%s|%s|%s|%s"),
				*Output.Name.ToString(),
				*Output.TypeName.ToString(),
				*AccessTypeLabel(Output.AccessType),
				*Output.VertexID.ToString(EGuidFormats::DigitsWithHyphens)));
		}

		for (const FMetasoundFrontendClass& Dependency : Document.Dependencies)
		{
			AppendLine(Text, FString::Printf(TEXT("D|%s|%s"),
				*Dependency.ID.ToString(EGuidFormats::DigitsWithHyphens),
				*Dependency.Metadata.GetClassName().ToString()));
		}

		return FCrc::StrCrc32(*Text);
	}
} // namespace CortexMetaSound
