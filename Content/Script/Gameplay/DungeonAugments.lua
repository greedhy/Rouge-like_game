-- 地下城导演提供清场和击杀事实。这里定义刻印的候选、领取里程碑及触发条件。
local M = {}

local cards = {
    {
        id = "silver_vein",
        title = "银脉契约",
        description = "此后每次清理战斗或精英房间，额外获得 {amount} 金币。",
        trigger = "room_clear",
        action = "coins",
        every = 1,
        amount = 8,
    },
    {
        id = "campfire_ward",
        title = "守炉火种",
        description = "此后每次清理战斗或精英房间，恢复 {amount}% 最大生命。成功恢复时出现暖色回声。",
        trigger = "room_clear",
        action = "heal_percent",
        presentation = "warm_echo",
        every = 1,
        amount = 18,
    },
    {
        id = "ember_siphon",
        title = "余烬导流",
        description = "领取后每亲手击杀 {every} 只普通怪，恢复 {amount}% 最大法力。",
        trigger = "normal_kill",
        action = "mana_percent",
        every = 5,
        amount = 12,
    },
    {
        id = "elite_echo",
        title = "猎印回响",
        description = "领取后每亲手击杀 {every} 只精英怪，恢复 {amount}% 最大生命。",
        trigger = "elite_kill",
        action = "heal_percent",
        every = 1,
        amount = 25,
    },
    {
        id = "fire_afterglow",
        title = "导火余光",
        description = "火球术每次施放首次造成伤害时，若目标仍存活，额外造成该次施法基础伤害的 {amount}% 火伤。",
        trigger = "on_choose",
        action = "fire_afterglow",
        rarity = "rare",
        requiresFireBolt = true,
        every = 1,
        amount = 25,
    },
    {
        id = "directed_commission",
        title = "定向委托",
        description = "清场额外获得 {amount} 金币。在 {room_goal} 个不同的战斗或精英房间各亲手击杀一只精英后，从当房起提高到 {completed_amount} 金币。",
        trigger = "room_clear",
        action = "commission_coins",
        rarity = "rare",
        every = 1,
        amount = 4,
        room_goal = 2,
        completed_amount = 12,
    },
}

local milestones = {1, 3}
local offerSize = 3
local rerollCost = 5
local rarityWeights = {common = 3, rare = 1}

-- 每次生成使用自己的随机状态，其他系统的抽取顺序不会影响这份候选。
local randomModulus = 2147483647
local randomMultiplier = 48271

local function cardWeight(card)
    return rarityWeights[card.rarity or "common"]
end

function M.EarnedChoices(cleared)
    local earned = 0
    for _, milestone in ipairs(milestones) do
        if cleared >= milestone then
            earned = earned + 1
        end
    end
    return earned
end

function M.RerollCost()
    return rerollCost
end

-- 重抽第一张限定在旧候选之外，其余位置使用完整的剩余池。
local function drawIndex(available, state, excluded)
    local totalWeight = 0
    for _, card in ipairs(available) do
        if not excluded or not excluded[card.id] then
            totalWeight = totalWeight + cardWeight(card)
        end
    end
    if totalWeight == 0 then
        return nil
    end

    local ticket = state % totalWeight + 1
    for index, card in ipairs(available) do
        if not excluded or not excluded[card.id] then
            ticket = ticket - cardWeight(card)
            if ticket <= 0 then
                return index
            end
        end
    end
end

function M.BuildOffer(seed, ownedIds, supportsFireAfterglow, previousIds)
    local state = math.tointeger(seed)
    if not state then
        return {}
    end
    state = state % (randomModulus - 1) + 1

    local owned = {}
    for _, id in ipairs(ownedIds) do
        owned[id] = true
    end
    local available = {}
    for _, card in ipairs(cards) do
        if not owned[card.id] and (not card.requiresFireBolt or supportsFireAfterglow == true) then
            available[#available + 1] = card
        end
    end
    if #available < offerSize then
        return {}
    end

    local previous
    if previousIds then
        previous = {}
        for _, id in ipairs(previousIds) do
            previous[id] = true
        end
    end

    local offer = {}
    for slot = 1, offerSize do
        state = state * randomMultiplier % randomModulus
        local index = drawIndex(available, state, slot == 1 and previous or nil)
        if not index then
            return {}
        end
        local card = table.remove(available, index)
        -- 候选是卡池配置的快照，调用方可持有这份副本。
        local snapshot = {}
        for field, value in pairs(card) do
            snapshot[field] = value
        end
        snapshot.description = card.description:gsub("{([%a_]+)}", card)
        snapshot.rarity = card.rarity or "common"
        offer[slot] = snapshot
    end
    return offer
end

function M.AdvanceCommission(event, creditedRoom, progress, goal)
    if event == "elite_kill" and not creditedRoom and progress < goal then
        return progress + 1
    end
    return progress
end

function M.Resolve(trigger, action, every, amount, event, progress, commissionProgress, roomGoal, completedAmount)
    if action ~= "coins" and action ~= "heal_percent" and action ~= "mana_percent" and action ~= "commission_coins" then
        return 0
    end
    -- C++ 传入领取后的同类击杀数。一次独立的清场事件以进度 1 调用。
    if trigger == event and every > 0 and progress > 0 and progress % every == 0 and amount > 0 then
        if action == "commission_coins" and commissionProgress >= roomGoal then
            return completedAmount
        end
        return amount
    end
    return 0
end

return M
