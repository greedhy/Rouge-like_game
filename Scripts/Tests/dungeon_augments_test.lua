local Augments = require("Gameplay.DungeonAugments")

local function expect(actual, expected, label)
    assert(actual == expected, ("%s: expected %s, got %s"):format(label, tostring(expected), tostring(actual)))
end

for cleared, expected in ipairs({0, 1, 1, 2, 2, 2}) do
    expect(Augments.EarnedChoices(cleared - 1), expected, "cleared rooms " .. (cleared - 1))
end

local function offerSignature(seed, ownedIds)
    local cards = Augments.BuildOffer(seed, ownedIds)
    local ids = {}
    for index, card in ipairs(cards) do
        ids[index] = card.id
    end
    return table.concat(ids, ","), cards
end

local expectedCards = {
    silver_vein = {"银脉契约", "room_clear", "coins", 1, 8},
    campfire_ward = {"守炉火种", "room_clear", "heal_percent", 1, 18},
    ember_siphon = {"余烬导流", "normal_kill", "mana_percent", 5, 12},
    elite_echo = {"猎印回响", "elite_kill", "heal_percent", 1, 25},
    directed_commission = {"定向委托", "room_clear", "commission_coins", 1, 4},
}

local signature, cards = offerSignature(9143, {})
expect(#cards, 3, "first offer size")
expect(offerSignature(9143, {}), signature, "same seed reproduces offer")
local seen = {}
for _, card in ipairs(cards) do
    assert(not seen[card.id], "duplicate card in one offer: " .. card.id)
    seen[card.id] = true
end

local owned = {cards[1].id}
local _, nextCards = offerSignature(9143, owned)
expect(#nextCards, 3, "second offer size")
for _, card in ipairs(nextCards) do
    assert(card.id ~= owned[1], "previously chosen card appeared again")
end
expect(#Augments.BuildOffer(9143, {cards[1].id, cards[2].id}), 3, "larger pool fills a third choice")
expect(#Augments.BuildOffer(9143, {cards[1].id, cards[2].id, cards[3].id}), 0,
    "insufficient pool yields no partial offer")

local threeOwned = {"silver_vein", "campfire_ward", "elite_echo"}
expect(#Augments.BuildOffer(9143, threeOwned, false), 0, "ineligible skill does not expand pool")
local eligibleCards = Augments.BuildOffer(9143, threeOwned, true)
expect(#eligibleCards, 3, "eligible skill expands pool")
local afterglow
for _, card in ipairs(eligibleCards) do
    if card.id == "fire_afterglow" then
        afterglow = card
    end
end
assert(afterglow, "eligible player can roll Fire Afterglow")
expect(afterglow.title, "导火余光", "Fire Afterglow title")
expect(afterglow.trigger, "on_choose", "Fire Afterglow trigger")
expect(afterglow.action, "fire_afterglow", "Fire Afterglow action")
expect(afterglow.every, 1, "Fire Afterglow uses one trigger per cast")
expect(afterglow.amount, 25, "Fire Afterglow damage percent")
expect(afterglow.rarity, "rare", "skill modification card is rare")
assert(afterglow.description:find("火球术", 1, true) and afterglow.description:find("25%", 1, true)
    and afterglow.description:find("每次施放", 1, true), "card displays eligible skill, damage and interval")
expect(#Augments.BuildOffer(9143, {"silver_vein", "campfire_ward", "elite_echo", afterglow.id}, true), 0,
    "owned Fire Afterglow stays out of the pool")
expect(Augments.Resolve("on_choose", "fire_afterglow", 1, 25, "room_clear", 1), 0,
    "selection action does not resolve from room events")

local offerVariants = {}
local commission
for seed = 1, 24 do
    local order, roll = offerSignature(seed, {})
    offerVariants[order] = true
    for _, card in ipairs(roll) do
        local values = assert(expectedCards[card.id], "unknown catalog card " .. card.id)
        expect(card.title, values[1], card.id .. " title")
        assert(card.description:find(tostring(values[5]), 1, true), card.id .. " description omits the amount")
        assert(not card.description:find("{", 1, true), card.id .. " has an unexpanded description")
        expect(card.trigger, values[2], card.id .. " trigger")
        expect(card.action, values[3], card.id .. " effect")
        expect(card.every, values[4], card.id .. " interval")
        expect(card.amount, values[5], card.id .. " amount")
        expect(card.presentation, card.id == "campfire_ward" and "warm_echo" or nil,
            card.id .. " presentation key")
        if card.id == "directed_commission" then
            commission = card
        end
    end
end
local firstVariant = next(offerVariants)
assert(next(offerVariants, firstVariant) ~= nil, "distinct seeds never change the offer")
assert(commission, "commission appears without a skill condition")
expect(commission.room_goal, 2, "commission needs two distinct rooms")
expect(commission.completed_amount, 12, "commission completed reward")
expect(commission.rarity, "rare", "task card is rare")
assert(commission.description:find("12", 1, true) and commission.description:find("不同", 1, true),
    "commission describes the upgrade and distinct-room requirement")
expect(Augments.AdvanceCommission("normal_kill", false, 0, 2), 0, "normal kill is excluded")
expect(Augments.AdvanceCommission("elite_kill", false, 0, 2), 1, "first elite room")
expect(Augments.AdvanceCommission("elite_kill", true, 1, 2), 1, "duplicate elite room")
expect(Augments.AdvanceCommission("elite_kill", false, 1, 2), 2, "second distinct elite room")
expect(Augments.AdvanceCommission("elite_kill", false, 2, 2), 2, "completed progress stays at goal")
expect(Augments.Resolve("room_clear", "commission_coins", 1, 4, "room_clear", 1, 1, 2, 12), 4,
    "incomplete commission pays base bonus")
expect(Augments.Resolve("room_clear", "commission_coins", 1, 4, "room_clear", 1, 2, 2, 12), 12,
    "completed commission pays upgraded bonus")
expect(Augments.Resolve("room_clear", "commission_coins", 1, 4, "elite_kill", 1, 2, 2, 12), 0,
    "elite kill advances progress but does not independently pay")

-- The RNG visits each of the 14 first-pick tickets once across these small seeds.
local firstPicks = {}
for seed = 1, 14 do
    local card = Augments.BuildOffer(seed, {}, true)[1]
    firstPicks[card.id] = (firstPicks[card.id] or 0) + 1
    local rare = card.id == afterglow.id or card.id == commission.id
    expect(card.rarity, rare and "rare" or "common", card.id .. " tier")
end
for id in pairs(expectedCards) do
    expect(firstPicks[id], id == commission.id and 1 or 3, id .. " first-pick weight")
end
expect(firstPicks[afterglow.id], 1, afterglow.id .. " first-pick weight")

expect(Augments.RerollCost(), 5, "reroll price")
local function cardIds(offer)
    local ids = {}
    for index, card in ipairs(offer) do
        ids[index] = card.id
    end
    return ids
end

for seed = 1, 24 do
    local ownedIds = {"silver_vein"}
    local previous = cardIds(Augments.BuildOffer(seed, ownedIds, false))
    local replacement = cardIds(Augments.BuildOffer(seed, ownedIds, false, previous))
    local seen, old = {}, {}
    for _, id in ipairs(previous) do
        old[id] = true
    end
    expect(#replacement, 3, "reroll keeps three choices after a previous claim")
    assert(not old[replacement[1]], "reroll includes a new card")
    for _, id in ipairs(replacement) do
        assert(id ~= ownedIds[1] and id ~= afterglow.id and not seen[id], "reroll respects card filters")
        seen[id] = true
    end
    expect(table.concat(replacement, ","), table.concat(cardIds(Augments.BuildOffer(seed, ownedIds, false, previous)), ","),
        "reroll remains deterministic")
end
local limited = {"silver_vein", "campfire_ward"}
local onlyThree = cardIds(Augments.BuildOffer(1, limited, false))
expect(#Augments.BuildOffer(2, limited, false, onlyThree), 0, "the same set is not a successful reroll")

cards[1].title = "mutated caller copy"
local _, rebuiltCards = offerSignature(9143, {})
expect(rebuiltCards[1].title, expectedCards[rebuiltCards[1].id][1], "caller cannot mutate shared catalog")

expect(Augments.Resolve("room_clear", "coins", 1, 8, "room_clear", 1), 8, "clear pays room bonus")
expect(Augments.Resolve("room_clear", "heal_percent", 1, 18, "normal_kill", 1), 0, "clear card ignores a kill")
expect(Augments.Resolve("normal_kill", "mana_percent", 5, 12, "normal_kill", 0), 0, "zero progress")
expect(Augments.Resolve("normal_kill", "mana_percent", 5, 12, "normal_kill", 4), 0, "early kill")
expect(Augments.Resolve("normal_kill", "mana_percent", 5, 12, "normal_kill", 5), 12, "fifth regular kill")
expect(Augments.Resolve("normal_kill", "mana_percent", 5, 12, "normal_kill", 10), 12, "tenth regular kill")
expect(Augments.Resolve("elite_kill", "heal_percent", 1, 25, "normal_kill", 1), 0, "regular kill does not trigger elite reward")
expect(Augments.Resolve("elite_kill", "heal_percent", 1, 25, "elite_kill", 1), 25, "elite kill recovers health")
expect(Augments.Resolve("elite_kill", "heal_percent", 0, 25, "elite_kill", 1), 0, "zero interval")
expect(Augments.Resolve("elite_kill", "unknown", 1, 25, "elite_kill", 1), 0, "unknown action")

print("Dungeon augments Lua checks passed")
