// 营地服务面板 → 本机角色的永久设计图/追踪目标 → 制作事务更新同一角色的背包。
#pragma once
#include "CoreMinimal.h"
#include "Game/PlayerProfession.h"

class UMyGameInstance;
class UExpeditionCampSave;
struct FBackpackItemDefEntry;

/** 导师、营地手册和地下城休整点共用同一份职业玩法说明。 */
struct FCampBuildGuide
{
    FName Id;
    EPlayerProfession Profession;
    const TCHAR* Name;
    const TCHAR* Usage;
};

struct FCampForgeItem
{
    FGuid Instance;
    FPrimaryAssetId Definition;
    FString Name;
};

/** 只用于显示和绑定一次玩家选择。提交后按角色、库存修订及两个物品身份重新校验。 */
struct FCampForgeView
{
    int64 Generation = 0;
    TArray<FCampForgeItem> Materials;
    TArray<FPrimaryAssetId> Patterns;
    TArray<FString> PatternNames;
};

namespace CampWorkshop
{
    /** 工房和居民商品共用同一套普通随机装备准入规则。 */
    TEST_25D_API bool IsForgeDefinition(const FBackpackItemDefEntry* Def);
    TEST_25D_API bool ReadForge(const UMyGameInstance& Game, FCampForgeView& Out, FText& Error);
    /** 永久记录样品的基础定义，样品继续归角色所有。 */
    TEST_25D_API bool LearnPattern(const UMyGameInstance& Game, FGuid Sample, int64 Generation, FText& Error);
    /** 销毁两个选定普通材料，同时生成固定种类、独立词条及新 GUID 的成品。 */
    TEST_25D_API bool Craft(const UMyGameInstance& Game, FPrimaryAssetId Pattern, FGuid First, FGuid Second,
                            int64 Generation, FText& Error);
    /** 独立于实际局内安装，永久保存该角色追踪下一局改装的选择。 */
    TEST_25D_API bool TrackChain(const UMyGameInstance& Game, bool bTrack, FText& Error);
    /** 目录仅含已经接入服务端休整点、实际可购买的构筑。 */
    TEST_25D_API TConstArrayView<FCampBuildGuide> BuildGuides();
    TEST_25D_API const FCampBuildGuide* FindBuild(EPlayerProfession Profession, FName Id);
    /** 从角色自己的营地档读取有效追踪，隐藏旧版其他职业留下的逐跳标记。 */
    TEST_25D_API FName ReadTrackedBuild(const UExpeditionCampSave* Record, EPlayerProfession Profession);
    /** 替换或取消当前追踪；提交时核对本机选档职业、导师资格和原选择。 */
    TEST_25D_API bool TrackBuild(const UMyGameInstance& Game, FName Previous, FName Desired, FText& Error);
}
