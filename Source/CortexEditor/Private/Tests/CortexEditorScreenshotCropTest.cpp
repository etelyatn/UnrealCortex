// editor.capture_screenshot region/widget cropping (issue 507). The widget happy path lives in
// CortexUMG's live interaction tests, which own the live widget refs.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "CortexEditorCommandHandler.h"
#include "CortexTypes.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "HAL/FileManager.h"
#include "IImageWrapper.h"
#include "IImageWrapperModule.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/App.h"
#include "Misc/Guid.h"
#include "Misc/ScopeExit.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"

namespace
{
TSharedPtr<FJsonObject> CortexCropRegion(double X, double Y, double Width, double Height)
{
	TSharedPtr<FJsonObject> Region = MakeShared<FJsonObject>();
	Region->SetNumberField(TEXT("x"), X);
	Region->SetNumberField(TEXT("y"), Y);
	Region->SetNumberField(TEXT("width"), Width);
	Region->SetNumberField(TEXT("height"), Height);
	return Region;
}

FIntPoint CortexCropPngSize(const FString& Path)
{
	TArray<uint8> Bytes;
	if (!FFileHelper::LoadFileToArray(Bytes, *Path))
	{
		return FIntPoint::ZeroValue;
	}
	IImageWrapperModule& Module = FModuleManager::LoadModuleChecked<IImageWrapperModule>(TEXT("ImageWrapper"));
	const TSharedPtr<IImageWrapper> Png = Module.CreateImageWrapper(EImageFormat::PNG);
	if (!Png.IsValid() || !Png->SetCompressed(Bytes.GetData(), Bytes.Num()))
	{
		return FIntPoint::ZeroValue;
	}
	return FIntPoint(Png->GetWidth(), Png->GetHeight());
}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorScreenshotCropRefusalsTest,
	"Cortex.Editor.CaptureScreenshot.Crop.Refusals",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorScreenshotCropRefusalsTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (GEditor == nullptr || GEditor->PlayWorld != nullptr)
	{
		AddError(TEXT("The crop refusal test requires an editor with no PIE session"));
		return false;
	}
	FCortexEditorCommandHandler Handler;
	const auto Capture = [&Handler](const TSharedPtr<FJsonObject>& Params)
	{
		return Handler.Execute(TEXT("capture_screenshot"), Params);
	};

	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetObjectField(TEXT("region"), CortexCropRegion(0, 0, 0, 10));
	TestEqual(TEXT("zero width is refused"), Capture(Params).ErrorCode, FString(TEXT("INVALID_FIELD")));
	Params->SetObjectField(TEXT("region"), CortexCropRegion(-1, 0, 10, 10));
	TestEqual(TEXT("negative origin is refused"), Capture(Params).ErrorCode, FString(TEXT("INVALID_FIELD")));
	Params->SetObjectField(TEXT("region"), CortexCropRegion(0.5, 0, 10, 10));
	TestEqual(TEXT("fractional pixels are refused"), Capture(Params).ErrorCode, FString(TEXT("INVALID_FIELD")));
	Params->SetStringField(TEXT("region"), TEXT("0,0,10,10"));
	TestEqual(TEXT("a non-object region is refused"), Capture(Params).ErrorCode, FString(TEXT("INVALID_FIELD")));

	Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("widget"), TEXT("uw-1"));
	Params->SetObjectField(TEXT("region"), CortexCropRegion(0, 0, 10, 10));
	TestEqual(TEXT("region and widget together are refused"), Capture(Params).ErrorCode, FString(TEXT("INVALID_FIELD")));

	Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("widget"), TEXT("uw-1"));
	Params->SetStringField(TEXT("source"), TEXT("editor"));
	TestEqual(TEXT("widget needs the PIE source"), Capture(Params).ErrorCode, FString(TEXT("INVALID_FIELD")));
	Params->RemoveField(TEXT("source"));
	TestEqual(TEXT("widget without PIE is PIE_NOT_ACTIVE"), Capture(Params).ErrorCode, FString(TEXT("PIE_NOT_ACTIVE")));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexEditorScreenshotCropRegionTest,
	"Cortex.Editor.CaptureScreenshot.Crop.Region",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexEditorScreenshotCropRegionTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	if (!FSlateApplication::IsInitialized() || !FApp::CanEverRender())
	{
		AddInfo(TEXT("Slate rendering unavailable; skipping CaptureScreenshot.Crop.Region"));
		return true;
	}
	FCortexEditorCommandHandler Handler;
	const FString Path = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("CortexScreenshots"),
		FString::Printf(TEXT("crop_test_%s.png"), *FGuid::NewGuid().ToString(EGuidFormats::Digits)));
	ON_SCOPE_EXIT
	{
		IFileManager::Get().Delete(*Path, false, true, true);
	};
	TSharedPtr<FJsonObject> Params = MakeShared<FJsonObject>();
	Params->SetStringField(TEXT("source"), TEXT("editor"));
	Params->SetStringField(TEXT("output_path"), FPaths::ConvertRelativePathToFull(Path));
	Params->SetObjectField(TEXT("region"), CortexCropRegion(4, 6, 64, 32));

	const FCortexCommandResult Result = Handler.Execute(TEXT("capture_screenshot"), Params);
	if (!TestTrue(TEXT("region capture succeeds"), Result.bSuccess))
	{
		return false;
	}
	TestEqual(TEXT("width is the region width"), static_cast<int32>(Result.Data->GetNumberField(TEXT("width"))), 64);
	TestEqual(TEXT("height is the region height"), static_cast<int32>(Result.Data->GetNumberField(TEXT("height"))), 32);
	const TSharedPtr<FJsonObject>* Applied = nullptr;
	if (TestTrue(TEXT("the reply echoes the applied region"), Result.Data->TryGetObjectField(TEXT("region"), Applied)))
	{
		TestEqual(TEXT("region x"), static_cast<int32>((*Applied)->GetNumberField(TEXT("x"))), 4);
		TestEqual(TEXT("region y"), static_cast<int32>((*Applied)->GetNumberField(TEXT("y"))), 6);
	}
	TestEqual(TEXT("the PNG is cropped"), CortexCropPngSize(Result.Data->GetStringField(TEXT("path"))), FIntPoint(64, 32));

	Params->SetObjectField(TEXT("region"), CortexCropRegion(1000000, 0, 10, 10));
	const FCortexCommandResult Outside = Handler.Execute(TEXT("capture_screenshot"), Params);
	TestEqual(TEXT("a region outside the image is refused"), Outside.ErrorCode, FString(TEXT("INVALID_FIELD")));
	return true;
}

#endif
