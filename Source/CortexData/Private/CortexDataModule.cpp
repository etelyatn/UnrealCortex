#include "CortexDataModule.h"
#include "CortexCoreModule.h"
#include "ICortexCommandRegistry.h"
#include "CortexDataCommandHandler.h"
#include "Editor.h"
#include "Operations/CortexGameplayTagOps.h"

DEFINE_LOG_CATEGORY(LogCortexData);

void FCortexDataModule::StartupModule()
{
    UE_LOG(LogCortexData, Log, TEXT("CortexData module starting up"));

    ICortexCommandRegistry& Registry =
        FModuleManager::GetModuleChecked<FCortexCoreModule>(TEXT("CortexCore"))
        .GetCommandRegistry();

    Registry.RegisterDomain(
        TEXT("data"),
        TEXT("Cortex Data"),
        TEXT("1.0.1"),
        MakeShared<FCortexDataCommandHandler>()
    );

    TagUndoRedoHandle = FEditorDelegates::PostUndoRedo.AddStatic(&FCortexDataGameplayTagOps::HandleEditorPostUndoRedo);

    UE_LOG(LogCortexData, Log, TEXT("CortexData registered with CortexCore"));
}

void FCortexDataModule::ShutdownModule()
{
    FEditorDelegates::PostUndoRedo.Remove(TagUndoRedoHandle);
    TagUndoRedoHandle.Reset();
    UE_LOG(LogCortexData, Log, TEXT("CortexData module shutting down"));
}

IMPLEMENT_MODULE(FCortexDataModule, CortexData)
