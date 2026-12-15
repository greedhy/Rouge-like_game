// 远征快照 → 校验地面与待投放队列 → 新世界重建并重新开放拾取。
#pragma once

#include "CoreMinimal.h"

class ADungeonRunDirector;
struct FCheckpointGround;

struct FExpeditionCheckpointGround
{
    static bool Capture(ADungeonRunDirector& Director, FCheckpointGround& Out, FText& Error);
    static bool Validate(ADungeonRunDirector& Director, const FCheckpointGround& Saved, FText& Error);
    static bool Restore(ADungeonRunDirector& Director, const FCheckpointGround& Saved, FText& Error);
};
