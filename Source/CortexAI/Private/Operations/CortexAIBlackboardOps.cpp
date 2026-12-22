#include "Operations/CortexAIBlackboardOps.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Class.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Enum.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType_Object.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/Decorators/BTDecorator_Blackboard.h"
#include "BehaviorTree/Decorators/BTDecorator_CompareBBEntries.h"
#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "Dom/JsonObject.h"
#include "Engine/Blueprint.h"
#include "Operations/CortexAIAsset.h"
#include "Operations/CortexAIKeyRefs.h"
#include "Operations/CortexAITreeModel.h"
#include "ScopedTransaction.h"
#include "UObject/UObjectHash.h"

namespace
{
UClass* ResolveKeyTypeClass(const FString& Name)
{
	UClass* Found = nullptr;
	if (Name.StartsWith(TEXT("/")))
	{
		Found = LoadObject<UClass>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}
	else
	{
		TArray<UClass*> Classes;
		GetDerivedClasses(UBlackboardKeyType::StaticClass(), Classes);
		for (UClass* Class : Classes)
		{
			if (Class->GetName() == Name || Class->GetName() == TEXT("BlackboardKeyType_") + Name)
			{
				Found = Class;
				break;
			}
		}
	}
	return Found && Found->IsChildOf(UBlackboardKeyType::StaticClass())
		&& !Found->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
		? Found
		: nullptr;
}

UClass* ResolveBaseClass(const FString& Name)
{
	if (!Name.StartsWith(TEXT("/")))
	{
		return UClass::TryFindTypeSlow<UClass>(Name);
	}
	UObject* Blueprint = nullptr;
	FString ResolvedPath;
	if (FCortexEditorUtils::FindAssetObject(Name, UBlueprint::StaticClass(), Blueprint, ResolvedPath) == FCortexEditorUtils::EAssetPathStatus::Found)
	{
		return CastChecked<UBlueprint>(Blueprint)->GeneratedClass;
	}
	return LoadObject<UClass>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet);
}

/** Applies base_class / enum_type to a key type; refuses params the type has no use for. */
bool ConfigureKeyType(UBlackboardKeyType* KeyType, const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
{
	FString BaseClassName;
	if (Params->TryGetStringField(TEXT("base_class"), BaseClassName))
	{
		UBlackboardKeyType_Object* ObjectKey = Cast<UBlackboardKeyType_Object>(KeyType);
		UBlackboardKeyType_Class* ClassKey = Cast<UBlackboardKeyType_Class>(KeyType);
		if (!ObjectKey && !ClassKey)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidField, TEXT("base_class applies to Object and Class keys only"));
			return false;
		}
		UClass* BaseClass = ResolveBaseClass(BaseClassName);
		if (!BaseClass)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::ClassNotFound, FString::Printf(TEXT("base_class not found: %s"), *BaseClassName));
			return false;
		}
		(ObjectKey ? ObjectKey->BaseClass : ClassKey->BaseClass) = BaseClass;
	}

	FString EnumName;
	if (Params->TryGetStringField(TEXT("enum_type"), EnumName))
	{
		UBlackboardKeyType_Enum* EnumKey = Cast<UBlackboardKeyType_Enum>(KeyType);
		if (!EnumKey)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidField, TEXT("enum_type applies to Enum keys only"));
			return false;
		}
		UEnum* Enum = EnumName.StartsWith(TEXT("/"))
			? LoadObject<UEnum>(nullptr, *EnumName, nullptr, LOAD_NoWarn | LOAD_Quiet)
			: UClass::TryFindTypeSlow<UEnum>(EnumName);
		if (!Enum)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidValue, FString::Printf(TEXT("enum_type not found: %s"), *EnumName));
			return false;
		}
		EnumKey->EnumType = Enum;
		EnumKey->EnumName.Reset();
		EnumKey->bIsEnumNameValid = false;
	}
	return true;
}

TSharedRef<FJsonObject> KeyToJson(const FBlackboardEntry& Entry, bool bInherited)
{
	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("name"), Entry.EntryName.ToString());
	if (const UBlackboardKeyType* KeyType = Entry.KeyType)
	{
		FString TypeName = KeyType->GetClass()->GetName();
		TypeName.RemoveFromStart(TEXT("BlackboardKeyType_"));
		Json->SetStringField(TEXT("key_type"), TypeName);
		Json->SetStringField(TEXT("key_class"), KeyType->GetClass()->GetPathName());
		const UClass* BaseClass = nullptr;
		if (const UBlackboardKeyType_Object* ObjectKey = Cast<UBlackboardKeyType_Object>(KeyType))
		{
			BaseClass = ObjectKey->BaseClass;
		}
		else if (const UBlackboardKeyType_Class* ClassKey = Cast<UBlackboardKeyType_Class>(KeyType))
		{
			BaseClass = ClassKey->BaseClass;
		}
		if (BaseClass)
		{
			Json->SetStringField(TEXT("base_class"), BaseClass->GetPathName());
		}
		const UBlackboardKeyType_Enum* EnumKey = Cast<UBlackboardKeyType_Enum>(KeyType);
		if (EnumKey && EnumKey->EnumType)
		{
			Json->SetStringField(TEXT("enum_type"), EnumKey->EnumType->GetPathName());
		}
	}
	Json->SetStringField(TEXT("description"), Entry.EntryDescription);
	Json->SetStringField(TEXT("category"), Entry.EntryCategory.IsNone() ? FString() : Entry.EntryCategory.ToString());
	Json->SetBoolField(TEXT("instance_synced"), Entry.bInstanceSynced);
	Json->SetBoolField(TEXT("is_inherited"), bInherited);
	return Json;
}

void ApplyMetadata(FBlackboardEntry& Entry, const TSharedPtr<FJsonObject>& Params)
{
	FString Text;
	if (Params->TryGetStringField(TEXT("description"), Text))
	{
		Entry.EntryDescription = Text;
	}
	if (Params->TryGetStringField(TEXT("category"), Text))
	{
		Entry.EntryCategory = FName(*Text);
	}
	bool bSynced = false;
	if (Params->TryGetBoolField(TEXT("instance_synced"), bSynced))
	{
		Entry.bInstanceSynced = bSynced;
	}
}

/** The same notification sequence the blackboard editor relies on, so loaded children follow. */
void NotifyKeysChanged(UBlackboardData* Blackboard)
{
	Blackboard->UpdateKeyIDs();
	Blackboard->UpdateIfHasSynchronizedKeys();
	FPropertyChangedEvent Event(FindFProperty<FProperty>(UBlackboardData::StaticClass(), GET_MEMBER_NAME_CHECKED(UBlackboardData, Keys)));
	Blackboard->PostEditChangeProperty(Event);
	CortexAI::RefreshOpenBlackboardViews();
}

struct FKeyWrite
{
	UBlackboardData* Blackboard = nullptr;
	FString Name;
	FName Key;
	bool bDryRun = false;

	bool Open(const TSharedPtr<FJsonObject>& Params, FCortexCommandResult& OutError)
	{
		Blackboard = CortexAI::LoadAsset<UBlackboardData>(Params, OutError);
		if (!Blackboard || !CortexAI::GetString(Params, TEXT("name"), Name, OutError)
			|| !CortexAI::CheckWrite(Blackboard, Params, OutError))
		{
			return false;
		}
		Key = FName(*Name);
		bDryRun = CortexAI::GetBool(Params, TEXT("dry_run"));
		return true;
	}

	/** Index of a key declared here that may be removed or retyped. */
	int32 OwnKeyIndex(FCortexCommandResult& OutError) const
	{
		const int32 Index = Blackboard->Keys.IndexOfByPredicate([this](const FBlackboardEntry& Entry) { return Entry.EntryName == Key; });
		if (Key == FBlackboard::KeySelf)
		{
			OutError = CortexAI::Fail(CortexErrorCodes::InvalidOperation, TEXT("SelfActor is a persistent key"));
			return INDEX_NONE;
		}
		if (Index == INDEX_NONE)
		{
			bool bInherited = false;
			OutError = CortexAI::FindKey(Blackboard, Key, &bInherited) && bInherited
				? CortexAI::Fail(CortexErrorCodes::InvalidOperation,
					FString::Printf(TEXT("Key '%s' is inherited; change it in the parent blackboard that declares it"), *Name))
				: CortexAI::Fail(CortexErrorCodes::InvalidField, FString::Printf(TEXT("Key not found: %s"), *Name));
		}
		return Index;
	}

	FCortexCommandResult Finish(const TSharedPtr<FJsonObject>& Params, const TSharedRef<FJsonObject>& Data) const
	{
		Data->SetStringField(TEXT("asset_path"), Blackboard->GetPathName());
		Data->SetStringField(TEXT("name"), Name);
		Data->SetBoolField(TEXT("dry_run"), bDryRun);
		bool bSaved = false;
		if (!bDryRun)
		{
			Blackboard->MarkPackageDirty();
			FCortexEditorUtils::NotifyAssetModified(Blackboard);
			if (CortexAI::GetBool(Params, TEXT("save")))
			{
				FCortexCommandResult Error;
				if (!CortexAI::SaveAsset(Blackboard, Error))
				{
					return Error;
				}
				bSaved = true;
			}
		}
		Data->SetBoolField(TEXT("saved"), bSaved);
		Data->SetObjectField(TEXT("fingerprint"), CortexAI::MakeFingerprint(Blackboard));
		return FCortexCommandRouter::Success(Data);
	}
};

/**
 * Tree references to Key among all consumers of the blackboard.
 * NewKeyType null selects every reference; otherwise only the ones the new type would break.
 */
TArray<TSharedPtr<FJsonValue>> AffectedReferences(
	UBlackboardData* Blackboard, FName Key, UBlackboardKeyType* OldKeyType, UBlackboardKeyType* NewKeyType)
{
	TArray<UBlackboardData*> Blackboards;
	TArray<UBehaviorTree*> Trees;
	CortexAI::CollectBlackboardFamily(Blackboard, Blackboards, Trees);

	// A blackboard decorator stores its operator as a number whose meaning depends on the key type.
	bool bReinterpretsOperator = false;
	if (OldKeyType && NewKeyType)
	{
		const UBlackboardKeyType_Enum* OldEnum = Cast<UBlackboardKeyType_Enum>(OldKeyType);
		const UBlackboardKeyType_Enum* NewEnum = Cast<UBlackboardKeyType_Enum>(NewKeyType);
		const EBlackboardKeyOperation::Type NewOperation = NewKeyType->GetTestOperation();
		// Non-basic operators also pick the operand field by key class (IntValue for Int, FloatValue for Float).
		bReinterpretsOperator = OldKeyType->GetTestOperation() != NewOperation
			|| (NewOperation != EBlackboardKeyOperation::Basic && OldKeyType->GetClass() != NewKeyType->GetClass())
			|| (OldEnum ? OldEnum->EnumType : nullptr) != (NewEnum ? NewEnum->EnumType : nullptr);
	}

	TArray<TSharedPtr<FJsonValue>> Affected;
	for (UBehaviorTree* Tree : Trees)
	{
		TArray<FCortexAITreeRef> Refs;
		CortexAI::CollectTreeRefs(CortexAI::BuildTreeView(Tree), Refs);
		for (const FCortexAITreeRef& Ref : Refs)
		{
			if (Ref.Ref.Key == Key
				&& (!NewKeyType || !CortexAI::IsKeyTypeAccepted(Ref.Ref, NewKeyType)
					|| (bReinterpretsOperator && Ref.Node->IsA<UBTDecorator_Blackboard>())
					// Compares two keys value by value, so both must keep the same type.
					|| (OldKeyType && OldKeyType->GetClass() != NewKeyType->GetClass() && Ref.Node->IsA<UBTDecorator_CompareBBEntries>())))
			{
				Affected.Add(MakeShared<FJsonValueObject>(CortexAI::RefToJson(Tree, Ref)));
			}
		}
	}
	return Affected;
}

/** Refuses an unforced change while references could be missed or would break. */
bool GuardReferences(
	const TSharedPtr<FJsonObject>& Params, const FKeyWrite& Write, UBlackboardKeyType* OldKeyType, UBlackboardKeyType* NewKeyType,
	const TSharedRef<FJsonObject>& Data, FCortexCommandResult& OutError)
{
	const bool bForce = CortexAI::GetBool(Params, TEXT("force"));
	if (!bForce && IAssetRegistry::GetChecked().IsLoadingAssets())
	{
		OutError = CortexAI::Fail(CortexErrorCodes::EditorNotReady,
			TEXT("The asset registry is still scanning; references cannot be checked yet"));
		return false;
	}
	const TArray<TSharedPtr<FJsonValue>> Affected = AffectedReferences(Write.Blackboard, Write.Key, OldKeyType, NewKeyType);
	if (!Affected.IsEmpty() && !bForce)
	{
		TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
		Details->SetArrayField(TEXT("references"), Affected);
		OutError = CortexAI::Fail(CortexErrorCodes::HasReferences,
			FString::Printf(TEXT("Key '%s' is used by %d Behavior Tree node properties; pass force to change it anyway"),
				*Write.Name, Affected.Num()),
			Details);
		return false;
	}
	Data->SetArrayField(TEXT("references"), Affected);
	if (!Affected.IsEmpty())
	{
		Data->SetStringField(TEXT("warning"),
			TEXT("Referencing trees keep the old key name until edited; saving one in the editor resets broken references"));
	}
	return true;
}
}

FCortexCommandResult FCortexAIBlackboardOps::Get(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	UBlackboardData* Blackboard = CortexAI::LoadAsset<UBlackboardData>(Params, Error);
	if (!Blackboard)
	{
		return Error;
	}

	TArray<const UBlackboardData*> Chain;
	for (const UBlackboardData* It = Blackboard; It && !Chain.Contains(It); It = It->Parent)
	{
		Chain.Insert(It, 0);
	}
	TArray<TSharedPtr<FJsonValue>> Keys;
	for (const UBlackboardData* Member : Chain)
	{
		for (const FBlackboardEntry& Entry : Member->Keys)
		{
			Keys.Add(MakeShared<FJsonValueObject>(KeyToJson(Entry, Member != Blackboard)));
		}
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Blackboard->GetPathName());
	Data->SetStringField(TEXT("parent"), Blackboard->Parent ? Blackboard->Parent->GetPathName() : FString());
	Data->SetArrayField(TEXT("keys"), Keys);
	Data->SetObjectField(TEXT("fingerprint"), CortexAI::MakeFingerprint(Blackboard));
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexAIBlackboardOps::AddKey(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FKeyWrite Write;
	FString TypeName;
	if (!Write.Open(Params, Error) || !CortexAI::GetString(Params, TEXT("key_type"), TypeName, Error))
	{
		return Error;
	}
	FText NameError;
	if (Write.Key.IsNone() || !Write.Key.IsValidObjectName(NameError))
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidValue, FString::Printf(TEXT("Invalid key name: %s"), *Write.Name));
	}
	UClass* TypeClass = ResolveKeyTypeClass(TypeName);
	if (!TypeClass)
	{
		return CortexAI::Fail(CortexErrorCodes::InvalidValue, FString::Printf(TEXT("Unknown key_type: %s"), *TypeName));
	}

	TArray<UBlackboardData*> Family;
	TArray<UBehaviorTree*> Trees;
	CortexAI::CollectBlackboardFamily(Write.Blackboard, Family, Trees);
	for (const UBlackboardData* Member : Family)
	{
		if (CortexAI::FindKey(Member, Write.Key))
		{
			return CortexAI::Fail(CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("Key '%s' already exists in %s or its parents"), *Write.Name, *Member->GetPathName()));
		}
	}

	UBlackboardKeyType* Candidate = NewObject<UBlackboardKeyType>(GetTransientPackage(), TypeClass);
	if (!ConfigureKeyType(Candidate, Params, Error))
	{
		return Error;
	}

	FBlackboardEntry Entry;
	Entry.EntryName = Write.Key;
	Entry.KeyType = Candidate;
	ApplyMetadata(Entry, Params);
	if (!Write.bDryRun)
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "AddKey", "Cortex: Add blackboard key"));
		Write.Blackboard->Modify();
		Entry.KeyType = DuplicateObject<UBlackboardKeyType>(Candidate, Write.Blackboard);
		Entry.KeyType->SetFlags(RF_Transactional);
		Write.Blackboard->Keys.Add(Entry);
		NotifyKeysChanged(Write.Blackboard);
	}

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetObjectField(TEXT("key"), KeyToJson(Entry, false));
	return Write.Finish(Params, Data);
}

FCortexCommandResult FCortexAIBlackboardOps::UpdateKey(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FKeyWrite Write;
	if (!Write.Open(Params, Error))
	{
		return Error;
	}
	const int32 Index = Write.OwnKeyIndex(Error);
	if (Index == INDEX_NONE)
	{
		return Error;
	}

	UBlackboardKeyType* OldKeyType = Write.Blackboard->Keys[Index].KeyType;
	UClass* TypeClass = OldKeyType ? OldKeyType->GetClass() : nullptr;
	FString TypeName;
	if (Params->TryGetStringField(TEXT("key_type"), TypeName))
	{
		TypeClass = ResolveKeyTypeClass(TypeName);
		if (!TypeClass)
		{
			return CortexAI::Fail(CortexErrorCodes::InvalidValue, FString::Printf(TEXT("Unknown key_type: %s"), *TypeName));
		}
	}
	const bool bTypeChanges = TypeClass && (!OldKeyType || OldKeyType->GetClass() != TypeClass);
	const bool bShapeChanges = bTypeChanges || Params->HasField(TEXT("base_class")) || Params->HasField(TEXT("enum_type"));

	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	UBlackboardKeyType* Candidate = nullptr;
	if (bShapeChanges)
	{
		Candidate = bTypeChanges
			? NewObject<UBlackboardKeyType>(GetTransientPackage(), TypeClass)
			: DuplicateObject<UBlackboardKeyType>(OldKeyType, GetTransientPackage());
		if (!Candidate || !ConfigureKeyType(Candidate, Params, Error)
			|| !GuardReferences(Params, Write, OldKeyType, Candidate, Data, Error))
		{
			return Error;
		}
	}

	FBlackboardEntry Preview = Write.Blackboard->Keys[Index];
	if (Candidate)
	{
		Preview.KeyType = Candidate;
	}
	ApplyMetadata(Preview, Params);
	if (!Write.bDryRun)
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "UpdateKey", "Cortex: Update blackboard key"));
		Write.Blackboard->Modify();
		if (Candidate)
		{
			Preview.KeyType = DuplicateObject<UBlackboardKeyType>(Candidate, Write.Blackboard);
			Preview.KeyType->SetFlags(RF_Transactional);
		}
		Write.Blackboard->Keys[Index] = Preview;
		NotifyKeysChanged(Write.Blackboard);
	}
	Data->SetObjectField(TEXT("key"), KeyToJson(Preview, false));
	return Write.Finish(Params, Data);
}

FCortexCommandResult FCortexAIBlackboardOps::RemoveKey(const TSharedPtr<FJsonObject>& Params)
{
	FCortexCommandResult Error;
	FKeyWrite Write;
	if (!Write.Open(Params, Error))
	{
		return Error;
	}
	const int32 Index = Write.OwnKeyIndex(Error);
	TSharedRef<FJsonObject> Data = MakeShared<FJsonObject>();
	if (Index == INDEX_NONE || !GuardReferences(Params, Write, nullptr, nullptr, Data, Error))
	{
		return Error;
	}

	if (!Write.bDryRun)
	{
		FScopedTransaction Transaction(NSLOCTEXT("CortexAI", "RemoveKey", "Cortex: Remove blackboard key"));
		Write.Blackboard->Modify();
		Write.Blackboard->Keys.RemoveAt(Index);
		NotifyKeysChanged(Write.Blackboard);
	}
	return Write.Finish(Params, Data);
}
