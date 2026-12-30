#pragma once

#include "CoreMinimal.h"

class FJsonObject;
class ULevelEditorPlaySettings;

/**
 * The separate save folder of an isolated play session. While one is begun, every file path at or below
 * <Saved>/SaveGames leads to <Saved>/Cortex/PlaytestSaves instead, through a platform file wrapper, so the real saves
 * are neither read nor written and a crash leaves nothing to restore. Process-wide: there is one platform file chain.
 */
class FCortexPlaytestSaves
{
public:
	/** The three folders of a redirect, as full paths. Tests pass their own, so they never touch the project's saves. */
	struct FFolders
	{
		/** The folder the default save system uses; redirected away from. */
		FString Saves;
		/** The folder an isolated session uses instead. It is emptied when a session begins. */
		FString Isolated;
		/** Holds one folder per named seed set. */
		FString SeedSets;

		/** <Saved>/SaveGames, <Saved>/Cortex/PlaytestSaves and <Project>/.cortex/save_sets. */
		static FFolders Project();
	};

	/** A seed set name is one path segment of letters, digits, '_' and '-'. */
	static bool IsValidSeedName(const FString& Name);

	/** Whether the project saves through the engine's file-based save system, the only one a redirect covers. */
	static bool UsesFileSaveSystem();
	/** Whether a session with these settings stays in this process, where the redirect lives. */
	static bool RunsInThisProcess(const ULevelEditorPlaySettings& Settings);

	/**
	 * Empties the isolated folder (unless bKeepContents), copies the seed set into it and redirects. It ends itself
	 * when the play session is gone, so call it just before the play request.
	 */
	static bool Begin(const FString& SeedName, bool bKeepContents, FString& OutError, const FFolders& Folders = FFolders::Project());
	/** Finishes pending async saves and stops redirecting. Safe to call when nothing was begun. */
	static void End();
	/** For module shutdown: ends and takes the wrapper, installed by the first Begin, out of the chain. */
	static void Shutdown();
	static bool IsActive();
	/** Adds save_dir, save_path and, for a seeded begin, save_seed and seeded_files. Adds nothing when not begun. */
	static void WriteReply(FJsonObject& Data);
};
