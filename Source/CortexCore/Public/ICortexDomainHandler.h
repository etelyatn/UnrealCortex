
#pragma once

#include "CoreMinimal.h"
#include "CortexTypes.h"

/**
 * Info about a command supported by a domain handler.
 */
struct CORTEXCORE_API FCortexParamInfo
{
	FString Name;
	FString Type;
	bool bRequired = false;
	FString Description;
};

struct CORTEXCORE_API FCortexCommandInfo
{
	// WARNING: No user-declared constructors - aggregate init is required
	// for unannotated domains (e.g., {TEXT("name"), TEXT("desc")}).
	// Adding a constructor will break compilation in all handler files.
	FString Name;
	FString Description;
	TArray<FCortexParamInfo> Params;
	bool bRollbackSafe = false;
	/** Also enforce declared-required presence at the router; see FCortexCommandContract. */
	bool bStrictParams = false;
	/** Per-object fields of the items batch param; target and expected_fingerprint are added by the helper. */
	TArray<FCortexParamInfo> BatchItemParams;
	/** Single-target field accepted inside items as an alias of target. */
	FString BatchTargetAlias;
	/**
	 * May run while a Blueprint breakpoint holds the game thread (see FCortexTcpServer). Only for commands
	 * that report status or drive the debugger itself: the Blueprint VM is suspended mid-frame, and an
	 * in-flight batch may still be on the stack, so the handler must not touch assets, worlds, PIE or batch state.
	 */
	bool bSafeWhilePaused = false;

	FCortexCommandInfo& Param(
		const FString& ParamName,
		const FString& ParamType,
		bool bParamRequired,
		const FString& ParamDescription)
	{
		Params.Add({ ParamName, ParamType, bParamRequired, ParamDescription });
		return *this;
	}

	FCortexCommandInfo& Required(
		const FString& ParamName,
		const FString& ParamType,
		const FString& ParamDescription)
	{
		return Param(ParamName, ParamType, true, ParamDescription);
	}

	FCortexCommandInfo& Optional(
		const FString& ParamName,
		const FString& ParamType,
		const FString& ParamDescription)
	{
		return Param(ParamName, ParamType, false, ParamDescription);
	}

	FCortexCommandInfo& OptionalBatchItems(
		const FString& ParamDescription,
		const FString& TargetAlias = FString(),
		TArray<FCortexParamInfo> ItemFields = {})
	{
		BatchTargetAlias = TargetAlias;
		BatchItemParams.Reset();
		BatchItemParams.Add({
			TEXT("target"),
			TEXT("string"),
			true,
			TargetAlias.IsEmpty() || TargetAlias == TEXT("target")
				? FString(TEXT("Per-item target"))
				: FString::Printf(TEXT("Per-item target; \"%s\" is accepted as an alias"), *TargetAlias)
		});
		BatchItemParams.Append(MoveTemp(ItemFields));
		BatchItemParams.Add({
			TEXT("expected_fingerprint"),
			TEXT("object"),
			false,
			TEXT("Optional stale-write guard for this item")
		});
		return Optional(TEXT("items"), TEXT("array"), ParamDescription);
	}

	FCortexCommandInfo& OptionalExpectedFingerprint(
		const FString& ParamDescription = TEXT("Optional stale-write guard for single-target mode"))
	{
		return Optional(TEXT("expected_fingerprint"), TEXT("object"), ParamDescription);
	}

	/** Opt in commands that are safe inside graph rollback-enabled batches. */
	FCortexCommandInfo& RollbackSafe()
	{
		bRollbackSafe = true;
		return *this;
	}

	/** Serialize one declared param, including the nested item shape of a batch items param. */
	TSharedPtr<FJsonObject> BuildParamJson(const FCortexParamInfo& ParamInfo) const
	{
		TSharedPtr<FJsonObject> ParamObj = MakeShared<FJsonObject>();
		ParamObj->SetStringField(TEXT("name"), ParamInfo.Name);
		ParamObj->SetStringField(TEXT("type"), ParamInfo.Type);
		ParamObj->SetBoolField(TEXT("required"), ParamInfo.bRequired);
		ParamObj->SetStringField(TEXT("description"), ParamInfo.Description);

		if (ParamInfo.Name == TEXT("items") && BatchItemParams.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> FieldArray;
			FieldArray.Reserve(BatchItemParams.Num());
			for (const FCortexParamInfo& Field : BatchItemParams)
			{
				TSharedPtr<FJsonObject> FieldObj = MakeShared<FJsonObject>();
				FieldObj->SetStringField(TEXT("name"), Field.Name);
				FieldObj->SetStringField(TEXT("type"), Field.Type);
				FieldObj->SetBoolField(TEXT("required"), Field.bRequired);
				FieldObj->SetStringField(TEXT("description"), Field.Description);
				FieldArray.Add(MakeShared<FJsonValueObject>(FieldObj));
			}

			TSharedPtr<FJsonObject> ItemSchema = MakeShared<FJsonObject>();
			ItemSchema->SetStringField(TEXT("type"), TEXT("object"));
			ItemSchema->SetArrayField(TEXT("fields"), FieldArray);
			ParamObj->SetObjectField(TEXT("item_schema"), ItemSchema);
		}

		return ParamObj;
	}

	/**
	 * Also enforce declared-required presence at the router: every Required() param must be present.
	 * Unknown params are refused for every declared command regardless. Declared types are not enforced.
	 *
	 * Opt in only when every Required() param is genuinely required by the handler - a command that
	 * also accepts an alternative shape (e.g. batch items or an alias) would refuse a working call.
	 */
	FCortexCommandInfo& StrictParams()
	{
		bStrictParams = true;
		return *this;
	}

	/** Opt in to running while the Blueprint debugger holds the game thread; see bSafeWhilePaused. */
	FCortexCommandInfo& SafeWhilePaused()
	{
		bSafeWhilePaused = true;
		return *this;
	}
};

/**
 * Interface for domain command handlers.
 * Each domain module implements this to handle its commands.
 */
class CORTEXCORE_API ICortexDomainHandler
{
public:
	virtual ~ICortexDomainHandler() = default;

	/** Execute a command. Called on Game Thread. */
	virtual FCortexCommandResult Execute(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback = nullptr
	) = 0;

	/** List supported commands for capability discovery. */
	virtual TArray<FCortexCommandInfo> GetSupportedCommands() const = 0;

	/**
	 * Called when the router refuses Command because Params violate its declaration, before the
	 * handler would have run. A domain whose responses carry a fixed envelope may attach it to
	 * InOutRefusal's details; it must not turn the refusal into success or change its code/message.
	 */
	virtual void DecorateParamRefusal(
		const FString& Command,
		const TSharedPtr<FJsonObject>& Params,
		FCortexCommandResult& InOutRefusal) const
	{
	}
};
