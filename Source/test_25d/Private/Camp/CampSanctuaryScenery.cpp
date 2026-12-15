// 调用链：营地场景宿主 → Build → 权威与本地碰撞 → 本地圆厅、居民工位、出征星盘和照明。
// 宿主在世界原点。这里没有玩家替身、操作输入、存档或 NPC 逻辑，组件与宿主同生共灭。
#include "Camp/CampSanctuaryScenery.h"
#include "Camp/CampSceneryMesh.h"

#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "GameFramework/Actor.h"
#include "GameFramework/RotatingMovementComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"

namespace CampSanctuaryScenery
{
    /** 动态依赖在 Scripts/Expedition/camp_scenery_packages.txt 中列出，包名与对象名一致。 */
    template <class T> static T* Asset(const TCHAR* Package)
    {
        const FString Path(Package);
        int32 Slash = INDEX_NONE;
        Path.FindLastChar('/', Slash);
        return LoadObject<T>(nullptr, *(Path + TEXT(".") + Path.Mid(Slash + 1)));
    }

    /** 先配置再注册，避免生成时出现一帧默认碰撞或原点处的灯光。 */
    template <class T>
    static T* Part(AActor& Host, FVector Position = FVector::ZeroVector, FRotator Rotation = FRotator::ZeroRotator,
                   FName Name = NAME_None)
    {
        auto* Component = NewObject<T>(&Host, Name, RF_Transient);
        Host.AddInstanceComponent(Component);
        Component->SetupAttachment(Host.GetRootComponent());
        Component->SetMobility(EComponentMobility::Movable);
        Component->SetCanEverAffectNavigation(false);
        Component->SetRelativeLocationAndRotation(Position, Rotation);
        return Component;
    }

    /** 所有物理边界忽略相机和屏幕射线。中央半径 65，外围矮墙即使朝向镜头也不会推近镜头。 */
    static void Block(UShapeComponent& Body)
    {
        // 胶囊脚下的地板固定在静态锚点上。保持静态可避免 CharacterMovement 将临时组件当作网络移动平台。
        Body.SetMobility(EComponentMobility::Static);
        Body.SetCollisionObjectType(ECC_WorldStatic);
        Body.SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
        Body.SetCollisionResponseToAllChannels(ECR_Ignore);
        Body.SetCollisionResponseToChannel(ECC_Pawn, ECR_Block);
        Body.SetGenerateOverlapEvents(false);
        Body.RegisterComponent();
    }

    // 台面和灯座位置同时供碰撞与本地陈设使用，不能根据各客户端的居民救援状态增减。
    static constexpr double TorchAngles[] = {-75., -26., 26., 75., 122., -149.};
    static const FVector ChartDesk(442, -631, 0);
    static const FVector MapLamp(294, -730, 0);
    static const FVector Forge(762, 0, 0);
    static const FVector PotionStand(210, 685, 0);

    /** 每件落地物使用单独的静态盒，不让角色自动迈上矮箱或卡在装饰缝里。 */
    static void Footprint(AActor& Host, FVector Base, FVector Size, double Yaw = 0)
    {
        auto* Body = Part<UBoxComponent>(Host, Base + FVector(0, 0, Size.Z * .5), FRotator(0, Yaw, 0));
        Body->InitBoxExtent(Size * .5);
        Body->CanCharacterStepUpOn = ECB_No;
        Block(*Body);
    }

    /** 真实角色共用一块连续地面，环形拼缝仅用于视觉。边界段相互搭接，不能从斜角挤出。 */
    static void Collision(AActor& Host)
    {
        // 静态地板是角色同步时的 MovementBase，大厅两端按同名锚点和组件解析这一引用。
        auto* Ground = Part<UBoxComponent>(Host, {0, 0, -70}, FRotator::ZeroRotator, TEXT("SanctuaryFloor"));
        Ground->SetNetAddressable();
        Ground->InitBoxExtent({1000, 1000, 70});
        Block(*Ground);
        auto* Core = Part<UCapsuleComponent>(Host, {0, 0, 100});
        Core->InitCapsuleSize(65, 100);
        Block(*Core);
        for (int32 Index = 0; Index < 24; ++Index)
        {
            const double Angle = Index * 15.;
            auto* Rim = Part<UBoxComponent>(Host, Polar(950, Angle, 280), FRotator(0, Angle, 0));
            Rim->InitBoxExtent({45, 137, 305});
            Block(*Rim);
        }
        Footprint(Host, ChartDesk, {184, 88, 94}, 39);
        Footprint(Host, MapLamp, {58, 58, 125});
        Footprint(Host, Forge, {355, 112, 106}, 90);
        Footprint(Host, PotionStand, {105, 62, 116}, -18);
        // 以一只盒包住整叠箱子，保留信使犬到出生点之间的通路。
        Footprint(Host, {-300.5, -680, 0}, {197, 76, 120});
        for (int32 Index = -1; Index <= 1; ++Index)
        {
            Footprint(Host, Polar(754, 53 + 6 * Index), {70, 70, Index == 0 ? 181. : 120.});
        }
        for (double Angle : TorchAngles)
        {
            Footprint(Host, Polar(878, Angle), {85, 85, FMath::Abs(Angle) > 90 ? 68. : 147.});
        }
    }

    /** 一次构造内复用灯管及实体色材质。发光颜色与场景局部光独立，光晕不会改变角色属性。 */
    static UMaterialInterface* Finish(AActor& Host, FLinearColor Color, float Emission = 0)
    {
        auto* Base =
            Emission > 0
                ? Asset<UMaterialInterface>(TEXT("/Game/resources/FXVarietyPack/EpicContent/Materials/M_LightTube"))
                : Asset<UMaterialInterface>(TEXT("/Engine/BasicShapes/BasicShapeMaterial"));
        if (!Base)
        {
            return nullptr;
        }
        auto* Material = UMaterialInstanceDynamic::Create(Base, &Host);
        if (Emission > 0)
        {
            Material->SetVectorParameterValue(TEXT("LightColor"), Color);
            Material->SetVectorParameterValue(TEXT("LightColor2"), Color);
            Material->SetScalarParameterValue(TEXT("Brightness"), Emission);
        }
        else
        {
            Material->SetVectorParameterValue(TEXT("Color"), Color);
        }
        return Material;
    }

    /** 临时配方只活到 Build 结束。场景持久依赖均由已注册的组件引用。 */
    struct FSanctuary
    {
        AActor& Host;
        UStaticMesh* BlockMesh = Asset<UStaticMesh>(TEXT("/Game/Assets/Dungeon/SM_Block_1x1x1"));
        UStaticMesh* Wall = Asset<UStaticMesh>(TEXT("/Game/Assets/Dungeon/SM_Wall_2x1"));
        UStaticMesh* Tower = Asset<UStaticMesh>(TEXT("/Game/Assets/Dungeon/SM_Wall_2x2"));
        UStaticMesh* Pillar = Asset<UStaticMesh>(TEXT("/Game/Assets/Dungeon/Beacon/SM_Pillar"));
        UNiagaraSystem* Fire = Asset<UNiagaraSystem>(TEXT("/Game/Assets/Effects/Fire/NS_Fire"));
        UMaterialInterface* Stone =
            Asset<UMaterialInterface>(TEXT("/Game/Assets/Dungeon/Materials/Tileset1/M_Tileset1"));
        UMaterialInterface* Bronze = Finish(Host, {.63f, .315f, .082f});
        UMaterialInterface* Slate = Finish(Host, {.036f, .047f, .073f});
        UMaterialInterface* Azure = Finish(Host, {.08f, .74f, 1.f}, 4.2f);
        UMaterialInterface* Amber = Finish(Host, {1.f, .41f, .08f}, 3.2f);
        FStonework Paving;
        FStonework Brass;
        FStonework Inset;
        FStonework Blue;
        FStonework Gold;

        /** 按包围盒底面中心对齐，不假定地城素材导入时使用统一的轴心或比例。 */
        void Place(UStaticMesh* Model, FVector Foot, FVector Size, double Yaw = 0,
                   UMaterialInterface* Surface = nullptr)
        {
            if (!Model)
            {
                return;
            }
            const FBox Box = Model->GetBoundingBox();
            if (Box.GetSize().GetMin() <= UE_SMALL_NUMBER)
            {
                return;
            }
            const FVector Scale = Size / Box.GetSize();
            const FVector Pivot(Box.GetCenter().X, Box.GetCenter().Y, Box.Min.Z);
            const FRotator Rotation(0, Yaw, 0);
            auto* Prop = Part<UStaticMeshComponent>(Host, Foot - Rotation.RotateVector(Pivot * Scale), Rotation);
            Prop->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Prop->SetGenerateOverlapEvents(false);
            Prop->SetRelativeScale3D(Scale);
            Prop->SetStaticMesh(Model);
            if (Surface)
            {
                Prop->SetMaterial(0, Surface);
            }
            Prop->RegisterComponent();
        }

        /** 只为局部光池分配无阴影灯，统一由月光生成角色接触阴影。 */
        void Pool(FVector Position, FLinearColor Color, float Power, float Reach)
        {
            auto* Light = Part<UPointLightComponent>(Host, Position);
            Light->IntensityUnits = ELightUnits::Lumens;
            Light->SetCastShadows(false);
            Light->SetLightColor(Color);
            Light->SetIntensity(Power);
            Light->SetAttenuationRadius(Reach);
            Light->RegisterComponent();
        }

        /** 炉火随场景组件销毁，矮底座适合镜头前沿，较高底座用于远处。 */
        void Brazier(FVector Foot, double Height)
        {
            Place(Pillar, Foot, {85, 85, Height});
            const FVector Top = Foot + FVector(0, 0, Height);
            if (Fire)
            {
                auto* Flame = Part<UNiagaraComponent>(Host, Top);
                Flame->SetRelativeScale3D(FVector(.79));
                Flame->SetAsset(Fire);
                Flame->RegisterComponent();
                Flame->Activate();
            }
            Pool(Top + FVector(0, 0, 28), {1.f, .325f, .068f}, 1260, 540);
        }

        /** 地砖及两圈刻度沿径向排布。露出下层深色石材形成缝隙，不让行走碰撞随图案起伏。 */
        void Floor()
        {
            Inset.Inlay(946, 945, -3);
            for (int32 Ring = 0; Ring < 8; ++Ring)
            {
                const int32 Count = 12 + 6 * Ring;
                const double Inner = 53 + 110 * Ring;
                const double Step = 360. / Count;
                for (int32 Index = 0; Index < Count; ++Index)
                {
                    const double Angle = Step * (Index + (Ring % 2) * .5);
                    Paving.Lathe(FTransform::Identity, {Inner + 109, -.25}, {Inner + 1, -.25}, 1, Angle + .06,
                                 Step - .12, true);
                }
            }
            for (double Radius : {271., 814.})
            {
                Inset.Inlay(Radius + 14, 28, .05);
                Brass.Inlay(Radius + 14, 3, .42);
                Brass.Inlay(Radius - 11, 3, .42);
                for (int32 Index = 0; Index < 48; ++Index)
                {
                    const double Angle = Index * 7.5;
                    Brass.Inlay(Radius + 8, 16, .45, Angle - .24, .48, 1);
                    if (Index % 6 == 0)
                    {
                        Gold.Needle(Radius - 7, Radius + 7, 5, Angle + 3.75, .6);
                    }
                }
            }
            Inset.Inlay(202, 201, .1);
            Brass.Inlay(203, 4, .5);
            Brass.Inlay(146, 2, .5);
            Blue.Inlay(96, 2, .5);
            for (int32 Index = 0; Index < 16; ++Index)
            {
                const double Angle = 22.5 * Index;
                const double Length = Index % 4 == 0 ? 252 : (Index % 2 ? 139 : 188);
                Brass.Needle(61, Length, Index % 2 ? 7 : 16, Angle, 1.);
                Blue.Needle(74, Length - 16, Index % 2 ? 2 : 5, Angle, 1.55);
                Blue.Inlay(183, 2, .65, Angle + 7, 8.5, 6);
            }
        }

        /** 外层拱廊以相机远侧为高、近侧为低。更远的第二层石阶和柱林延续到视野外。 */
        void Gallery()
        {
            Paving.Lathe(FTransform::Identity, {940, -620}, {940, 0}, 64, 0, 360, true);
            for (int32 Step = 0; Step < 6; ++Step)
            {
                const double R = 935 + Step * 68;
                const double Z = -33 - Step * 33;
                Paving.Lathe(FTransform::Identity, {R + 68, Z}, {R, Z}, 56, 0, 360, true);
                Paving.Lathe(FTransform::Identity, {R + 68, Z - 33}, {R + 68, Z}, 56, 0, 360, true);
            }
            Paving.Lathe(FTransform::Identity, {3000, -460}, {1250, -460}, 96, 0, 360, true);
            for (int32 Index = -12; Index < 12; ++Index)
            {
                const double Angle = 15. * Index;
                const bool Back = FMath::Abs(Angle) <= 75;
                Place(Wall, Polar(952, Angle, -42), {242, 85, Back ? 145. : 86.}, Angle + 90);
                Place(BlockMesh, Polar(952, Angle, Back ? 103 : 44), {243, 90, 12}, Angle + 90);
                const double Height = Back ? 370 : 100;
                Place(Pillar, Polar(985, Angle + 7.5), {122, 122, Height}, Angle + 7.5);
                if (Back)
                {
                    // 拱弧从两侧柱顶向上合拢，窗内细铜线与中央星盘形成呼应。
                    const FTransform Frame(FRotator(0, Angle + 90, 90), Polar(977, Angle, Height));
                    Paving.Hoop(Frame, 169, 76, 85, 180, 180, 16);
                    Brass.Hoop(Frame, 106, 6, 89, 180, 180, 16);
                    Place(Tower, Polar(1320, Angle, -360), {355, 146, 578}, Angle + 90);
                    Place(Pillar, Polar(1400, Angle, -280), {165, 165, 700}, Angle);
                    Gold.Hoop(FTransform(FRotator(0, Angle + 90, 90), Polar(1280, Angle, 320)), 51, 3, 4, 0, 360, 12);
                }
                // 在最远一圈使用交错高低的墩柱，留出可看到雾层的间隔。
                const double DistantHeight = 340 + 140 * ((Index + 12) % 3);
                Place(Tower, Polar(1690, Angle, -480), {421, 152, DistantHeight}, Angle + 90);
                Place(Pillar, Polar(1880, Angle + 7.5, -470), {267, 267, DistantHeight + 283}, Angle);
            }
            for (double Angle : TorchAngles)
            {
                Brazier(Polar(878, Angle), FMath::Abs(Angle) > 90 ? 68 : 147);
            }
        }

        /** 四处工具始终在场。是否有居民、是否可进行交易由营地交互层按对应角色读取。 */
        void Workshops()
        {
            // 绘图桌和铜边纸卷。
            const FVector Chart = ChartDesk;
            Place(Wall, Chart, {174, 82, 73}, 39);
            Place(BlockMesh, Chart + FVector(0, 0, 73), {184, 88, 10}, 39, Bronze);
            Place(BlockMesh, Chart + FVector(0, 0, 83), {120, 72, 3}, 26);
            for (double Side : {-1., 1.})
            {
                Place(BlockMesh, Chart + Polar(54 * Side, 26, 86), {9, 78, 8}, 26, Bronze);
            }
            Place(Asset<UStaticMesh>(TEXT("/Game/Assets/Dungeon/Beacon/SM_Beacon")), MapLamp, {58, 58, 125});
            Pool({395, -578, 170}, {1.f, .7f, .25f}, 750, 340);

            // 工房用低矮炉床和带齿的锻造台。锤头直接复用地城石魔陈设。
            Place(Wall, Forge, {335, 108, 96}, 90);
            Place(BlockMesh, {762, 0, 94}, {355, 112, 12}, 90, Slate);
            Brazier({765, 100, 105}, 48);
            Place(Asset<UStaticMesh>(TEXT("/Game/StoneGolem/Mesh/SM_StoneGolem_Hammer")), {741, -69, 107},
                  {88, 98, 139}, -28);
            for (int32 Index = 0; Index < 4; ++Index)
            {
                Place(BlockMesh, {739., -3. + 14 * Index, 107}, {54, 11, 9}, 0, Bronze);
            }

            // 导师的水晶簇与药剂架。
            auto* Crystal = Asset<UStaticMesh>(TEXT("/Game/Assets/Pickups/HealthCrystal/SM_HealthCrystal"));
            auto* Potion = Asset<UStaticMesh>(TEXT("/Game/Assets/Pickups/Potions/SM_PotionBottle"));
            for (int32 Index = -1; Index <= 1; ++Index)
            {
                const double Height = Index == 0 ? 90 : 60;
                const FVector Base = Polar(754, 53 + 6 * Index);
                Place(Pillar, Base, {70, 70, Height});
                Place(Crystal, Base + FVector(0, 0, Height), {42, 43, Index == 0 ? 91. : 60.}, Index * 53);
            }
            Place(BlockMesh, PotionStand, {105, 62, 64}, -18);
            Place(Potion, {219, 675, 64}, {46, 46, 52}, -45);
            Pool({394, 591, 158}, {.48f, .13f, 1.f}, 1070, 420);

            // 信使犬身后叠放的铜扣行李箱。
            for (int32 Index = 0; Index < 3; ++Index)
            {
                const double Angle = Index == 2 ? -18 : 0;
                const FVector Base(-350 + 99 * Index - (Index == 2 ? 155 : 0), -680, Index == 2 ? 60 : 0);
                Place(BlockMesh, Base, {96, 69, 57}, Angle, Slate);
                Place(BlockMesh, Base + FVector(0, 0, 42), {98, 71, 5}, Angle, Bronze);
                for (double Side : {-1., 1.})
                {
                    Place(BlockMesh, Base + Polar(28 * Side, Angle), {7, 72, 60}, Angle, Bronze);
                }
            }
            Pool({-283, -526, 172}, {1.f, .51f, .18f}, 995, 390);
        }

        /** 分离显示网格和碰撞，只有星盘悬环需要持续转动。 */
        UProceduralMeshComponent* Geometry(FVector Position)
        {
            auto* Mesh = Part<UProceduralMeshComponent>(Host, Position);
            Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
            Mesh->SetGenerateOverlapEvents(false);
            return Mesh;
        }

        /** 三圈斜轨包围悬浮的双锥星核。运动组件只旋转悬环，绝不能自动选中宿主根节点。 */
        void Astrolabe()
        {
            Place(Pillar, FVector::ZeroVector, {119, 119, 62});
            Brass.Hoop(FTransform(FVector(0, 0, 58)), 63, 9, 9, 0, 360, 12);
            Blue.Hoop(FTransform(FVector(0, 0, 63)), 60, 8, 4, 0, 360, 12);
            FStonework Rings;
            FStonework Gem;
            FStonework Shine;
            for (int32 Index = 0; Index < 3; ++Index)
            {
                const FTransform Tilt(FRotator(0, Index * 60, 65 - Index * 22));
                const double Radius = 59 - Index * 8;
                Rings.Hoop(Tilt, Radius, 4, 4);
                Shine.Hoop(Tilt, Radius + .25, 1, 1.7);
            }
            Gem.Lathe(FTransform::Identity, {.05, -32}, {19, 2}, 6);
            Gem.Lathe(FTransform::Identity, {19, 2}, {.05, 32}, 6);
            auto* Orbit = Geometry({0, 0, 122});
            Rings.Submit(*Orbit, Bronze);
            Gem.Submit(*Orbit, Azure);
            Shine.Submit(*Orbit, Amber);
            Orbit->RegisterComponent();
            auto* Spin = NewObject<URotatingMovementComponent>(&Host, NAME_None, RF_Transient);
            Host.AddInstanceComponent(Spin);
            Spin->bAutoRegisterUpdatedComponent = false;
            Spin->RotationRate = FRotator(0, 29, 0);
            Spin->SetUpdatedComponent(Orbit);
            Spin->RegisterComponent();
            Pool({0, 0, 144}, {.055f, .62f, 1.f}, 1470, 491);
        }

        /** 月光描出实体阴影，间接补光保证背光角色可读。固定曝光防止朝向火盆时全局忽明忽暗。 */
        void Lighting()
        {
            auto* Moon = Part<UDirectionalLightComponent>(Host, {0, 0, 1700}, FRotator(-52, 136, 0));
            Moon->SetLightColor({.48f, .64f, 1.f});
            Moon->SetIntensity(9.f);
            Moon->SetLightSourceAngle(6.f);
            Moon->SetForwardShadingPriority(1);
            Moon->RegisterComponent();
            auto* Fill = Part<UDirectionalLightComponent>(Host, {0, 0, 1200}, FRotator(-45, -27, 0));
            Fill->SetCastShadows(false);
            Fill->SetLightColor({.57f, .69f, 1.f});
            Fill->SetIntensity(2.8f);
            Fill->RegisterComponent();
            // 从镜头侧以暖白光照亮出生角色和上行步道，逐步过渡到星盘的青色光池。
            Pool({-595, 70, 275}, {1.f, .81f, .65f}, 1410, 622);
            Pool({-322, -85, 292}, {.78f, .86f, 1.f}, 945, 474);
            // 工位的火光在居民背后，从走道侧补亮交谈时的面部和手部。
            Pool({369, -45, 224}, {1.f, .71f, .42f}, 985, 418);
            Pool({224, -336, 215}, {1.f, .85f, .60f}, 720, 357);
            Pool({224, 336, 215}, {.64f, .83f, 1.f}, 760, 357);
            auto* Haze = Part<UExponentialHeightFogComponent>(Host, {0, 0, -180});
            Haze->SetFogDensity(.047f);
            Haze->SetFogHeightFalloff(.51f);
            Haze->SetFogInscatteringColor({.072f, .13f, .235f});
            Haze->SetStartDistance(1510);
            Haze->RegisterComponent();
            auto* Post = Part<UPostProcessComponent>(Host);
            Post->bUnbound = true;
            auto& Settings = Post->Settings;
            Settings.bOverride_AutoExposureMinBrightness = true;
            Settings.bOverride_AutoExposureMaxBrightness = true;
            Settings.bOverride_AutoExposureBias = true;
            Settings.AutoExposureMinBrightness = 2.65f;
            Settings.AutoExposureMaxBrightness = 2.65f;
            Settings.AutoExposureBias = 0.f;
            Settings.bOverride_BloomIntensity = true;
            Settings.BloomIntensity = .52f;
            Settings.bOverride_VignetteIntensity = true;
            Settings.VignetteIntensity = .45f;
            Post->RegisterComponent();
        }

        /** 静态细节共享一份网格，建造完毕后无需逐帧重建。 */
        void Furnish()
        {
            Lighting();
            Floor();
            Gallery();
            Workshops();
            Astrolabe();
            auto* Shell = Geometry(FVector::ZeroVector);
            Paving.Submit(*Shell, Stone);
            Brass.Submit(*Shell, Bronze);
            Inset.Submit(*Shell, Slate);
            Blue.Submit(*Shell, Azure);
            Gold.Submit(*Shell, Amber);
            Shell->RegisterComponent();
        }
    };

    /** 关卡宿主即使再次收到初始化通知也只装配一次。专用服务器只需维护物理边界。 */
    void Build(AActor& Host)
    {
        static const FName Built(TEXT("SanctuarySceneryBuilt"));
        if (!Host.GetRootComponent() || Host.ActorHasTag(Built))
        {
            return;
        }
        Host.Tags.Add(Built);
        Collision(Host);
        if (Host.GetNetMode() != NM_DedicatedServer)
        {
            FSanctuary Sanctuary{Host};
            Sanctuary.Furnish();
        }
    }
} // namespace CampSanctuaryScenery
