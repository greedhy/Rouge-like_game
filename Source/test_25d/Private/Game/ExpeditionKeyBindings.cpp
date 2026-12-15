// 调用链：营地选键 → 写入本机配置 → 本地控制器投影到其私有 IMC，营地移动与拾取提示读取相同键值。
#include "Game/ExpeditionLocalSettings.h"
#include "InputMappingContext.h"

FKey UExpeditionLocalSettings::GetGameplayKey(FKey DefaultKey)
{
    const FName* Saved = GetDefault<UExpeditionLocalSettings>()->GameplayKeys.Find(DefaultKey.GetFName());
    const FKey Choice = Saved ? FKey(*Saved) : DefaultKey;
    return Choice.IsValid() ? Choice : DefaultKey;
}

bool UExpeditionLocalSettings::AssignKey(const UInputMappingContext* Context, FKey Original, FKey Chosen,
                                         bool bRoomInteraction, FText& Feedback)
{
    // 移动和房间服务继续使用键盘，鼠标主副键仅允许作为原本的施法键恢复。
    const bool bOriginalMouse = !bRoomInteraction && Original.IsMouseButton() && Chosen == Original;
    if (!Context || !Chosen.IsValid() ||
        (!bOriginalMouse && Chosen.GetMenuCategory() != EKeys::NAME_KeyboardCategory) || Chosen.IsModifierKey() ||
        Chosen == EKeys::Escape || Chosen == EKeys::Tab || Chosen == EKeys::Tilde || Chosen == EKeys::T)
    {
        Feedback = NSLOCTEXT("Expedition", "InvalidRebind", "请选择一个空闲的键盘按键。Esc、Tab、T 与控制台键已保留。");
        return false;
    }
    bool bOriginalExists = bRoomInteraction;
    bool bTaken = !bRoomInteraction && Chosen == GetInteractionKey();
    for (const FEnhancedActionKeyMapping& Mapping : Context->GetMappings())
    {
        if (!bRoomInteraction && Mapping.Key == Original)
        {
            bOriginalExists = true;
        }
        else if (GetGameplayKey(Mapping.Key) == Chosen)
        {
            bTaken = true;
        }
    }
    if (bTaken || !bOriginalExists)
    {
        Feedback = NSLOCTEXT("Expedition", "BusyBinding", "该键已有用途，或该操作不在角色当前的按键表中。");
        return false;
    }
    if (bRoomInteraction)
    {
        InteractionKey = Chosen.GetFName();
    }
    else if (Original == Chosen)
    {
        GameplayKeys.Remove(Original.GetFName());
    }
    else
    {
        GameplayKeys.Add(Original.GetFName(), Chosen.GetFName());
    }
    SaveConfig();
    Feedback = FText::Format(NSLOCTEXT("Expedition", "AssignedBinding", "已保存为 {0}。"), Chosen.GetDisplayName());
    return true;
}
