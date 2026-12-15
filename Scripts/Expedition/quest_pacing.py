"""Read-only Q4 economy checks. One worksheet per character, with three immutable profile snapshots per run."""

import argparse
import json
import re
from pathlib import Path
from uuid import UUID


def require(ok, message):
    if not ok:
        raise ValueError(message)


def counter(value):
    """Version 1 writes nonnegative int64 counters as decimal strings."""
    require(isinstance(value, str) and re.fullmatch(r"0|[1-9][0-9]{0,18}", value)
            and int(value) < 2**63, "Invalid save counter")
    return int(value)


def account(data):
    wallet = data["QuestAccount"]
    count = wallet["SuccessfulRuns"]
    permit = wallet["bSupplyPermit"]
    require(type(count) is int and 0 <= count <= 3 and type(permit) is bool, "Invalid quest account")
    return counter(wallet["Marks"]), count, permit


def receipts(data):
    values = data["InventoryExtractionReceipts"]
    require(isinstance(values, dict), "Missing receipt map")
    rows = {UUID(key): item for key, item in values.items()}
    require(len(rows) == len(values) and all(key.int for key in rows), "Duplicate or missing receipt identity")
    for item in rows.values():
        pending, mask = item["PendingTrophies"], item["ClaimedTrophyMask"]
        require(isinstance(pending, list) and len(pending) <= 2 and type(mask) is int
                and 0 <= mask < 1 << len(pending), "Invalid trophy claim")
    return rows


def award(receipt, count):
    """Mirror the published v1 receipt protocol, not today's editable event catalog."""
    mask = receipt["QuestMask"]
    event = receipt["EventReward"]
    name = event["Id"] if "Id" in event else event["ID"]
    version, amount = event["Version"], event["Marks"]
    require(type(mask) is int and 0 <= mask <= 15 and type(version) is int and type(amount) is int,
            "Unsupported reward protocol")
    require((name == "None" and version == amount == 0)
            or (name in ("LostManifest", "GuardChallenge", "BrokenPassage") and version == 1 and 1 <= amount <= 5),
            "Unknown event receipt")
    outcome = receipt["Outcome"]
    require(outcome in ("Extracted", "Defeated", "Abandoned"), "Missing terminal outcome")
    require(outcome == "Extracted" or not (amount or mask), "Unexpected reward after defeat or abandonment")
    basic = sum(price for bit, price in ((1, 1), (2, 1), (4, 2), (8, 2)) if mask & bit)
    milestone = 3 if count == 2 and basic + amount > 0 else 0
    return basic, amount, milestone


def summarize(records, kind):
    """One character across roles. All IDs stay local and are omitted from the returned summary."""
    require(kind in ("natural", "scripted") and records, "Missing sample kind or records")
    prior = None
    first_exchange = first_permit = None
    rows, by_role = [], {}
    for index, record in enumerate(records, 1):
        role = record["role"]
        require(role in ("solo", "host", "guest"), "Invalid player role")
        before, settled, ready = (record[phase] for phase in ("before", "settled", "ready"))
        identities = {(UUID(d["CharacterId"]), d["Profession"]) for d in (before, settled, ready)}
        require(len(identities) == 1 and UUID(before["CharacterId"]).int, "Character mismatch")
        before_gen, paid_gen, ready_gen = (counter(d["InventoryGeneration"]) for d in (before, settled, ready))
        opening, paid, final = (receipts(d) for d in (before, settled, ready))
        if prior is not None:
            require(prior == (identities, before_gen, account(before), opening),
                    "Skipped, repeated or unrelated departure")
        added = paid.keys() - opening.keys()
        require(len(added) == 1 and opening.keys() <= paid.keys() and paid.keys() == final.keys(),
                "Expected exactly one new expedition, not a retry or a second settlement")
        receipt = paid[next(iter(added))]
        require(counter(receipt["BaselineGeneration"]) == before_gen and paid_gen == before_gen + 1
                and ready_gen >= paid_gen, "Wrong inventory revision")
        # Claiming pending trophies may change just the claimed mask, never the original payout.
        for earlier, later in ((opening, paid), (paid, final)):
            for key, old in earlier.items():
                mask = old["ClaimedTrophyMask"]
                require(later[key]["ClaimedTrophyMask"] & mask == mask, "Trophy claim rolled back")
                require({k: v for k, v in old.items() if k != "ClaimedTrophyMask"} ==
                        {k: v for k, v in later[key].items() if k != "ClaimedTrophyMask"},
                        "Prior reward changed")
        start, count, permit = account(before)
        balance, credited, still_permit = account(settled)
        end, finished, unlocked = account(ready)
        basic, event, milestone = award(receipt, count)
        income = basic + event + milestone
        require(balance - start == income and credited == finished == min(3, count + int(income > 0))
                and still_permit == permit, "Unexpected credit or milestone")
        spent = balance - end
        require(spent >= 0 and (not permit or unlocked) and (not spent or ready_gen > paid_gen),
                "Invalid camp balance or revision")
        if unlocked and not permit:
            require(spent >= 3, "Permit without payment")
            first_permit = first_permit or index
        if spent:
            first_exchange = first_exchange or index

        # These fields require observation. No offer counts or player choices are inferred from rewards.
        seen, accepted = record.get("seen"), record.get("accepted")
        claims = record.get("claims")
        require((seen is None and accepted is None)
                or (type(seen) is int and type(accepted) is int and 0 <= accepted <= seen), "Invalid offer counts")
        require(claims is None or (type(claims) is int and claims >= 0), "Invalid claim count")
        item = record.get("first_item")
        require(item is None or (spent > 0 and isinstance(item, str) and item.strip()),
                "A recorded purchase requires a paid exchange")
        require(item != "Permit" or (not permit and unlocked), "Recorded permit was not unlocked")
        stats = by_role.setdefault(role, {"runs": 0, "seen": 0, "accepted": 0, "net": 0, "observations": 0})
        stats["runs"] += 1
        stats["net"] += end - start
        if seen is not None:
            stats["observations"] += 1
            stats["seen"] += seen
            stats["accepted"] += accepted
        rows.append({"run": index, "role": role, "outcome": receipt["Outcome"], "before": start, "settled": balance,
                     "ready": end, "basic": basic, "event": event, "milestone": milestone, "income": income,
                     "spent": spent, "net": end - start, "permit": unlocked, "claims": claims,
                     "seen": seen, "accepted": accepted, "build_room": record.get("build_room"),
                     "first_item": record.get("first_item")})
        prior = identities, ready_gen, account(ready), final
    for stats in by_role.values():
        stats["acceptance"] = stats["accepted"] / stats["seen"] if stats["seen"] else None
    return {"kind": kind, "profession": before["Profession"], "runs": rows, "by_role": by_role,
            "first_exchange": first_exchange, "first_permit": first_permit}


def load_worksheet(path):
    """The worksheet references explicit copies. Never enumerate or update a live SaveGames directory."""
    sheet = json.loads(path.read_text(encoding="utf-8-sig"))
    for row in sheet["runs"]:
        for phase in ("before", "settled", "ready"):
            document = json.loads((path.parent / row[phase]).read_text(encoding="utf-8-sig"))
            require(document["Format"] == "test_25d.SaveGame" and type(document["Version"]) is int
                    and document["Version"] == 1 and document["Class"] in (
                        "/Script/test_25d.LoadScreenSaveGame",
                        "/Game/BluePrints/Game/BP_LoadScreenSaveGame.BP_LoadScreenSaveGame_C"),
                    "Expected a v1 character snapshot")
            row[phase] = document["Data"]
    return summarize(sheet["runs"], sheet["kind"])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("worksheet", type=Path)
    args = parser.parse_args()
    try:
        print(json.dumps(load_worksheet(args.worksheet), ensure_ascii=False, indent=2))
    except (OSError, ValueError, TypeError, KeyError) as error:
        parser.error(str(error))
