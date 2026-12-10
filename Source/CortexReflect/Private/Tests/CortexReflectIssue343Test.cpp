// Issue 343 item 3: reflect class resolution accepts the package path, the Blueprint object path and
// the generated-class path (`_C`) of the same class, so impact_analysis can be called with whichever
// form the caller read from the asset browser or a class reference.

#include "Misc/AutomationTest.h"

#include "CortexCommandRouter.h"
#include "CortexReflectCommandHandler.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "EdGraph/EdGraphPin.h"
#include "EdGraphSchema_K2.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "GameFramework/Actor.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/Guid.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexReflectIssue343Test
{
	inline void Issue343CleanupBlueprint(UBlueprint* Blueprint, UPackage* Package)
	{
		if (Blueprint)
		{
			Blueprint->ClearFlags(RF_Standalone);
			Blueprint->MarkAsGarbage();
		}
		if (Package)
		{
			Package->ClearFlags(RF_Standalone);
			Package->MarkAsGarbage();
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue343ClassPathTest,
	"Cortex.Reflect.Issue343.ClassPathForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectIssue343ClassPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	UPackage* Package = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/CortexReflectIssue343_%s"),
		*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8)));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), Package, FName(TEXT("BP_Issue343Paths")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("fixture Blueprint created"), Blueprint))
	{
		CortexReflectIssue343Test::Issue343CleanupBlueprint(Blueprint, Package);
		return false;
	}

	FEdGraphPinType IntType;
	IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Issue343Marker"), IntType);
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	if (!TestNotNull(TEXT("generated class exists"), Blueprint->GeneratedClass.Get()))
	{
		CortexReflectIssue343Test::Issue343CleanupBlueprint(Blueprint, Package);
		return false;
	}

	const FString PackagePath = Package->GetName();
	const FString ObjectPath = Blueprint->GetPathName();
	const FString ClassPath = Blueprint->GeneratedClass->GetPathName();
	TestTrue(TEXT("the class path ends in _C"), ClassPath.EndsWith(TEXT("_C")));

	FCortexReflectCommandHandler Handler;
	const TArray<FString> Forms = { PackagePath, ObjectPath, ClassPath };
	for (const FString& Form : Forms)
	{
		TSharedPtr<FJsonObject> UsageParams = MakeShared<FJsonObject>();
		UsageParams->SetStringField(TEXT("symbol"), TEXT("Issue343Marker"));
		UsageParams->SetStringField(TEXT("class_name"), Form);
		UsageParams->SetStringField(TEXT("path_filter"), TEXT("/Game/Temp/"));
		UsageParams->SetNumberField(TEXT("limit"), 5);
		const FCortexCommandResult UsageResult = Handler.Execute(TEXT("find_usages"), UsageParams);
		TestTrue(FString::Printf(TEXT("find_usages accepts class_name '%s' (code %s: %s)"),
			*Form, *UsageResult.ErrorCode, *UsageResult.ErrorMessage), UsageResult.bSuccess);

		TSharedPtr<FJsonObject> DetailParams = MakeShared<FJsonObject>();
		DetailParams->SetStringField(TEXT("class_name"), Form);
		const FCortexCommandResult DetailResult = Handler.Execute(TEXT("class_detail"), DetailParams);
		if (TestTrue(FString::Printf(TEXT("class_detail accepts class_name '%s'"), *Form), DetailResult.bSuccess))
		{
			FString ResolvedAsset;
			TestTrue(TEXT("class_detail reports the Blueprint asset"),
				DetailResult.Data.IsValid() && DetailResult.Data->TryGetStringField(TEXT("asset_path"), ResolvedAsset));
			TestEqual(TEXT("class_detail resolves the same Blueprint for every form"), ResolvedAsset, ObjectPath);
		}
	}

	// A wrong object name is refused instead of falling back to the package's only Blueprint.
	TSharedPtr<FJsonObject> WrongNameParams = MakeShared<FJsonObject>();
	WrongNameParams->SetStringField(TEXT("class_name"), ObjectPath + TEXT("Typo"));
	const FCortexCommandResult WrongName = Handler.Execute(TEXT("class_detail"), WrongNameParams);
	TestFalse(TEXT("A wrong Blueprint object name is refused"), WrongName.bSuccess);
	TestEqual(TEXT("The wrong Blueprint object name is CLASS_NOT_FOUND"),
		WrongName.ErrorCode, FString(CortexErrorCodes::ClassNotFound));

	CortexReflectIssue343Test::Issue343CleanupBlueprint(Blueprint, Package);
	return true;
}

// Follow-up to issue 343 item 3: a Blueprint whose own asset name ends in _C must still resolve by
// package and object path. The trailing _C is the generated-class convention only when the path
// names a UClass; otherwise it is part of the asset name.
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexReflectIssue343SuffixPathTest,
	"Cortex.Reflect.Issue343.SuffixPathForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexReflectIssue343SuffixPathTest::RunTest(const FString& Parameters)
{
	(void)Parameters;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	UPackage* Package = CreatePackage(*FString::Printf(
		TEXT("/Game/Temp/BP_Issue343Suffix_%s_C"), *Suffix));
	UBlueprint* Blueprint = FKismetEditorUtilities::CreateBlueprint(
		AActor::StaticClass(), Package, FName(TEXT("BP_Issue343Suffix_C")), BPTYPE_Normal,
		UBlueprint::StaticClass(), UBlueprintGeneratedClass::StaticClass());
	if (!TestNotNull(TEXT("suffix fixture Blueprint created"), Blueprint))
	{
		CortexReflectIssue343Test::Issue343CleanupBlueprint(Blueprint, Package);
		return false;
	}

	FEdGraphPinType IntType;
	IntType.PinCategory = UEdGraphSchema_K2::PC_Int;
	FBlueprintEditorUtils::AddMemberVariable(Blueprint, TEXT("Issue343SuffixMarker"), IntType);
	FKismetEditorUtilities::CompileBlueprint(Blueprint);
	if (!TestNotNull(TEXT("suffix generated class exists"), Blueprint->GeneratedClass.Get()))
	{
		CortexReflectIssue343Test::Issue343CleanupBlueprint(Blueprint, Package);
		return false;
	}

	const FString PackagePath = Package->GetName();
	const FString ObjectPath = Blueprint->GetPathName();
	const FString ClassPath = Blueprint->GeneratedClass->GetPathName();
	TestTrue(TEXT("the suffix package path ends in _C"), PackagePath.EndsWith(TEXT("_C")));
	TestTrue(TEXT("the suffix object path ends in _C"), ObjectPath.EndsWith(TEXT("_C")));

	FCortexReflectCommandHandler Handler;
	const TArray<FString> Forms = { PackagePath, ObjectPath, ClassPath };
	for (const FString& Form : Forms)
	{
		TSharedPtr<FJsonObject> UsageParams = MakeShared<FJsonObject>();
		UsageParams->SetStringField(TEXT("symbol"), TEXT("Issue343SuffixMarker"));
		UsageParams->SetStringField(TEXT("class_name"), Form);
		UsageParams->SetStringField(TEXT("path_filter"), TEXT("/Game/Temp/"));
		UsageParams->SetNumberField(TEXT("limit"), 5);
		const FCortexCommandResult UsageResult = Handler.Execute(TEXT("find_usages"), UsageParams);
		TestTrue(FString::Printf(TEXT("find_usages accepts suffix class_name '%s' (code %s: %s)"),
			*Form, *UsageResult.ErrorCode, *UsageResult.ErrorMessage), UsageResult.bSuccess);

		TSharedPtr<FJsonObject> DetailParams = MakeShared<FJsonObject>();
		DetailParams->SetStringField(TEXT("class_name"), Form);
		const FCortexCommandResult DetailResult = Handler.Execute(TEXT("class_detail"), DetailParams);
		if (TestTrue(FString::Printf(TEXT("class_detail accepts suffix class_name '%s' (code %s: %s)"),
			*Form, *DetailResult.ErrorCode, *DetailResult.ErrorMessage), DetailResult.bSuccess))
		{
			FString ResolvedAsset;
			TestTrue(TEXT("class_detail reports the suffix Blueprint asset"),
				DetailResult.Data.IsValid() && DetailResult.Data->TryGetStringField(TEXT("asset_path"), ResolvedAsset));
			TestEqual(TEXT("class_detail resolves the same suffix Blueprint for every form"), ResolvedAsset, ObjectPath);
		}
	}

	CortexReflectIssue343Test::Issue343CleanupBlueprint(Blueprint, Package);
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
