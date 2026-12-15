// 休整房按钮 → 导演核对局、房间与距离 → 本人机关/钥匙 → 房主先存资格 → 客人永久登记。
#include "Roguelike/DungeonRunController.h"
#include "Game/ExpeditionCamp.h"
#include "Game/MyGameInstance.h"
#include "Roguelike/DungeonRunDirector.h"

ECampQuestStage ADungeonRunController::GetCampQuestStage() const
{
    const auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    const auto* Journal = Session ? Session->Current() : nullptr;
    const auto* Member = Journal ? Session->FindMember(PreparedCharacter) : nullptr;
    if (!Member || !PreparedCharacter.IsValid() || BoundProfileCharacter != PreparedCharacter ||
        BoundProfileRun != RunView.RunId || Journal->Outcome != EExpeditionOutcome::Active || bQuestTutor)
    {
        return ECampQuestStage::None;
    }
    if (bQuestSmith && !Member->RescuedResidents.Contains(TEXT("RuneTutor")))
    {
        switch (Member->RunePuzzleStep)
        {
        case 0:
            return ECampQuestStage::WetWard;
        case 1:
            return ECampQuestStage::FreezeWard;
        case 2:
            return ECampQuestStage::FreeTutor;
        default:
            return ECampQuestStage::None;
        }
    }
    if (bQuestChart && !bQuestSmith && !Member->RescuedResidents.Contains(TEXT("Smith")))
    {
        return GetRuneState().ClaimedEliteRooms.IsEmpty() ? ECampQuestStage::FindKey : ECampQuestStage::UnlockSmith;
    }
    return ECampQuestStage::None;
}

bool ADungeonRunController::AdvanceCampQuest(EDungeonInteraction Action, FText& Result)
{
    const auto Stage = GetCampQuestStage();
    FName Resident;
    int32 NextStep = 0;
    if (Action == EDungeonInteraction::UnlockSmith && Stage == ECampQuestStage::UnlockSmith)
    {
        Resident = TEXT("Smith");
    }
    else if (Action == EDungeonInteraction::WetRuneWard && Stage == ECampQuestStage::WetWard)
    {
        NextStep = 1;
    }
    else if (Action == EDungeonInteraction::FreezeRuneWard && Stage == ECampQuestStage::FreezeWard)
    {
        NextStep = 2;
    }
    else if (Action == EDungeonInteraction::FreeRuneTutor && Stage == ECampQuestStage::FreeTutor)
    {
        Resident = TEXT("RuneTutor");
    }
    else
    {
        Result = FText::FromString(TEXT("任务条件已变化，请核对当前任务提示。"));
        return false;
    }
    auto* Session = GetGameInstance()->GetSubsystem<UExpeditionSessionSubsystem>();
    if (!Session || !Session->AdvanceCampQuest(PreparedCharacter, Resident, NextStep, Result))
    {
        return false;
    }
    if (!Resident.IsNone())
    {
        ClientCampResident(Session->Current()->Expedition, PreparedCharacter, Resident);
        Result = FText::FromString(TEXT("救援完成。营地居民的资格已登记到本次远征。"));
    }
    else
    {
        Result = FText::FromString(NextStep == 1 ? TEXT("机关已潮湿，可以施加寒气。") : TEXT("机关冻结，封印已经解除。"));
    }
    return true;
}

void ADungeonRunController::ClientCampResident_Implementation(FGuid Expedition, FGuid CharacterId, FName Resident)
{
    const auto* Game = GetGameInstance<UMyGameInstance>();
    FText Error;
    const auto* Ticket = UExpeditionSessionSubsystem::ReadTicket(CharacterId, Error);
    if (!Game || Game->SelectedCharacterId != CharacterId || !Ticket || Ticket->Expedition != Expedition)
    {
        return;
    }
    if (!ExpeditionCamp::RecordRescue(*Game, Resident, Expedition, Error))
    {
        UE_LOG(LogTemp, Warning, TEXT("Camp rescue %s: %s"), *Resident.ToString(), *Error.ToString());
        ClientMessage(Error.ToString());
    }
}
