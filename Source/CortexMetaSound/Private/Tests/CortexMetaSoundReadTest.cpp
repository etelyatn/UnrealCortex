#include "Misc/AutomationTest.h"

#include "CortexMetaSoundTestUtils.h"
#include "Operations/CortexMetaSoundTypes.h"
#include "Misc/PackageName.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundReadGraphTest,
	"Cortex.MetaSound.Read.Graph",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundReadGraphTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FCortexMetaSoundCommandHandler Handler;
	const FString AssetPath = CortexMetaSoundTest::MakeAssetPath(TEXT("MS_Read"));

	if (!TestNotNull(TEXT("create_source returns data"),
		CortexMetaSoundTest::CreateSource(*this, Handler, AssetPath, TEXT("mono"), /*bOneShot=*/false, false).Get()))
	{
		return false;
	}

	const TSharedPtr<FJsonObject> Data = CortexMetaSoundTest::ReadGraph(*this, Handler, AssetPath);
	if (!TestNotNull(TEXT("get_graph returns data"), Data.Get()))
	{
		CortexMetaSoundTest::DeleteAsset(AssetPath);
		return false;
	}

	TestEqual(TEXT("asset_path matches"), Data->GetStringField(TEXT("asset_path")), AssetPath + TEXT(".") + FPackageName::GetShortName(FPackageName::ObjectPathToPackageName(AssetPath)));
	TestEqual(TEXT("format is mono"), Data->GetStringField(TEXT("format")), TEXT("mono"));
	TestFalse(TEXT("loop source reports one_shot false"), Data->GetBoolField(TEXT("one_shot")));

	const TSharedPtr<FJsonObject>* Page = nullptr;
	if (TestTrue(TEXT("page is present"), Data->TryGetObjectField(TEXT("page"), Page) && Page != nullptr))
	{
		TestEqual(TEXT("the default page is named Default"), (*Page)->GetStringField(TEXT("name")), TEXT("Default"));
	}

	const TArray<TSharedPtr<FJsonValue>>* Pages = CortexMetaSoundTest::ArrayField(Data, TEXT("pages"));
	if (TestNotNull(TEXT("pages are present"), Pages))
	{
		TestEqual(TEXT("a new source has one page"), Pages->Num(), 1);
		const TSharedPtr<FJsonObject> PageJson = (*Pages)[0]->AsObject();
		TestTrue(TEXT("the single page is the default page"), PageJson->GetBoolField(TEXT("is_default")));
	}

	TestTrue(TEXT("the output node exposes Audio:0"),
		CortexMetaSoundTest::HasNodeNameContaining(Data, TEXT("Audio:0")));
	TestTrue(TEXT("the graph interface declares an Audio output"),
		CortexMetaSoundTest::ArrayField(Data, TEXT("outputs")) != nullptr
		&& CortexMetaSoundTest::ArrayField(Data, TEXT("outputs"))->Num() > 0);

	TSharedPtr<FJsonObject> MissingPageParams = CortexMetaSoundTest::ParamsWithPath(AssetPath);
	MissingPageParams->SetStringField(TEXT("page"), TEXT("NoSuchPage"));
	const FCortexCommandResult MissingPage = CortexMetaSoundTest::Run(
		Handler, TEXT("get_graph"), MissingPageParams);
	TestFalse(TEXT("an unknown page is refused"), MissingPage.bSuccess);
	TestEqual(TEXT("unknown page reports PAGE_NOT_FOUND"), MissingPage.ErrorCode, TEXT("PAGE_NOT_FOUND"));

	CortexMetaSoundTest::DeleteAsset(AssetPath);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexMetaSoundReadPagesTest,
	"Cortex.MetaSound.Read.Pages",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexMetaSoundReadPagesTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	FMetasoundFrontendDocument Document;
	const FGuid CustomPageId = FGuid::NewGuid();
	Document.RootGraph.AddGraphPage(CustomPageId, /*bDuplicateLastGraph=*/false, /*bSetAsBuildGraph=*/false);
	Document.RootGraph.AddGraphPage(FGuid::NewGuid(), /*bDuplicateLastGraph=*/false, /*bSetAsBuildGraph=*/false);

	CortexMetaSound::FPageRef Page;
	FCortexCommandResult Error;

	TSharedPtr<FJsonObject> EmptyParams = MakeShared<FJsonObject>();
	TestFalse(TEXT("a two-page document refuses a missing page"),
		CortexMetaSound::ResolvePage(Document, EmptyParams, false, Page, Error));
	TestEqual(TEXT("the refusal reports PAGE_REQUIRED"), Error.ErrorCode, TEXT("PAGE_REQUIRED"));
	TestTrue(TEXT("the refusal lists the available pages"),
		Error.ErrorDetails.IsValid() && Error.ErrorDetails->HasField(TEXT("pages")));

	TSharedPtr<FJsonObject> GuidParams = MakeShared<FJsonObject>();
	GuidParams->SetStringField(TEXT("page"), CustomPageId.ToString(EGuidFormats::DigitsWithHyphens));
	TestTrue(TEXT("a page GUID selects the page on read"),
		CortexMetaSound::ResolvePage(Document, GuidParams, false, Page, Error));
	TestEqual(TEXT("the selected page is the requested one"), Page.Id, CustomPageId);

	TSharedPtr<FJsonObject> WriteParams = MakeShared<FJsonObject>();
	WriteParams->SetStringField(TEXT("page"), CustomPageId.ToString(EGuidFormats::DigitsWithHyphens));
	TestFalse(TEXT("an unregistered page cannot be a write target"),
		CortexMetaSound::ResolvePage(Document, WriteParams, true, Page, Error));

	TSharedPtr<FJsonObject> UnknownParams = MakeShared<FJsonObject>();
	UnknownParams->SetStringField(TEXT("page"), TEXT("NoSuchPage"));
	TestFalse(TEXT("an unknown page is refused"),
		CortexMetaSound::ResolvePage(Document, UnknownParams, false, Page, Error));
	TestEqual(TEXT("the unknown page reports PAGE_NOT_FOUND"), Error.ErrorCode, TEXT("PAGE_NOT_FOUND"));

	return true;
}
