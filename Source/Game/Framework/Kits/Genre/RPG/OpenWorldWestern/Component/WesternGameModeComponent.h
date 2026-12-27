/**
 * @file WesternGameModeComponent.h
 * @brief 서부극 키트의 디렉터 — 서부극 데이터(`WesternCatalog`)와 판 상태를 열고, 플레이어의 명예 · 법 · 생존 · 사냥(`WesternOutlaw`)을 돌리고, 휘파람으로 말을 부르고, 행동 자리를 씁니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트의 `WesternOutlaw` · `WesternHorse` …)을 들고 씬과 잇는다. 카메라 초점 · HUD 는 클라이언트 모듈(`Game_Client_OpenWorldWestern` 의
 *          `WesternRiderViewComponent`)이 이 디렉터의 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다. 휘파람 · 행동은 기수 폰의 의도 버튼으로 읽는다(서버가 받은 조종 명령과 같은 길).
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternCatalog.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternEncounter.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternOutlaw.h"
#include "Game/Framework/Kits/Genre/RPG/OpenWorldWestern/WesternStore.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/SocialResponseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Shop/ShopCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Law/IWantedLevelSource.h"
#include "Game/Framework/Runtime/Gameplay/Law/LawState.h"
#include "Game/Framework/Runtime/World/Environment/WeatherState.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class InventoryComponent;
    class PawnComponent;
    class SceneComponent;
    class WalletComponent;
    class WesternInteractionComponent;
    class WesternHorseComponent;

    /**
     * @class WesternGameModeComponent
     * @brief 레드 데드 리뎀션 2 · 젤다 BotW 식 오픈월드 승마 한 판입니다. 걷는 기수(`_player`)가 가까운 말에 상호작용 버튼으로 올라타고(`MountInteractionComponent`),
     *        말을 몰고(`MountMovementComponent` · `WesternHorseComponent`), 같은 버튼으로 내립니다(`VehicleExitComponent`). 이 디렉터는 그 흐름을 돌리지 않고 둘레만 맡습니다.
     * @details 타기 · 몰기 · 내리기는 키트와 기반 컴포넌트가 하고, 말 한 마리의 상태(`WesternHorse`)는 말 오브젝트의 `WesternHorseComponent` 가 가진다(품종은 이 디렉터의 카탈로그에서 찾는다).
     *          이 디렉터가 하는 일은 셋이다. 판을 열 때 서부극 카탈로그 · 날씨를 읽고 같은 오브젝트의 월드 상태(`GameStateComponent`, 맨 앞)와 플레이어 상태 오브젝트(`_playerState` — 조종자)의 평판(`ReputationComponent`)을 열고 지갑(`WalletComponent`)을 찾는다(없으면 판을 열지 않는다).
     *          기수가 걷는 동안 휘파람 버튼이 발동하면 그 기수를 주인으로 둔 말 AI(`FollowOwnerAIControllerComponent`)를 모두 부른다. 행동 버튼이 발동하면 곁의 자리(`WesternInteractionComponent`)를 쓰고, 쓴 자리의 총소리는 곁의 말을 놀라게 한다. 데드아이 버튼은 데드아이를 켜고(그 동안 행동 버튼은 사냥 자리를 표시하고 월드 시간이 늦어진다) 다시 누르면 표시한 자리를 쏜다(사냥 수가 차면 단계가 오른다). 돌봄 버튼은 곁의 말(탔으면 탄 말)을 달래고 · 솔질하고 · 먹인다(`WesternHorse::care`). 탄 동안 조종자가 말 폰에 있으므로 돌봄은 말 폰의 버튼으로 읽는다.
     *          무법자가 정한 월드 시간 배율 · 말들의 게임 시간 · 탄 말의 총상은 프레임마다 월드에 건다(`applyOutlawToWorld`).
     *          판 상태는 플레이어의 삶(`WesternOutlaw`)이고 시계 · 날씨는 월드 상태, 지갑 · 평판은 플레이어 상태 오브젝트의 컴포넌트가 싣는다(규칙은 틱 뒤 게임 스레드에서 돌아 다른 오브젝트를 읽고 쓴다). 말 상태는 말 컴포넌트가 스냅숏에 싣는다.
     *          자동 플레이(`_bAutoPlay` · 게임의 자동 플레이 스위치)는 기수를 가장 가까운 말에 태운다.
     *          맵이 켜는 규칙 셋(모두 기본 꺼짐): 판을 열 때의 수배(`_startingCrime`), 든 사체를 말 곁에서 행동 버튼으로 싣기(카탈로그의 `<Haul>`), 길목의 매복(`_encounterTable` — 기수가
     *          `_encounterSite` 에 다가오면 터지고, 곁에 있는 동안 체력 코어가 깎이며 행동 버튼이 습격자를 하나씩 쓰러뜨린다).
     */
    REFLECT( Category = "Western", DisplayName = "Western Game Mode", Tooltip = "Opens the western catalog, runs the player's honor, law, survival and hunting, whistles horses and does deeds" )
    class SW_KIT_API WesternGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        static constexpr StateFormatDesc kStateFormat{ "WWDR" };

        explicit WesternGameModeComponent( GameObject& owner );
        ~WesternGameModeComponent() override;

        /** @brief 판을 끝내며 이 월드의 시간 배율을 1 로 되돌립니다(데드아이를 켠 채 끝나도 씬이 느린 채 남지 않는다). */
        void onEndPlay() override;

        /** @brief 판이 열렸으면 읽은 서부극 카탈로그이고, 아니면 nullptr 입니다(말 컴포넌트가 품종을 찾는다). */
        const WesternCatalog* findWesternCatalog() const { return isStarted() ? _pWesternCatalog.get() : nullptr; }
        /** @brief 판이 열렸으면 게임 범위의 아이템 카탈로그이고, 아니면 nullptr 입니다(말 컴포넌트가 먹이 조각을 찾는다). */
        const ItemCatalog* findItemCatalog() const { return isStarted() ? _pItemCatalog.get() : nullptr; }
        /** @brief 판이 열렸으면 플레이어의 명예 · 법 · 생존 · 사냥이고, 아니면 nullptr 입니다(클라이언트 모듈 · 감시 값이 읽는다). */
        const WesternOutlaw* findOutlaw() const { return _outlaw.findValue(); }

        // 감시 값입니다. 판을 열기 전에는 값이 없다.
        FUNCTION( Watch = "Western.Honor", Tooltip = "Honor of the western game mode on target" )
        optional<int32> findHonor() const { return _outlaw.transform( &WesternOutlaw::getHonorValue ); }
        FUNCTION( Watch = "Western.Bounty", Tooltip = "Bounty in the region of the western game mode on target" )
        optional<int32> findBounty() const { return _outlaw.transform( &WesternOutlaw::getBounty ); }
        FUNCTION( Watch = "Western.Wanted", Tooltip = "Wanted level in the region of the western game mode on target" )
        optional<int32> findWantedLevel() const { return _outlaw.transform( &WesternOutlaw::getWantedLevel ); }
        FUNCTION( Watch = "Western.PendingReports", Tooltip = "Witnesses waiting to report on the western game mode on target" )
        optional<int32> countPendingReports() const { return _outlaw.transform( &WesternOutlaw::countPendingReports ); }
        FUNCTION( Watch = "Western.Money", Tooltip = "Money in the catalog currency of the western game mode on target" )
        optional<int64> findMoney() const { return _outlaw.transform( &WesternOutlaw::getMoney ); }
        FUNCTION( Watch = "Western.SentenceDays", Tooltip = "Days left in jail on the western game mode on target (0 when free)" )
        optional<int32> findSentenceDays() const { return _outlaw.transform( &WesternOutlaw::getSentenceDays ); }
        FUNCTION( Watch = "Western.Day", Tooltip = "World clock day of the western game mode on target" )
        optional<int32> findDay() const { return _outlaw.transform( &WesternOutlaw::getDay ); }
        FUNCTION( Watch = "Western.Carcasses", Tooltip = "Carcasses held by the western game mode on target" )
        optional<int32> countCarcasses() const { return _outlaw.transform( &WesternOutlaw::getCarcassCount ); }
        FUNCTION( Watch = "Western.Pelts", Tooltip = "Pelts held by the western game mode on target" )
        optional<int32> countPelts() const { return _outlaw.transform( &WesternOutlaw::getPeltCount ); }
        FUNCTION( Watch = "Western.StaminaCore", Tooltip = "Stamina core (0..100) of the western game mode on target" )
        optional<float32> findStaminaCore() const
        {
            return _outlaw.transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getCore( WesternCore::Stamina ); } );
        }
        FUNCTION( Watch = "Western.HealthCore", Tooltip = "Health core (0..100) of the western game mode on target" )
        optional<float32> findHealthCore() const
        {
            return _outlaw.transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getCore( WesternCore::Health ); } );
        }
        FUNCTION( Watch = "Western.Raiders", Tooltip = "Raiders standing at the road ambush of the western game mode on target (0 before it is triggered)" )
        optional<int32> findRaiderCount() const { return _encounter.transform( &WesternEncounter::getAliveCount ); }
        FUNCTION( Watch = "Western.Warmth", Tooltip = "Warmth of the clothes worn on the western game mode on target" )
        optional<float32> findWarmth() const
        {
            return _outlaw.transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().computeWarmth(); } );
        }
        FUNCTION( Watch = "Western.SlowAimMarks", Tooltip = "Targets marked with dead eye (0 while it is off) on the western game mode on target" )
        optional<int32> countSlowAimMarks() const
        {
            return _outlaw.transform( []( const WesternOutlaw& outlaw )
            { return static_cast<int32>( outlaw.getSurvival().getMarks().size() ); } );
        }
        FUNCTION( Watch = "Western.SlowAimTimeScale", Tooltip = "Time scale dead eye asks of the world (1 while it is off) on the western game mode on target" )
        optional<float32> findSlowAimTimeScale() const
        {
            return _outlaw.transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getTimeScale(); } );
        }
        FUNCTION( Watch = "Western.SlowAimLevel", Tooltip = "Dead eye level (rises with hunts) of the western game mode on target" )
        optional<int32> findSlowAimLevel() const
        {
            return _outlaw.transform( []( const WesternOutlaw& outlaw )
            { return outlaw.getSurvival().getSlowAimLevel(); } );
        }

        FUNCTION( Watch = "Western.Basket", Tooltip = "Goods picked and not yet paid on the western game mode on target" )
        optional<int32> countBasket() const
        {
            return _store.transform( []( const WesternStore& store )
            { return store.getBasketItems().getTotalCount(); } );
        }
        FUNCTION( Watch = "Western.Loaded", Tooltip = "Goods loaded on the horse on the western game mode on target" )
        optional<int32> countLoaded() const
        {
            return _store.transform( []( const WesternStore& store )
            { return store.getLoadedItems().getTotalCount(); } );
        }

        FUNCTION( Watch = "Western.WeaponFouling", Tooltip = "Worst weapon fouling (0..100) on the western game mode on target" )
        optional<int32> findWeaponFouling() const { return _outlaw.transform( &WesternOutlaw::getWorstFouling ); }
        FUNCTION( Watch = "Western.Properties", Tooltip = "Businesses owned on the western game mode on target" )
        optional<int32> countProperties() const { return _outlaw.transform( &WesternOutlaw::getPropertyCount ); }

        /** @brief 지금 조종하는 주인공의 폰입니다. 없으면 nullptr 입니다. */
        const PawnComponent* findPlayerPawn() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 무법자입니다. 열리지 않았으면 멈춥니다(틱 · 상태 읽기 · 쓰기는 열린 판에서만 돈다). */
        const WesternOutlaw& requireOutlaw() const { return _outlaw.value( SW_FUNCTION_SIGNATURE ); }
        WesternOutlaw&       requireOutlaw() { return _outlaw.value( SW_FUNCTION_SIGNATURE ); }

        /** @brief 이 기수를 주인으로 둔 말 AI 를 모두 부릅니다. 틱 뒤에 돕니다. */
        void whistleHorses();
        /** @brief 곁의 행동 자리를 씁니다. 데드아이가 켜져 있으면 쓰는 대신 곁의 사냥 자리를 표시합니다. 틱 뒤에 돕니다. */
        void useInteraction();
        /** @brief 기수 곁의 가장 가까운 사람(`SocialResponseComponent`)에게 청한 말 걸기를 합니다. 틱 뒤에 돕니다. */
        void talkToNearest();
        /** @brief 가게 주인(`_shopkeeper`)이 화나지 않았는지입니다. 주인을 정하지 않은 맵은 늘 true 입니다. */
        bool isShopkeeperServing() const;
        /** @brief 데드아이를 켜고, 켜져 있으면 끄며 표시한 사냥 자리를 표시한 차례로 쏩니다. 틱 뒤에 돕니다. */
        void toggleSlowAim();
        /** @brief 탄 말이 있으면 그 말을, 아니면 기수 곁의 가장 가까운 말(`_careRange` 안)을 돌봅니다(달래기 · 솔질 · 먹이 — `WesternHorse::care`, 탄 채로는 솔질하지 않는다). 곁에 말이 없으면 아무것도 하지 않습니다. 틱 뒤에 돕니다. */
        void careForHorse();
        /** @brief 탄 말(없으면 곁의 말)을 그 곁의 다른 말과 교배합니다. */
        void breedHorse();
        /** @brief 지금 주인공의 오브젝트입니다. 주인공을 나누지 않는 맵은 `_player` 이고, 저장된 주인공이 씬에 없으면 무효 핸들입니다. */
        GameObjectHandle findPlayerHandle() const;
        /** @brief 기수로 쓸 폰 @p pawn 에 디렉터가 읽는 버튼이 모두 있는지 봅니다. 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateRiderPawn( const PawnComponent& pawn ) const;
        /** @brief 다음 주인공으로 바꿉니다(수배 · 갇힘 · 데드아이 · 탑승 중이거나 치르지 않은 장바구니가 있으면 거절). 틱 뒤에 돕니다. */
        void switchProtagonist();
        /** @brief 로컬 플레이어의 조종자를 지금 주인공의 폰에 빙의시킵니다. 틱 뒤에 돕니다. */
        void possessPlayerPawn();
        /** @brief 기수 폰이 선 자리(오브젝트의 장면 루트)입니다. 폰이나 장면이 없으면 nullptr 입니다. */
        const SceneComponent* findPlayerScene() const;
        /** @brief 기수 곁의 가장 가까운 말(`_careRange` 안)입니다. 없으면 nullptr 입니다. */
        WesternHorseComponent* findNearestHorse();
        /** @brief 기수가 탄 말(운전석의 주인)입니다. 걷고 있으면 nullptr 입니다. */
        WesternHorseComponent* findMountedHorse() const;
        /** @brief 지금 기수의 의도를 받는 폰입니다 — 탔으면 말의 폰, 걸으면 기수 폰(탄 동안 조종자가 말 폰에 빙의해 기수 폰의 버튼은 눌리지 않는다). 없으면 nullptr 입니다. @p pMount 는 `findMountedHorse` 의 결과(프레임마다 두 번 찾지 않게 호출자가 넘긴다). */
        const PawnComponent* findControlledPawn( const WesternHorseComponent* pMount ) const;
        /**
         * @brief 이 프레임에 무법자가 정한 것을 월드에 겁니다 — 월드 시간 배율(데드아이), 말들의 게임 시간, 탄 말의 총상. 틱 뒤에 돕니다.
         * @details 시간 배율은 이 씬의 세계 시계(`SceneTimeClocks`)라 월드 하나에만 걸린다(씬 · 물리 · 애니메이션이 함께 느려진다). 이 판은 월드에 플레이어가 하나라 데드아이가 곧 월드 배율이다.
         *          shortcut: 여러 플레이어가 한 월드를 나누는 온라인 판이면 한 명의 데드아이가 모두를 늦추므로 플레이어별 효과(그 폰의 이동 · 애니메이션 배율)로 내려야 한다 — 서부극 키트에는 네트워크가 없다.
         */
        void applyOutlawToWorld();
        /** @brief 보안관(`LawResponderComponent`)을 걷게 합니다. 수배가 있을 때만 마지막 확인 위치를 넘깁니다(목격 · 신고가 있어야 움직인다). */
        void moveLawmen();
        /** @brief 법이 방금 확인한 자리를 절대 자리로 적습니다. 범죄 · 시야 판정 바로 뒤에 부른다 - 다음 프레임으로 미루면 그 사이의 저장이 자리를 잃는다. */
        void recordSighting( const GameObjectManager& manager );
        /** @brief 사냥 수가 데드아이 다음 단계를 열었으면 단계를 올립니다(내리지 않는다). */
        void raiseSlowAimLevel();
        /** @brief 쓴 행동 자리의 총소리 · 소동이 닿는 거리 안의 말을 놀라게 합니다(세기 0 이면 아무것도 하지 않는다). */
        void frightenHorses( const WesternInteractionComponent& deed );
        /** @brief 수배 중이면 보안관이 기수를 보는지 법에 알립니다. 틱 뒤에 돕니다. */
        void updateLawSight();
        /** @brief 자동 플레이: 기수를 가장 가까운 빈 좌석에 태웁니다. 접속한 클라이언트의 월드에서는 태우지 않습니다. 틱 뒤에 돕니다. */
        FUNCTION( DevOnly )
        void mountNearestHorse();
        /** @brief 법 · 명예의 알림을 소리와 로그로 알립니다. */
        void reportEvents();
        /** @brief 가게 카탈로그를 읽고 지갑 · 가방을 빌려 가게를 엽니다. 가방이 없거나 가게를 못 열면 오류이고 false 입니다. */
        [[nodiscard]] bool openStore( WalletComponent& wallet, InventoryComponent* pBag );
        /** @brief 재입고 · 값을 안 치르고 나가기 · 진열 갱신입니다. 틱 뒤에 돕니다. */
        void updateStore();
        /** @brief 계산대에서 `_storeLeaveRange` 를 벗어난 바구니를 훔친 것으로 처리합니다(목격자가 있어야 신고된다). */
        void leaveStoreUnpaid( GameObjectManager& manager, const float3& position );
        /** @brief 진열대 · 계산대 · 기수 · 말의 `GoodsDisplayComponent` 에 가게의 목록을 넣습니다. */
        void refreshGoods( GameObjectManager& manager );
        /** @brief 사체를 들어 옮기는 카탈로그(`<Haul>`)면 사냥 자리마다 사체 몸이 있는지 봅니다. 없는 자리가 있으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateCarcassBodies() const;
        /** @brief 기수가 사체를 든 채 말 곁(`_careRange`)이면 그 사체를 싣습니다. 싣기를 시도했으면(가득 차 거절돼도) true 라 다른 행동 자리를 대신 쓰지 않습니다. 틱 뒤에 돕니다. */
        bool stowHeldCarcass();
        /** @brief 구성 표를 읽고 매복을 엽니다. 표 · 자리가 없거나 표의 항목이 카탈로그의 습격자가 아니면 오류이고 false 입니다. */
        [[nodiscard]] bool openEncounter();
        /** @brief 기수가 매복 자리 곁(`_encounterRange`)에 있는지입니다. */
        bool isRiderAtEncounter() const;
        /** @brief 매복의 시간을 흘리고(기수가 다가와 터진 뒤부터) 곁의 기수 체력 코어를 깎고, 선 습격자 수만큼 몸을 켭니다. 틱 뒤에 돕니다. */
        void updateEncounter();
        /** @brief 매복 곁에서 선 습격자 하나를 쓰러뜨리고 그 값을 지갑에 넣습니다. 쓰러뜨렸으면 true 입니다. 틱 뒤에 돕니다. */
        bool fightEncounter();

    private:
        PROPERTY( Category = "Data", DisplayName = "Western Data", Tooltip = "WesternCatalog XML (horse breeds, bond levels, survival)" )
        AssetRef<WesternCatalog> _westernDataPath;
        PROPERTY( Category = "Scene", DisplayName = "Player", Tooltip = "Rider object (pawn with Mount Interaction)" )
        GameObjectHandle _player{};
        PROPERTY( Category = "Control", DisplayName = "Whistle Button", Tooltip = "Intent button on the rider pawn that calls the horses" )
        hashed_string _whistleButton{};
        PROPERTY( Category = "Control", DisplayName = "Use Button", Tooltip = "Intent button on the rider pawn that does the deed at the nearest spot" )
        hashed_string _useButton{};
        PROPERTY( Category = "Control", DisplayName = "Dead Eye Button", Tooltip = "Intent button on the rider pawn that turns dead eye on, and off to fire the marked targets (the use button marks while it is on)" )
        hashed_string _deadEyeButton{};
        PROPERTY( Category = "Control", DisplayName = "Care Button", Tooltip = "Intent button on the rider pawn and on every horse pawn that calms, brushes or feeds the nearest horse (the ridden one while mounted)" )
        hashed_string _careButton{};
        PROPERTY( Category = "Input", DisplayName = "Breed Button", Tooltip = "Button that breeds the horse in use with the other horse beside it" )
        hashed_string _breedButton{};
        PROPERTY( Category = "Control", DisplayName = "Switch Button", Tooltip = "Intent button on every protagonist pawn that switches to the next protagonist; empty means this map has one protagonist" )
        hashed_string _switchButton{};
        PROPERTY( Category = "Control", DisplayName = "Care Range", Min = 0.1, Tooltip = "How near the rider must be to a horse to care for it", Units = m )
        float32 _careRange{ 2.5f };
        // shortcut: 먹이는 가방이 아니라 정한 먹이 하나를 값없이 준다(프레리 플레이어에게 가방이 없다). 코어가 비어야 먹으므로 모을 수는 없다. 가방이 붙으면 가방에서 덜어 내는 쪽으로 올린다.
        PROPERTY( Required, Category = "Control", DisplayName = "Horse Food", Tooltip = "<Item id> with a WesternFood fragment in the item catalog that the care button feeds a hungry horse" )
        CatalogKey<ItemDef> _horseFood{};
        PROPERTY( Category = "Data", DisplayName = "Weather Data", Tooltip = "Weather catalog; the weather's temperature value moves the air temperature" )
        AssetRef<WeatherCatalog> _weatherDataPath;
        PROPERTY( Category = "Outlaw", DisplayName = "Region", Tooltip = "<Region id> in the western catalog this map belongs to" )
        CatalogKey<LawRegionDef> _regionID{};
        PROPERTY( Category = "Outlaw", DisplayName = "Base Temperature", Tooltip = "Air temperature of the region before the weather" )
        float32 _regionBaseTemperature{ 20.0f };
        PROPERTY( Category = "Outlaw", DisplayName = "Seconds Per Day", Min = 1.0, Tooltip = "Real seconds of one game day", Units = s )
        Duration _dayLength{ Duration::fromSeconds( 1440 ) };
        PROPERTY( Category = "Outlaw", DisplayName = "Witness Sight Range", Min = 0.0, Tooltip = "How far witnesses see a crime or the player", Units = m )
        float32 _witnessSightRange{ 12.0f };
        PROPERTY( Category = "Outlaw", DisplayName = "Starting Money", Min = 0, Tooltip = "Money of a new game, in the catalog currency" )
        int32 _startingMoney{ 0 };
        PROPERTY( Category = "Outlaw", DisplayName = "Starting Crime", Tooltip = "<Crime id> the law already holds against the player when a new game opens (its bounty and wanted level); empty opens with a clean record" )
        CatalogKey<LawCrimeDef> _startingCrime{};
        PROPERTY( Category = "Encounter", DisplayName = "Encounter Table", Tooltip = "Who lies in wait on the road and how many (*.spawns.xml; every entry id is a <Raider> of the western catalog); empty means this map has no ambush" )
        AssetRef<SpawnTable> _encounterTable;
        PROPERTY( Category = "Encounter", DisplayName = "Encounter Site", Tooltip = "Object the ambush lies around" )
        GameObjectHandle _encounterSite{};
        PROPERTY( Category = "Encounter", DisplayName = "Encounter Range", Min = 0.1, Tooltip = "How near the site the rider triggers the ambush, is shot at and shoots back", Units = m )
        float32 _encounterRange{ 8.0f };
        PROPERTY( Category = "Encounter", DisplayName = "Encounter Seed", Min = 1 )
        uint32 _encounterSeed{ 1 };
        PROPERTY( Category = "Encounter", DisplayName = "Raider Bodies", Tooltip = "Objects turned on as the raiders standing, in standing order; more raiders than bodies stand unseen" )
        vector<GameObjectHandle> _listRaiderBody{};
        PROPERTY( Required, Category = "Sound", DisplayName = "LawEventKind Sounds", Tooltip = "Sound event per LawEventKind; an empty value is silent (every key must be written)" )
        EnumArray<LawEventKind, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Honor Tier Sound" )
        hashed_string _honorTierSound;

        PROPERTY( Category = "Store", DisplayName = "Shops", Tooltip = "Shop catalog of the town store; empty means this map has no store" )
        AssetRef<ShopCatalog> _shopDataPath;
        PROPERTY( Category = "Store", DisplayName = "Shop", Tooltip = "Shop id in the shop catalog" )
        hashed_string _shopID{};
        PROPERTY( Category = "Store", DisplayName = "Unpaid Crime", Tooltip = "<Crime id> committed when goods leave the store unpaid" )
        CatalogKey<LawCrimeDef> _unpaidCrime{};
        PROPERTY( Category = "Store", DisplayName = "Leave Range", Min = 0.1, Tooltip = "Farther than this from the counter counts as leaving the store", Units = m )
        float32 _storeLeaveRange{ 8.0f };
        PROPERTY( Category = "Store", DisplayName = "Shopkeeper", Tooltip = "Object with a Social Response; while angry the counter refuses to sell" )
        GameObjectHandle _shopkeeper{};
        PROPERTY( Required, Category = "Control", DisplayName = "Social Buttons", Tooltip = "Intent button on the rider pawn per SocialVerb (every key must be written)" )
        EnumArray<SocialVerb, hashed_string> _arrSocialButton;

        PROPERTY( CustomState )
        optional<WesternOutlaw> _outlaw;
        PROPERTY( CustomState )
        optional<WesternStore> _store;
        PROPERTY( CustomState )
        optional<WesternEncounter>    _encounter;
        BoundAssetRef<SpawnTable>     _pEncounterTable; ///< 매복의 감독이 빌려 쓴다
        BoundAssetRef<WesternCatalog> _pWesternCatalog;
        BoundAssetRef<ItemCatalog>    _pItemCatalog; ///< 음식 · 옷 · 사냥 무기 조각(게임 범위의 아이템 카탈로그)
        BoundAssetRef<ShopCatalog>    _pShopCatalog;
        PROPERTY( Transient )
        vector<LawEvent> _listLawEvent; ///< `reportEvents` 의 임시 목록(용량만 넘긴다)
        PROPERTY( Transient )
        vector<ReputationEvent> _listHonorEvent; ///< `reportEvents` 의 임시 목록(용량만 넘긴다)
        PROPERTY( Transient )
        vector<LawWitness> _listWitness; ///< `updateLawSight` 가 프레임마다 다시 채우는 목격자 목록(용량을 다시 쓴다 — 상태가 아니다)
        PROPERTY( Transient )
        vector<SocialVerb> _listRequestedVerb; ///< 이번 프레임에 누른 말 걸기 모두(틱 뒤에 차례로 쓴다)
        PROPERTY( RuntimeState )
        float3 _lastKnownPosition{}; ///< 법이 마지막으로 확인한 자리(절대 자리)
        PROPERTY( RuntimeState )
        uint8 _bPositionKnown{ SW_FALSE };
        PROPERTY( Transient )
        float32 _frameSeconds{ 0.0f }; ///< 이번 프레임의 게임 시간(초, 틱 뒤의 보안관 걷기가 읽는다)
        PROPERTY( Transient )
        uint8 _bAutoMountRequested : 1; ///< 자동 플레이가 기수를 태우라고 한 번 청했다
        PROPERTY( Transient )
        uint8 _bGoodsDirty : 1; ///< 진열 메시를 다시 맞춰야 한다
        PROPERTY( Transient )
        uint8                  _bPossessDirty : 1; ///< 불러온 주인공의 폰에 조종자를 다시 빙의시켜야 한다
        [[maybe_unused]] uint8 _reserved      : 5;

        PROPERTY( Interface = IWantedLevelSource )
        WantedLevelPort<WesternGameModeComponent> _wantedLevelPort{ *this };
    };
} // namespace sw
