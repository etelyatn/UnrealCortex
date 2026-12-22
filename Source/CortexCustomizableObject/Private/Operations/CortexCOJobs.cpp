#include "Operations/CortexCOJobs.h"

#include "CortexTypes.h"
#include "MuCOE/CompileRequest.h"
#include "MuCO/CustomizableObject.h"
#include "MuCO/CustomizableObjectInstance.h"
#include "MuCO/CustomizableObjectSystemPrivate.h"

namespace CortexCO
{
	FString FCortexCOJob::KindToString() const
	{
		switch (Kind)
		{
		case ECortexCOJobKind::Compile:
			return TEXT("compile");
		case ECortexCOJobKind::Update:
			return TEXT("update");
		case ECortexCOJobKind::Bake:
			return TEXT("bake");
		default:
			return TEXT("unknown");
		}
	}

	FCortexCOJobRegistry::FCortexCOJobRegistry()
	{
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::CreateJob(ECortexCOJobKind Kind, const FString& Target)
	{
		TSharedPtr<FCortexCOJob> Job = MakeShared<FCortexCOJob>();
		Job->Id = FGuid::NewGuid();
		Job->IdString = Job->Id.ToString(EGuidFormats::DigitsWithHyphens);
		Job->Kind = Kind;
		Job->Target = Target;
		Job->StartTimeSeconds = FPlatformTime::Seconds();
		Job->Status = TEXT("queued");
		Job->Registry = SharedThis(this);
		return Job;
	}

	void FCortexCOJobRegistry::RegisterJob(const TSharedPtr<FCortexCOJob>& Job)
	{
		if (Job.IsValid())
		{
			Jobs.Add(Job->IdString, Job);
		}
	}

	void FCortexCOJobRegistry::MarkTerminal(const TSharedPtr<FCortexCOJob>& Job, bool bSucceeded, const FString& FailureMessage)
	{
		if (!Job.IsValid() || Job->bTerminal)
		{
			return;
		}

		Job->bTerminal = true;
		Job->Status = bSucceeded ? TEXT("succeeded") : TEXT("failed");
		Job->FailureMessage = FailureMessage;

		// Release rooted targets once the result is captured.
		Job->RootObject.Reset();
		Job->InstanceObject.Reset();
		if (Job->CloneObject.IsValid())
		{
			Job->CloneObject->MarkAsGarbage();
		}
		Job->CloneObject.Reset();
		Job->CompileRequest.Reset();
		Job->UpdateContext.Reset();

		TerminalOrder.Add(Job->IdString);
		while (TerminalOrder.Num() > 32)
		{
			const FString Oldest = TerminalOrder[0];
			TerminalOrder.RemoveAt(0);
			Jobs.Remove(Oldest);
		}
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindJob(const FString& JobId) const
	{
		const TSharedPtr<FCortexCOJob>* Found = Jobs.Find(JobId);
		return Found != nullptr ? *Found : nullptr;
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindActiveCompileForRoot(const UCustomizableObject* Root) const
	{
		if (Root == nullptr)
		{
			return nullptr;
		}
		for (const TPair<FString, TSharedPtr<FCortexCOJob>>& Entry : Jobs)
		{
			const TSharedPtr<FCortexCOJob>& Job = Entry.Value;
			if (Job.IsValid() && !Job->bTerminal && Job->Kind == ECortexCOJobKind::Compile
				&& Job->RootObject.Get() == Root)
			{
				return Job;
			}
		}
		return nullptr;
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindActiveForRoot(const UCustomizableObject* Root, bool bExcludeKind, ECortexCOJobKind ExcludeKind) const
	{
		if (Root == nullptr)
		{
			return nullptr;
		}
		for (const TPair<FString, TSharedPtr<FCortexCOJob>>& Entry : Jobs)
		{
			const TSharedPtr<FCortexCOJob>& Job = Entry.Value;
			if (Job.IsValid() && !Job->bTerminal && Job->RootObject.Get() == Root
				&& (!bExcludeKind || Job->Kind != ExcludeKind))
			{
				return Job;
			}
		}
		return nullptr;
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindActiveForRootAny(const UCustomizableObject* Root) const
	{
		return FindActiveForRoot(Root, false, ECortexCOJobKind::Compile);
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindActiveUpdateForInstance(const UCustomizableObjectInstance* Instance) const
	{
		if (Instance == nullptr)
		{
			return nullptr;
		}
		for (const TPair<FString, TSharedPtr<FCortexCOJob>>& Entry : Jobs)
		{
			const TSharedPtr<FCortexCOJob>& Job = Entry.Value;
			if (Job.IsValid() && !Job->bTerminal && Job->Kind == ECortexCOJobKind::Update
				&& Job->InstanceObject.Get() == Instance)
			{
				return Job;
			}
		}
		return nullptr;
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindActiveForInstanceAny(const UCustomizableObjectInstance* Instance) const
	{
		if (Instance == nullptr)
		{
			return nullptr;
		}
		for (const TPair<FString, TSharedPtr<FCortexCOJob>>& Entry : Jobs)
		{
			const TSharedPtr<FCortexCOJob>& Job = Entry.Value;
			if (Job.IsValid() && !Job->bTerminal && Job->InstanceObject.Get() == Instance)
			{
				return Job;
			}
		}
		return nullptr;
	}

	TSharedPtr<FCortexCOJob> FCortexCOJobRegistry::FindActiveBake() const
	{
		for (const TPair<FString, TSharedPtr<FCortexCOJob>>& Entry : Jobs)
		{
			const TSharedPtr<FCortexCOJob>& Job = Entry.Value;
			if (Job.IsValid() && !Job->bTerminal && Job->Kind == ECortexCOJobKind::Bake)
			{
				return Job;
			}
		}
		return nullptr;
	}

	void FCortexCOJobRegistry::Clear()
	{
		for (TPair<FString, TSharedPtr<FCortexCOJob>>& Entry : Jobs)
		{
			if (Entry.Value.IsValid() && Entry.Value->CloneObject.IsValid())
			{
				Entry.Value->CloneObject->MarkAsGarbage();
			}
		}
		Jobs.Reset();
		TerminalOrder.Reset();
	}

	FString TruncateText(const FString& Text, int32 MaxChars)
	{
		if (Text.Len() <= MaxChars)
		{
			return Text;
		}
		return Text.Left(FMath::Max(0, MaxChars - 3)) + TEXT("...");
	}

	static int32 CountFieldItems(const FCortexCOJob& Job, const FString& Field)
	{
		if (Field == TEXT("diagnostics"))
		{
			return Job.Diagnostics.Num();
		}
		if (Field == TEXT("saved_packages"))
		{
			return Job.SavedPackages.Num();
		}
		if (Field == TEXT("applied"))
		{
			return Job.Applied.Num();
		}
		if (Field == TEXT("ignored"))
		{
			return Job.Ignored.Num();
		}
		if (Field == TEXT("components"))
		{
			return Job.Components.Num();
		}
		return -1;
	}

	static const TArray<TSharedPtr<FJsonValue>>* FindFieldItems(const FCortexCOJob& Job, const FString& Field)
	{
		if (Field == TEXT("diagnostics"))
		{
			return &Job.Diagnostics;
		}
		if (Field == TEXT("saved_packages"))
		{
			return &Job.SavedPackages;
		}
		if (Field == TEXT("applied"))
		{
			return &Job.Applied;
		}
		if (Field == TEXT("ignored"))
		{
			return &Job.Ignored;
		}
		if (Field == TEXT("components"))
		{
			return &Job.Components;
		}
		return nullptr;
	}

	TSharedPtr<FJsonObject> BuildJobSummary(const FCortexCOJob& Job, int32 PreviewLimit, int32 PreviewChars)
	{
		TSharedPtr<FJsonObject> Out = MakeShared<FJsonObject>();
		Out->SetStringField(TEXT("job_id"), Job.IdString);
		Out->SetStringField(TEXT("kind"), Job.KindToString());
		Out->SetStringField(TEXT("status"), Job.Status);
		Out->SetStringField(TEXT("target"), Job.Target);
		Out->SetNumberField(TEXT("elapsed_seconds"), FPlatformTime::Seconds() - Job.StartTimeSeconds);

		if (Job.bTerminal)
		{
			TSharedPtr<FJsonObject> Result = Job.ResultScalars.IsValid()
				? MakeShared<FJsonObject>(*Job.ResultScalars)
				: MakeShared<FJsonObject>();
			if (!Job.FailureMessage.IsEmpty())
			{
				Result->SetStringField(TEXT("message"), Job.FailureMessage);
			}

			if (Job.Kind == ECortexCOJobKind::Compile)
			{
				TArray<TSharedPtr<FJsonValue>> Preview;
				const int32 Count = FMath::Min(Job.Diagnostics.Num(), FMath::Max(0, PreviewLimit));
				for (int32 Index = 0; Index < Count; ++Index)
				{
					const TSharedPtr<FJsonObject>* DiagObj = nullptr;
					if (Job.Diagnostics[Index].IsValid() && Job.Diagnostics[Index]->TryGetObject(DiagObj) && DiagObj != nullptr)
					{
						TSharedPtr<FJsonObject> Copy = MakeShared<FJsonObject>(**DiagObj);
						FString Message;
						if (Copy->TryGetStringField(TEXT("message"), Message))
						{
							Copy->SetStringField(TEXT("message"), TruncateText(Message, PreviewChars));
						}
						Preview.Add(MakeShared<FJsonValueObject>(Copy));
					}
					else
					{
						Preview.Add(Job.Diagnostics[Index]);
					}
				}
				Result->SetArrayField(TEXT("diagnostics"), Preview);
				Result->SetNumberField(TEXT("diagnostics_total"), Job.Diagnostics.Num());
				Result->SetBoolField(TEXT("diagnostics_preview_truncated"), Job.Diagnostics.Num() > Preview.Num());
			}
			if (Job.Options.IsValid() && Job.Kind != ECortexCOJobKind::Update)
			{
				Result->SetObjectField(
					Job.Kind == ECortexCOJobKind::Compile ? TEXT("compile_options") : TEXT("bake_options"), Job.Options);
			}
			Result->SetNumberField(TEXT("saved_packages_total"), FMath::Max(Job.SavedPackagesTotal, Job.SavedPackages.Num()));
			Result->SetNumberField(TEXT("applied_total"), Job.Applied.Num());
			Result->SetNumberField(TEXT("ignored_total"), Job.Ignored.Num());
			Result->SetNumberField(TEXT("components_total"), Job.Components.Num());
			Out->SetObjectField(TEXT("result"), Result);
		}

		TSharedPtr<FJsonObject> Fields = MakeShared<FJsonObject>();
		if (Job.Diagnostics.Num() > 0)
		{
			Fields->SetNumberField(TEXT("diagnostics"), Job.Diagnostics.Num());
		}
		if (Job.SavedPackages.Num() > 0)
		{
			Fields->SetNumberField(TEXT("saved_packages"), Job.SavedPackages.Num());
		}
		if (Job.Applied.Num() > 0)
		{
			Fields->SetNumberField(TEXT("applied"), Job.Applied.Num());
		}
		if (Job.Ignored.Num() > 0)
		{
			Fields->SetNumberField(TEXT("ignored"), Job.Ignored.Num());
		}
		if (Job.Components.Num() > 0)
		{
			Fields->SetNumberField(TEXT("components"), Job.Components.Num());
		}
		Out->SetObjectField(TEXT("fields"), Fields);
		return Out;
	}

	bool BuildJobFieldPage(
		const FCortexCOJob& Job,
		const FString& Field,
		int32 Offset,
		int32 Limit,
		TSharedPtr<FJsonObject>& OutPage,
		FString& OutErrorCode,
		FString& OutError)
	{
		const TArray<TSharedPtr<FJsonValue>>* Items = FindFieldItems(Job, Field);
		if (Items == nullptr)
		{
			OutErrorCode = CortexErrorCodes::InvalidField;
			OutError = FString::Printf(
				TEXT("Unknown job result field '%s'; expected diagnostics, saved_packages, applied, ignored or components"),
				*Field);
			return false;
		}

		const int32 Total = Items->Num();
		const int32 ClampedOffset = FMath::Clamp(Offset, 0, Total);
		const int32 ClampedLimit = FMath::Clamp(Limit, 1, 200);
		const int32 Count = FMath::Min(ClampedLimit, Total - ClampedOffset);

		TArray<TSharedPtr<FJsonValue>> PageItems;
		PageItems.Reserve(Count);
		for (int32 Index = 0; Index < Count; ++Index)
		{
			PageItems.Add((*Items)[ClampedOffset + Index]);
		}

		OutPage = MakeShared<FJsonObject>();
		OutPage->SetStringField(TEXT("job_id"), Job.IdString);
		OutPage->SetStringField(TEXT("kind"), Job.KindToString());
		OutPage->SetStringField(TEXT("status"), Job.Status);
		OutPage->SetStringField(TEXT("field"), Field);
		OutPage->SetArrayField(TEXT("items"), PageItems);
		OutPage->SetNumberField(TEXT("total"), Total);
		OutPage->SetNumberField(TEXT("offset"), ClampedOffset);
		OutPage->SetNumberField(TEXT("limit"), ClampedLimit);
		OutPage->SetNumberField(TEXT("returned_count"), Count);

		const bool bHasMore = ClampedOffset + Count < Total;
		OutPage->SetBoolField(TEXT("has_more"), bHasMore);
		if (bHasMore)
		{
			OutPage->SetNumberField(TEXT("next_offset"), ClampedOffset + Count);
		}
		else
		{
			OutPage->SetField(TEXT("next_offset"), MakeShared<FJsonValueNull>());
		}
		return true;
	}
}
