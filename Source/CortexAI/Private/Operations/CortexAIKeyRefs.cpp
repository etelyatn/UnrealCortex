#include "Operations/CortexAIKeyRefs.h"

#include "AssetRegistry/AssetRegistryModule.h"
#include "BehaviorTree/BehaviorTree.h"
#include "BehaviorTree/BehaviorTreeTypes.h"
#include "BehaviorTree/Blackboard/BlackboardKeyType.h"
#include "BehaviorTree/BlackboardData.h"
#include "BehaviorTree/ValueOrBBKey.h"
#include "StructUtils/InstancedStruct.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"
#include "UObject/UnrealType.h"
#include "UObject/UObjectIterator.h"

namespace
{
struct FKeyRefWalk
{
	TArray<FCortexAIKeyRef>& Out;
	const UObject* Node;
	FName RootProperty;
	TSet<const UObject*> Visited;

	void Fields(const UStruct* Struct, const void* Container, const FString& Prefix)
	{
		for (TFieldIterator<FProperty> It(Struct); It; ++It)
		{
			Property(*It, Container, Prefix + It->GetName());
		}
	}

	/** Every element of a property, including fixed-size arrays. */
	void Property(const FProperty* Member, const void* Container, const FString& Path)
	{
		for (int32 Index = 0; Index < Member->ArrayDim; ++Index)
		{
			Value(Member, Member->ContainerPtrToValuePtr<void>(Container, Index),
				Member->ArrayDim > 1 ? FString::Printf(TEXT("%s[%d]"), *Path, Index) : Path);
		}
	}

	void Add(FName Key, const void* Data, const FString& Path, bool bSelector)
	{
		Out.Add({ Path, RootProperty, Key, Data, bSelector });
	}

	void Value(const FProperty* Property, const void* Data, const FString& Path)
	{
		static const UScriptStruct* ValueOrKey = FindObjectChecked<UScriptStruct>(nullptr, TEXT("/Script/AIModule.ValueOrBlackboardKeyBase"));
		if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
		{
			const UScriptStruct* Struct = StructProperty->Struct;
			if (Struct->IsChildOf(FBlackboardKeySelector::StaticStruct()))
			{
				Add(static_cast<const FBlackboardKeySelector*>(Data)->SelectedKeyName, Data, Path, true);
			}
			else if (Struct->IsChildOf(ValueOrKey))
			{
				Add(static_cast<const FValueOrBlackboardKeyBase*>(Data)->GetKey(), Data, Path, false);
			}
			else if (Struct == FInstancedStruct::StaticStruct())
			{
				const FInstancedStruct* Instanced = static_cast<const FInstancedStruct*>(Data);
				if (Instanced->IsValid())
				{
					Fields(Instanced->GetScriptStruct(), Instanced->GetMemory(), Path + TEXT("."));
				}
			}
			else
			{
				Fields(Struct, Data, Path + TEXT("."));
			}
		}
		else if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
		{
			FScriptArrayHelper Helper(ArrayProperty, Data);
			for (int32 Index = 0; Index < Helper.Num(); ++Index)
			{
				Value(ArrayProperty->Inner, Helper.GetRawPtr(Index), FString::Printf(TEXT("%s[%d]"), *Path, Index));
			}
		}
		else if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
		{
			FScriptSetHelper Helper(SetProperty, Data);
			for (FScriptSetHelper::FIterator It = Helper.CreateIterator(); It; ++It)
			{
				Value(SetProperty->ElementProp, Helper.GetElementPtr(It), Path);
			}
		}
		else if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
		{
			FScriptMapHelper Helper(MapProperty, Data);
			for (FScriptMapHelper::FIterator It = Helper.CreateIterator(); It; ++It)
			{
				Value(MapProperty->ValueProp, Helper.GetValuePtr(It), Path);
			}
		}
		else if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
		{
			const UObject* Inner = ObjectProperty->GetObjectPropertyValue(Data);
			if (Inner && Inner->IsIn(Node) && !Visited.Contains(Inner))
			{
				Visited.Add(Inner);
				Fields(Inner->GetClass(), Inner, Path + TEXT("."));
			}
		}
	}
};

bool DerivesFrom(const UBlackboardData* Blackboard, const UBlackboardData* Base)
{
	TSet<const UBlackboardData*> Seen;
	for (const UBlackboardData* It = Blackboard; It && !Seen.Contains(It); It = It->Parent)
	{
		if (It == Base)
		{
			return true;
		}
		Seen.Add(It);
	}
	return false;
}
}

void CortexAI::CollectKeyRefs(const UObject* Node, TArray<FCortexAIKeyRef>& Out)
{
	if (!Node)
	{
		return;
	}
	FKeyRefWalk Walk{ Out, Node, NAME_None, {} };
	for (TFieldIterator<FProperty> It(Node->GetClass()); It; ++It)
	{
		Walk.RootProperty = It->GetFName();
		Walk.Property(*It, Node, It->GetName());
	}
}

bool CortexAI::IsKeyTypeAccepted(const FCortexAIKeyRef& Ref, UBlackboardKeyType* KeyType)
{
	if (!KeyType)
	{
		return false;
	}
	if (!Ref.bSelector)
	{
		return static_cast<const FValueOrBlackboardKeyBase*>(Ref.Value)->IsCompatibleType(KeyType);
	}
	const FBlackboardKeySelector* Selector = static_cast<const FBlackboardKeySelector*>(Ref.Value);
	return Selector->AllowedTypes.IsEmpty() || Selector->AllowedTypes.ContainsByPredicate([KeyType](const TObjectPtr<UBlackboardKeyType>& Filter)
	{
		return Filter && KeyType->IsAllowedByFilter(Filter);
	});
}

const FBlackboardEntry* CortexAI::FindKey(const UBlackboardData* Blackboard, FName Name, bool* bOutInherited)
{
	TSet<const UBlackboardData*> Seen;
	for (const UBlackboardData* It = Blackboard; It && !Seen.Contains(It); It = It->Parent)
	{
		Seen.Add(It);
		const FBlackboardEntry* Entry = It->Keys.FindByPredicate([Name](const FBlackboardEntry& Candidate)
		{
			return Candidate.EntryName == Name;
		});
		if (Entry)
		{
			if (bOutInherited)
			{
				*bOutInherited = It != Blackboard;
			}
			return Entry;
		}
	}
	return nullptr;
}

void CortexAI::CollectBlackboardFamily(UBlackboardData* Blackboard, TArray<UBlackboardData*>& OutBlackboards, TArray<UBehaviorTree*>& OutTrees)
{
	OutBlackboards.Add(Blackboard);
	for (TObjectIterator<UBlackboardData> It; It; ++It)
	{
		if (!It->HasAnyFlags(RF_ClassDefaultObject) && It->GetOutermost() != GetTransientPackage() && DerivesFrom(*It, Blackboard))
		{
			OutBlackboards.AddUnique(*It);
		}
	}

	IAssetRegistry& Registry = IAssetRegistry::GetChecked();
	TArray<FName> Pending;
	TSet<FName> Seen;
	for (const UBlackboardData* Member : OutBlackboards)
	{
		Pending.Add(Member->GetOutermost()->GetFName());
	}
	while (!Pending.IsEmpty())
	{
		const FName PackageName = Pending.Pop();
		if (Seen.Contains(PackageName))
		{
			continue;
		}
		Seen.Add(PackageName);

		TArray<FName> Referencers;
		Registry.GetReferencers(PackageName, Referencers);
		for (const FName Referencer : Referencers)
		{
			TArray<FAssetData> Assets;
			Registry.GetAssetsByPackageName(Referencer, Assets);
			for (const FAssetData& Asset : Assets)
			{
				if (Asset.IsInstanceOf(UBlackboardData::StaticClass()))
				{
					UBlackboardData* Child = Cast<UBlackboardData>(Asset.GetAsset());
					if (Child && DerivesFrom(Child, Blackboard))
					{
						OutBlackboards.AddUnique(Child);
						Pending.Add(Referencer);
					}
				}
				else if (Asset.IsInstanceOf(UBehaviorTree::StaticClass()))
				{
					// Loaded here so the loaded-object pass below sees it.
					Asset.GetAsset();
				}
				else if (Asset.IsRedirector())
				{
					Pending.Add(Referencer);
				}
			}
		}
	}

	for (TObjectIterator<UBehaviorTree> It; It; ++It)
	{
		if (!It->HasAnyFlags(RF_ClassDefaultObject) && It->GetOutermost() != GetTransientPackage()
			&& It->BlackboardAsset && OutBlackboards.Contains(It->BlackboardAsset.Get()))
		{
			OutTrees.Add(*It);
		}
	}
	OutTrees.Sort([](const UBehaviorTree& A, const UBehaviorTree& B) { return A.GetPathName() < B.GetPathName(); });
}
