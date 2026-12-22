#include "Operations/CortexSequencerMutation.h"

#include "Bindings/MovieSceneSpawnableBinding.h"
#include "CortexCommandRouter.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "ILevelSequenceEditorToolkit.h"
#include "ISequencer.h"
#include "LevelSequence.h"
#include "Misc/PackageName.h"
#include "MovieScene.h"
#include "MovieSceneBindingReferences.h"
#include "MovieScenePossessable.h"
#include "MovieSceneSpawnable.h"
#include "Operations/CortexSequencerAsset.h"
#include "Subsystems/AssetEditorSubsystem.h"
#include "UniversalObjectLocatorResolveParams.h"
#include "UObject/UObjectGlobals.h"

bool FCortexSequencerMutation::Prepare(
	const TSharedPtr<FJsonObject>& Params,
	FCortexSequencerResolvedAsset& OutAsset,
	bool& bOutSave,
	FCortexCommandResult& OutError)
{
	if (!FCortexSequencerAsset::Resolve(Params, OutAsset, OutError)
		|| !FCortexSequencerAsset::CheckFingerprint(Params, OutAsset.Sequence, OutError)
		|| !FCortexSequencerJson::TryReadBool(Params, TEXT("save"), false, bOutSave, OutError))
	{
		return false;
	}
#if WITH_EDITORONLY_DATA
	// Engine setters silently do nothing on a locked sequence, which would report a partial write.
	if (OutAsset.MovieScene->IsReadOnly())
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidOperation, TEXT("The sequence is locked (read-only); unlock it in Sequencer"));
		return false;
	}
#endif
	return true;
}

bool FCortexSequencerMutation::TryReadInterp(
	const TSharedPtr<FJsonObject>& KeyObject,
	ERichCurveInterpMode& OutInterp,
	FCortexCommandResult& OutError)
{
	FString Value = TEXT("linear");
	if (!FCortexSequencerJson::TryReadString(KeyObject, TEXT("interp"), false, Value, OutError))
	{
		return false;
	}
	if (Value == TEXT("linear"))
	{
		OutInterp = RCIM_Linear;
	}
	else if (Value == TEXT("constant"))
	{
		OutInterp = RCIM_Constant;
	}
	else if (Value == TEXT("cubic"))
	{
		OutInterp = RCIM_Cubic;
	}
	else
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::InvalidValue, TEXT("interp must be linear, constant or cubic"));
		return false;
	}
	return true;
}

FCortexCommandResult FCortexSequencerMutation::Finish(
	ULevelSequence* Sequence,
	bool bSave,
	const TSharedPtr<FJsonObject>& Data)
{
	if (const TSharedPtr<ISequencer> Sequencer = FindSequencer(Sequence))
	{
		Sequencer->NotifyMovieSceneDataChanged(EMovieSceneDataChangeType::RefreshAllImmediately);
	}

	FCortexCommandResult SaveError;
	if (!FCortexSequencerAsset::SaveIfRequested(Sequence, bSave, SaveError))
	{
		return SaveError;
	}
	if (Data.IsValid())
	{
		Data->SetObjectField(TEXT("fingerprint"), FCortexSequencerAsset::MakeFingerprint(Sequence));
	}
	return FCortexCommandRouter::Success(Data);
}

TSharedPtr<ISequencer> FCortexSequencerMutation::FindSequencer(ULevelSequence* Sequence)
{
	UAssetEditorSubsystem* Editors = GEditor != nullptr ? GEditor->GetEditorSubsystem<UAssetEditorSubsystem>() : nullptr;
	if (Editors == nullptr || Sequence == nullptr)
	{
		return nullptr;
	}
	IAssetEditorInstance* Editor = Editors->FindEditorForAsset(Sequence, false);
	if (Editor == nullptr || Editor->GetEditorName() != FName(TEXT("LevelSequenceEditor")))
	{
		return nullptr;
	}
	return static_cast<ILevelSequenceEditorToolkit*>(Editor)->GetSequencer();
}

bool FCortexSequencerMutation::LoadAsset(const FString& Path, UObject*& OutObject, FCortexCommandResult& OutError)
{
	OutObject = nullptr;
	const FString PackageName = FPackageName::ObjectPathToPackageName(Path);
	if (PackageName.IsEmpty())
	{
		OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, TEXT("Object path is empty or invalid"));
		return false;
	}
	if (FindPackage(nullptr, *PackageName) != nullptr || FPackageName::DoesPackageExist(PackageName))
	{
		OutObject = LoadObject<UObject>(nullptr, *Path);
		if (OutObject == nullptr || OutObject->IsA<UPackage>())
		{
			OutObject = LoadObject<UObject>(
				nullptr,
				*FString::Printf(TEXT("%s.%s"), *PackageName, *FPackageName::GetShortName(PackageName)));
		}
	}
	if (OutObject == nullptr)
	{
		OutError = FCortexCommandRouter::Error(
			CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Object not found: %s"), *Path));
		return false;
	}
	return true;
}

UObject* FCortexSequencerMutation::ResolveBoundObject(ULevelSequence* Sequence, const FGuid& BindingId)
{
	UMovieScene* MovieScene = Sequence != nullptr ? Sequence->GetMovieScene() : nullptr;
	if (MovieScene == nullptr)
	{
		return nullptr;
	}

	if (const FMovieSceneSpawnable* Spawnable = MovieScene->FindSpawnable(BindingId))
	{
		return const_cast<UObject*>(Spawnable->GetObjectTemplate());
	}
	if (const FMovieSceneBindingReferences* References = Sequence->GetBindingReferences())
	{
		if (const FMovieSceneBindingReference* Reference = References->GetReference(BindingId, 0))
		{
			if (UMovieSceneSpawnableBindingBase* Spawnable = Cast<UMovieSceneSpawnableBindingBase>(Reference->CustomBinding))
			{
				return Spawnable->GetObjectTemplate();
			}
		}
	}

	const FMovieScenePossessable* Possessable = MovieScene->FindPossessable(BindingId);
	UObject* Context = GEditor != nullptr ? GEditor->GetEditorWorldContext().World() : nullptr;
	if (Possessable == nullptr || Context == nullptr)
	{
		return nullptr;
	}
	if (Possessable->GetParent().IsValid())
	{
		UObject* Parent = ResolveBoundObject(Sequence, Possessable->GetParent());
		if (Parent == nullptr)
		{
			return nullptr;
		}
		if (Sequence->AreParentContextsSignificant())
		{
			Context = Parent;
		}
	}

	TArray<UObject*, TInlineAllocator<1>> Objects;
	Sequence->LocateBoundObjects(BindingId, UE::UniversalObjectLocator::FResolveParams(Context), nullptr, Objects);
	return Objects.Num() > 0 ? Objects[0] : nullptr;
}
