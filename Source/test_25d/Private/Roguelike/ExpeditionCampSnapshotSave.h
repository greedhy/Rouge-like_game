// 营地快照服务 → 固定顺序的文件清单和原始文件 → FJsonSaveCodec → 单次原子发布。
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/SaveGame.h"
#include "ExpeditionCampSnapshotSave.generated.h"

/** 每个逻辑来源有且只有一行。无居民档等正常缺省也要记录，不能用外部路径解析来源。 */
USTRUCT()
struct FCampSnapshotFile
{
    GENERATED_BODY()

    UPROPERTY()
    FString Role;
    UPROPERTY()
    bool bPresent = false;
    UPROPERTY()
    int32 Size = 0;
    UPROPERTY()
    FString Digest;
    /** 原始 JSON 或历史 GVAS 文件。保留精确字节，不通过重编角色来重建收据。 */
    UPROPERTY()
    TArray<uint8> Bytes;
};

/** 只有营地快照服务消费此类型，正常选档、重连和结算仍读取各自的正式主档。 */
UCLASS()
class UExpeditionCampSnapshotSave : public USaveGame
{
    GENERATED_BODY()
public:
    UPROPERTY()
    int32 FormatVersion = 1;
    UPROPERTY()
    FGuid Character;
    UPROPERTY()
    int64 InventoryGeneration = 0;
    UPROPERTY()
    TArray<FGuid> Receipts;
    UPROPERTY()
    TArray<FCampSnapshotFile> Files;
};
