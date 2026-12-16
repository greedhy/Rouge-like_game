# UE5 联机 Roguelike 动作 RPG

一款支持单人和双人局域网合作的俯视角 RPG。玩家从营地出发，探索随机地牢，用装备和刻印改造技能，在清场后决定继续深入还是携带战利品撤离。

**技术栈**　Unreal Engine 5.8 · C++ · Blueprint · GAS · Lua / UnLua · Mass Entity · OnlineSubsystemNull · Niagara · UMG · Unreal Insights

## 核心工作

- **[技能组装](docs/ga-framework-reference.md)**　将投射、选敌、伤害和控制拆成可复用节点，支持运行时替换节点、追加分支。每次施法冻结配方，后续改装不会改变在途火球。
- **[Lua 局内刻印](Content/Script/Gameplay/DungeonAugments.lua)**　Lua 管理三选一、抽取权重和触发条件，C++ 在服务端校验并结算。刻印可为火球每次施法的首次有效命中追加火伤。
- **[联机远征](Source/test_25d/Private/Online/RoomSubsystem.cpp)**　通过 Session 和监听服务器实现密码组队、全队换图与地牢布局同步，支持安全点续局和个人结算去重。
- **[Mass 混合战斗](Source/test_25d/Private/PureMass/PureMassCrowd.cpp)**　普通近战怪可由 Mass 批量模拟，通过 Fast Array 同步状态。玩家、精英和 Boss 保留 Actor/GAS，技能可命中两类目标。
- **[对象池与性能分析](docs/2026-11-03-damage-number-pooling.md)**　用生命代次隔离怪物复用前的旧回调。单人 PIE 每秒 500 次飘字请求的对照实验中，组件创建次数从 12,000 降至 415。

[功能清单](docs/project-feature-catalog.md) · [技能制作与调用示例](docs/ga-composition-authoring-runtime-walkthrough.md) · [多目标性能测试](docs/2026-11-03-damage-number-distribution.md)

项目基于 Stephen Ulibarri 的 [Aura 课程工程](https://github.com/DruidMech/GameplayAbilitySystem_Aura) 扩展，其他参考见[学习笔记](docs/aura-learning-notes.md)。仓库未包含全部地图、蓝图和美术资产，完整试玩需要配套资源。
