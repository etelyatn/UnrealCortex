#include "Operations/CortexObjectLocator.h"

#include "CortexCommandRouter.h"
#include "CortexSerializer.h"
#include "Dom/JsonValue.h"
#include "Editor.h"
#include "EditorSubsystem.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Misc/PackageName.h"
#include "Misc/StringOutputDevice.h"
#include "Subsystems/EngineSubsystem.h"
#include "Subsystems/GameInstanceSubsystem.h"
#include "Subsystems/LocalPlayerSubsystem.h"
#include "Subsystems/WorldSubsystem.h"
#include "UObject/UnrealType.h"

namespace
{
	const TCHAR* const SubsystemPrefix = TEXT("subsystem:");

	bool IsRootSelector(const FString& Path)
	{
		return Path == TEXT("player_controller") || Path == TEXT("pawn")
			|| Path == TEXT("game_instance") || Path == TEXT("game_state");
	}

	UObject* NotFound(const FString& Message, FCortexCommandResult& OutError)
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::ObjectNotFound, Message);
		return nullptr;
	}

	UObject* ResolveRootSelector(const FString& Selector, FCortexCommandResult& OutError)
	{
		UWorld* World = CortexObjectLocator::GetPlayWorld();
		if (World == nullptr)
		{
			OutError = CortexObjectLocator::PlaySessionRequiredError();
			return nullptr;
		}

		UObject* Root = nullptr;
		if (Selector == TEXT("game_instance"))
		{
			Root = World->GetGameInstance();
		}
		else if (Selector == TEXT("game_state"))
		{
			Root = World->GetGameState();
		}
		else
		{
			APlayerController* Controller = World->GetFirstPlayerController();
			Root = Controller;
			if (Selector == TEXT("pawn"))
			{
				Root = Controller != nullptr ? Controller->GetPawn() : nullptr;
			}
		}

		return IsValid(Root)
			? Root
			: NotFound(FString::Printf(TEXT("The play session has no %s"), *Selector), OutError);
	}

	UObject* ResolveSubsystem(const FString& ClassName, FCortexCommandResult& OutError)
	{
		UClass* Class = CortexObjectLocator::ResolveClass(ClassName, OutError);
		if (Class == nullptr)
		{
			return nullptr;
		}

		// Refuse a class that is no subsystem before asking for a play session, which would not help.
		if (!Class->IsChildOf(UEngineSubsystem::StaticClass()) && !Class->IsChildOf(UEditorSubsystem::StaticClass())
			&& !Class->IsChildOf(UWorldSubsystem::StaticClass()) && !Class->IsChildOf(UGameInstanceSubsystem::StaticClass())
			&& !Class->IsChildOf(ULocalPlayerSubsystem::StaticClass()))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, FString::Printf(
				TEXT("%s is not an engine, editor, world, game instance or local player subsystem class"),
				*Class->GetName()));
			return nullptr;
		}

		UObject* Subsystem = nullptr;
		if (Class->IsChildOf(UEngineSubsystem::StaticClass()))
		{
			Subsystem = GEngine->GetEngineSubsystemBase(Class);
		}
		else if (Class->IsChildOf(UEditorSubsystem::StaticClass()))
		{
			Subsystem = GEditor->GetEditorSubsystemBase(Class);
		}
		else
		{
			UWorld* World = CortexObjectLocator::GetPlayWorld();
			if (World == nullptr)
			{
				OutError = CortexObjectLocator::PlaySessionRequiredError();
				return nullptr;
			}

			UGameInstance* GameInstance = World->GetGameInstance();
			if (Class->IsChildOf(UWorldSubsystem::StaticClass()))
			{
				Subsystem = World->GetSubsystemBase(Class);
			}
			else if (Class->IsChildOf(UGameInstanceSubsystem::StaticClass()))
			{
				Subsystem = GameInstance != nullptr ? GameInstance->GetSubsystemBase(Class) : nullptr;
			}
			else
			{
				const ULocalPlayer* Player = GameInstance != nullptr ? GameInstance->GetFirstGamePlayer() : nullptr;
				Subsystem = Player != nullptr ? Player->GetSubsystemBase(Class) : nullptr;
			}
		}

		return IsValid(Subsystem)
			? Subsystem
			: NotFound(FString::Printf(TEXT("No %s subsystem is running"), *Class->GetName()), OutError);
	}

	FString NormalizeObjectPath(const FString& Path)
	{
		int32 ColonIndex = INDEX_NONE;
		FString Base = Path;
		FString Suffix;
		if (Path.FindChar(TEXT(':'), ColonIndex))
		{
			Base = Path.Left(ColonIndex);
			Suffix = Path.Mid(ColonIndex);
		}

		const int32 LastSlash = Base.Find(TEXT("/"), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		const int32 LastDot = Base.Find(TEXT("."), ESearchCase::CaseSensitive, ESearchDir::FromEnd);
		if (LastDot == INDEX_NONE || LastDot < LastSlash)
		{
			const FString AssetName = Base.Mid(LastSlash + 1);
			if (AssetName.IsEmpty())
			{
				return FString();
			}
			Base = Base + TEXT(".") + AssetName;
		}

		return Base + Suffix;
	}

	bool PackageIsAvailable(const FString& ObjectPath)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(ObjectPath);
		return !PackageName.IsEmpty()
			&& (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName));
	}
}

UWorld* CortexObjectLocator::GetPlayWorld()
{
	return GEditor != nullptr ? GEditor->PlayWorld.Get() : nullptr;
}

FCortexCommandResult CortexObjectLocator::PlaySessionRequiredError()
{
	return FCortexCommandRouter::Error(
		CortexErrorCodes::PIENotActive,
		TEXT("Operation requires an active PIE session. Start PIE with editor.start_pie, then retry."));
}

UObject* CortexObjectLocator::ResolveObject(const FString& RawPath, FCortexCommandResult& OutError)
{
	const FString Path = RawPath.TrimStartAndEnd();
	if (IsRootSelector(Path))
	{
		return ResolveRootSelector(Path, OutError);
	}
	if (Path.StartsWith(SubsystemPrefix))
	{
		return ResolveSubsystem(Path.RightChop(FCString::Strlen(SubsystemPrefix)), OutError);
	}

	const FString ObjectPath = Path.IsEmpty() ? FString() : NormalizeObjectPath(Path);
	if (ObjectPath.IsEmpty())
	{
		return NotFound(FString::Printf(TEXT("Invalid object path: %s"), *RawPath), OutError);
	}

	if (UObject* Found = FindObject<UObject>(nullptr, *ObjectPath))
	{
		// A destroyed object stays findable until garbage collection.
		return IsValid(Found) ? Found : NotFound(FString::Printf(TEXT("Object was destroyed: %s"), *ObjectPath), OutError);
	}

	if (ObjectPath.Contains(TEXT(":")))
	{
		// Sub-objects (map actors, components, asset sub-objects) are addressable only while
		// their owner is loaded. Loading a world package to reach an actor would be a second
		// editor world, so no load is attempted here.
		return NotFound(FString::Printf(
			TEXT("Object is not loaded: %s (open the owning asset or world first)"), *ObjectPath), OutError);
	}

	if (PackageIsAvailable(ObjectPath))
	{
		UObject* Loaded = LoadObject<UObject>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		if (IsValid(Loaded))
		{
			return Loaded;
		}
	}
	return NotFound(FString::Printf(TEXT("Object not found: %s"), *ObjectPath), OutError);
}

UClass* CortexObjectLocator::ResolveClass(const FString& RawName, FCortexCommandResult& OutError)
{
	const FString Name = RawName.TrimStartAndEnd();
	UClass* Class = nullptr;
	if (Name.StartsWith(TEXT("/")))
	{
		Class = FindObject<UClass>(nullptr, *Name);
		if (Class == nullptr && !Name.StartsWith(TEXT("/Script/")))
		{
			// A Blueprint asset path or its generated class path.
			FString ClassPath = NormalizeObjectPath(Name);
			if (!ClassPath.EndsWith(TEXT("_C")))
			{
				ClassPath += TEXT("_C");
			}
			if (PackageIsAvailable(ClassPath))
			{
				Class = LoadObject<UClass>(nullptr, *ClassPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
			}
		}
	}
	else if (!Name.IsEmpty())
	{
		Class = FindFirstObject<UClass>(*Name, EFindFirstObjectOptions::NativeFirst);
		if (Class == nullptr)
		{
			Class = FindFirstObject<UClass>(*(Name + TEXT("_C")), EFindFirstObjectOptions::NativeFirst);
		}
		if (Class == nullptr && Name.Len() > 1 && (Name[0] == TEXT('U') || Name[0] == TEXT('A')))
		{
			Class = FindFirstObject<UClass>(*Name.RightChop(1), EFindFirstObjectOptions::NativeFirst);
		}
	}

	if (Class == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::ClassNotFound, FString::Printf(TEXT("Class not found: %s"), *RawName));
	}
	return Class;
}

bool CortexObjectLocator::ImportValue(
	const TSharedPtr<FJsonValue>& Json,
	const FProperty* Property,
	void* ValuePtr,
	UObject* Owner,
	FString& OutError,
	TArray<FString>& OutWarnings)
{
	if (Json->Type == EJson::String)
	{
		// AsString() returns a copy and the importer returns a pointer into it, so keep it alive.
		const FString Text = Json->AsString();

		// The engine reads a word given to an integer as the name of an entry of any loaded enum.
		const FNumericProperty* Numeric = CastField<FNumericProperty>(Property);
		const FString Trimmed = Text.TrimStartAndEnd();
		if (Numeric != nullptr && Numeric->IsInteger() && !Numeric->IsEnum()
			&& !Trimmed.IsEmpty() && FChar::IsAlpha(Trimmed[0]))
		{
			OutError = FString::Printf(TEXT("'%s' is not a %s"), *Text, *Property->GetCPPType());
			return false;
		}

		FStringOutputDevice ImportErrors;
		const TCHAR* End = Property->ImportText_Direct(*Text, ValuePtr, Owner, PPF_None, &ImportErrors);
		if (End == nullptr)
		{
			OutError = ImportErrors.IsEmpty()
				? FString::Printf(TEXT("Could not import a %s value"), *Property->GetCPPType())
				: FString(ImportErrors);
			return false;
		}

		const FString Remaining(End);
		if (!Remaining.TrimStartAndEnd().IsEmpty())
		{
			OutError = FString::Printf(TEXT("Unexpected trailing text after the value: %s"), *Remaining);
			return false;
		}
		return true;
	}

	if (!FCortexSerializer::JsonToProperty(Json, Property, ValuePtr, Owner, OutWarnings))
	{
		OutError = OutWarnings.Num() > 0
			? FString::Join(OutWarnings, TEXT("; "))
			: FString::Printf(TEXT("Could not import a %s value"), *Property->GetCPPType());
		return false;
	}

	if (OutWarnings.Num() > 0)
	{
		// A partially applied value must not be reported as applied: for a struct whose fields
		// are not reflected the serializer only warns.
		OutError = FString::Join(OutWarnings, TEXT("; "));
		return false;
	}
	return true;
}

FString CortexObjectLocator::ExportLiveValue(const FProperty* Property, const void* ValuePtr)
{
	const UObject* Referenced = nullptr;
	if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
	{
		Referenced = ObjectProperty->GetObjectPropertyValue(ValuePtr);
	}
	else if (const FWeakObjectProperty* WeakProperty = CastField<FWeakObjectProperty>(Property))
	{
		Referenced = WeakProperty->GetObjectPropertyValue(ValuePtr);
	}
	else
	{
		FString Text;
		Property->ExportTextItem_Direct(Text, ValuePtr, nullptr, nullptr, PPF_None);
		return Text;
	}
	return Referenced != nullptr ? Referenced->GetPathName() : TEXT("None");
}
