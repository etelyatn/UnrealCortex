#include "CortexPlaytestSaves.h"

#include "Containers/Ticker.h"
#include "CortexEditorModule.h"
#include "Dom/JsonObject.h"
#include "Editor.h"
#include "Editor/EditorEngine.h"
#include "GenericPlatform/GenericPlatformFile.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformFileManager.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/Paths.h"
#include "PlatformFeatures.h"
#include "SaveGameSystem.h"
#include "Settings/LevelEditorPlaySettings.h"

#include <atomic>

FCortexPlaytestSaves::FFolders FCortexPlaytestSaves::FFolders::Project()
{
	FFolders Folders;
	Folders.Saves = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("SaveGames"));
	Folders.Isolated = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("Cortex/PlaytestSaves"));
	Folders.SeedSets = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT(".cortex/save_sets"));
	return Folders;
}

bool FCortexPlaytestSaves::IsValidSeedName(const FString& Name)
{
	if (Name.IsEmpty())
	{
		return false;
	}
	for (const TCHAR Character : Name)
	{
		if (!FChar::IsAlnum(Character) && Character != TEXT('_') && Character != TEXT('-'))
		{
			return false;
		}
	}
	return true;
}

bool FCortexPlaytestSaves::UsesFileSaveSystem()
{
	// The base class hands out the file-based system; a platform module or a project's own one hands out another.
	IPlatformFeaturesModule& Features = IPlatformFeaturesModule::Get();
	return Features.GetSaveGameSystem() == Features.IPlatformFeaturesModule::GetSaveGameSystem();
}

bool FCortexPlaytestSaves::RunsInThisProcess(const ULevelEditorPlaySettings& Settings)
{
	// With it on, the engine starts clients and a server inside the editor. With it off, further clients or a server,
	// also a client added during play, are processes of their own.
	bool bOneProcess = true;
	Settings.GetRunUnderOneProcess(bOneProcess);
	return bOneProcess;
}

#if !UE_VERSION_OLDER_THAN(5, 8, 0)

namespace
{
/** The async save pipe is a protected static of the save system interface. */
struct FCortexSaveTaskPipe : FGenericSaveGameSystem
{
	static void Drain()
	{
		AsyncTaskPipe.WaitUntilEmpty();
	}
};

/**
 * Sends paths at or below one folder to another. While off, every call goes to the lower layer as it came. It is put
 * on top of the platform file chain once and stays there, so no thread ever meets a layer being taken out.
 */
class FCortexSaveRedirectPlatformFile final : public IPlatformFile
{
public:
	/** Full paths. Only written while off, and only when they differ: outside tests they are set once. */
	FString From;
	FString To;
	std::atomic<bool> bRedirecting{false};

	/** True when Path was at or below From, with OutPath the same place below To. */
	bool Map(const TCHAR* Path, FString& OutPath) const
	{
		if (!bRedirecting.load())
		{
			return false;
		}
		// Full, with "." and ".." collapsed, so no spelling of the folder slips past the comparison below.
		return Reroot(FPaths::ConvertRelativePathToFull(Path), From, To, OutPath);
	}

	static bool Reroot(const FString& Full, const FString& Old, const FString& New, FString& OutPath)
	{
		if (!Full.StartsWith(Old, ESearchCase::IgnoreCase) || (Full.Len() > Old.Len() && Full[Old.Len()] != TEXT('/')))
		{
			return false;
		}
		OutPath = New + Full.RightChop(Old.Len());
		return true;
	}

	/** Holds the mapped path, or the given one. */
	struct FPath
	{
		FPath(const FCortexSaveRedirectPlatformFile& Owner, const TCHAR* InPath)
			: Requested(InPath)
		{
			bMapped = Owner.Map(InPath, Mapped);
		}
		const TCHAR* operator*() const
		{
			return bMapped ? *Mapped : Requested;
		}
		const TCHAR* Requested;
		FString Mapped;
		bool bMapped = false;
	};

	/** Reports entries of a mapped folder under the folder that was asked for. */
	static FString AsRequested(const TCHAR* Found, const FPath& Directory)
	{
		FString Result;
		if (Directory.bMapped && Reroot(Found, Directory.Mapped, Directory.Requested, Result))
		{
			return Result;
		}
		return Found;
	}

	class FVisitor final : public FDirectoryVisitor
	{
	public:
		FVisitor(FDirectoryVisitor& InInner, const FPath& InDirectory)
			: FDirectoryVisitor(InInner.DirectoryVisitorFlags), Inner(InInner), Directory(InDirectory)
		{
		}
		virtual bool ShouldVisitLeafPathname(FStringView Leaf) override
		{
			return Inner.ShouldVisitLeafPathname(Leaf);
		}
		virtual bool Visit(const TCHAR* Name, bool bIsDirectory) override
		{
			return Inner.Visit(*AsRequested(Name, Directory), bIsDirectory);
		}
		FDirectoryVisitor& Inner;
		const FPath& Directory;
	};

	class FStatVisitor final : public FDirectoryStatVisitor
	{
	public:
		FStatVisitor(FDirectoryStatVisitor& InInner, const FPath& InDirectory)
			: Inner(InInner), Directory(InDirectory)
		{
		}
		virtual bool ShouldVisitLeafPathname(FStringView Leaf) override
		{
			return Inner.ShouldVisitLeafPathname(Leaf);
		}
		virtual bool Visit(const TCHAR* Name, const FFileStatData& Stat) override
		{
			return Inner.Visit(*AsRequested(Name, Directory), Stat);
		}
		FDirectoryStatVisitor& Inner;
		const FPath& Directory;
	};

	// Chain
	virtual bool ShouldBeUsed(IPlatformFile* Inner, const TCHAR* CmdLine) const override { return false; }
	virtual bool Initialize(IPlatformFile* Inner, const TCHAR* CmdLine) override { Lower = Inner; return Inner != nullptr; }
	virtual IPlatformFile* GetLowerLevel() override { return Lower; }
	virtual void SetLowerLevel(IPlatformFile* NewLower) override { Lower = NewLower; }
	virtual const TCHAR* GetName() const override { return TEXT("CortexPlaytestSaves"); }
	// The lower layers were initialized and are ticked by whoever put them there.
	virtual void SetSandboxEnabled(bool bEnabled) override { Lower->SetSandboxEnabled(bEnabled); }
	virtual bool IsSandboxEnabled() const override { return Lower->IsSandboxEnabled(); }
	virtual void InitializeAfterProjectFilePath() override { Lower->InitializeAfterProjectFilePath(); }
	virtual void MakeUniquePakFilesForTheseFiles(const TArray<TArray<FString>>& Files) override { Lower->MakeUniquePakFilesForTheseFiles(Files); }
	virtual void InitializeNewAsyncIO() override { Lower->InitializeNewAsyncIO(); }
	virtual void AddLocalDirectories(TArray<FString>& Directories) override { Lower->AddLocalDirectories(Directories); }
	virtual void BypassSecurity(bool bBypass) override { Lower->BypassSecurity(bBypass); }
	virtual void Tick() override { Lower->Tick(); }
	virtual void SetAsyncMinimumPriority(EAsyncIOPriorityAndFlags Priority) override { Lower->SetAsyncMinimumPriority(Priority); }
	virtual bool SendMessageToServer(const TCHAR* Message, IFileServerMessageHandler* Handler) override { return Lower->SendMessageToServer(Message, Handler); }
	virtual bool DoesCreatePublicFiles() override { return Lower->DoesCreatePublicFiles(); }
	virtual void SetCreatePublicFiles(bool bPublic) override { Lower->SetCreatePublicFiles(bPublic); }
	virtual int64 GetAllowedBytesToWriteThrottledStorage(const TCHAR* Path) override { return Path ? Lower->GetAllowedBytesToWriteThrottledStorage(*FPath(*this, Path)) : Lower->GetAllowedBytesToWriteThrottledStorage(Path); }

	// Files
	virtual bool FileExists(const TCHAR* Name) override { return Lower->FileExists(*FPath(*this, Name)); }
	virtual int64 FileSize(const TCHAR* Name) override { return Lower->FileSize(*FPath(*this, Name)); }
	virtual bool DeleteFile(const TCHAR* Name) override { return Lower->DeleteFile(*FPath(*this, Name)); }
	virtual bool IsReadOnly(const TCHAR* Name) override { return Lower->IsReadOnly(*FPath(*this, Name)); }
	virtual bool MoveFile(const TCHAR* Target, const TCHAR* Source) override { return Lower->MoveFile(*FPath(*this, Target), *FPath(*this, Source)); }
	virtual bool SetReadOnly(const TCHAR* Name, bool bReadOnly) override { return Lower->SetReadOnly(*FPath(*this, Name), bReadOnly); }
	virtual FDateTime GetTimeStamp(const TCHAR* Name) override { return Lower->GetTimeStamp(*FPath(*this, Name)); }
	virtual void SetTimeStamp(const TCHAR* Name, FDateTime Time) override { Lower->SetTimeStamp(*FPath(*this, Name), Time); }
	virtual FDateTime GetAccessTimeStamp(const TCHAR* Name) override { return Lower->GetAccessTimeStamp(*FPath(*this, Name)); }
	virtual FDateTime GetTimeStampLocal(const TCHAR* Name) override { return Lower->GetTimeStampLocal(*FPath(*this, Name)); }
	virtual void GetTimeStampPair(const TCHAR* A, const TCHAR* B, FDateTime& OutA, FDateTime& OutB) override { Lower->GetTimeStampPair(*FPath(*this, A), *FPath(*this, B), OutA, OutB); }
	virtual FString GetFilenameOnDisk(const TCHAR* Name) override
	{
		const FPath Path(*this, Name);
		const FString OnDisk = Lower->GetFilenameOnDisk(*Path);
		FString Result;
		return Path.bMapped && Reroot(OnDisk, To, From, Result) ? Result : OnDisk;
	}
	virtual ESymlinkResult IsSymlink(const TCHAR* Name) override { return Lower->IsSymlink(*FPath(*this, Name)); }
	virtual bool HasMarkOfTheWeb(FStringView Name, FString* OutSourceURL) override { return Lower->HasMarkOfTheWeb(FStringView(*FPath(*this, *FString(Name))), OutSourceURL); }
	virtual bool SetMarkOfTheWeb(FStringView Name, bool bNewStatus, const FString* InSourceURL) override { return Lower->SetMarkOfTheWeb(FStringView(*FPath(*this, *FString(Name))), bNewStatus, InSourceURL); }

	virtual IFileHandle* OpenRead(const TCHAR* Name, bool bAllowWrite) override { return Lower->OpenRead(*FPath(*this, Name), bAllowWrite); }
	virtual FFileOpenResult OpenRead(const TCHAR* Name, EOpenReadFlags Flags) override { return Lower->OpenRead(*FPath(*this, Name), Flags); }
	virtual IFileHandle* OpenReadNoBuffering(const TCHAR* Name, bool bAllowWrite) override { return Lower->OpenReadNoBuffering(*FPath(*this, Name), bAllowWrite); }
	virtual FFileOpenResult OpenReadNoBuffering(const TCHAR* Name, EOpenReadFlags Flags) override { return Lower->OpenReadNoBuffering(*FPath(*this, Name), Flags); }
	virtual IFileHandle* OpenWrite(const TCHAR* Name, bool bAppend, bool bAllowRead) override { return Lower->OpenWrite(*FPath(*this, Name), bAppend, bAllowRead); }
	virtual FFileOpenResult OpenWrite(const TCHAR* Name, EOpenWriteFlags Flags) override { return Lower->OpenWrite(*FPath(*this, Name), Flags); }
	virtual FFileOpenAsyncResult OpenAsyncRead(const TCHAR* Name, EOpenReadFlags Flags) override { return Lower->OpenAsyncRead(*FPath(*this, Name), Flags); }
	virtual IAsyncReadFileHandle* OpenAsyncRead(const TCHAR* Name, bool bAllowWrite) override { return Lower->OpenAsyncRead(*FPath(*this, Name), bAllowWrite); }
	virtual FOpenMappedResult OpenMappedEx(const TCHAR* Name, EOpenReadFlags Options, int64 MaximumSize) override { return Lower->OpenMappedEx(*FPath(*this, Name), Options, MaximumSize); }
	virtual FOpenMappedResult OpenMappedEx2(const TCHAR* Name, EOpenMappedFlags Options, int64 MaximumSize) override { return Lower->OpenMappedEx2(*FPath(*this, Name), Options, MaximumSize); }
	virtual FString ConvertToAbsolutePathForExternalAppForRead(const TCHAR* Name) override { return Lower->ConvertToAbsolutePathForExternalAppForRead(*FPath(*this, Name)); }
	virtual FString ConvertToAbsolutePathForExternalAppForWrite(const TCHAR* Name) override { return Lower->ConvertToAbsolutePathForExternalAppForWrite(*FPath(*this, Name)); }

	// Directories
	virtual bool DirectoryExists(const TCHAR* Name) override { return Lower->DirectoryExists(*FPath(*this, Name)); }
	virtual bool CreateDirectory(const TCHAR* Name) override { return Lower->CreateDirectory(*FPath(*this, Name)); }
	virtual bool DeleteDirectory(const TCHAR* Name) override { return Lower->DeleteDirectory(*FPath(*this, Name)); }
	virtual FFileStatData GetStatData(const TCHAR* Name) override { return Lower->GetStatData(*FPath(*this, Name)); }
	virtual bool IterateDirectory(const TCHAR* Name, FDirectoryVisitor& Visitor) override
	{
		const FPath Path(*this, Name);
		FVisitor Mapping(Visitor, Path);
		return Lower->IterateDirectory(*Path, Path.bMapped ? Mapping : Visitor);
	}
	virtual bool IterateDirectoryStat(const TCHAR* Name, FDirectoryStatVisitor& Visitor) override
	{
		const FPath Path(*this, Name);
		FStatVisitor Mapping(Visitor, Path);
		return Lower->IterateDirectoryStat(*Path, Path.bMapped ? static_cast<FDirectoryStatVisitor&>(Mapping) : Visitor);
	}

	// Helpers over whole trees. A walk may start above the redirected folder, so while redirecting they use the base
	// versions, which go through the calls above one folder at a time; while off the lower layer's own run.
	virtual bool IterateDirectory(const TCHAR* Name, FDirectoryVisitorFunc Visitor) override
	{
		return bRedirecting.load() ? IPlatformFile::IterateDirectory(Name, Visitor) : Lower->IterateDirectory(Name, Visitor);
	}
	virtual bool IterateDirectoryStat(const TCHAR* Name, FDirectoryStatVisitorFunc Visitor) override
	{
		return bRedirecting.load() ? IPlatformFile::IterateDirectoryStat(Name, Visitor) : Lower->IterateDirectoryStat(Name, Visitor);
	}
	virtual bool IterateDirectoryRecursively(const TCHAR* Name, FDirectoryVisitor& Visitor) override
	{
		return bRedirecting.load() ? IPlatformFile::IterateDirectoryRecursively(Name, Visitor) : Lower->IterateDirectoryRecursively(Name, Visitor);
	}
	virtual bool IterateDirectoryStatRecursively(const TCHAR* Name, FDirectoryStatVisitor& Visitor) override
	{
		return bRedirecting.load() ? IPlatformFile::IterateDirectoryStatRecursively(Name, Visitor) : Lower->IterateDirectoryStatRecursively(Name, Visitor);
	}
	virtual bool IterateDirectoryRecursively(const TCHAR* Name, FDirectoryVisitorFunc Visitor) override
	{
		return bRedirecting.load() ? IPlatformFile::IterateDirectoryRecursively(Name, Visitor) : Lower->IterateDirectoryRecursively(Name, Visitor);
	}
	virtual bool IterateDirectoryStatRecursively(const TCHAR* Name, FDirectoryStatVisitorFunc Visitor) override
	{
		return bRedirecting.load() ? IPlatformFile::IterateDirectoryStatRecursively(Name, Visitor) : Lower->IterateDirectoryStatRecursively(Name, Visitor);
	}
	virtual void FindFiles(TArray<FString>& Found, const TCHAR* Name, const TCHAR* Extension) override
	{
		bRedirecting.load() ? IPlatformFile::FindFiles(Found, Name, Extension) : Lower->FindFiles(Found, Name, Extension);
	}
	virtual void FindFilesRecursively(TArray<FString>& Found, const TCHAR* Name, const TCHAR* Extension) override
	{
		bRedirecting.load() ? IPlatformFile::FindFilesRecursively(Found, Name, Extension) : Lower->FindFilesRecursively(Found, Name, Extension);
	}
	virtual bool DeleteDirectoryRecursively(const TCHAR* Name) override
	{
		return bRedirecting.load() ? IPlatformFile::DeleteDirectoryRecursively(Name) : Lower->DeleteDirectoryRecursively(Name);
	}
	virtual bool CreateDirectoryTree(const TCHAR* Name) override { return Lower->CreateDirectoryTree(*FPath(*this, Name)); }
	virtual bool CopyFile(const TCHAR* Target, const TCHAR* Source, EPlatformFileRead ReadFlags, EPlatformFileWrite WriteFlags) override
	{
		return Lower->CopyFile(*FPath(*this, Target), *FPath(*this, Source), ReadFlags, WriteFlags);
	}
	virtual bool CopyDirectoryTree(const TCHAR* Target, const TCHAR* Source, bool bOverwrite) override
	{
		return bRedirecting.load() ? IPlatformFile::CopyDirectoryTree(Target, Source, bOverwrite) : Lower->CopyDirectoryTree(Target, Source, bOverwrite);
	}

	// File journal
	virtual bool FileJournalIsAvailable(const TCHAR* Path, ELogVerbosity::Type* OutLevel, FString* OutError) override { return Lower->FileJournalIsAvailable(Path, OutLevel, OutError); }
	virtual uint64 FileJournalGetMaximumSize(const TCHAR* Path, ELogVerbosity::Type* OutLevel, FString* OutError) const override { return Lower->FileJournalGetMaximumSize(Path, OutLevel, OutError); }
	virtual EFileJournalResult FileJournalGetLatestEntry(const TCHAR* Volume, FFileJournalId& OutId, FFileJournalEntryHandle& OutEntry, FString* OutError) override { return Lower->FileJournalGetLatestEntry(Volume, OutId, OutEntry, OutError); }
	virtual bool FileJournalIterateDirectory(const TCHAR* Name, FDirectoryJournalVisitorFunc Visitor, FString* OutError) override { return Lower->FileJournalIterateDirectory(*FPath(*this, Name), Visitor, OutError); }
	virtual FFileJournalData FileJournalGetFileData(const TCHAR* Name, FString* OutError) override { return Lower->FileJournalGetFileData(*FPath(*this, Name), OutError); }
	virtual EFileJournalResult FileJournalReadModified(const TCHAR* Volume, const FFileJournalId& Id, const FFileJournalEntryHandle& Start,
		TMap<FFileJournalFileHandle, FString>& Known, TSet<FString>& OutModified, FFileJournalEntryHandle& OutNext, FString* OutError) override
	{
		return Lower->FileJournalReadModified(Volume, Id, Start, Known, OutModified, OutNext, OutError);
	}
	virtual FString FileJournalGetVolumeName(FStringView Path) override { return Lower->FileJournalGetVolumeName(Path); }

private:
	IPlatformFile* Lower = nullptr;
};

struct FCortexPlaytestSavesState
{
	FCortexSaveRedirectPlatformFile PlatformFile;
	bool bInstalled = false;
	FString Seed;
	int32 SeededFiles = 0;
	FDelegateHandle ShutdownPIEHandle;
	FTSTicker::FDelegateHandle WatchHandle;
};

FCortexPlaytestSavesState& State()
{
	static FCortexPlaytestSavesState Instance;
	return Instance;
}

/** Stops redirecting, leaving the wrapper in place for the next session. */
void StopRedirecting()
{
	FCortexPlaytestSavesState& Current = State();
	if (Current.WatchHandle.IsValid())
	{
		FTSTicker::GetCoreTicker().RemoveTicker(Current.WatchHandle);
		Current.WatchHandle.Reset();
	}
	FEditorDelegates::ShutdownPIE.Remove(Current.ShutdownPIEHandle);
	Current.ShutdownPIEHandle.Reset();
	if (Current.PlatformFile.bRedirecting.load())
	{
		// A save still queued on the pipe belongs to the session that queued it.
		FCortexSaveTaskPipe::Drain();
		Current.PlatformFile.bRedirecting.store(false);
		UE_LOG(LogCortexEditor, Log, TEXT("Playtest saves: back to %s"), *Current.PlatformFile.From);
	}
}
}

bool FCortexPlaytestSaves::Begin(const FString& SeedName, bool bKeepContents, FString& OutError, const FFolders& Folders)
{
	StopRedirecting();
	FCortexPlaytestSavesState& Current = State();
	// A save an earlier session queued with the real folders must not be redirected.
	FCortexSaveTaskPipe::Drain();

	IFileManager& Files = IFileManager::Get();
	const FString SeedDir = SeedName.IsEmpty() ? FString() : Folders.SeedSets / SeedName;
	if (!SeedName.IsEmpty() && (!IsValidSeedName(SeedName) || !Files.DirectoryExists(*SeedDir)))
	{
		OutError = FString::Printf(TEXT("No save set %s in %s"), *SeedName, *Folders.SeedSets);
		return false;
	}
	if (!bKeepContents && !Files.DeleteDirectory(*Folders.Isolated, false, true) && Files.DirectoryExists(*Folders.Isolated))
	{
		OutError = FString::Printf(TEXT("Could not empty %s; a file in it may be open"), *Folders.Isolated);
		return false;
	}
	if (!Files.MakeDirectory(*Folders.Isolated, true))
	{
		OutError = FString::Printf(TEXT("Could not create %s"), *Folders.Isolated);
		return false;
	}

	Current.Seed = SeedName;
	Current.SeededFiles = 0;
	if (!SeedName.IsEmpty())
	{
		TArray<FString> SeedFiles;
		Files.FindFilesRecursive(SeedFiles, *SeedDir, TEXT("*"), true, false);
		if (!FPlatformFileManager::Get().GetPlatformFile().CopyDirectoryTree(*Folders.Isolated, *SeedDir, true))
		{
			OutError = FString::Printf(TEXT("Could not copy %s to %s"), *SeedDir, *Folders.Isolated);
			return false;
		}
		Current.SeededFiles = SeedFiles.Num();
	}

	FCortexSaveRedirectPlatformFile& PlatformFile = Current.PlatformFile;
	// Another thread may still be reading them from a call it made while the last session was redirected, so they are
	// not rewritten with what they already hold.
	if (PlatformFile.From != Folders.Saves || PlatformFile.To != Folders.Isolated)
	{
		PlatformFile.From = Folders.Saves;
		PlatformFile.To = Folders.Isolated;
	}
	if (!Current.bInstalled)
	{
		FPlatformFileManager& Manager = FPlatformFileManager::Get();
		PlatformFile.Initialize(&Manager.GetPlatformFile(), TEXT(""));
		Manager.SetPlatformFile(PlatformFile);
		Current.bInstalled = true;
	}
	PlatformFile.bRedirecting.store(true);
	UE_LOG(LogCortexEditor, Log, TEXT("Playtest saves: %s instead of %s"), *Folders.Isolated, *Folders.Saves);

	// ShutdownPIE follows the world's EndPlay and the game instance's shutdown, where games save.
	Current.ShutdownPIEHandle = FEditorDelegates::ShutdownPIE.AddLambda([](bool) { StopRedirecting(); });
	// A cancelled or failed start never reaches it.
	Current.WatchHandle = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateLambda([](float)
	{
		if (GEditor && (GEditor->IsPlaySessionInProgress() || GEditor->PlayWorld))
		{
			return true;
		}
		State().WatchHandle.Reset();
		StopRedirecting();
		return false;
	}));
	return true;
}

void FCortexPlaytestSaves::End()
{
	StopRedirecting();
}

void FCortexPlaytestSaves::Shutdown()
{
	StopRedirecting();
	FCortexPlaytestSavesState& Current = State();
	if (Current.bInstalled)
	{
		FPlatformFileManager& Manager = FPlatformFileManager::Get();
		if (Manager.FindPlatformFile(Current.PlatformFile.GetName()) == &Current.PlatformFile)
		{
			Manager.RemovePlatformFile(&Current.PlatformFile);
		}
		Current.bInstalled = false;
	}
}

bool FCortexPlaytestSaves::IsActive()
{
	return State().PlatformFile.bRedirecting.load();
}

void FCortexPlaytestSaves::WriteReply(FJsonObject& Data)
{
	const FCortexPlaytestSavesState& Current = State();
	if (!IsActive())
	{
		return;
	}
	Data.SetStringField(TEXT("save_dir"), TEXT("isolated"));
	Data.SetStringField(TEXT("save_path"), Current.PlatformFile.To);
	if (!Current.Seed.IsEmpty())
	{
		Data.SetStringField(TEXT("save_seed"), Current.Seed);
		Data.SetNumberField(TEXT("seeded_files"), Current.SeededFiles);
	}
}

#else

bool FCortexPlaytestSaves::Begin(const FString& SeedName, bool bKeepContents, FString& OutError, const FFolders& Folders)
{
	OutError = TEXT("Isolated playtest saves need Unreal Engine 5.8 or newer");
	return false;
}

void FCortexPlaytestSaves::End()
{
}

void FCortexPlaytestSaves::Shutdown()
{
}

bool FCortexPlaytestSaves::IsActive()
{
	return false;
}

void FCortexPlaytestSaves::WriteReply(FJsonObject& Data)
{
}

#endif
