// Issue 365: the shared asset path resolver accepts package, object and generated-class forms and
// keeps a real asset whose own name ends in _C ahead of the generated-class convention.

#include "Misc/AutomationTest.h"

#include "CortexEditorUtils.h"
#include "Curves/CurveFloat.h"
#include "Engine/DataTable.h"
#include "Misc/Guid.h"
#include "Misc/PackageName.h"
#include "UObject/ObjectRedirector.h"
#include "UObject/Package.h"

#if WITH_EDITOR && WITH_AUTOMATION_TESTS

namespace CortexAssetPathResolveTest
{
	/** The package's short name matches the asset name, the one-asset-per-package convention. */
	UPackage* MakePackage(const TCHAR* Label, const TCHAR* AssetName)
	{
		return CreatePackage(*FString::Printf(
			TEXT("/Temp/CortexAssetPath_%s_%s/%s"),
			Label,
			*FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8),
			AssetName));
	}

	UCurveFloat* MakeCurve(UPackage* Package, const TCHAR* Name)
	{
		return NewObject<UCurveFloat>(Package, FName(Name), RF_Public | RF_Standalone);
	}

	void Cleanup(UCurveFloat* FirstCurve, UCurveFloat* SecondCurve, UPackage* FirstPackage, UPackage* SecondPackage)
	{
		TArray<UObject*> Objects = { FirstCurve, SecondCurve };
		for (UObject* Object : Objects)
		{
			if (Object != nullptr)
			{
				Object->ClearFlags(RF_Standalone);
				Object->MarkAsGarbage();
			}
		}

		TArray<UPackage*> Packages = { FirstPackage, SecondPackage };
		for (UPackage* Package : Packages)
		{
			if (Package != nullptr)
			{
				Package->ClearFlags(RF_Standalone);
				Package->MarkAsGarbage();
			}
		}
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCoreAssetPathResolveTest,
	"Cortex.Core.AssetPath.ResolveForms",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCoreAssetPathResolveTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetPathResolveTest;
	using EStatus = FCortexEditorUtils::EAssetPathStatus;

	UPackage* CurvePackage = MakePackage(TEXT("Curve"), TEXT("Curve_Probe"));
	UPackage* SuffixPackage = MakePackage(TEXT("Suffix"), TEXT("Curve_Probe_C"));
	if (!TestNotNull(TEXT("curve package"), CurvePackage) || !TestNotNull(TEXT("suffix package"), SuffixPackage))
	{
		Cleanup(nullptr, nullptr, CurvePackage, SuffixPackage);
		return false;
	}

	UCurveFloat* Curve = MakeCurve(CurvePackage, TEXT("Curve_Probe"));
	UCurveFloat* SuffixCurve = MakeCurve(SuffixPackage, TEXT("Curve_Probe_C"));
	if (!TestNotNull(TEXT("curve"), Curve) || !TestNotNull(TEXT("suffix curve"), SuffixCurve))
	{
		Cleanup(Curve, SuffixCurve, CurvePackage, SuffixPackage);
		return false;
	}

	const FString CurvePackagePath = CurvePackage->GetName();
	const FString CurveObjectPath = Curve->GetPathName();
	const FString CurveClassPath = CurveObjectPath + TEXT("_C");
	const FString SuffixPackagePath = SuffixPackage->GetName();
	const FString SuffixObjectPath = SuffixCurve->GetPathName();

	TestEqual(TEXT("a generated-class path resolves to the asset object path"),
		FCortexEditorUtils::ResolveAssetObjectPath(CurveClassPath), CurveObjectPath);
	TestEqual(TEXT("an asset object path is unchanged"),
		FCortexEditorUtils::ResolveAssetObjectPath(CurveObjectPath), CurveObjectPath);
	TestEqual(TEXT("a package path is unchanged"),
		FCortexEditorUtils::ResolveAssetObjectPath(CurvePackagePath), CurvePackagePath);
	TestEqual(TEXT("a real asset whose name ends in _C keeps its literal path"),
		FCortexEditorUtils::ResolveAssetObjectPath(SuffixObjectPath), SuffixObjectPath);
	TestEqual(TEXT("a package path naming a _C-suffixed package is unchanged"),
		FCortexEditorUtils::ResolveAssetObjectPath(SuffixPackagePath), SuffixPackagePath);

	UObject* Found = nullptr;
	FString ResolvedPath;
	TestTrue(TEXT("the generated-class form finds the asset"),
		FCortexEditorUtils::FindAssetObject(CurveClassPath, UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Found);
	TestEqual(TEXT("the generated-class form reports the asset object path"), ResolvedPath, CurveObjectPath);
	TestTrue(TEXT("the found object is the asset"), Found == static_cast<UObject*>(Curve));

	Found = nullptr;
	TestTrue(TEXT("the package form finds the asset"),
		FCortexEditorUtils::FindAssetObject(CurvePackagePath, UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Found);
	TestTrue(TEXT("the package form finds the same asset"), Found == static_cast<UObject*>(Curve));

	Found = nullptr;
	TestTrue(TEXT("the _C-named asset is found literally"),
		FCortexEditorUtils::FindAssetObject(SuffixObjectPath, UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Found);
	TestTrue(TEXT("the _C-named asset is not stripped"), Found == static_cast<UObject*>(SuffixCurve));

	Found = nullptr;
	TestTrue(TEXT("a package path naming a _C-suffixed package finds its asset"),
		FCortexEditorUtils::FindAssetObject(SuffixPackagePath, UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Found);
	TestTrue(TEXT("the package path finds the same _C-named asset"), Found == static_cast<UObject*>(SuffixCurve));

	Found = nullptr;
	TestTrue(TEXT("a wrong object name is not found"),
		FCortexEditorUtils::FindAssetObject(CurvePackagePath + TEXT(".WrongName"), UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::ObjectNotFound);
	TestNull(TEXT("a wrong object name yields no object"), Found);

	Found = nullptr;
	TestTrue(TEXT("a wrong object name with the generated-class suffix stays not found"),
		FCortexEditorUtils::FindAssetObject(CurvePackagePath + TEXT(".WrongName_C"), UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::ObjectNotFound);
	TestNull(TEXT("a wrong object name with the suffix yields no object"), Found);

	Found = nullptr;
	TestTrue(TEXT("a wrong asset class is refused"),
		FCortexEditorUtils::FindAssetObject(CurveObjectPath, UDataTable::StaticClass(), Found, ResolvedPath) == EStatus::WrongClass);
	TestNull(TEXT("a wrong asset class yields no object"), Found);

	Found = nullptr;
	TestTrue(TEXT("a missing package is reported"),
		FCortexEditorUtils::FindAssetObject(TEXT("/Game/Temp/CortexAssetPath_Missing"), UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::PackageNotFound);
	TestTrue(TEXT("an empty path is reported"),
		FCortexEditorUtils::FindAssetObject(FString(), UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Empty);

	Cleanup(Curve, SuffixCurve, CurvePackage, SuffixPackage);
	return true;
}

// ============================================================================
// Redirectors: an asset redirector is followed; a class redirector is the
// consolidated form of the generated-class convention.
// ============================================================================
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCoreAssetPathRedirectorTest,
	"Cortex.Core.AssetPath.Redirectors",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FCortexCoreAssetPathRedirectorTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	using namespace CortexAssetPathResolveTest;
	using EStatus = FCortexEditorUtils::EAssetPathStatus;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits).Right(8);
	UPackage* TargetPackage = CreatePackage(*FString::Printf(TEXT("/Temp/CortexAssetPathTarget_%s/Curve_Target"), *Suffix));
	UPackage* StubPackage = CreatePackage(*FString::Printf(TEXT("/Temp/CortexAssetPathStub_%s/Curve_Stub"), *Suffix));
	UPackage* ClassPackage = CreatePackage(*FString::Printf(TEXT("/Temp/CortexAssetPathClass_%s/Curve_Moved"), *Suffix));
	if (!TestNotNull(TEXT("target package"), TargetPackage)
		|| !TestNotNull(TEXT("stub package"), StubPackage)
		|| !TestNotNull(TEXT("class package"), ClassPackage))
	{
		Cleanup(nullptr, nullptr, TargetPackage, StubPackage);
		if (ClassPackage != nullptr)
		{
			ClassPackage->MarkAsGarbage();
		}
		return false;
	}

	UCurveFloat* Target = MakeCurve(TargetPackage, TEXT("Curve_Target"));
	UCurveFloat* Moved = MakeCurve(ClassPackage, TEXT("Curve_Moved"));
	UObjectRedirector* AssetStub = NewObject<UObjectRedirector>(StubPackage, TEXT("Curve_Stub"), RF_Public | RF_Standalone);
	UObjectRedirector* ClassStub = NewObject<UObjectRedirector>(ClassPackage, TEXT("Curve_Moved_C"), RF_Public | RF_Standalone);
	if (!TestNotNull(TEXT("target curve"), Target) || !TestNotNull(TEXT("moved curve"), Moved)
		|| !TestNotNull(TEXT("asset redirector"), AssetStub) || !TestNotNull(TEXT("class redirector"), ClassStub))
	{
		Cleanup(Target, Moved, TargetPackage, ClassPackage);
		StubPackage->MarkAsGarbage();
		return false;
	}
	AssetStub->DestinationObject = Target;
	ClassStub->DestinationObject = UCurveFloat::StaticClass();

	UObject* Found = nullptr;
	FString ResolvedPath;
	TestTrue(TEXT("an asset redirector is followed"),
		FCortexEditorUtils::FindAssetObject(AssetStub->GetPathName(), UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Found);
	TestTrue(TEXT("the asset redirector yields its destination"), Found == static_cast<UObject*>(Target));

	Found = nullptr;
	TestEqual(TEXT("a class redirector is treated like the generated-class form"),
		FCortexEditorUtils::ResolveAssetObjectPath(ClassStub->GetPathName()), Moved->GetPathName());
	TestTrue(TEXT("a class redirector resolves to the owning asset"),
		FCortexEditorUtils::FindAssetObject(ClassStub->GetPathName(), UCurveFloat::StaticClass(), Found, ResolvedPath) == EStatus::Found);
	TestTrue(TEXT("the class redirector resolves the moved asset"), Found == static_cast<UObject*>(Moved));

	Cleanup(Target, Moved, TargetPackage, ClassPackage);
	AssetStub->MarkAsGarbage();
	StubPackage->MarkAsGarbage();
	return true;
}

#endif // WITH_EDITOR && WITH_AUTOMATION_TESTS
