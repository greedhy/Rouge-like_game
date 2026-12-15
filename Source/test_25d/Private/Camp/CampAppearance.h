// 调用链：营地或大厅的本机控制器完成占有 → ApplyLocal → 读取所选角色装备记录 → 刷新受控角色外观。
#pragma once

class APlayerController;

namespace CampAppearance
{
    /** 在本机 Pawn 的 BeginPlay 和 PlayerState 绑定完成后调用一次。无可用存档武器时保留角色默认装束。 */
    void ApplyLocal(APlayerController& Controller);
} // namespace CampAppearance
