#include "Operations/CortexBPVariableDefaults.h"

#include "Engine/Blueprint.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "UObject/UnrealType.h"

FString CortexBPVariableDefaults::ReadCdoText(UBlueprint* Blueprint, const FName Name, bool& bOutValid)
{
	bOutValid = false;
	UObject* Cdo = Blueprint != nullptr && Blueprint->GeneratedClass != nullptr
		? Blueprint->GeneratedClass->GetDefaultObject(false) : nullptr;
	const FProperty* Property = Cdo != nullptr ? FindFProperty<FProperty>(Cdo->GetClass(), Name) : nullptr;
	if (Property == nullptr)
	{
		return FString();
	}
	FString Text;
	bOutValid = FBlueprintEditorUtils::PropertyValueToString(Property, reinterpret_cast<const uint8*>(Cdo), Text);
	return Text;
}

bool CortexBPVariableDefaults::WriteCdoText(UBlueprint* Blueprint, const FName Name, const FString& Text)
{
	UObject* Cdo = Blueprint != nullptr && Blueprint->GeneratedClass != nullptr
		? Blueprint->GeneratedClass->GetDefaultObject(false) : nullptr;
	const FProperty* Property = Cdo != nullptr ? FindFProperty<FProperty>(Cdo->GetClass(), Name) : nullptr;
	return Property != nullptr
		&& FBlueprintEditorUtils::PropertyValueFromString(Property, Text, reinterpret_cast<uint8*>(Cdo), Cdo);
}
