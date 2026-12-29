#include "Misc/AutomationTest.h"
#include "CortexCoreCommandHandler.h"
#include "CortexCommandRouter.h"
#include "CortexTestRetire.h"
#include "CortexTypes.h"
#include "Operations/CortexAssetImportOps.h"
#include "AssetExportTask.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor.h"
#include "Engine/StaticMesh.h"
#include "Engine/Texture2D.h"
#include "Exporters/Exporter.h"
#include "HAL/FileManager.h"
#include "HAL/IConsoleManager.h"
#include "ImageUtils.h"
#include "Misc/FileHelper.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Selection.h"
#include "Sound/SoundWave.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectHash.h"

namespace CortexAssetImportTest
{
	/** Source files and a content folder of one test; both are removed when it ends. */
	struct FFixture
	{
		const FString Id = FGuid::NewGuid().ToString(EGuidFormats::Digits);
		const FString SourceDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("CortexImportTest") / Id);
		const FString Folder = FString::Printf(TEXT("/Game/CortexImportTest_%s"), *Id);

		// Interchange points the Content Browser at what it imported, and a rendering editor selects
		// it a few ticks later, after this fixture has retired it. The selection does not keep the
		// asset alive, and the next play session crashes on the collected entry (issue 592).
		IConsoleVariable* const SyncToBrowser = IConsoleManager::Get().FindConsoleVariable(
			TEXT("Interchange.FeatureFlags.Import.SyncToBrowser"));
		const bool bSyncedToBrowser = SyncToBrowser != nullptr && SyncToBrowser->GetBool();

		FFixture()
		{
			IFileManager::Get().MakeDirectory(*SourceDir, true);
			if (SyncToBrowser != nullptr)
			{
				SyncToBrowser->SetWithCurrentPriority(false);
			}
		}

		~FFixture()
		{
			IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>(TEXT("AssetRegistry")).Get();
			TArray<FAssetData> Assets;
			Registry.GetAssetsByPath(FName(*Folder), Assets, true);
			for (const FAssetData& AssetData : Assets)
			{
				if (UObject* Asset = AssetData.FastGetAsset(false))
				{
					CortexTest::Retire(Asset);
				}
			}
			IFileManager::Get().DeleteDirectory(*SourceDir, false, true);
			IFileManager::Get().DeleteDirectory(
				*FPackageName::LongPackageNameToFilename(Folder + TEXT("/")), false, true);
			if (SyncToBrowser != nullptr)
			{
				SyncToBrowser->SetWithCurrentPriority(bSyncedToBrowser);
			}
		}

		FString WritePng(const TCHAR* Name, int32 Width, int32 Height) const
		{
			const FString Path = SourceDir / Name;
			TArray<FColor> Pixels;
			Pixels.Init(FColor(200, 60, 20, 255), Width * Height);
			FImageUtils::SaveImageByExtension(*Path, FImageView(Pixels.GetData(), Width, Height));
			return Path;
		}

		/** A quarter of a second of 16 bit mono silence at 8000 Hz. */
		FString WriteWav(const TCHAR* Name) const
		{
			const uint32 SampleRate = 8000;
			const uint32 DataSize = (SampleRate / 4) * 2;
			TArray<uint8> Bytes;
			auto Tag = [&Bytes](const char* Text) { Bytes.Append(reinterpret_cast<const uint8*>(Text), 4); };
			auto U32 = [&Bytes](uint32 Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), 4); };
			auto U16 = [&Bytes](uint16 Value) { Bytes.Append(reinterpret_cast<const uint8*>(&Value), 2); };
			Tag("RIFF");
			U32(36 + DataSize);
			Tag("WAVE");
			Tag("fmt ");
			U32(16);
			U16(1);
			U16(1);
			U32(SampleRate);
			U32(SampleRate * 2);
			U16(2);
			U16(16);
			Tag("data");
			U32(DataSize);
			Bytes.AddZeroed(DataSize);

			const FString Path = SourceDir / Name;
			FFileHelper::SaveArrayToFile(Bytes, *Path);
			return Path;
		}

		/** The engine cube exported to FBX, so no binary source file lives in the repository. */
		FString WriteCubeFbx(const TCHAR* Name) const
		{
			const FString Path = SourceDir / Name;
			TStrongObjectPtr<UAssetExportTask> Task(NewObject<UAssetExportTask>());
			Task->Object = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
			Task->Filename = Path;
			Task->bAutomated = true;
			Task->bPrompt = false;
			UExporter::RunAssetExportTask(Task.Get());
			return Path;
		}
	};

	static FCortexCommandResult Run(const TCHAR* Command, const TSharedRef<FJsonObject>& Params)
	{
		FCortexCommandRouter Router;
		FCortexCoreCommandHandler Handler(&Router);
		return Handler.Execute(Command, Params);
	}

	static TSharedRef<FJsonObject> ImportParams(const TArray<FString>& Files, const FString& Destination)
	{
		TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
		TArray<TSharedPtr<FJsonValue>> Values;
		for (const FString& File : Files)
		{
			Values.Add(MakeShared<FJsonValueString>(File));
		}
		Params->SetArrayField(TEXT("files"), Values);
		Params->SetStringField(TEXT("destination"), Destination);
		return Params;
	}

	static TSharedRef<FJsonObject> PathParams(const FString& AssetPath)
	{
		TSharedRef<FJsonObject> Params = MakeShared<FJsonObject>();
		Params->SetStringField(TEXT("asset_path"), AssetPath);
		return Params;
	}

	/** files[0].assets[0] of an import reply, or null. */
	static TSharedPtr<FJsonObject> FirstAsset(const FCortexCommandResult& Result)
	{
		const TArray<TSharedPtr<FJsonValue>>* Files = nullptr;
		const TArray<TSharedPtr<FJsonValue>>* Assets = nullptr;
		if (!Result.Data.IsValid() || !Result.Data->TryGetArrayField(TEXT("files"), Files) || Files->IsEmpty()
			|| !(*Files)[0]->AsObject()->TryGetArrayField(TEXT("assets"), Assets) || Assets->IsEmpty())
		{
			return nullptr;
		}
		return (*Assets)[0]->AsObject();
	}
}

/** A rendering editor's Content Browser applies a requested selection on a later tick, so this waits some frames. */
DEFINE_LATENT_AUTOMATION_COMMAND_THREE_PARAMETER(FCortexImportExpectNotSelected,
	FAutomationTestBase*, Test, FString, Folder, int32, FramesLeft);

bool FCortexImportExpectNotSelected::Update()
{
	if (FramesLeft-- > 0)
	{
		return false;
	}
	TArray<UObject*> Selected;
	GEditor->GetSelectedObjects()->GetSelectedObjects(Selected);
	for (const UObject* Object : Selected)
	{
		if (Object->GetPathName().StartsWith(Folder))
		{
			Test->AddError(FString::Printf(TEXT("the import fixture left %s selected in the editor"), *Object->GetPathName()));
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexImportSelectionTest, "Cortex.Core.AssetImport.FixtureLeavesNoSelection",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexImportSelectionTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Png = Fixture.WritePng(TEXT("T_Selected.png"), 4, 4);
	const FCortexCommandResult Result = Run(TEXT("import_files"), ImportParams({Png}, Fixture.Folder));
	TestTrue(*FString::Printf(TEXT("import succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
	ADD_LATENT_AUTOMATION_COMMAND(FCortexImportExpectNotSelected(this, Fixture.Folder, 10));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexImportTextureTest, "Cortex.Core.AssetImport.Texture",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexImportTextureTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Png = Fixture.WritePng(TEXT("T_Red.png"), 16, 8);
	const FString ObjectPath = Fixture.Folder + TEXT("/T_Red.T_Red");

	TSharedRef<FJsonObject> DryParams = ImportParams({Png}, Fixture.Folder);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Run(TEXT("import_files"), DryParams);
	TestTrue(TEXT("dry run succeeds"), Dry.bSuccess);
	TestNull(TEXT("dry run imports nothing"), FindObject<UTexture2D>(nullptr, *ObjectPath));

	TSharedRef<FJsonObject> Params = ImportParams({Png}, Fixture.Folder);
	TSharedRef<FJsonObject> Texture = MakeShared<FJsonObject>();
	Texture->SetStringField(TEXT("compression"), TEXT("TC_EditorIcon"));
	Texture->SetBoolField(TEXT("srgb"), false);
	Texture->SetStringField(TEXT("lod_group"), TEXT("TEXTUREGROUP_UI"));
	Params->SetObjectField(TEXT("texture"), Texture);
	const FCortexCommandResult Result = Run(TEXT("import_files"), Params);

	TestTrue(*FString::Printf(TEXT("import succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
	const TSharedPtr<FJsonObject> Asset = FirstAsset(Result);
	if (!TestTrue(TEXT("reply names the asset"), Asset.IsValid()))
	{
		return false;
	}
	TestEqual(TEXT("asset path"), Asset->GetStringField(TEXT("asset_path")), ObjectPath);
	TestEqual(TEXT("class"), Asset->GetStringField(TEXT("class")), FString(TEXT("Texture2D")));
	TestEqual(TEXT("width"), Asset->GetIntegerField(TEXT("width")), 16);
	TestEqual(TEXT("height"), Asset->GetIntegerField(TEXT("height")), 8);
	TestFalse(TEXT("it did not exist before"), Asset->GetBoolField(TEXT("existed")));
	TestFalse(TEXT("not saved by default"), Asset->GetBoolField(TEXT("saved")));
	TestFalse(TEXT("no package file"), FPackageName::DoesPackageExist(Fixture.Folder + TEXT("/T_Red")));

	const UTexture2D* Loaded = FindObject<UTexture2D>(nullptr, *ObjectPath);
	if (!TestNotNull(TEXT("texture exists"), Loaded))
	{
		return false;
	}
	TestEqual(TEXT("compression"), static_cast<int32>(Loaded->CompressionSettings), static_cast<int32>(TC_EditorIcon));
	TestFalse(TEXT("sRGB"), static_cast<bool>(Loaded->SRGB));
	TestEqual(TEXT("LOD group"), static_cast<int32>(Loaded->LODGroup), static_cast<int32>(TEXTUREGROUP_UI));

	const FString Odd = Fixture.WritePng(TEXT("T Odd.v2 (final).png"), 4, 4);
	TSharedRef<FJsonObject> OddDry = ImportParams({Odd}, Fixture.Folder);
	OddDry->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Planned = Run(TEXT("import_files"), OddDry);
	const TArray<TSharedPtr<FJsonValue>>* PlannedFiles = nullptr;
	if (!TestTrue(TEXT("an awkward name is planned"),
			Planned.Data.IsValid() && Planned.Data->TryGetArrayField(TEXT("files"), PlannedFiles) && PlannedFiles->Num() == 1))
	{
		return false;
	}
	const TSharedPtr<FJsonObject> OddAsset = FirstAsset(Run(TEXT("import_files"), ImportParams({Odd}, Fixture.Folder)));
	if (TestTrue(TEXT("an awkward name is imported"), OddAsset.IsValid()))
	{
		TestEqual(TEXT("as planned"), OddAsset->GetStringField(TEXT("asset_path")),
			(*PlannedFiles)[0]->AsObject()->GetStringField(TEXT("asset_path")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexImportReplaceTest, "Cortex.Core.AssetImport.ReplaceExisting",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexImportReplaceTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Png = Fixture.WritePng(TEXT("Source.png"), 8, 8);

	TSharedRef<FJsonObject> First = ImportParams({Png}, Fixture.Folder);
	First->SetStringField(TEXT("asset_name"), TEXT("T_Named"));
	First->SetBoolField(TEXT("save"), true);
	const FCortexCommandResult Saved = Run(TEXT("import_files"), First);
	TestTrue(*FString::Printf(TEXT("import succeeds: %s"), *Saved.ErrorMessage), Saved.bSuccess);
	TestTrue(TEXT("saved to disk"), FPackageName::DoesPackageExist(Fixture.Folder + TEXT("/T_Named")));
	if (const TSharedPtr<FJsonObject> Asset = FirstAsset(Saved))
	{
		TestTrue(TEXT("reported saved"), Asset->GetBoolField(TEXT("saved")));
	}

	Fixture.WritePng(TEXT("Source.png"), 32, 32);
	TSharedRef<FJsonObject> Again = ImportParams({Png}, Fixture.Folder);
	Again->SetStringField(TEXT("asset_name"), TEXT("T_Named"));
	const FCortexCommandResult Refused = Run(TEXT("import_files"), Again);
	TestEqual(TEXT("an existing asset is refused"), Refused.ErrorCode, CortexErrorCodes::AssetAlreadyExists);

	Again->SetBoolField(TEXT("replace_existing"), true);
	const FCortexCommandResult Replaced = Run(TEXT("import_files"), Again);
	TestTrue(*FString::Printf(TEXT("replace succeeds: %s"), *Replaced.ErrorMessage), Replaced.bSuccess);
	const TSharedPtr<FJsonObject> Asset = FirstAsset(Replaced);
	if (!TestTrue(TEXT("reply names the asset"), Asset.IsValid()))
	{
		return false;
	}
	TestTrue(TEXT("it existed before"), Asset->GetBoolField(TEXT("existed")));
	TestEqual(TEXT("new width"), Asset->GetIntegerField(TEXT("width")), 32);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexImportRefusalsTest, "Cortex.Core.AssetImport.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexImportRefusalsTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Png = Fixture.WritePng(TEXT("T_Ok.png"), 4, 4);
	const FString Missing = Fixture.SourceDir / TEXT("T_Missing.png");
	const FString Csv = Fixture.SourceDir / TEXT("Rows.csv");
	FFileHelper::SaveStringToFile(TEXT("a,b\n"), *Csv);

	auto Refuses = [this](const TCHAR* What, const TSharedRef<FJsonObject>& Params, const FString& Code)
	{
		const FCortexCommandResult Result = Run(TEXT("import_files"), Params);
		TestEqual(What, Result.ErrorCode, Code);
	};

	Refuses(TEXT("no files"), ImportParams({}, Fixture.Folder), CortexErrorCodes::InvalidField);
	Refuses(TEXT("a missing file"), ImportParams({Png, Missing}, Fixture.Folder), CortexErrorCodes::FileNotFound);
	TestNull(TEXT("nothing is imported when one file is refused"),
		FindObject<UTexture2D>(nullptr, *(Fixture.Folder + TEXT("/T_Ok.T_Ok"))));
	Refuses(TEXT("an unsupported extension"), ImportParams({Csv}, Fixture.Folder), CortexErrorCodes::InvalidField);
	Refuses(TEXT("an engine destination"), ImportParams({Png}, TEXT("/Engine/CortexImport")), CortexErrorCodes::InvalidField);
	Refuses(TEXT("two files with one name"), ImportParams({Png, Png}, Fixture.Folder), CortexErrorCodes::InvalidField);

	TSharedRef<FJsonObject> Named = ImportParams({Png, Csv}, Fixture.Folder);
	Named->SetStringField(TEXT("asset_name"), TEXT("T_One"));
	Refuses(TEXT("asset_name with two files"), Named, CortexErrorCodes::InvalidField);

	TSharedRef<FJsonObject> Unused = ImportParams({Png}, Fixture.Folder);
	TSharedRef<FJsonObject> Fbx = MakeShared<FJsonObject>();
	Fbx->SetStringField(TEXT("mesh_type"), TEXT("static"));
	Unused->SetObjectField(TEXT("fbx"), Fbx);
	Refuses(TEXT("fbx options without an FBX file"), Unused, CortexErrorCodes::InvalidField);

	TSharedRef<FJsonObject> BadEnum = ImportParams({Png}, Fixture.Folder);
	TSharedRef<FJsonObject> Texture = MakeShared<FJsonObject>();
	Texture->SetStringField(TEXT("compression"), TEXT("TC_Nope"));
	BadEnum->SetObjectField(TEXT("texture"), Texture);
	Refuses(TEXT("an unknown compression"), BadEnum, CortexErrorCodes::InvalidValue);

	TSharedRef<FJsonObject> BadKey = ImportParams({Png}, Fixture.Folder);
	TSharedRef<FJsonObject> Typo = MakeShared<FJsonObject>();
	Typo->SetBoolField(TEXT("sRGBB"), true);
	BadKey->SetObjectField(TEXT("texture"), Typo);
	Refuses(TEXT("an unknown texture option"), BadKey, CortexErrorCodes::InvalidField);

	const FString Model = Fixture.SourceDir / TEXT("Any.fbx");
	FFileHelper::SaveStringToFile(TEXT("; never read\n"), *Model);
	auto FbxParams = [&Fixture, &Model](const TCHAR* MeshType, const TCHAR* Field, const TSharedPtr<FJsonValue>& Value)
	{
		TSharedRef<FJsonObject> Params = ImportParams({Model}, Fixture.Folder);
		TSharedRef<FJsonObject> Options = MakeShared<FJsonObject>();
		Options->SetStringField(TEXT("mesh_type"), MeshType);
		Options->SetField(Field, Value);
		Params->SetObjectField(TEXT("fbx"), Options);
		return Params;
	};
	Refuses(TEXT("a skeleton that is not a path"),
		FbxParams(TEXT("skeletal"), TEXT("skeleton"), MakeShared<FJsonValueNumber>(1)), CortexErrorCodes::InvalidField);
	Refuses(TEXT("combine_meshes on a skeletal mesh"),
		FbxParams(TEXT("skeletal"), TEXT("combine_meshes"), MakeShared<FJsonValueBoolean>(true)), CortexErrorCodes::InvalidField);
	Refuses(TEXT("animations of a static mesh"),
		FbxParams(TEXT("static"), TEXT("import_animations"), MakeShared<FJsonValueBoolean>(true)), CortexErrorCodes::InvalidField);
	const FCortexCommandResult Still = Run(TEXT("import_files"),
		FbxParams(TEXT("animation"), TEXT("import_animations"), MakeShared<FJsonValueBoolean>(false)));
	TestTrue(*FString::Printf(TEXT("an animation import without animations is refused for that: %s"), *Still.ErrorMessage),
		Still.ErrorMessage.Contains(TEXT("import_animations")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexImportSoundAndMeshTest, "Cortex.Core.AssetImport.SoundAndStaticMesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexImportSoundAndMeshTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Wav = Fixture.WriteWav(TEXT("S_Silence.wav"));

	const FCortexCommandResult Sound = Run(TEXT("import_files"), ImportParams({Wav}, Fixture.Folder));
	TestTrue(*FString::Printf(TEXT("sound import succeeds: %s"), *Sound.ErrorMessage), Sound.bSuccess);
	const TSharedPtr<FJsonObject> SoundAsset = FirstAsset(Sound);
	if (TestTrue(TEXT("sound reply"), SoundAsset.IsValid()))
	{
		TestEqual(TEXT("class"), SoundAsset->GetStringField(TEXT("class")), FString(TEXT("SoundWave")));
		TestEqual(TEXT("duration"), SoundAsset->GetNumberField(TEXT("duration")), 0.25, 0.01);
		TestEqual(TEXT("channels"), SoundAsset->GetIntegerField(TEXT("channels")), 1);
	}

	const FString Fbx = Fixture.WriteCubeFbx(TEXT("SM_Cube.fbx"));
	if (!TestTrue(TEXT("FBX fixture written"), IFileManager::Get().FileExists(*Fbx)))
	{
		return false;
	}
	TSharedRef<FJsonObject> Params = ImportParams({Fbx}, Fixture.Folder);
	TSharedRef<FJsonObject> Options = MakeShared<FJsonObject>();
	Options->SetStringField(TEXT("mesh_type"), TEXT("static"));
	Options->SetBoolField(TEXT("import_materials"), false);
	Options->SetBoolField(TEXT("import_textures"), false);
	Params->SetObjectField(TEXT("fbx"), Options);
	const FCortexCommandResult Mesh = Run(TEXT("import_files"), Params);

	TestTrue(*FString::Printf(TEXT("mesh import succeeds: %s"), *Mesh.ErrorMessage), Mesh.bSuccess);
	const TSharedPtr<FJsonObject> MeshAsset = FirstAsset(Mesh);
	if (TestTrue(TEXT("mesh reply"), MeshAsset.IsValid()))
	{
		TestEqual(TEXT("class"), MeshAsset->GetStringField(TEXT("class")), FString(TEXT("StaticMesh")));
		const UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
		TestEqual(TEXT("triangles of the exported cube"), MeshAsset->GetIntegerField(TEXT("triangles")),
			Cube->GetNumTriangles(0));
		TestTrue(TEXT("has bounds"), MeshAsset->HasTypedField<EJson::Array>(TEXT("bounds_size")));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexReimportTest, "Cortex.Core.AssetImport.Reimport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReimportTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Png = Fixture.WritePng(TEXT("T_Again.png"), 8, 8);
	const FString ObjectPath = Fixture.Folder + TEXT("/T_Again.T_Again");
	TestTrue(TEXT("import succeeds"), Run(TEXT("import_files"), ImportParams({Png}, Fixture.Folder)).bSuccess);

	Fixture.WritePng(TEXT("T_Again.png"), 64, 16);
	TSharedRef<FJsonObject> DryParams = PathParams(ObjectPath);
	DryParams->SetBoolField(TEXT("dry_run"), true);
	const FCortexCommandResult Dry = Run(TEXT("reimport"), DryParams);
	TestTrue(*FString::Printf(TEXT("dry run succeeds: %s"), *Dry.ErrorMessage), Dry.bSuccess);

	const FCortexCommandResult Result = Run(TEXT("reimport"), PathParams(ObjectPath));
	TestTrue(*FString::Printf(TEXT("reimport succeeds: %s"), *Result.ErrorMessage), Result.bSuccess);
	if (Result.Data.IsValid())
	{
		TestEqual(TEXT("new width"), Result.Data->GetIntegerField(TEXT("width")), 64);
		TestEqual(TEXT("new height"), Result.Data->GetIntegerField(TEXT("height")), 16);
		TestFalse(TEXT("not saved by default"), Result.Data->GetBoolField(TEXT("saved")));
	}

	const FCortexCommandResult ByPackage = Run(TEXT("reimport"), PathParams(Fixture.Folder + TEXT("/T_Again")));
	TestEqual(TEXT("a package path is answered with the object path"),
		ByPackage.Data.IsValid() ? ByPackage.Data->GetStringField(TEXT("asset_path")) : FString(), ObjectPath);

	IFileManager::Get().Delete(*Png);
	const FCortexCommandResult Gone = Run(TEXT("reimport"), PathParams(ObjectPath));
	TestEqual(TEXT("a missing source is refused"), Gone.ErrorCode, CortexErrorCodes::FileNotFound);

	const FCortexCommandResult NoSource = Run(TEXT("reimport"),
		PathParams(TEXT("/Engine/BasicShapes/BasicShapeMaterial.BasicShapeMaterial")));
	TestFalse(TEXT("an engine asset is refused"), NoSource.bSuccess);

	const FCortexCommandResult Unknown = Run(TEXT("reimport"), PathParams(Fixture.Folder + TEXT("/T_None")));
	TestEqual(TEXT("an unknown asset"), Unknown.ErrorCode, CortexErrorCodes::AssetNotFound);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCortexImportFailureTest, "Cortex.Core.AssetImport.ImporterFailure",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexImportFailureTest::RunTest(const FString& Parameters)
{
	using namespace CortexAssetImportTest;
	const FFixture Fixture;
	const FString Broken = Fixture.SourceDir / TEXT("T_Broken.png");
	FFileHelper::SaveStringToFile(TEXT("not a png"), *Broken);

	// The importer logs why it failed.
	for (const TCHAR* Logged : {TEXT("zero width or height"), TEXT("Unable to retrieve the payload"),
			TEXT("nothing to import"), TEXT("contains no miplevels"), TEXT("Failed to find object")})
	{
		AddExpectedMessage(Logged, ELogVerbosity::Warning, EAutomationExpectedMessageFlags::Contains, -1, false);
	}
	const FCortexCommandResult Result = Run(TEXT("import_files"), ImportParams({Broken}, Fixture.Folder));
	TestEqual(TEXT("a broken file fails"), Result.ErrorCode, CortexErrorCodes::ImportFailed);

	const TArray<TSharedPtr<FJsonValue>>* Files = nullptr;
	const TArray<TSharedPtr<FJsonValue>>* Errors = nullptr;
	if (!TestTrue(TEXT("the importer's errors are in details"), Result.ErrorDetails.IsValid()
			&& Result.ErrorDetails->TryGetArrayField(TEXT("files"), Files) && Files->Num() == 1
			&& (*Files)[0]->AsObject()->TryGetArrayField(TEXT("errors"), Errors) && !Errors->IsEmpty()))
	{
		return false;
	}

	// Interchange logs a message and also returns it; the reply holds it once.
	TArray<FString> Lines = {TEXT("LogInterchangeEngine: [T.png : '', Texture2D] No payload."), TEXT("LogTexture: bad")};
	FCortexAssetImportOps::AddImporterMessage(Lines, TEXT("No payload."));
	TestEqual(TEXT("reported once"), FString::Join(Lines, TEXT("|")), FString(TEXT("LogTexture: bad|No payload.")));

	TestTrue(TEXT("an ensure is named"), FCortexAssetImportOps::IsReplyMessage(
		TEXT("LogOutputDevice"), TEXT("Ensure condition failed: Index < Num")));
	TestFalse(TEXT("its call stack is not"), FCortexAssetImportOps::IsReplyMessage(
		TEXT("LogOutputDevice"), TEXT("[Callstack] 0x00007ff8 UnrealEditor-InterchangeImport.dll!Foo()")));
	TestFalse(TEXT("nor its blank lines"), FCortexAssetImportOps::IsReplyMessage(TEXT("LogOutputDevice"), TEXT("")));
	TestFalse(TEXT("nor the repeat that carries the stack"), FCortexAssetImportOps::IsReplyMessage(
		TEXT("EnsureFailed"), TEXT("Ensure condition failed: Index < Num\r\nStack: \r\n0x00007ff8 Foo()")));
	TestTrue(TEXT("other categories are kept"), FCortexAssetImportOps::IsReplyMessage(TEXT("LogTexture"), TEXT("bad")));
	return true;
}
