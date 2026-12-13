#include "Operations/CortexMetaSoundAuditionOps.h"

#include "Components/AudioComponent.h"
#include "Containers/Ticker.h"
#include "CortexCommandRouter.h"
#include "CortexMetaSoundErrorCodes.h"
#include "Editor.h"
#include "Engine/Engine.h"
#include "Engine/World.h"
#include "MetasoundDocumentInterface.h"
#include "MetasoundEditorSubsystem.h"
#include "UObject/StrongObjectPtr.h"
#include "MetasoundGeneratorHandle.h"
#include "MetasoundSource.h"
#include "Operations/CortexMetaSoundAsset.h"
#include "Operations/CortexMetaSoundCompileOps.h"
#include "Operations/CortexMetaSoundTypes.h"

namespace CortexMetaSound
{
	namespace
	{
		bool bAuditionActive = false;

		struct FAuditionState
		{
			TWeakObjectPtr<UAudioComponent> Component;
			TStrongObjectPtr<UMetasoundGeneratorHandle> GeneratorHandle;
			FGuid PageId;
			FString PageName;
			double Seconds = 1.0;
			double StartSeconds = 0.0;
			bool bGeneratorObserved = false;
		};

		FString FormatName(EMetaSoundOutputAudioFormat Format)
		{
			switch (Format)
			{
			case EMetaSoundOutputAudioFormat::Mono:
				return TEXT("mono");

			case EMetaSoundOutputAudioFormat::Stereo:
				return TEXT("stereo");

			case EMetaSoundOutputAudioFormat::Quad:
				return TEXT("quad");

			case EMetaSoundOutputAudioFormat::FiveDotOne:
				return TEXT("5.1");

			case EMetaSoundOutputAudioFormat::SevenDotOne:
				return TEXT("7.1");

			case EMetaSoundOutputAudioFormat::ChannelAgnostic:
				return TEXT("channel_agnostic");

			default:
				return TEXT("unknown");
			}
		}

		bool ResolveAuditionPage(
			const FMetasoundFrontendDocument& Document,
			FPageRef& OutPage,
			FCortexCommandResult& OutError)
		{
			const TArray<FPageRef> Pages = ListPages(Document);
			if (Pages.IsEmpty())
			{
				OutError = Error(CortexMetaSoundErrorCodes::PageNotFound,
					TEXT("The MetaSound source has no graph page"));
				return false;
			}

			for (const FPageRef& Page : Pages)
			{
				if (Page.bIsDefault)
				{
					OutPage = Page;
					return true;
				}
			}

			OutPage = Pages[0];
			return true;
		}

		void ReleaseAudition(FAuditionState& State)
		{
			bAuditionActive = false;

			if (UAudioComponent* Component = State.Component.Get())
			{
				Component->Stop();
				// DestroyComponent marks the component garbage, which asserts while it is rooted.
				Component->RemoveFromRoot();
				Component->DestroyComponent();
			}

			if (State.GeneratorHandle.IsValid())
			{
				State.GeneratorHandle->RemoveFromRoot();
				State.GeneratorHandle.Reset();
			}
		}
	} // namespace

	FCortexCommandResult Audition(
		const TSharedPtr<FJsonObject>& Params,
		FDeferredResponseCallback DeferredCallback)
	{
		FString AssetPath;
		double Seconds = 1.0;
		FCortexCommandResult CommandError;
		if (!ReadStringParam(Params, TEXT("asset_path"), true, AssetPath, CommandError)
			|| !ReadNumberParam(Params, TEXT("seconds"), 1.0, 0.1, 10.0, Seconds, CommandError))
		{
			return CommandError;
		}

		if (!DeferredCallback)
		{
			return InvalidOperationError(TEXT("audition answers deferred and needs a deferred callback"));
		}

		UObject* Asset = nullptr;
		FString ResolvedPath;
		if (!LoadMetaSoundAsset(AssetPath, Asset, ResolvedPath, CommandError))
		{
			return CommandError;
		}

		UMetaSoundSource* Source = Cast<UMetaSoundSource>(Asset);
		if (Source == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' is not a MetaSound Source; a patch cannot be auditioned directly"), *ResolvedPath));
		}

		const IMetaSoundDocumentInterface* DocumentInterface = Cast<IMetaSoundDocumentInterface>(Asset);
		if (DocumentInterface == nullptr)
		{
			return InvalidOperationError(FString::Printf(
				TEXT("'%s' does not implement the MetaSound document interface"), *ResolvedPath));
		}

		FPageRef Page;
		if (!ResolveAuditionPage(DocumentInterface->GetConstDocument(), Page, CommandError))
		{
			return CommandError;
		}

		const TSharedPtr<FJsonObject> CompileReport = BuildCompileReport(Asset, Page, 100);
		bool bCompiled = false;
		if (CompileReport.IsValid())
		{
			CompileReport->TryGetBoolField(TEXT("compiled"), bCompiled);
		}
		if (!bCompiled)
		{
			return Error(
				CortexErrorCodes::CompileFailed,
				TEXT("The MetaSound page has compile errors; fix them before auditioning"),
				CompileReport);
		}

		if (bAuditionActive)
		{
			return Error(
				CortexMetaSoundErrorCodes::AuditionInProgress,
				TEXT("Another MetaSound audition is still playing; wait for it to finish"));
		}

		if (GEngine == nullptr || GEngine->GetMainAudioDeviceRaw() == nullptr)
		{
			return Error(
				CortexErrorCodes::NotAvailable,
				TEXT("No audio device is available in this editor; audition requires live audio output"));
		}

		if (GEditor == nullptr)
		{
			return Error(CortexErrorCodes::EditorNotAvailable, TEXT("The editor is not available"));
		}

		UWorld* World = GEditor->GetEditorWorldContext().World();
		if (World == nullptr)
		{
			return Error(CortexErrorCodes::EditorNotAvailable, TEXT("The editor world is not available"));
		}

		bAuditionActive = true;

		UAudioComponent* Component = NewObject<UAudioComponent>(World);
		Component->bAutoActivate = false;
		Component->bIsUISound = true;
		Component->bAllowSpatialization = false;
		Component->bAutoDestroy = false;
		Component->RegisterComponentWithWorld(World);
		Component->SetSound(Source);
		Component->AddToRoot();

		UMetaSoundEditorSubsystem::GetChecked().RegisterGraphWithFrontend(*Source);

		UMetasoundGeneratorHandle* GeneratorHandle = UMetasoundGeneratorHandle::CreateMetaSoundGeneratorHandle(Component);

		TSharedPtr<FAuditionState> State = MakeShared<FAuditionState>();
		State->Component = Component;
		State->PageId = Page.Id;
		State->PageName = Page.Name.ToString();
		State->Seconds = Seconds;
		State->StartSeconds = FPlatformTime::Seconds();
		if (GeneratorHandle != nullptr)
		{
			GeneratorHandle->AddToRoot();
			State->GeneratorHandle.Reset(GeneratorHandle);
		}

		Component->Play();

		const FString AssetObjectPath = Asset->GetPathName();
		const FString Format = FormatName(Source->OutputFormat);
		const bool bOneShot = Source->IsOneShot();
		const FString AudioComponentId = FString::Printf(TEXT("%llu"), Component->GetAudioComponentID());

		FTSTicker::GetCoreTicker().AddTicker(
			FTickerDelegate::CreateLambda(
				[State, Callback = MoveTemp(DeferredCallback), AssetObjectPath, Format, bOneShot, AudioComponentId](float) mutable -> bool
				{
					if (State->GeneratorHandle.IsValid() && State->GeneratorHandle->GetGenerator().IsValid())
					{
						State->bGeneratorObserved = true;
					}

					const double Elapsed = FPlatformTime::Seconds() - State->StartSeconds;
					if (Elapsed < State->Seconds)
					{
						return true;
					}

					ReleaseAudition(*State);

					FCortexCommandResult Result;
					TSharedPtr<FJsonObject> Data = MakeShared<FJsonObject>();
					Data->SetStringField(TEXT("asset_path"), AssetObjectPath);
					Data->SetNumberField(TEXT("seconds"), State->Seconds);
					Data->SetBoolField(TEXT("generator_created"), State->bGeneratorObserved);
					Data->SetStringField(TEXT("audio_component_id"), AudioComponentId);
					Data->SetStringField(TEXT("format"), Format);
					Data->SetBoolField(TEXT("one_shot"), bOneShot);

					if (State->bGeneratorObserved)
					{
						Data->SetBoolField(TEXT("auditioned"), true);
						Result = FCortexCommandRouter::Success(Data);
					}
					else
					{
						Data->SetBoolField(TEXT("auditioned"), false);
						Result = Error(
							CortexMetaSoundErrorCodes::AuditionFailed,
							TEXT("No MetaSound generator was created during the playback window; the graph did not reach playback"),
							Data);
					}

					Callback(MoveTemp(Result));
					return false;
				}),
			0.05f);

		FCortexCommandResult Deferred;
		Deferred.bIsDeferred = true;
		Deferred.DeferredTimeoutSeconds = Seconds + 5.0;
		return Deferred;
	}
} // namespace CortexMetaSound
