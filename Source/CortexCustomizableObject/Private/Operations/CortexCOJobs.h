#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "MuCO/DescriptorHash.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/WeakObjectPtr.h"

class UCustomizableObject;
class UCustomizableObjectInstance;
struct FBakingConfiguration;
struct FCompilationRequest;
class FUpdateContextPrivate;

namespace CortexCO
{
	enum class ECortexCOJobKind : uint8
	{
		Compile,
		Update,
		Bake,
	};

	class FCortexCOJobRegistry;

	struct FCortexCOJob : TSharedFromThis<FCortexCOJob>
	{
		TWeakPtr<FCortexCOJobRegistry> Registry;
		FGuid Id;
		FString IdString;
		ECortexCOJobKind Kind = ECortexCOJobKind::Compile;
		FString Status = TEXT("queued");
		FString Target;
		FString RootObjectPath;
		FString InstancePath;
		double StartTimeSeconds = 0.0;
		bool bTerminal = false;
		FString FailureMessage;

		// Rooted targets while active.
		TStrongObjectPtr<UCustomizableObject> RootObject;
		TStrongObjectPtr<UCustomizableObjectInstance> InstanceObject;
		TStrongObjectPtr<UCustomizableObjectInstance> CloneObject;
		TSharedPtr<FCompilationRequest> CompileRequest;
		TSharedPtr<FUpdateContextPrivate> UpdateContext;

		// Compile phase.
		bool bCompileRequestFailed = false;
		bool bCompileSkipped = false;
		bool bCompileCompiled = false;
		bool bCompileErrors = false;
		bool bCompileWarnings = false;

		// Update phase.
		bool bHasUpdateResult = false;
		FDescriptorHash PreCommittedHash;
		FDescriptorHash ExpectedCapturedHash;
		bool bPreHasCommittedHash = false;

		// Bake phase.
		bool bBakeSucceeded = false;
		FString BakeOutputPath;
		FString BakeBaseName;
		bool bBakeExportAll = false;
		/** The configuration handed to the engine bake, set at job creation. */
		TSharedPtr<FBakingConfiguration> BakeConfig;
		int32 SavedPackagesTotal = 0;
		int32 BakeCompileErrorCount = 0;
		int32 BakeCompileWarningCount = 0;

		/** Applied compile options (compile jobs) or bake output options (bake jobs), reported in the job result. */
		TSharedPtr<FJsonObject> Options;

		// Scalar result fields and paged arrays.
		TSharedPtr<FJsonObject> ResultScalars;
		TArray<TSharedPtr<FJsonValue>> Diagnostics;
		TArray<TSharedPtr<FJsonValue>> SavedPackages;
		TArray<TSharedPtr<FJsonValue>> Applied;
		TArray<TSharedPtr<FJsonValue>> Ignored;
		TArray<TSharedPtr<FJsonValue>> Components;

		FString KindToString() const;
	};

	class FCortexCOJobRegistry : public TSharedFromThis<FCortexCOJobRegistry>
	{
	public:
		FCortexCOJobRegistry();

		TSharedPtr<FCortexCOJob> CreateJob(ECortexCOJobKind Kind, const FString& Target);
		void RegisterJob(const TSharedPtr<FCortexCOJob>& Job);
		void MarkTerminal(const TSharedPtr<FCortexCOJob>& Job, bool bSucceeded, const FString& FailureMessage = FString());
		TSharedPtr<FCortexCOJob> FindJob(const FString& JobId) const;

		TSharedPtr<FCortexCOJob> FindActiveCompileForRoot(const UCustomizableObject* Root) const;
		TSharedPtr<FCortexCOJob> FindActiveForRoot(const UCustomizableObject* Root, bool bExcludeKind, ECortexCOJobKind ExcludeKind) const;
		TSharedPtr<FCortexCOJob> FindActiveForRootAny(const UCustomizableObject* Root) const;
		TSharedPtr<FCortexCOJob> FindActiveUpdateForInstance(const UCustomizableObjectInstance* Instance) const;
		TSharedPtr<FCortexCOJob> FindActiveForInstanceAny(const UCustomizableObjectInstance* Instance) const;
		TSharedPtr<FCortexCOJob> FindActiveBake() const;

		void Clear();

	private:
		TMap<FString, TSharedPtr<FCortexCOJob>> Jobs;
		TArray<FString> TerminalOrder;
	};

	FString TruncateText(const FString& Text, int32 MaxChars);
	TSharedPtr<FJsonObject> BuildJobSummary(const FCortexCOJob& Job, int32 PreviewLimit = 20, int32 PreviewChars = 400);
	bool BuildJobFieldPage(
		const FCortexCOJob& Job,
		const FString& Field,
		int32 Offset,
		int32 Limit,
		TSharedPtr<FJsonObject>& OutPage,
		FString& OutErrorCode,
		FString& OutError);
}
