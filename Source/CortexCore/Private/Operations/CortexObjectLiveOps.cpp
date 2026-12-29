#include "Operations/CortexObjectLiveOps.h"

#include "CortexCommandRouter.h"
#include "CortexEngineCompat.h"
#include "CortexPropertyUtils.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Operations/CortexObjectLocator.h"
#include "UnrealEngine.h"
#include "UObject/GCObject.h"
#include "UObject/Stack.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectHash.h"

namespace
{
	constexpr int32 DefaultFindLimit = 50;
	/** The MCP router's page ceiling. */
	constexpr int32 MaxFindLimit = 200;
	constexpr int32 MaxSelectedProperties = 20;
	constexpr int32 MaxListedFunctions = 40;

	FCortexCommandResult InvalidField(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	/** An optional string field that, when present, must be a non-empty string. */
	bool ReadOptionalString(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field, FString& OutValue)
	{
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(Field);
		if (!Value.IsValid())
		{
			return true;
		}
		if (Value->Type != EJson::String || Value->AsString().IsEmpty())
		{
			return false;
		}
		OutValue = Value->AsString();
		return true;
	}

	bool ReadFindLimit(const TSharedPtr<FJsonObject>& Params, int32& OutLimit)
	{
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(TEXT("limit"));
		if (!Value.IsValid())
		{
			return true;
		}
		double Number = 0.0;
		if (Value->Type != EJson::Number || !Value->TryGetNumber(Number)
			|| Number != FMath::FloorToDouble(Number) || Number < 1 || Number > MaxFindLimit)
		{
			return false;
		}
		OutLimit = static_cast<int32>(Number);
		return true;
	}

	bool ReadPropertyPaths(const TSharedPtr<FJsonObject>& Params, TArray<FString>& OutPaths)
	{
		const TSharedPtr<FJsonValue> Value = Params->TryGetField(TEXT("properties"));
		if (!Value.IsValid())
		{
			return true;
		}
		if (Value->Type != EJson::Array || Value->AsArray().Num() > MaxSelectedProperties)
		{
			return false;
		}
		for (const TSharedPtr<FJsonValue>& Item : Value->AsArray())
		{
			if (!Item.IsValid() || Item->Type != EJson::String || Item->AsString().IsEmpty())
			{
				return false;
			}
			OutPaths.Add(Item->AsString());
		}
		return true;
	}

	FString ActorLabelOf(const UObject* Object)
	{
		const AActor* Actor = Cast<AActor>(Object);
		return Actor != nullptr ? Actor->GetActorLabel() : FString();
	}

	TSharedPtr<FJsonObject> DescribeMatch(UObject* Object, const TArray<FString>& PropertyPaths)
	{
		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("object_path"), Object->GetPathName());
		Entry->SetStringField(TEXT("name"), Object->GetName());
		Entry->SetStringField(TEXT("class"), Object->GetClass()->GetName());
		const FString Label = ActorLabelOf(Object);
		if (!Label.IsEmpty())
		{
			Entry->SetStringField(TEXT("label"), Label);
		}

		if (PropertyPaths.IsEmpty())
		{
			return Entry;
		}

		TSharedPtr<FJsonObject> Values = MakeShared<FJsonObject>();
		TSharedPtr<FJsonObject> Errors = MakeShared<FJsonObject>();
		for (const FString& Path : PropertyPaths)
		{
			FCortexResolvedPropertyPath Resolved;
			const ECortexPropertyPathStatus Status =
				FCortexPropertyUtils::ResolvePropertyPathExtended(Object, Path, Resolved);
			if (Status == ECortexPropertyPathStatus::Ok)
			{
				Values->SetStringField(Path, CortexObjectLocator::ExportLiveValue(Resolved.Property, Resolved.ValuePtr));
			}
			else
			{
				Errors->SetStringField(Path, Status == ECortexPropertyPathStatus::Malformed
					? TEXT("INVALID_PROPERTY_PATH")
					: TEXT("PROPERTY_NOT_FOUND"));
			}
		}
		Entry->SetObjectField(TEXT("properties"), Values);
		if (Errors->Values.Num() > 0)
		{
			Entry->SetObjectField(TEXT("errors"), Errors);
		}
		return Entry;
	}

	bool IsBlueprintCallable(const UFunction* Function)
	{
		return Function->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure);
	}

	/** Latent and custom-thunk functions need a Blueprint frame, which a direct call does not have. */
	bool NeedsBlueprintFrame(const UFunction* Function)
	{
		return Function->HasMetaData(TEXT("Latent")) || Function->HasMetaData(TEXT("CustomThunk"));
	}

	UFunction* FindCallable(const UObject* Target, const FString& Name)
	{
		UFunction* Function = Target->FindFunction(FName(*Name, FNAME_Find));
		// Blueprint shows K2_GetActorLocation as GetActorLocation.
		return Function != nullptr ? Function : Target->FindFunction(FName(*(TEXT("K2_") + Name), FNAME_Find));
	}

	FCortexCommandResult FunctionNotFoundError(const UObject* Target, const FString& Name)
	{
		TArray<TSharedPtr<FJsonValue>> Names;
		int32 Total = 0;
		for (TFieldIterator<UFunction> It(Target->GetClass()); It; ++It)
		{
			if (IsBlueprintCallable(*It) && !NeedsBlueprintFrame(*It) && ++Total <= MaxListedFunctions)
			{
				Names.Add(MakeShared<FJsonValueString>(It->GetName()));
			}
		}
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetStringField(TEXT("class"), Target->GetClass()->GetName());
		Details->SetArrayField(TEXT("callable_functions"), Names);
		Details->SetNumberField(TEXT("callable_functions_total"), Total);
		return FCortexCommandRouter::Error(
			CortexErrorCodes::FunctionNotFound,
			FString::Printf(TEXT("%s has no function %s"), *Target->GetClass()->GetName(), *Name),
			Details);
	}

	bool IsInputParam(const FProperty* Property)
	{
		// A const reference is flagged as an out param too; a pure out param is not flagged as a reference.
		return !Property->HasAnyPropertyFlags(CPF_ReturnParm)
			&& (!Property->HasAnyPropertyFlags(CPF_OutParm)
				|| Property->HasAnyPropertyFlags(CPF_ReferenceParm | CPF_ConstParm));
	}

	bool IsOutputParam(const FProperty* Property)
	{
		return Property->HasAnyPropertyFlags(CPF_ReturnParm)
			|| (Property->HasAnyPropertyFlags(CPF_OutParm) && !Property->HasAnyPropertyFlags(CPF_ConstParm));
	}

	TArray<TSharedPtr<FJsonValue>> DescribeParams(const UFunction* Function)
	{
		TArray<TSharedPtr<FJsonValue>> Params;
		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			if (IsInputParam(*It))
			{
				Params.Add(MakeShared<FJsonValueString>(
					FString::Printf(TEXT("%s %s"), *It->GetCPPType(), *It->GetName())));
			}
		}
		return Params;
	}

	/**
	 * Parameter memory of one call, initialized and destroyed property by property. The called code may
	 * collect garbage, so the frame reports the target, the function and every reference it holds.
	 */
	class FCallFrame : public FGCObject
	{
	public:
		FCallFrame(UObject* InTarget, UFunction* InFunction)
			: Target(InTarget)
			, Function(InFunction)
			, Memory(static_cast<uint8*>(FMemory::Malloc(
				FMath::Max<int32>(Function->ParmsSize, 1), Function->GetMinAlignment())))
		{
			FMemory::Memzero(Memory, FMath::Max<int32>(Function->ParmsSize, 1));
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				It->InitializeValue_InContainer(Memory);
			}
		}

		virtual ~FCallFrame() override
		{
			for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
			{
				It->DestroyValue_InContainer(Memory);
			}
			FMemory::Free(Memory);
		}

		FCallFrame(const FCallFrame&) = delete;
		FCallFrame& operator=(const FCallFrame&) = delete;

		uint8* Get() const { return Memory; }

		virtual void AddReferencedObjects(FReferenceCollector& Collector) override
		{
			Collector.AddReferencedObject(Target);
			Collector.AddReferencedObject(Function);
			Collector.AddPropertyReferences(Function, Memory);
		}

		virtual FString GetReferencerName() const override { return TEXT("CortexObjectCallFrame"); }

	private:
		TObjectPtr<UObject> Target;
		TObjectPtr<UFunction> Function;
		uint8* Memory;
	};

	bool ImportArguments(
		UObject* Target,
		const UFunction* Function,
		const TSharedPtr<FJsonObject>& Args,
		uint8* Frame,
		FCortexCommandResult& OutError)
	{
		auto Refuse = [Function, &OutError](const FString& Code, const FString& Message)
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetStringField(TEXT("function"), Function->GetName());
			Details->SetArrayField(TEXT("parameters"), DescribeParams(Function));
			OutError = FCortexCommandRouter::Error(Code, Message, Details);
			return false;
		};

		TSet<FString> Unused;
		if (Args.IsValid())
		{
			for (const auto& Pair : Args->Values)
			{
				Unused.Add(CortexEngineCompat::JsonKeyToString(Pair.Key));
			}
		}

		for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
		{
			FProperty* Property = *It;
			if (!IsInputParam(Property))
			{
				continue;
			}

			const FString Name = Property->GetName();
			void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Frame);
			const TSharedPtr<FJsonValue> Value = Args.IsValid() ? Args->TryGetField(Name) : nullptr;
			if (Value.IsValid())
			{
				// JSON field lookup ignores case, as property names do.
				for (auto Key = Unused.CreateIterator(); Key; ++Key)
				{
					if (Key->Equals(Name, ESearchCase::IgnoreCase))
					{
						Key.RemoveCurrent();
					}
				}

				FString ImportError;
				TArray<FString> Warnings;
				if (!CortexObjectLocator::ImportValue(Value, Property, ValuePtr, Target, ImportError, Warnings))
				{
					return Refuse(CortexErrorCodes::InvalidPropertyValue,
						FString::Printf(TEXT("Invalid argument '%s': %s"), *Name, *ImportError));
				}
				continue;
			}

			const FName DefaultKey(*(TEXT("CPP_Default_") + Name));
			if (!Function->HasMetaData(DefaultKey))
			{
				return Refuse(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Missing argument '%s' of %s"), *Name, *Function->GetName()));
			}
			// Defaults are stored in the Blueprint form ("1,2,3" for a vector), which ImportText does not read.
			if (!FBlueprintEditorUtils::PropertyValueFromString_Direct(
				Property, Function->GetMetaData(DefaultKey), static_cast<uint8*>(ValuePtr), Target))
			{
				return Refuse(CortexErrorCodes::InvalidField,
					FString::Printf(TEXT("Pass '%s': its C++ default cannot be read"), *Name));
			}
		}

		if (Unused.Num() > 0)
		{
			TArray<FString> Names = Unused.Array();
			Names.Sort();
			return Refuse(CortexErrorCodes::InvalidField, FString::Printf(
				TEXT("%s has no input parameter '%s'"), *Function->GetName(), *FString::Join(Names, TEXT("', '"))));
		}
		return true;
	}
}

FCortexCommandResult FCortexObjectLiveOps::Find(const TSharedPtr<FJsonObject>& Params)
{
	FString ClassName;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("class"), ClassName) || ClassName.IsEmpty())
	{
		return InvalidField(TEXT("Missing required param: class"));
	}

	FString WorldName = TEXT("pie");
	FString NameFilter;
	FString OuterPath;
	int32 Limit = DefaultFindLimit;
	TArray<FString> PropertyPaths;
	if (!ReadOptionalString(Params, TEXT("world"), WorldName)
		|| (WorldName != TEXT("pie") && WorldName != TEXT("editor")))
	{
		return InvalidField(TEXT("'world' must be \"pie\" or \"editor\""));
	}
	if (!ReadOptionalString(Params, TEXT("name_contains"), NameFilter)
		|| !ReadOptionalString(Params, TEXT("outer"), OuterPath))
	{
		return InvalidField(TEXT("'name_contains' and 'outer' must be non-empty strings"));
	}
	if (!ReadFindLimit(Params, Limit))
	{
		return InvalidField(FString::Printf(TEXT("'limit' must be an integer between 1 and %d"), MaxFindLimit));
	}
	if (!ReadPropertyPaths(Params, PropertyPaths))
	{
		return InvalidField(FString::Printf(
			TEXT("'properties' must be an array of at most %d property paths"), MaxSelectedProperties));
	}

	const UWorld* World = WorldName == TEXT("pie")
		? CortexObjectLocator::GetPlayWorld()
		: GEditor->GetEditorWorldContext().World();
	if (World == nullptr)
	{
		return WorldName == TEXT("pie")
			? CortexObjectLocator::PlaySessionRequiredError()
			: FCortexCommandRouter::Error(CortexErrorCodes::EditorNotReady, TEXT("No editor world is open"));
	}

	FCortexCommandResult ResolveError;
	UClass* Class = CortexObjectLocator::ResolveClass(ClassName, ResolveError);
	if (Class == nullptr)
	{
		return ResolveError;
	}

	const UObject* Outer = nullptr;
	if (!OuterPath.IsEmpty())
	{
		Outer = CortexObjectLocator::ResolveObject(OuterPath, ResolveError);
		if (Outer == nullptr)
		{
			return ResolveError;
		}
	}

	TArray<UObject*> Candidates;
	GetObjectsOfClass(Class, Candidates, /*bIncludeDerivedClasses=*/ true,
		RF_ClassDefaultObject | RF_ArchetypeObject, EInternalObjectFlags::Garbage);

	TArray<TPair<FString, UObject*>> Matches;
	for (UObject* Candidate : Candidates)
	{
		if (!IsValid(Candidate) || (Outer != nullptr && !Candidate->IsIn(Outer)) || Candidate->GetWorld() != World)
		{
			continue;
		}
		if (!NameFilter.IsEmpty()
			&& !Candidate->GetName().Contains(NameFilter, ESearchCase::IgnoreCase)
			&& !ActorLabelOf(Candidate).Contains(NameFilter, ESearchCase::IgnoreCase))
		{
			continue;
		}
		Matches.Emplace(Candidate->GetPathName(), Candidate);
	}
	Matches.Sort([](const TPair<FString, UObject*>& Left, const TPair<FString, UObject*>& Right)
	{
		return Left.Key < Right.Key;
	});

	TArray<TSharedPtr<FJsonValue>> Objects;
	for (int32 Index = 0; Index < FMath::Min(Matches.Num(), Limit); ++Index)
	{
		Objects.Add(MakeShared<FJsonValueObject>(DescribeMatch(Matches[Index].Value, PropertyPaths)));
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("class"), Class->GetName());
	Data->SetStringField(TEXT("class_path"), Class->GetPathName());
	Data->SetStringField(TEXT("world"), WorldName);
	Data->SetNumberField(TEXT("count"), Objects.Num());
	Data->SetNumberField(TEXT("total"), Matches.Num());
	Data->SetBoolField(TEXT("truncated"), Matches.Num() > Objects.Num());
	Data->SetArrayField(TEXT("objects"), Objects);
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexObjectLiveOps::Call(const TSharedPtr<FJsonObject>& Params)
{
	FString ObjectPath;
	FString FunctionName;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("object_path"), ObjectPath) || ObjectPath.IsEmpty()
		|| !Params->TryGetStringField(TEXT("function"), FunctionName) || FunctionName.IsEmpty())
	{
		return InvalidField(TEXT("Missing required param: object_path and function"));
	}

	const TSharedPtr<FJsonObject>* Args = nullptr;
	if (Params->HasField(TEXT("args")) && !Params->TryGetObjectField(TEXT("args"), Args))
	{
		return InvalidField(TEXT("'args' must be an object of parameter names to values"));
	}

	UWorld* World = CortexObjectLocator::GetPlayWorld();
	if (World == nullptr)
	{
		return CortexObjectLocator::PlaySessionRequiredError();
	}

	FCortexCommandResult ResolveError;
	UObject* Target = CortexObjectLocator::ResolveObject(ObjectPath, ResolveError);
	if (Target == nullptr)
	{
		return ResolveError;
	}
	if (Target->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject) || Target->GetWorld() != World)
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("object.call only calls functions on objects of the play session: %s"),
				*Target->GetPathName()));
	}

	UFunction* Function = FindCallable(Target, FunctionName);
	if (Function == nullptr)
	{
		return FunctionNotFoundError(Target, FunctionName);
	}
	if (!IsBlueprintCallable(Function))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::FunctionNotCallable,
			FString::Printf(TEXT("%s is not BlueprintCallable or BlueprintPure"), *Function->GetName()));
	}
	if (NeedsBlueprintFrame(Function))
	{
		return FCortexCommandRouter::Error(
			CortexErrorCodes::UnsupportedOperation,
			FString::Printf(TEXT("%s is latent or custom-thunk and cannot be called"), *Function->GetName()));
	}

	const FCallFrame Frame(Target, Function);
	FCortexCommandResult ArgumentError;
	if (!ImportArguments(Target, Function, Args != nullptr ? *Args : nullptr, Frame.Get(), ArgumentError))
	{
		return ArgumentError;
	}

	// The function may destroy its object, so name it first.
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("object_path"), Target->GetPathName());
	Data->SetStringField(TEXT("class"), Target->GetClass()->GetName());
	Data->SetStringField(TEXT("function"), Function->GetName());

	{
		const FWorldContext* Context = GEngine->GetWorldContextFromWorld(World);
		const FTemporaryPlayInEditorIDOverride PlayId(Context != nullptr ? Context->PIEInstance : INDEX_NONE);
		Target->ProcessEvent(Function, Frame.Get());
	}

	TSharedPtr<FJsonObject> Outputs = MakeShared<FJsonObject>();
	for (TFieldIterator<FProperty> It(Function); It && It->HasAnyPropertyFlags(CPF_Parm); ++It)
	{
		if (IsOutputParam(*It))
		{
			Outputs->SetStringField(
				It->HasAnyPropertyFlags(CPF_ReturnParm) ? FString(TEXT("ReturnValue")) : It->GetName(),
				CortexObjectLocator::ExportLiveValue(*It, It->ContainerPtrToValuePtr<void>(Frame.Get())));
		}
	}
	Data->SetObjectField(TEXT("outputs"), Outputs);
	return FCortexCommandRouter::Success(Data);
}
