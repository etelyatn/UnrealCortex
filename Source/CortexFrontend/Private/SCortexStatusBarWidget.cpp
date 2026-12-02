#include "SCortexStatusBarWidget.h"

#include "CortexCoreModule.h"
#include "CortexFrontendModule.h"
#include "HAL/PlatformApplicationMisc.h"
#include "HAL/PlatformProcess.h"
#include "Misc/Paths.h"
#include "Interfaces/IPluginManager.h"
#include "Styling/AppStyle.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Input/SComboButton.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SSeparator.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "CortexStatusBar"

void SCortexStatusBarWidget::Construct(const FArguments& InArgs)
{
	// Read plugin version once
	TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(TEXT("UnrealCortex"));
	if (Plugin.IsValid())
	{
		PluginVersion = Plugin->GetDescriptor().VersionName;
	}
	else
	{
		PluginVersion = TEXT("unknown");
	}

	ChildSlot
	[
		SNew(SComboButton)
		.ContentPadding(FMargin(6.0f, 0.0f))
		.ComboButtonStyle(&FAppStyle::Get().GetWidgetStyle<FComboButtonStyle>("SimpleComboButton"))
		.MenuPlacement(MenuPlacement_AboveAnchor)
		.ToolTipText_Raw(this, &SCortexStatusBarWidget::GetTooltipText)
		.OnGetMenuContent_Raw(this, &SCortexStatusBarWidget::BuildDropdownContent)
		.ButtonContent()
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0.0f, 0.0f, 4.0f, 0.0f)
			[
				SNew(SImage)
				.DesiredSizeOverride(FVector2D(8.0f, 8.0f))
				.ColorAndOpacity_Raw(this, &SCortexStatusBarWidget::GetDotColor)
				.Image(FAppStyle::GetBrush("Icons.FilledCircle"))
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.TextStyle(&FAppStyle::Get().GetWidgetStyle<FTextBlockStyle>("NormalText"))
				.Text_Raw(this, &SCortexStatusBarWidget::GetLabelText)
			]
		]
	];
}

FCortexCoreModule* SCortexStatusBarWidget::GetCoreModule() const
{
	return FModuleManager::GetModulePtr<FCortexCoreModule>(TEXT("CortexCore"));
}

bool SCortexStatusBarWidget::HasMismatchedClient() const
{
	FCortexCoreModule* Core = GetCoreModule();
	if (!Core || !Core->IsServerRunning())
	{
		return false;
	}
	const FString EditorProject = FPaths::GetProjectFilePath();
	for (const FCortexClientInfo& Info : Core->GetClientInfos())
	{
		if (!Info.ProjectPath.IsEmpty() && !CortexProjectPathsMatch(Info.ProjectPath, EditorProject))
		{
			return true;
		}
	}
	return false;
}

FSlateColor SCortexStatusBarWidget::GetDotColor() const
{
	FCortexCoreModule* Core = GetCoreModule();
	if (!Core || !Core->IsServerRunning())
	{
		return FSlateColor(FLinearColor(0.5f, 0.1f, 0.1f)); // Red
	}
	if (HasMismatchedClient())
	{
		return FSlateColor(FLinearColor(0.9f, 0.45f, 0.1f)); // Orange: a client works on another instance
	}
	if (Core->GetClientCount() > 0)
	{
		return FSlateColor(FLinearColor(0.1f, 0.7f, 0.1f)); // Green
	}
	return FSlateColor(FLinearColor(0.8f, 0.7f, 0.1f)); // Yellow
}

FText SCortexStatusBarWidget::GetLabelText() const
{
	FCortexCoreModule* Core = GetCoreModule();
	if (Core && Core->IsServerRunning())
	{
		// The instance folder name tells editors of different workspace instances apart at a glance.
		const FString InstanceName = FPaths::GetCleanFilename(FPaths::GetPath(FPaths::GetProjectFilePath()));
		return FText::FromString(FString::Printf(TEXT("Cortex %s :%d"), *InstanceName, Core->GetServerPort()));
	}
	return LOCTEXT("LabelDown", "Cortex");
}

FText SCortexStatusBarWidget::GetTooltipText() const
{
	FCortexCoreModule* Core = GetCoreModule();
	if (!Core || !Core->IsServerRunning())
	{
		return LOCTEXT("TooltipDown", "Cortex MCP server is not running. Restart the editor to recover.");
	}

	const int32 Port = Core->GetServerPort();
	const int32 Clients = Core->GetClientCount();
	const FText Folder = FText::FromString(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()));

	if (Clients > 0)
	{
		return FText::Format(
			LOCTEXT("TooltipConnected", "Cortex MCP server listening on port {0} \u2014 {1} {1}|plural(one=client,other=clients) connected\nProject folder: {2}"),
			Port, Clients, Folder);
	}

	return FText::Format(
		LOCTEXT("TooltipNoClients", "Cortex MCP server listening on port {0} \u2014 no clients\nProject folder: {1}"),
		Port, Folder);
}

TSharedRef<SWidget> SCortexStatusBarWidget::BuildDropdownContent()
{
	FCortexCoreModule* Core = GetCoreModule();

	const bool bRunning = Core && Core->IsServerRunning();
	const int32 Port = bRunning ? Core->GetServerPort() : 0;
	const int32 Clients = bRunning ? Core->GetClientCount() : 0;
	const int32 Domains = Core ? Core->GetDomainCount() : 0;

	// Instances of one workspace share the project file name, so show the folder this editor runs from.
	const FString ProjectDir = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	const FString ProjectFile = FPaths::GetProjectFilePath();
	const FString InstanceName = FPaths::GetCleanFilename(FPaths::GetPath(FPaths::GetProjectFilePath()));

	auto MakeInfoRow = [](const FText& Label, const FText& Value) -> TSharedRef<SWidget>
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(8.0f, 2.0f)
			[
				SNew(SBox)
				.MinDesiredWidth(60.0f)
				[
					SNew(STextBlock)
					.Text(Label)
					.ColorAndOpacity(FSlateColor::UseSubduedForeground())
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.Padding(4.0f, 2.0f)
			[
				// Long values (client folders, the project folder) wrap instead of running off the screen.
				SNew(STextBlock)
				.Text(Value)
				.WrapTextAt(380.0f)
			];
	};

	const FText StatusValue = bRunning
		? FText::FromString(FString::Printf(TEXT("Listening on :%d"), Port))
		: LOCTEXT("Disconnected", "Disconnected");

	const FText ClientsValue = (Clients > 0)
		? FText::Format(LOCTEXT("ClientsCount", "{0} connected"), Clients)
		: LOCTEXT("NoClients", "No clients");

	const FText DomainsValue = FText::Format(LOCTEXT("DomainsCount", "{0} registered"), Domains);

	const FText VersionValue = FText::FromString(PluginVersion);

	// One row per connected client: who it is and which folder it works in. A client whose folder is not
	// this editor's project is flagged, since that is the wrong-instance case.
	TSharedRef<SVerticalBox> ClientRows = SNew(SVerticalBox);
	if (bRunning)
	{
		for (const FCortexClientInfo& Info : Core->GetClientInfos())
		{
			FString Who = Info.Client.IsEmpty() ? TEXT("unidentified (no hello)") : Info.Client;
			if (!Info.Harness.IsEmpty())
			{
				Who += TEXT(" (") + Info.Harness + TEXT(")");
			}
			if (!Info.ProjectPath.IsEmpty())
			{
				const bool bSameProject = CortexProjectPathsMatch(Info.ProjectPath, ProjectFile);
				Who += TEXT(" in ") + FPaths::GetPath(Info.ProjectPath) + (bSameProject ? TEXT("") : TEXT("  [OTHER WORKSPACE FOLDER]"));
			}
			ClientRows->AddSlot().AutoHeight()
			[
				MakeInfoRow(LOCTEXT("LabelClient", "Client"), FText::FromString(Who))
			];
		}
	}

	return SNew(SVerticalBox)
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
		[
			MakeInfoRow(LOCTEXT("LabelStatus", "Status"), StatusValue)
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInfoRow(LOCTEXT("LabelClients", "Clients"), ClientsValue)
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			ClientRows
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInfoRow(LOCTEXT("LabelInstance", "Instance"), FText::FromString(InstanceName))
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInfoRow(LOCTEXT("LabelFolder", "Folder"), FText::FromString(ProjectDir))
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInfoRow(LOCTEXT("LabelDomains", "Domains"), DomainsValue)
		]
		+ SVerticalBox::Slot().AutoHeight()
		[
			MakeInfoRow(LOCTEXT("LabelVersion", "Version"), VersionValue)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(0.0f, 4.0f)
		[
			SNew(SSeparator)
		]
		+ SVerticalBox::Slot().AutoHeight().Padding(8.0f, 2.0f, 8.0f, 4.0f)
		[
			SNew(SButton)
			.Text(LOCTEXT("CopyConnectionInfo", "Copy Connection Info"))
			.IsEnabled(bRunning)
			.OnClicked_Lambda([this]()
			{
				CopyConnectionInfo();
				return FReply::Handled();
			})
		];
}

void SCortexStatusBarWidget::CopyConnectionInfo() const
{
	FCortexCoreModule* Core = GetCoreModule();
	if (!Core || !Core->IsServerRunning())
	{
		return;
	}

	// Server binds to FIPv4Address::InternalLoopback (127.0.0.1) — safe to hardcode here.
	// Forward slashes only: a backslash in the hand-built JSON would be an invalid escape.
	FString ProjectPath = FPaths::ConvertRelativePathToFull(FPaths::GetProjectFilePath());
	FPaths::NormalizeFilename(ProjectPath);
	const FString Json = FString::Printf(
		TEXT("{\"host\": \"127.0.0.1\", \"port\": %d, \"pid\": %d, \"project_path\": \"%s\"}"),
		Core->GetServerPort(),
		static_cast<int32>(FPlatformProcess::GetCurrentProcessId()),
		*ProjectPath);

	FPlatformApplicationMisc::ClipboardCopy(*Json);
}

#undef LOCTEXT_NAMESPACE
