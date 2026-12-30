#pragma once

#include "GameFramework/SaveGame.h"
#include "CortexEditorPlaytestSaveProbe.generated.h"

/** USaveGame is abstract; the playtest saves test needs one it can write through the game's own calls. */
UCLASS()
class UCortexEditorPlaytestSaveProbe : public USaveGame
{
	GENERATED_BODY()
};
