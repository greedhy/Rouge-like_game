// 调用链：自动化创建裸 C++ 角色 → 角色及武器组件查询挂点 → 装载实际骨骼并复查挂点变换。
#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Character/StanderPlayer.h"
#include "Components/SkeletalMeshComponent.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/World.h"
#include "Misc/OutputDeviceRedirector.h"
#include "Misc/ScopeExit.h"

namespace
{
    // 捕获本用例同步触发的空骨骼挂点警告，其他警告仍由引擎正常记录。
    class FEmptyMeshSocketWarnings : public FOutputDevice
    {
    public:
        void Serialize(const TCHAR* Message, ELogVerbosity::Type Verbosity, const FName& Category) override
        {
            static const FName SkinnedMeshLog(TEXT("LogSkinnedMeshComp"));
            if (Verbosity == ELogVerbosity::Warning && Category == SkinnedMeshLog &&
                FCString::Strstr(Message, TEXT("No SkeletalMesh for Component")))
            {
                ++Count;
            }
        }

        int32 Count = 0;
    };
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FCharacterAttachmentAssetLifecycle,
                                 "test_25d.Stander.Attachment.AssetLifecycle",
                                 EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

// 空网格按组件原位置回退。绑定实际骨骼后恢复骨骼坐标，随后卸载也能保持挂接。
bool FCharacterAttachmentAssetLifecycle::RunTest(const FString&)
{
    UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
    if (!TestNotNull(TEXT("Create isolated game world"), World))
    {
        return false;
    }
    ON_SCOPE_EXIT
    {
        World->DestroyWorld(false);
    };

    FEmptyMeshSocketWarnings Warnings;
    GLog->AddOutputDevice(&Warnings);
    ON_SCOPE_EXIT
    {
        GLog->RemoveOutputDevice(&Warnings);
    };

    const FName Hand(TEXT("ik_hand_r"));
    AStanderPlayer* Player = World->SpawnActor<AStanderPlayer>(FVector(300, 20, 100), FRotator(0, 30, 0));
    if (!TestNotNull(TEXT("Spawn native Stander without a blueprint or skeletal asset"), Player))
    {
        return false;
    }
    USkeletalMeshComponent* Mesh = Player->GetMesh();
    USkeletalMeshComponent* Weapon = Player->GetWeapon_Implementation();
    TestNull(TEXT("Native body begins without a mesh"), Mesh->GetSkeletalMeshAsset());
    TestNull(TEXT("Native weapon begins without a mesh"), Weapon->GetSkeletalMeshAsset());
    TestTrue(TEXT("Empty body socket falls back to body transform"),
             Mesh->GetSocketTransform(Hand).Equals(Mesh->GetComponentTransform()));
    TestTrue(TEXT("Empty weapon tip falls back to weapon transform"),
             Weapon->GetSocketTransform(TEXT("TipSocket")).Equals(Weapon->GetComponentTransform()));

    USkeletalMesh* Stander = LoadObject<USkeletalMesh>(nullptr, TEXT("/Game/PlatformAnimation/Models/Stander.Stander"));
    if (!TestNotNull(TEXT("Load the project's Stander skeletal mesh"), Stander))
    {
        return false;
    }
    Mesh->SetSkeletalMeshAsset(Stander);
    const int32 HandBone = Mesh->GetBoneIndex(Hand);
    if (!TestTrue(TEXT("Authored Stander has its right-hand attachment bone"), HandBone != INDEX_NONE))
    {
        return false;
    }
    const FTransform HandTransform = Mesh->GetSocketTransform(Hand);
    TestTrue(TEXT("Mesh assignment restores the authored bone transform"),
             HandTransform.Equals(Mesh->GetBoneTransform(HandBone)));
    TestFalse(TEXT("An authored hand bone is distinct from the component origin"),
              HandTransform.Equals(Mesh->GetComponentTransform()));

    Mesh->SetSkeletalMeshAsset(nullptr);
    TestTrue(TEXT("Mesh removal restores component fallback"),
             Mesh->GetSocketTransform(Hand).Equals(Mesh->GetComponentTransform()));
    TestEqual(TEXT("Weapon remains attached with its authored socket for a subsequent mesh assignment"),
              Weapon->GetAttachSocketName(), FName(TEXT("WeaponHandSocket")));
    TestEqual(TEXT("Meshless attachments do not issue repeating skeletal lookup warnings"), Warnings.Count, 0);
    return true;
}
#endif
