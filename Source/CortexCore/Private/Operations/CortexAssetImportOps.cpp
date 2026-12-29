#include "Operations/CortexAssetImportOps.h"

#include "CortexCommandRouter.h"
#include "CortexEditorUtils.h"
#include "CortexEngineCompat.h"
#include "Operations/CortexStrictParams.h"
#include "Animation/AnimSequence.h"
#include "Animation/Skeleton.h"
#include "AssetCompilingManager.h"
#include "AssetImportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "AssetToolsModule.h"
#include "EditorReimportHandler.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Factories/FbxImportUI.h"
#include "Factories/FbxStaticMeshImportData.h"
#include "HAL/FileManager.h"
#include "IAssetTools.h"
#include "InterchangeManager.h"
#include "InterchangeResult.h"
#include "InterchangeResultsContainer.h"
#include "Misc/OutputDevice.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "ObjectTools.h"
#include "Rendering/SkeletalMeshRenderData.h"
#include "Sound/SoundWave.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"
#include "UObject/StrongObjectPtr.h"

namespace
{
	/** Other factories (CSV, JSON, T3D) can open dialogs, so only these are imported. */
	enum class EImportKind : uint8
	{
		Unsupported,
		Fbx,
		Mesh,
		Image,
		Sound,
	};

	EImportKind KindOf(const FString& File)
	{
		const FString Extension = FPaths::GetExtension(File).ToLower();
		if (Extension == TEXT("fbx"))
		{
			return EImportKind::Fbx;
		}
		static const TSet<FString> Meshes = {TEXT("obj"), TEXT("gltf"), TEXT("glb")};
		static const TSet<FString> Images = {TEXT("png"), TEXT("jpg"), TEXT("jpeg"), TEXT("tga"), TEXT("bmp"),
			TEXT("exr"), TEXT("hdr"), TEXT("tif"), TEXT("tiff"), TEXT("psd"), TEXT("dds")};
		static const TSet<FString> Sounds = {TEXT("wav"), TEXT("ogg"), TEXT("flac"), TEXT("aif"), TEXT("aiff")};
		if (Meshes.Contains(Extension))
		{
			return EImportKind::Mesh;
		}
		if (Images.Contains(Extension))
		{
			return EImportKind::Image;
		}
		return Sounds.Contains(Extension) ? EImportKind::Sound : EImportKind::Unsupported;
	}

	/** Keeps the warnings and errors logged while an importer runs; legacy factories report only there. */
	class FImportLogCapture final : public FOutputDevice
	{
	public:
		FImportLogCapture()
		{
			GLog->AddOutputDevice(this);
		}

		virtual ~FImportLogCapture() override
		{
			GLog->RemoveOutputDevice(this);
		}

		virtual void Serialize(const TCHAR* Text, ELogVerbosity::Type Verbosity, const FName& Category) override
		{
			const ELogVerbosity::Type Level =
				static_cast<ELogVerbosity::Type>(Verbosity & ELogVerbosity::VerbosityMask);
			if (Text == nullptr || (Level != ELogVerbosity::Warning && Level != ELogVerbosity::Error)
				|| !FCortexAssetImportOps::IsReplyMessage(Category, Text))
			{
				return;
			}
			FScopeLock Lock(&Guard);
			(Level == ELogVerbosity::Error ? Errors : Warnings)
				.AddUnique(FString::Printf(TEXT("%s: %s"), *Category.ToString(), Text));
		}

		virtual bool CanBeUsedOnAnyThread() const override
		{
			return true;
		}

		virtual bool CanBeUsedOnMultipleThreads() const override
		{
			return true;
		}

		/** Other threads may still be logging while the lines are read. */
		void Read(TArray<FString>& OutWarnings, TArray<FString>& OutErrors)
		{
			FScopeLock Lock(&Guard);
			OutWarnings = Warnings;
			OutErrors = Errors;
		}

	private:
		FCriticalSection Guard;
		TArray<FString> Warnings;
		TArray<FString> Errors;
	};

	struct FImportMessages
	{
		TArray<FString> Warnings;
		TArray<FString> Errors;

		void Add(UInterchangeResultsContainer* Container)
		{
			if (Container == nullptr)
			{
				return;
			}
			for (const UInterchangeResult* Result : Container->GetResults())
			{
				if (Result->GetResultType() == EInterchangeResultType::Warning)
				{
					FCortexAssetImportOps::AddImporterMessage(Warnings, Result->GetText().ToString());
				}
				else if (Result->GetResultType() == EInterchangeResultType::Error)
				{
					FCortexAssetImportOps::AddImporterMessage(Errors, Result->GetText().ToString());
				}
			}
		}

		void WriteTo(FJsonObject& Object) const
		{
			auto Write = [&Object](const TCHAR* Field, const TArray<FString>& Lines)
			{
				constexpr int32 MaxLines = 20;
				TArray<TSharedPtr<FJsonValue>> Values;
				for (int32 Index = 0; Index < FMath::Min(Lines.Num(), MaxLines); ++Index)
				{
					Values.Add(MakeShared<FJsonValueString>(Lines[Index]));
				}
				if (Lines.Num() > MaxLines)
				{
					Values.Add(MakeShared<FJsonValueString>(
						FString::Printf(TEXT("%d more in the editor log"), Lines.Num() - MaxLines)));
				}
				if (!Values.IsEmpty())
				{
					Object.SetArrayField(Field, Values);
				}
			};
			Write(TEXT("warnings"), Warnings);
			Write(TEXT("errors"), Errors);
		}
	};

	struct FTextureOptions
	{
		TOptional<TextureCompressionSettings> Compression;
		TOptional<bool> Srgb;
		TOptional<TextureGroup> LodGroup;
	};

	struct FPlannedFile
	{
		FString Source;
		EImportKind Kind = EImportKind::Unsupported;
		FString AssetName;
		FString PackageName;
		bool bExists = false;

		FString ObjectPath() const
		{
			return PackageName + TEXT(".") + AssetName;
		}
	};

	FCortexCommandResult RefuseImport(const FString& Message)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidField, Message);
	}

	TArray<TSharedPtr<FJsonValue>> ToJsonStrings(const TArray<FString>& Values)
	{
		TArray<TSharedPtr<FJsonValue>> Result;
		for (const FString& Value : Values)
		{
			Result.Add(MakeShared<FJsonValueString>(Value));
		}
		return Result;
	}

	bool ReadOptionalObject(const TSharedPtr<FJsonObject>& Params, const TCHAR* Field,
		const TArray<FString>& Keys, TSharedPtr<FJsonObject>& OutObject, FCortexCommandResult& OutError)
	{
		if (!Params->HasField(Field))
		{
			return true;
		}
		const TSharedPtr<FJsonObject>* Object = nullptr;
		if (!Params->TryGetObjectField(Field, Object))
		{
			OutError = RefuseImport(FString::Printf(TEXT("'%s' must be an object"), Field));
			return false;
		}
		for (const auto& Pair : (*Object)->Values)
		{
			const FString Key = CortexEngineCompat::JsonKeyToString(Pair.Key);
			if (!Keys.Contains(Key))
			{
				OutError = RefuseImport(FString::Printf(TEXT("'%s' has no option '%s'; it takes %s"),
					Field, *Key, *FString::Join(Keys, TEXT(", "))));
				return false;
			}
		}
		OutObject = *Object;
		return true;
	}

	bool ReadEnumName(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field, const UEnum* Enum,
		TOptional<int64>& OutValue, FCortexCommandResult& OutError)
	{
		if (!Object->HasField(Field))
		{
			return true;
		}
		FString Name;
		const int64 Value = Object->TryGetStringField(Field, Name) ? Enum->GetValueByNameString(Name) : INDEX_NONE;
		if (Value == INDEX_NONE || Value == Enum->GetMaxEnumValue())
		{
			TArray<FString> Names;
			for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
			{
				Names.Add(Enum->GetNameStringByIndex(Index));
			}
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue,
				FString::Printf(TEXT("'%s' must be one of %s"), Field, *FString::Join(Names, TEXT(", "))));
			return false;
		}
		OutValue = Value;
		return true;
	}

	bool ReadTextureOptions(const TSharedPtr<FJsonObject>& Object, FTextureOptions& Out, FCortexCommandResult& OutError)
	{
		TOptional<int64> Compression;
		TOptional<int64> LodGroup;
		if (!ReadEnumName(Object, TEXT("compression"), StaticEnum<TextureCompressionSettings>(), Compression, OutError)
			|| !ReadEnumName(Object, TEXT("lod_group"), StaticEnum<TextureGroup>(), LodGroup, OutError))
		{
			return false;
		}
		if (Compression.IsSet())
		{
			Out.Compression = static_cast<TextureCompressionSettings>(Compression.GetValue());
		}
		if (LodGroup.IsSet())
		{
			Out.LodGroup = static_cast<TextureGroup>(LodGroup.GetValue());
		}
		if (Object->HasField(TEXT("srgb")))
		{
			bool bSrgb = false;
			if (!CortexStrictParams::ReadStrictBool(Object, TEXT("srgb"), false, bSrgb, OutError))
			{
				return false;
			}
			Out.Srgb = bSrgb;
		}
		return true;
	}

	/** FBX options travel as the legacy import UI; Interchange converts it to its own pipelines. */
	bool ReadFbxOptions(const TSharedPtr<FJsonObject>& Object, UFbxImportUI& Ui, FCortexCommandResult& OutError)
	{
		FString MeshType;
		Object->TryGetStringField(TEXT("mesh_type"), MeshType);
		if (MeshType != TEXT("static") && MeshType != TEXT("skeletal") && MeshType != TEXT("animation"))
		{
			OutError = FCortexCommandRouter::Error(CortexErrorCodes::InvalidValue,
				TEXT("fbx.mesh_type is required and must be static, skeletal or animation"));
			return false;
		}
		const bool bStatic = MeshType == TEXT("static");
		const bool bAnimationOnly = MeshType == TEXT("animation");

		bool bMaterials = true;
		bool bTextures = true;
		bool bAnimations = !bStatic;
		bool bCombine = false;
		if (!CortexStrictParams::ReadStrictBool(Object, TEXT("import_materials"), !bAnimationOnly, bMaterials, OutError)
			|| !CortexStrictParams::ReadStrictBool(Object, TEXT("import_textures"), !bAnimationOnly, bTextures, OutError)
			|| !CortexStrictParams::ReadStrictBool(Object, TEXT("import_animations"), !bStatic, bAnimations, OutError)
			|| !CortexStrictParams::ReadStrictBool(Object, TEXT("combine_meshes"), false, bCombine, OutError))
		{
			return false;
		}

		// An option the chosen mesh type would ignore is refused rather than dropped.
		if (!bStatic && Object->HasField(TEXT("combine_meshes")))
		{
			OutError = RefuseImport(TEXT("fbx.combine_meshes applies to a static mesh only"));
			return false;
		}
		if ((bStatic && bAnimations) || (bAnimationOnly && !bAnimations))
		{
			OutError = RefuseImport(bStatic
				? TEXT("fbx.import_animations does not apply to a static mesh")
				: TEXT("fbx.import_animations cannot be false for mesh_type animation"));
			return false;
		}

		FString SkeletonPath;
		if (Object->HasField(TEXT("skeleton")))
		{
			// TryGetStringField would take a number as its text.
			if (!Object->HasTypedField<EJson::String>(TEXT("skeleton"))
				|| !Object->TryGetStringField(TEXT("skeleton"), SkeletonPath) || SkeletonPath.IsEmpty())
			{
				OutError = RefuseImport(TEXT("fbx.skeleton must be the asset path of a Skeleton"));
				return false;
			}
			if (bStatic)
			{
				OutError = RefuseImport(TEXT("fbx.skeleton does not apply to a static mesh"));
				return false;
			}
			UObject* Skeleton = nullptr;
			FString ResolvedPath;
			if (FCortexEditorUtils::FindAssetObject(SkeletonPath, USkeleton::StaticClass(), Skeleton, ResolvedPath)
				!= FCortexEditorUtils::EAssetPathStatus::Found)
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::AssetNotFound,
					FString::Printf(TEXT("Skeleton not found: %s"), *SkeletonPath));
				return false;
			}
			Ui.Skeleton = Cast<USkeleton>(Skeleton);
		}
		else if (bAnimationOnly)
		{
			OutError = RefuseImport(TEXT("fbx.skeleton is required for mesh_type animation"));
			return false;
		}

		Ui.bAutomatedImportShouldDetectType = false;
		Ui.MeshTypeToImport = bStatic ? FBXIT_StaticMesh : (bAnimationOnly ? FBXIT_Animation : FBXIT_SkeletalMesh);
		Ui.OriginalImportType = Ui.MeshTypeToImport;
		Ui.bImportAsSkeletal = !bStatic;
		Ui.bImportMesh = !bAnimationOnly;
		Ui.bImportMaterials = bMaterials;
		Ui.bImportTextures = bTextures;
		Ui.bImportAnimations = bAnimations;
		Ui.StaticMeshImportData->bCombineMeshes = bCombine;
		return true;
	}

	bool AssetExists(const FString& PackageName)
	{
		if (FPackageName::DoesPackageExist(PackageName))
		{
			return true;
		}
		const IAssetRegistry& Registry =
			FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
		TArray<FAssetData> Assets;
		Registry.GetAssetsByPackageName(FName(*PackageName), Assets);
		return !Assets.IsEmpty();
	}

	/** Size, triangle count and duration of an imported asset. */
	void WriteFacts(UObject* Asset, FJsonObject& Out)
	{
		auto Bounds = [&Out](const FVector& Size)
		{
			Out.SetArrayField(TEXT("bounds_size"), {
				MakeShared<FJsonValueNumber>(Size.X),
				MakeShared<FJsonValueNumber>(Size.Y),
				MakeShared<FJsonValueNumber>(Size.Z)});
		};

		if (UTexture2D* Texture = Cast<UTexture2D>(Asset))
		{
			Out.SetNumberField(TEXT("width"), Texture->Source.GetSizeX());
			Out.SetNumberField(TEXT("height"), Texture->Source.GetSizeY());
		}
		else if (UStaticMesh* Mesh = Cast<UStaticMesh>(Asset))
		{
			if (Mesh->GetRenderData() != nullptr)
			{
				Out.SetNumberField(TEXT("triangles"), Mesh->GetNumTriangles(0));
				Out.SetNumberField(TEXT("vertices"), Mesh->GetNumVertices(0));
				Bounds(Mesh->GetBoundingBox().GetSize());
			}
		}
		else if (USkeletalMesh* Skeletal = Cast<USkeletalMesh>(Asset))
		{
			const FSkeletalMeshRenderData* RenderData = Skeletal->GetResourceForRendering();
			if (RenderData != nullptr && !RenderData->LODRenderData.IsEmpty())
			{
				Out.SetNumberField(TEXT("triangles"), RenderData->LODRenderData[0].GetTotalFaces());
				Out.SetNumberField(TEXT("vertices"), RenderData->LODRenderData[0].GetNumVertices());
				Bounds(Skeletal->GetBounds().BoxExtent * 2.0);
			}
			Out.SetNumberField(TEXT("bones"), Skeletal->GetRefSkeleton().GetNum());
		}
		else if (const USoundWave* Sound = Cast<USoundWave>(Asset))
		{
			Out.SetNumberField(TEXT("duration"), Sound->Duration);
			Out.SetNumberField(TEXT("channels"), Sound->NumChannels);
			Out.SetNumberField(TEXT("sample_rate"), Sound->GetImportedSampleRate());
		}
		else if (const UAnimSequence* Animation = Cast<UAnimSequence>(Asset))
		{
			Out.SetNumberField(TEXT("duration"), Animation->GetPlayLength());
			Out.SetNumberField(TEXT("frames"), Animation->GetNumberOfSampledKeys());
		}
	}

	bool SaveAssetPackage(UObject* Asset)
	{
		UPackage* Package = Asset->GetPackage();
		const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(),
			Package->ContainsMap() ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension());
		FSavePackageArgs Args;
		Args.TopLevelFlags = RF_Public | RF_Standalone;
		Args.SaveFlags = SAVE_NoError;
		return UPackage::SavePackage(Package, Asset, *Filename, Args);
	}

	void ApplyTextureOptions(UTexture& Texture, const FTextureOptions& Options)
	{
		Texture.PreEditChange(nullptr);
		if (Options.Compression.IsSet())
		{
			Texture.CompressionSettings = Options.Compression.GetValue();
		}
		if (Options.Srgb.IsSet())
		{
			Texture.SRGB = Options.Srgb.GetValue();
		}
		if (Options.LodGroup.IsSet())
		{
			Texture.LODGroup = Options.LodGroup.GetValue();
		}
		Texture.PostEditChange();
		Texture.MarkPackageDirty();
	}

	bool BuildPlan(const TSharedPtr<FJsonObject>& Params, const FString& Destination,
		TArray<FPlannedFile>& OutPlan, FCortexCommandResult& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* Files = nullptr;
		if (!Params->TryGetArrayField(TEXT("files"), Files) || Files->IsEmpty())
		{
			OutError = RefuseImport(TEXT("'files' must be a non-empty array of source file paths"));
			return false;
		}
		FString AssetName;
		if (Params->HasField(TEXT("asset_name")))
		{
			if (!Params->TryGetStringField(TEXT("asset_name"), AssetName) || AssetName.IsEmpty()
				|| ObjectTools::SanitizeObjectName(AssetName) != AssetName)
			{
				OutError = RefuseImport(TEXT("'asset_name' must be a valid asset name"));
				return false;
			}
			if (Files->Num() != 1)
			{
				OutError = RefuseImport(TEXT("'asset_name' needs exactly one file"));
				return false;
			}
		}

		TSet<FString> PackageNames;
		for (const TSharedPtr<FJsonValue>& Value : *Files)
		{
			FPlannedFile File;
			if (!Value.IsValid() || Value->Type != EJson::String || Value->AsString().IsEmpty())
			{
				OutError = RefuseImport(TEXT("'files' entries must be file paths"));
				return false;
			}
			File.Source = Value->AsString();
			if (FPaths::IsRelative(File.Source))
			{
				File.Source = FPaths::ProjectDir() / File.Source;
			}
			File.Source = FPaths::ConvertRelativePathToFull(File.Source);
			File.Kind = KindOf(File.Source);
			if (File.Kind == EImportKind::Unsupported)
			{
				OutError = RefuseImport(FString::Printf(
					TEXT("Unsupported file type: %s. Meshes (fbx, obj, gltf, glb), images and sounds are imported"),
					*File.Source));
				return false;
			}
			if (!IFileManager::Get().FileExists(*File.Source))
			{
				OutError = FCortexCommandRouter::Error(CortexErrorCodes::FileNotFound,
					FString::Printf(TEXT("Source file not found: %s"), *File.Source));
				return false;
			}
			File.AssetName = AssetName.IsEmpty()
				? ObjectTools::SanitizeObjectName(FPaths::GetBaseFilename(File.Source))
				: AssetName;
			File.PackageName = Destination / File.AssetName;
			FString Filename;
			FString PathError;
			if (!FCortexEditorUtils::ValidateNewAssetPackageName(File.PackageName, Filename, PathError))
			{
				OutError = RefuseImport(PathError);
				return false;
			}
			bool bDuplicate = false;
			PackageNames.Add(File.PackageName, &bDuplicate);
			if (bDuplicate)
			{
				OutError = RefuseImport(FString::Printf(
					TEXT("Two files would import as %s; import them separately with asset_name"), *File.PackageName));
				return false;
			}
			File.bExists = AssetExists(File.PackageName);
			OutPlan.Add(MoveTemp(File));
		}
		return true;
	}
}

bool FCortexAssetImportOps::IsReplyMessage(FName Category, const FString& Text)
{
	// An engine ensure dumps its call stack line by line and once more as one EnsureFailed message;
	// the condition line says what broke.
	if (Category == TEXT("EnsureFailed"))
	{
		return false;
	}
	return Category != TEXT("LogOutputDevice") || Text.StartsWith(TEXT("Ensure condition failed"));
}

void FCortexAssetImportOps::AddImporterMessage(TArray<FString>& Lines, const FString& Message)
{
	Lines.RemoveAll([&Message](const FString& Line) { return !Message.IsEmpty() && Line.EndsWith(Message); });
	Lines.Add(Message);
}

FCortexCommandResult FCortexAssetImportOps::ImportFiles(const TSharedPtr<FJsonObject>& Params)
{
	if (!Params.IsValid())
	{
		return RefuseImport(TEXT("Missing params"));
	}
	FCortexCommandResult Error;
	bool bDryRun = false;
	bool bReplace = false;
	bool bSave = false;
	if (!CortexStrictParams::ReadStrictBool(Params, TEXT("dry_run"), false, bDryRun, Error)
		|| !CortexStrictParams::ReadStrictBool(Params, TEXT("replace_existing"), false, bReplace, Error)
		|| !CortexStrictParams::ReadStrictBool(Params, TEXT("save"), false, bSave, Error))
	{
		return Error;
	}
	FString Destination;
	if (!Params->TryGetStringField(TEXT("destination"), Destination) || !Destination.StartsWith(TEXT("/")))
	{
		return RefuseImport(TEXT("'destination' must be a content folder such as /Game/Textures"));
	}
	Destination.RemoveFromEnd(TEXT("/"));

	TArray<FPlannedFile> Plan;
	if (!BuildPlan(Params, Destination, Plan, Error))
	{
		return Error;
	}

	TSharedPtr<FJsonObject> TextureJson;
	TSharedPtr<FJsonObject> FbxJson;
	if (!ReadOptionalObject(Params, TEXT("texture"),
			{TEXT("compression"), TEXT("srgb"), TEXT("lod_group")}, TextureJson, Error)
		|| !ReadOptionalObject(Params, TEXT("fbx"),
			{TEXT("mesh_type"), TEXT("skeleton"), TEXT("import_materials"), TEXT("import_textures"),
				TEXT("import_animations"), TEXT("combine_meshes")}, FbxJson, Error))
	{
		return Error;
	}
	auto HasKind = [&Plan](EImportKind Kind)
	{
		return Plan.ContainsByPredicate([Kind](const FPlannedFile& File) { return File.Kind == Kind; });
	};

	FTextureOptions TextureOptions;
	if (TextureJson.IsValid())
	{
		if (!HasKind(EImportKind::Image))
		{
			return RefuseImport(TEXT("'texture' options need an image file in 'files'"));
		}
		if (!ReadTextureOptions(TextureJson, TextureOptions, Error))
		{
			return Error;
		}
	}
	TStrongObjectPtr<UFbxImportUI> FbxUi;
	if (FbxJson.IsValid())
	{
		if (!HasKind(EImportKind::Fbx))
		{
			return RefuseImport(TEXT("'fbx' options need an FBX file in 'files'"));
		}
		FbxUi.Reset(NewObject<UFbxImportUI>());
		if (!ReadFbxOptions(FbxJson, *FbxUi, Error))
		{
			return Error;
		}
	}

	TArray<TSharedPtr<FJsonValue>> Entries;
	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	Data->SetStringField(TEXT("destination"), Destination);

	if (bDryRun)
	{
		for (const FPlannedFile& File : Plan)
		{
			TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("source"), File.Source);
			Entry->SetStringField(TEXT("asset_path"), File.ObjectPath());
			Entry->SetBoolField(TEXT("exists"), File.bExists);
			Entry->SetBoolField(TEXT("would_import"), bReplace || !File.bExists);
			Entries.Add(MakeShared<FJsonValueObject>(Entry));
		}
		Data->SetArrayField(TEXT("files"), Entries);
		return FCortexCommandRouter::Success(Data);
	}

	if (FCortexCommandRouter::IsInBatch())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("import_files cannot be undone and cannot run inside batch_query; call it directly or from run_steps"));
	}
	if (!bReplace)
	{
		for (const FPlannedFile& File : Plan)
		{
			if (File.bExists)
			{
				return FCortexCommandRouter::Error(CortexErrorCodes::AssetAlreadyExists,
					FString::Printf(TEXT("%s already exists; pass replace_existing=true to overwrite it"),
						*File.PackageName));
			}
		}
	}

	IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
	TSet<FString> Existing;
	{
		TArray<FAssetData> Assets;
		Registry.GetAssetsByPath(FName(*Destination), Assets, true);
		for (const FAssetData& Asset : Assets)
		{
			Existing.Add(Asset.GetObjectPathString());
		}
	}

	IAssetTools& AssetTools = FModuleManager::LoadModuleChecked<FAssetToolsModule>(TEXT("AssetTools")).Get();
	int32 Imported = 0;
	for (const FPlannedFile& File : Plan)
	{
		TStrongObjectPtr<UAssetImportTask> Task(NewObject<UAssetImportTask>());
		Task->Filename = File.Source;
		Task->DestinationPath = Destination;
		// The name the plan checked, so the importer cannot derive another one from the file.
		Task->DestinationName = File.AssetName;
		Task->bAutomated = true;
		Task->bReplaceExisting = bReplace;
		Task->bSave = false;
		Task->bAsync = false;
		if (File.Kind == EImportKind::Fbx && FbxUi.IsValid())
		{
			Task->Options = FbxUi.Get();
		}

		FImportMessages Messages;
		TArray<UObject*> Objects;
		{
			TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);
			FImportLogCapture Capture;
			AssetTools.ImportAssetTasks({Task.Get()});
			Objects = Task->GetObjects();
			Objects.RemoveAll([](const UObject* Object) { return Object == nullptr; });
			FAssetCompilingManager::Get().FinishCompilationForObjects(Objects);
			Capture.Read(Messages.Warnings, Messages.Errors);
		}
		if (Task->AsyncResults.IsValid())
		{
			Messages.Add(Task->AsyncResults->GetResults());
		}

		// The asset named after the file leads; materials and textures a mesh brought follow.
		const FString MainPath = File.ObjectPath();
		Objects.StableSort([&MainPath](const UObject& A, const UObject& B)
		{
			return A.GetPathName() == MainPath && B.GetPathName() != MainPath;
		});

		TArray<TSharedPtr<FJsonValue>> Assets;
		for (UObject* Object : Objects)
		{
			if (File.Kind == EImportKind::Image)
			{
				UTexture* Texture = Cast<UTexture>(Object);
				if (Texture != nullptr && TextureJson.IsValid())
				{
					ApplyTextureOptions(*Texture, TextureOptions);
					FAssetCompilingManager::Get().FinishCompilationForObjects({Object});
				}
			}
			TSharedPtr<FJsonObject> Asset = MakeShared<FJsonObject>();
			Asset->SetStringField(TEXT("asset_path"), Object->GetPathName());
			Asset->SetStringField(TEXT("class"), Object->GetClass()->GetName());
			Asset->SetBoolField(TEXT("existed"), Existing.Contains(Object->GetPathName()));
			WriteFacts(Object, *Asset);
			FCortexEditorUtils::NotifyAssetModified(Object);
			const bool bSaved = bSave && SaveAssetPackage(Object);
			Asset->SetBoolField(TEXT("saved"), bSaved);
			if (bSave && !bSaved)
			{
				Messages.Errors.Add(FString::Printf(TEXT("Failed to save %s"), *Object->GetPathName()));
			}
			Assets.Add(MakeShared<FJsonValueObject>(Asset));
		}

		TSharedPtr<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("source"), File.Source);
		Entry->SetBoolField(TEXT("ok"), !Assets.IsEmpty());
		Entry->SetArrayField(TEXT("assets"), Assets);
		if (Assets.IsEmpty())
		{
			if (Messages.Errors.IsEmpty())
			{
				Messages.Errors.Add(TEXT("The importer produced no asset; see the editor log"));
			}
		}
		else
		{
			++Imported;
		}
		Messages.WriteTo(*Entry);
		Entries.Add(MakeShared<FJsonValueObject>(Entry));
	}

	Data->SetNumberField(TEXT("imported"), Imported);
	Data->SetNumberField(TEXT("failed"), Plan.Num() - Imported);
	Data->SetArrayField(TEXT("files"), Entries);
	if (Imported == 0)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::ImportFailed,
			TEXT("No file was imported; details.files holds the importer's messages"), Data);
	}
	return FCortexCommandRouter::Success(Data);
}

FCortexCommandResult FCortexAssetImportOps::Reimport(const TSharedPtr<FJsonObject>& Params)
{
	FString AssetPath;
	if (!Params.IsValid() || !Params->TryGetStringField(TEXT("asset_path"), AssetPath) || AssetPath.IsEmpty())
	{
		return RefuseImport(TEXT("Missing or empty 'asset_path' field"));
	}
	FCortexCommandResult Error;
	bool bDryRun = false;
	bool bSave = false;
	if (!CortexStrictParams::ReadStrictBool(Params, TEXT("dry_run"), false, bDryRun, Error)
		|| !CortexStrictParams::ReadStrictBool(Params, TEXT("save"), false, bSave, Error))
	{
		return Error;
	}

	UObject* Asset = nullptr;
	FString ObjectPath;
	if (FCortexEditorUtils::FindAssetObject(AssetPath, UObject::StaticClass(), Asset, ObjectPath)
		!= FCortexEditorUtils::EAssetPathStatus::Found)
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::AssetNotFound,
			FString::Printf(TEXT("Asset not found: %s"), *AssetPath));
	}
	FString MountError;
	if (!FCortexEditorUtils::IsWritableMountedContentPath(Asset->GetPackage()->GetName(), MountError))
	{
		return RefuseImport(MountError);
	}

	// The reimport manager opens a file dialog for an asset without a usable source, so both are checked first.
	TArray<FString> Sources;
	if (!FReimportManager::Instance()->CanReimport(Asset, &Sources) || Sources.IsEmpty())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			FString::Printf(TEXT("%s has no import source to reimport from"), *ObjectPath));
	}
	for (const FString& Source : Sources)
	{
		if (Source.IsEmpty() || !IFileManager::Get().FileExists(*Source))
		{
			TSharedPtr<FJsonObject> Details = MakeShared<FJsonObject>();
			Details->SetArrayField(TEXT("source_files"), ToJsonStrings(Sources));
			return FCortexCommandRouter::Error(CortexErrorCodes::FileNotFound,
				FString::Printf(TEXT("Source file not found: %s. Import it again with import_files"), *Source),
				Details);
		}
		if (KindOf(Source) == EImportKind::Unsupported)
		{
			return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
				FString::Printf(TEXT("Reimport from this file type is not supported: %s"), *Source));
		}
	}

	TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
	Data->SetStringField(TEXT("asset_path"), Asset->GetPathName());
	Data->SetStringField(TEXT("class"), Asset->GetClass()->GetName());
	Data->SetArrayField(TEXT("source_files"), ToJsonStrings(Sources));
	Data->SetBoolField(TEXT("dry_run"), bDryRun);
	if (bDryRun)
	{
		return FCortexCommandRouter::Success(Data);
	}
	if (FCortexCommandRouter::IsInBatch())
	{
		return FCortexCommandRouter::Error(CortexErrorCodes::InvalidOperation,
			TEXT("reimport cannot be undone and cannot run inside batch_query; call it directly or from run_steps"));
	}

	FImportMessages Messages;
	bool bFailed = false;
	{
		TGuardValue<bool> Unattended(GIsRunningUnattendedScript, true);
		FImportLogCapture Capture;
		const UE::Interchange::FAssetImportResultRef Result = FReimportManager::Instance()->ReimportAsync(
			Asset, false, false, FString(), nullptr, INDEX_NONE, false, true);
		Result->WaitUntilDone();
		FAssetCompilingManager::Get().FinishCompilationForObjects({Asset});
		Capture.Read(Messages.Warnings, Messages.Errors);

		FImportMessages Reported;
		Reported.Add(Result->GetResults());
		bFailed = !Reported.Errors.IsEmpty();
		Messages.Add(Result->GetResults());
	}
	if (bFailed)
	{
		Messages.WriteTo(*Data);
		return FCortexCommandRouter::Error(CortexErrorCodes::ImportFailed,
			FString::Printf(TEXT("Reimport failed: %s"), *ObjectPath), Data);
	}

	WriteFacts(Asset, *Data);
	Asset->MarkPackageDirty();
	FCortexEditorUtils::NotifyAssetModified(Asset);
	const bool bSaved = bSave && SaveAssetPackage(Asset);
	Data->SetBoolField(TEXT("saved"), bSaved);
	if (bSave && !bSaved)
	{
		Messages.Errors.Add(FString::Printf(TEXT("Failed to save %s"), *ObjectPath));
	}
	Messages.WriteTo(*Data);
	return FCortexCommandRouter::Success(Data);
}
