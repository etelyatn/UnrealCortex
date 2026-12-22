#include "Misc/AutomationTest.h"

#include "Dom/JsonObject.h"
#include "Operations/CortexCOParameterJson.h"

namespace
{
	TSharedRef<FJsonValueArray> CortexCOVec(double X, double Y, double Z)
	{
		return MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{
			MakeShared<FJsonValueNumber>(X), MakeShared<FJsonValueNumber>(Y), MakeShared<FJsonValueNumber>(Z) });
	}

	TSharedRef<FJsonObject> CortexCOProjectorObject()
	{
		TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
		Obj->SetField(TEXT("position"), CortexCOVec(1, 2, 3));
		Obj->SetField(TEXT("direction"), CortexCOVec(0, 0, 1));
		Obj->SetField(TEXT("up"), CortexCOVec(0, 1, 0));
		Obj->SetField(TEXT("scale"), CortexCOVec(5, 6, 7));
		Obj->SetNumberField(TEXT("angle"), 0.5);
		return Obj;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOTransformJsonTest,
	"Cortex.CustomizableObject.Parameters.TransformJson",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOTransformJsonTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	TSharedRef<FJsonObject> Obj = MakeShared<FJsonObject>();
	Obj->SetField(TEXT("location"), CortexCOVec(10, 20, 30));
	Obj->SetField(TEXT("rotation"), CortexCOVec(0, 90, 0));
	Obj->SetField(TEXT("scale"), CortexCOVec(1, 2, 3));

	FTransform Transform;
	if (TestTrue(TEXT("a complete transform parses"), CortexCO::TryParseTransformJson(MakeShared<FJsonValueObject>(Obj), Transform)))
	{
		TestTrue(TEXT("location"), Transform.GetLocation().Equals(FVector(10, 20, 30), 1e-6));
		TestTrue(TEXT("scale"), Transform.GetScale3D().Equals(FVector(1, 2, 3), 1e-6));
		TestTrue(TEXT("rotation is pitch,yaw,roll"), Transform.Rotator().Equals(FRotator(0, 90, 0), 1e-3));
	}

	for (const TCHAR* Missing : { TEXT("location"), TEXT("rotation"), TEXT("scale") })
	{
		TSharedRef<FJsonObject> Partial = MakeShared<FJsonObject>(*Obj);
		Partial->RemoveField(Missing);
		TestFalse(*FString::Printf(TEXT("transform without %s is refused"), Missing),
			CortexCO::TryParseTransformJson(MakeShared<FJsonValueObject>(Partial), Transform));
	}
	TSharedRef<FJsonObject> Short = MakeShared<FJsonObject>(*Obj);
	Short->SetField(TEXT("location"), MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{ MakeShared<FJsonValueNumber>(1) }));
	TestFalse(TEXT("a one-component vector is refused"), CortexCO::TryParseTransformJson(MakeShared<FJsonValueObject>(Short), Transform));
	TSharedRef<FJsonObject> Text = MakeShared<FJsonObject>(*Obj);
	Text->SetField(TEXT("scale"), MakeShared<FJsonValueArray>(TArray<TSharedPtr<FJsonValue>>{
		MakeShared<FJsonValueString>(TEXT("1")), MakeShared<FJsonValueNumber>(1), MakeShared<FJsonValueNumber>(1) }));
	TestFalse(TEXT("a numeric string component is refused"), CortexCO::TryParseTransformJson(MakeShared<FJsonValueObject>(Text), Transform));
	TSharedRef<FJsonObject> Misspelt = MakeShared<FJsonObject>(*Obj);
	Misspelt->SetField(TEXT("locaton"), CortexCOVec(1, 1, 1));
	TestFalse(TEXT("an unknown transform key is refused rather than ignored"),
		CortexCO::TryParseTransformJson(MakeShared<FJsonValueObject>(Misspelt), Transform));
	TestFalse(TEXT("a non-object is refused"), CortexCO::TryParseTransformJson(MakeShared<FJsonValueString>(TEXT("x")), Transform));
	TestFalse(TEXT("null is refused"), CortexCO::TryParseTransformJson(nullptr, Transform));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FCortexCOProjectorJsonTest,
	"Cortex.CustomizableObject.Parameters.ProjectorJson",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter
)

bool FCortexCOProjectorJsonTest::RunTest(const FString& Parameters)
{
	(void)Parameters;
	FCustomizableObjectProjector Projector;
	bool bMismatch = true;

	// Without a type the stored type is kept.
	if (TestTrue(TEXT("a projector without type parses"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(CortexCOProjectorObject()),
			ECustomizableObjectProjectorType::Cylindrical, Projector, bMismatch)))
	{
		TestFalse(TEXT("no type means no mismatch"), bMismatch);
		TestTrue(TEXT("the stored projection type is kept"), Projector.ProjectionType == ECustomizableObjectProjectorType::Cylindrical);
		TestTrue(TEXT("position"), Projector.Position.Equals(FVector3f(1, 2, 3), 1e-6f));
		TestTrue(TEXT("scale"), Projector.Scale.Equals(FVector3f(5, 6, 7), 1e-6f));
		TestTrue(TEXT("angle"), FMath::IsNearlyEqual(Projector.Angle, 0.5f, 1e-6f));
	}

	// The same type is accepted; a different known type parses but is reported as a mismatch for the caller to refuse.
	TSharedRef<FJsonObject> Typed = CortexCOProjectorObject();
	Typed->SetStringField(TEXT("type"), TEXT("Cylindrical"));
	TestTrue(TEXT("the stored type parses"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(Typed), ECustomizableObjectProjectorType::Cylindrical, Projector, bMismatch));
	TestFalse(TEXT("the stored type is not a mismatch"), bMismatch);
	TestTrue(TEXT("a different known type parses"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(Typed), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	TestTrue(TEXT("a different type is reported as a mismatch"), bMismatch);

	// Malformed projectors are refused.
	TSharedRef<FJsonObject> UnknownType = CortexCOProjectorObject();
	UnknownType->SetStringField(TEXT("type"), TEXT("Spherical"));
	TestFalse(TEXT("an unknown type name is refused"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(UnknownType), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	for (const TCHAR* Missing : { TEXT("position"), TEXT("direction"), TEXT("up"), TEXT("scale"), TEXT("angle") })
	{
		TSharedRef<FJsonObject> Partial = MakeShared<FJsonObject>(*CortexCOProjectorObject());
		Partial->RemoveField(Missing);
		TestFalse(*FString::Printf(TEXT("projector without %s is refused"), Missing),
			CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(Partial), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	}
	TSharedRef<FJsonObject> Misspelt = CortexCOProjectorObject();
	Misspelt->SetNumberField(TEXT("angel"), 1.0);
	TestFalse(TEXT("an unknown projector key is refused rather than ignored"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(Misspelt), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	// 1e39 is finite as a double but overflows the projector's single precision.
	TSharedRef<FJsonObject> Overflow = CortexCOProjectorObject();
	Overflow->SetField(TEXT("scale"), CortexCOVec(1e39, 1, 1));
	TestFalse(TEXT("a value that overflows single precision is refused"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(Overflow), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	TSharedRef<FJsonObject> AngleOverflow = CortexCOProjectorObject();
	AngleOverflow->SetNumberField(TEXT("angle"), 1e39);
	TestFalse(TEXT("an angle that overflows single precision is refused"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(AngleOverflow), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	TSharedRef<FJsonObject> BadAngle = CortexCOProjectorObject();
	BadAngle->SetStringField(TEXT("angle"), TEXT("wide"));
	TestFalse(TEXT("a non-numeric angle is refused"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueObject>(BadAngle), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	TestFalse(TEXT("a non-object is refused"),
		CortexCO::TryParseProjectorJson(MakeShared<FJsonValueNumber>(1), ECustomizableObjectProjectorType::Planar, Projector, bMismatch));
	return true;
}
