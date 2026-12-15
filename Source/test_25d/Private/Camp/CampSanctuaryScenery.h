// 调用链：营地关卡场景宿主 → Build → 独立碰撞体、圆厅、星盘、岗位陈设与本地照明。
#pragma once

class AActor;

namespace CampSanctuaryScenery
{
    /** 对原点处带根组件的宿主构建一次实景，地面为 Z=0。全部组件由宿主持有，随关卡离开释放。 */
    void Build(AActor& Host);
} // namespace CampSanctuaryScenery
