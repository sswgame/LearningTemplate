/**
 * @file AdventureGameModeComponent.h
 * @brief 액션 어드벤처 키트(`Game_ActionAdventure`)의 디렉터 — 플레이어를 지역 사이로 걷게 하고(입력 명령), 지역에 들어서면 진행 규칙(`AdventureCampaign`)을 돌리고,
 *        봉화 · 야영지를 쓰게 하고, 퀘스트 보상을 주고, 자동 저장에 지역 이동 · 보스 앞 · 체크포인트를 알립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트의 `AdventureCampaign` · `AdventureRegionCatalog`)을 들고 씬과 잇는다. 입력 읽기 · 모습은 클라이언트 모듈
 *          (`Game_Client_ActionAdventure` 의 `AdventureViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          지역 전투는 이 디렉터가 돌리지 않는다. 전투 키트를 섞는 것은 게임이다. 전투를 도는 쪽은 같은 오브젝트의 뒤에 붙어 기다리는 전투(`getPendingEncounter`)를 열고(`openEncounter` —
 *          게이트가 닫힌다) 피해(`applyPlayerDamage`) · 보스 앞(`announceBoss`) · 클리어(`finishEncounter`)를 알린다. 도는 쪽이 없으면 게이트는 닫히지 않는다(탐험만 한다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCampaign.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCooking.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureDungeonCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureElementGrid.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRelicState.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureShadowWorld.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureWorldMap.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleCatalog.h"
#include "Game/Framework/Runtime/Character/AI/Schedule/ScheduleSimulation.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Health/HealthStateMachine.h"
#include "Game/Framework/Runtime/Character/Movement/FacingDirection.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Quest/QuestLog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameStateComponent;
    class QuestCatalog;
    class WalletComponent;

    /** @brief 플레이어 입력 한 걸음치입니다(이동 축 + 이번 프레임에 누른 행동). */
    struct AdventurePlayerCommand
    {
        float2 _move{ 0.0f, 0.0f };
        bool   _bUse{ false };           ///< 봉화 켜기 · 야영지에서 쉬기
        bool   _bCook{ false };          ///< 야영지 냄비에서 가방의 재료로 요리해 먹기
        bool   _bTorch{ false };         ///< 바라보는 앞 칸의 풀에 횃불을 댄다
        bool   _bPowerNext{ false };     ///< 다음 유물 능력으로 넘긴다
        bool   _bPowerUse{ false };      ///< 고른 유물 능력을 쓴다(`AdventureRelicState`)
        bool   _bStow{ false };          ///< 지닌 장비를 넣거나 꺼낸다(벼락 피하기)
        bool   _bSwapOrbReward{ false }; ///< 증표로 받을 그릇을 하트 ↔ 지구력으로 바꾼다
        bool   _bSprint{ false };        ///< 누르고 있는 동안 질주한다(전투 중에는 대시가 대신한다)
        bool   _bSense{ false };         ///< 누르고 있는 동안 변한 모습이 냄새 자국을 본다(`AdventureShadowFragmentDef::_listTrail`)
    };

    /**
     * @class AdventureGameModeComponent
     * @brief 지역을 걷는 액션 어드벤처 한 판입니다. 같은 오브젝트의 월드 상태(`GameStateComponent`, 맨 앞, 깃발)와 플레이어 상태 오브젝트(`_playerState` — 조종자)의 퀘스트 일지(`QuestLogComponent`)를 열고 지갑(`WalletComponent`)을 쓴다.
     * @details 지역 표(`AdventureRegionCatalog`) · 퀘스트(`QuestCatalog`)는 게임 기능 `ActionAdventure` 가 미니게임 범위에 건 것을 같이 쥔다(확장 팩이 층으로 항목을 더한다).
     *          - 걷기: 지역 밖으로는 나가지 못한다(지역이 땅이다). 전투가 열린 동안에는 그 지역 경계 안에 묶인다(게이트가 닫힌다).
     *          - 지역 진입: 진행 규칙에 알리고 자동 저장에 지역 이동을 알린다. 깨지 않은 전투가 있으면 기다리는 전투로 둔다.
     *          - 쓰기: 곁의 봉화를 켜거나(퀘스트 `Light`), 곁의 야영지에서 쉰다(체력을 채우고 일어설 지역 · 자동 저장 체크포인트). 전투 중에는 쓰지 못한다.
     *          - 요리: 야영지 곁에서 요리 명령을 받으면 가방의 재료(`AdventureIngredient`)로 냄비(`AdventureCooking` · 레시피 카탈로그)를 채워 요리하고 바로 먹는다 — 체력이 차고 효과(`_guardEffect` 는 받는 피해를 줄인다)가 시간 동안 남는다.
     *          - 풀밭: 설정한 사각(`_grassMin` ~ `_grassMax`)은 화학 격자(`AdventureElementGrid`)의 풀이다. 횃불 명령은 바라보는 앞 칸에 불을 붙이고, 불은 옮겨 붙어 타고 사라진다. 타는 칸에 선 플레이어는 격자 걸음마다 피해를 입는다. 지역의 `<Cell>` 은 그 칸을 금속 · 물로 바꾸고, 전기가 흐르는 칸에 선 플레이어도 같은 피해를 입는다.
     *          - 지구력: 질주 · 수영 · 바위와 얼음 기둥 기어오르기 · 활공이 지구력을 쓴다. 다하면 걷거나 떨어지고, 물에서는 피해를 입고 마지막으로 선 물가로 돌아온다.
     *            타는 풀 칸의 상승 기류는 몸을 띄우고(떠 있는 동안은 불에 데지 않는다), 벗어나면 활공하며 내려온다.
     *          - 벼락: 폭풍 동안 가방의 `Metal` 태그 장비를 꺼내 두었거나 금속을 들었으면 불꽃이 튄 뒤 벼락이 플레이어를 친다. 장비를 넣으면 놓인 금속을 친다.
     *          - 겹세계: 거울 능력은 빛 세계의 틈 곁에서 어둠으로, 어둠에서는 그 자리의 빛 세계로 넘긴다(`AdventureShadowWorld`). 한쪽 겹에만 선 벽이 걷기를 막고, 어둠의 공기는 등불 밖에서 체력을 깎고,
     *            부적 깃발 없이 들어간 모습은 거울 말고는 능력을 쓰지 못한다. 쓰러지면 빛 세계에서 일어선다.
     *            거울 없는 판은 `_bUseCrossesPortal` 로 틈에서 쓰기를 눌러 넘는다. 어둠의 조각(`_listFragment`)을 걸어서 다 모으면 부적 깃발이 켜져 제 모습을 찾고,
     *            변한 모습은 쓰기를 누르고 있는 동안 조각으로 이어지는 냄새 자국을 본다.
     *          - 월드 지도: 방 그래프(`AreaGraph`)는 지역에 들어설 때 방문하고, 봉화는 탑(`AdventureWorldMap`)이라 켜면 그 지역의 방이 드러난다. 전투 지역은 사당이라 들어서면 찾고 깨면 증표를 받으며,
     *            증표는 야영지에서 쉴 때 하트 그릇이나 지구력 그릇(증표 보상 바꾸기 명령으로 고른다)으로 바뀐다. 방 그래프와 지도는 판마다 공유 에셋의 사본이라 에셋을 바꾸지 않는다.
     *          - 던전: 전투를 깬 지역에서 쓰기를 누르면 같은 id 의 던전(`AdventureDungeonState`)의 닫힌 상자를 차례로 연다. 지도 상자는 던전 지역의 방을 드러내고 나머지는 보상이 된다.
     *            곁에 장치(`<Device>`)가 있으면 상자보다 먼저 그것을 쓴다 — 장치의 도구 플래그(연 상자 · 푼 발판이 켠 것)가 있어야 움직이고, 던전의 회로가 걸음마다 돌아 풀린 장치의 플래그를 켠다(`<Barrier needs>` 가 그 플래그로 열린다).
     *          - 쓰러지면 전투가 닫히고 일어설 지역의 자리에서 체력을 채워 일어선다. 그 지역의 전투는 깨지 않은 채로 남는다. 쓰러짐 플래그(`_fallFlag`)를 적었으면 쓰러질 때마다 하나 오른다(목표 디렉터가 그 수로 판을 지게 한다).
     *          - 자동 저장 요청은 게임 스레드에서 낸다(틱 뒤 플러시) — 관리자는 게임 스레드 전용이다.
     *          - 불러온 판의 지역이 지금 표에 없으면(확장 팩을 끈 판) 플레이어를 일어설 지역(없으면 시작 지역)으로 옮긴다 — 판은 이어진다.
     *          카메라는 `FollowCameraComponent` 가 `tryGetCameraFocus` 로 따라간다.
     */
    REFLECT( Category = "ActionAdventure", DisplayName = "Adventure Game Mode",
             Tooltip = "Runs an action adventure: regions, beacons, camps, quest rewards and autosave hooks; region fights are run by another game mode behind it on the same object" )
    class SW_KIT_API AdventureGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( AdventureGameModeComponent );

        static constexpr StateFormatDesc kStateFormat{ "VLDR" };

        explicit AdventureGameModeComponent( GameObject& owner );
        ~AdventureGameModeComponent() override;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /**
         * @brief 이번 프레임의 플레이어 입력을 넘깁니다. 다음 규칙 걸음(`updateGame`)이 걷기 · 쓰기 · 요리로 씁니다.
         * @details 이동은 마지막 값으로 덮고, 쓰기 · 요리 누름은 걸음이 쓸 때까지 모은다(한 걸음 사이에 들어온 누름을 잃지 않는다).
         * @return 판이 열렸으면 true 입니다. 아니면 받지 않고 false 입니다.
         */
        [[nodiscard]] bool submitPlayerInput( const AdventurePlayerCommand& command );

        // ---- 전투를 도는 쪽의 명령(틱 뒤 게임 스레드) ----
        /** @brief 지금 지역에 들어서며 기다리게 된 전투의 지역입니다(열기 전). 없으면 빈 이름입니다. */
        const hashed_string& getPendingEncounter() const { return _pendingEncounter; }
        /** @brief 전투가 열린 지역입니다(게이트가 닫혔다). 열린 전투가 없으면 빈 이름입니다. */
        const hashed_string& getEncounterRegion() const { return _encounterRegion; }
        /** @brief 기다리는 전투를 열고 그 지역을 돌려줍니다(게이트가 닫힌다). 기다리는 전투가 없거나 표에서 빠졌으면 nullptr 입니다. */
        [[nodiscard]] const AdventureRegionDef* openEncounter();
        /** @brief 열린 전투의 보스가 곧 나옵니다 — 자동 저장에 보스 앞을 알립니다. */
        void announceBoss();
        /** @brief 4분의 1 하트 단위 피해입니다. 이번에 쓰러졌으면 true 이고, 전투를 닫고 일어설 지역의 자리에서 일어서 있습니다. */
        [[nodiscard]] bool applyPlayerDamage( int32 quarters );
        /** @brief 개발 명령의 입구입니다. 쓰러졌는지는 명령의 성공 · 실패가 아니라 감시 값으로 본다. */
        FUNCTION( DevCommand = "adventure.hurt", Tooltip = "Damage the player by this many quarter hearts" )
        void hurtPlayer( int32 quarters ) { (void)applyPlayerDamage( quarters ); }
        /** @brief 4분의 1 하트 단위로 회복합니다(처형 회복). 가득 찬 몫은 버립니다. */
        void healPlayer( int32 quarters ) { (void)_campaign.getVitals().heal( quarters ); }
        /** @brief 걷기 속도 배율입니다(듣기 모드의 감속). 부르는 쪽이 걸음마다 다시 정합니다. */
        void setMoveSpeedScale( float32 scale ) { _moveSpeedScale = scale; }
        /** @brief 열린 전투를 깼습니다. 클리어 깃발 · 퀘스트(`Clear` · `Defeat`)를 알리고 그 보상까지 준 뒤 게이트를 엽니다. 열린 전투가 없으면 아무것도 하지 않습니다. */
        void finishEncounter();
        /** @brief 깨지 않고 열린 전투를 닫습니다(전투 지역이 다시 읽은 표에서 빠진 때). 다시 들어서면 다시 기다린다. */
        void cancelEncounter() { _encounterRegion = hashed_string{}; }
        /**
         * @brief 쓰러뜨린 몬스터의 처치 보상 한 줄(`gold` · `heart` · 가방의 아이템 id)을 줍니다 — 몬스터 표는 전투 키트의 것이라 전투를 도는 쪽이 `drop` 목록을 한 항목씩 넘긴다.
         * @param sourceID 경고에 붙일 몬스터 종 id 입니다. 지갑이 없으면(판이 열리지 않음) 주지 않는다. 아이템은 가방에 다 들어가지 않으면 경고하고 넘치는 몫을 버린다.
         */
        void grantReward( const hashed_string& rewardID, int32 amount, const hashed_string& sourceID );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 쥔 지역 표입니다. 판을 열기 전에는 nullptr 입니다. */
        const AdventureRegionCatalog* findRegions() const { return _pRegions.get(); }
        /** @brief 쥔 던전 표입니다(뷰가 장치의 자리를 그린다). 판을 열기 전에는 nullptr 입니다. */
        const AdventureDungeonCatalog* findDungeonCatalog() const { return _pDungeonCatalog.get(); }
        const float2&                  getPlayerPosition() const { return _playerPosition; }
        /** @brief 마지막 이동 명령의 축입니다(걸음이 이 값으로 걷는다). 전투를 도는 쪽이 주목 입력(옆걸음 · 회피 방향)으로 읽는다. */
        const float2& getCommandMove() const { return _commandMove; }
        /** @brief 걷기 밖의 이동(주목 회피의 옆 뛰기 · 공중제비)을 벽 · 지역 판정을 지나 더합니다. 판이 열려 있지 않으면 아무것도 하지 않습니다. */
        void            shovePlayer( const float2& offset );
        FacingDirection getFacing() const { return _facing; }
        FUNCTION( Watch = "Adventure.MapAreas", Tooltip = "Rooms of the area graph shown on the map" )
        int32 getDiscoveredAreaCount() const;
        FUNCTION( Watch = "Adventure.Orbs", Tooltip = "Shrine orbs not yet exchanged for a heart container" )
        int32 getOrbCount() const { return _worldMap.has_value() ? _worldMap->getOrbCount() : 0; }
        FUNCTION( Watch = "Adventure.BurningCells", Tooltip = "Cells of the grass patch that are burning" )
        int32 getBurningCount() const { return _elements.has_value() ? _elements->countBurning() : 0; }
        /** @brief 풀밭의 화학 격자입니다. 판을 열기 전에는 nullptr 입니다. 격자 (0, 0) 칸의 모서리는 `getGrassMin` 이고 칸 한 변은 `getElementCellSize` 입니다. */
        const AdventureElementGrid* findElements() const { return _elements.findValue(); }
        const float2&               getGrassMin() const { return _grassMin; }
        const float2&               getGrassMax() const { return _grassMax; }
        float32                     getElementCellSize() const { return _elementCellSize; }
        FUNCTION( Watch = "Adventure.PlayerX", Tooltip = "Adventure player plane X (m)" )
        float32 getPlayerX() const { return _playerPosition._x; }
        FUNCTION( Watch = "Adventure.PlayerZ", Tooltip = "Adventure player plane Z (m)" )
        float32 getPlayerZ() const { return _playerPosition._y; }
        FUNCTION( Watch = "Adventure.Health", Tooltip = "Adventure player health in quarter hearts" )
        int32 getHealthQuarters() const { return _campaign.getVitals().computeHealthQuarters(); }
        FUNCTION( Watch = "Adventure.Hearts", Tooltip = "Adventure player heart containers" )
        int32 getHeartCount() const { return _campaign.getVitals().getHeartCount(); }
        FUNCTION( Watch = "Adventure.Stamina", Tooltip = "Adventure player stamina left" )
        float32 getStamina() const { return _campaign.getVitals().getStamina(); }
        FUNCTION( Watch = "Adventure.StaminaMax", Tooltip = "Adventure player stamina wheel size, vessels included" )
        float32 getStaminaMax() const { return _campaign.getVitals().getStaminaMax(); }
        FUNCTION( Watch = "Adventure.Altitude", Tooltip = "Height of the player above the ground (m): climbing, updrafts, gliding, ceilings" )
        float32 getAltitude() const { return _relicState.getAltitude(); }
        FUNCTION( Watch = "Adventure.Gliding", Tooltip = "1 while an updraft or the glide after it holds the player in the air" )
        int32 getGlidingValue() const { return _relicState.isGliding() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.OrbReward", Tooltip = "Vessel the shrine orbs are exchanged for at a camp" )
        optional<string> getOrbRewardName() const;
        FUNCTION( Watch = "Adventure.Falls", Tooltip = "Times the adventure player fell this game" )
        int32 getFallCount() const { return _fallCount; }
        // ---- 유물 능력(클라이언트 모듈 · 전투를 도는 쪽 · 감시 값) ----
        const AdventureRelicState& getRelicState() const { return _relicState; }
        const AdventureRelicRules& getRelicRules() const { return _relicRules; }
        /** @brief 주민 수와 지금 시각의 평면 자리입니다(일정 `*.schedules.xml` 의 NPC). */
        int32  getVillagerCount() const { return _villagers.getNPCCount(); }
        float2 computeVillagerPosition( int32 villagerIndex ) const
        {
            const float3 position = _villagers.getNPCView( villagerIndex )._location._position;
            return float2{ position._x, position._z };
        }
        /** @brief 무기에 합친 재료가 더하는 피해입니다(전투를 도는 쪽이 읽는다). */
        FUNCTION( Watch = "Adventure.FuseBonus", Tooltip = "Weapon damage added by the fused material" )
        int32 computeWeaponFuseBonus() const { return _relicState.computeFuseBonus( _relicRules ); }
        FUNCTION( Watch = "Adventure.Power", Tooltip = "Selected relic power" )
        optional<string> getPowerName() const;
        FUNCTION( Watch = "Adventure.Mask", Tooltip = "Mask worn by the player" )
        optional<string> getMaskName() const;
        FUNCTION( Watch = "Adventure.HeldProp", Tooltip = "Id of the prop the magnet holds (empty: none)" )
        optional<string> getHeldPropName() const { return string( _relicState.getHeldProp().c_str() ); }
        FUNCTION( Watch = "Adventure.FrozenProp", Tooltip = "Id of the prop stopped in time (empty: none)" )
        optional<string> getFrozenPropName() const { return string( _relicState.getFrozenProp().c_str() ); }
        FUNCTION( Watch = "Adventure.PropX", Tooltip = "Plane X (m) of the prop given as key" )
        optional<float32> findPropX( const hashed_string& propID ) const;
        FUNCTION( Watch = "Adventure.NpcX", Tooltip = "Plane X (m) of the villager given as key at the current time of day" )
        optional<float32> findNPCPositionX( const hashed_string& npcID ) const;
        FUNCTION( Watch = "Adventure.PropsBroken", Tooltip = "Rocks and ice pillars broken by bombs" )
        int32 getBrokenPropCount() const { return _relicState.getBrokenCount(); }
        FUNCTION( Watch = "Adventure.Pillars", Tooltip = "Ice pillars standing on water" )
        int32 getPillarCount() const { return _relicState.countPillar(); }
        FUNCTION( Watch = "Adventure.Riding", Tooltip = "1 while riding an attached device" )
        int32 getRidingValue() const { return _relicState.isRiding() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Copies", Tooltip = "Objects summoned by copying" )
        int32 getCopyCount() const { return _relicState.getCopyCount(); }
        FUNCTION( Watch = "Adventure.High", Tooltip = "1 while above a ceiling" )
        int32 getHighValue() const { return _relicState.isHigh() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.SurfCharges", Tooltip = "Shield surfs left before the shield wears out" )
        int32 getSurfCharges() const { return _relicState.getSurfCharges(); }
        FUNCTION( Watch = "Adventure.Night", Tooltip = "1 during the night half of the day" )
        int32 getNightValue() const { return _relicState.isNight( _relicRules ) ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Day", Tooltip = "Day of the current time loop, from 0" )
        int32 getDay() const { return _relicState.getDay(); }
        FUNCTION( Watch = "Adventure.Loops", Tooltip = "Times the days ran out and the world returned to the first day" )
        int32 getLoopCount() const { return _relicState.getLoopCount(); }
        FUNCTION( Watch = "Adventure.Storm", Tooltip = "1 while the storm song holds" )
        int32 getStormValue() const { return _relicState.isStorming() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Sparks", Tooltip = "1 while sparks warn that lightning will strike the carried metal" )
        int32 getSparkValue() const { return _relicState.isSparking() ? 1 : 0; }
        /** @brief 장비를 넣어 두었는지입니다(전투를 도는 쪽은 맨손으로 친다). */
        FUNCTION( Watch = "Adventure.Stowed", Tooltip = "1 while the player keeps the gear put away" )
        int32 getStowedValue() const { return _relicState.isStowed() ? 1 : 0; }
        // ---- 겹세계(클라이언트 모듈 · 감시 값) ----
        const AdventureShadowWorld&      getShadowWorld() const { return _shadowWorld; }
        const AdventureShadowWorldRules& getShadowRules() const { return _shadowRules; }
        FUNCTION( Watch = "Adventure.World", Tooltip = "World layer the adventure player is in (Light, Shadow)" )
        optional<string> getWorldLayerName() const;
        FUNCTION( Watch = "Adventure.Transformed", Tooltip = "1 while the player entered the shadow world without the charm and cannot use powers" )
        int32 getTransformedValue() const { return _shadowWorld.isTransformed() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.ReturnPortal", Tooltip = "1 while the mirror left a portal back into the shadow world" )
        int32 getReturnPortalValue() const { return _shadowWorld.hasReturnPortal() ? 1 : 0; }
        FUNCTION( Watch = "Adventure.Fragments", Tooltip = "Shadow world fragments collected this game" )
        int32 getCollectedFragmentCount() const { return _shadowWorld.getFragmentCount(); }
        /** @brief 변한 모습이 쓰기를 누르고 있어 냄새 자국을 보는 중이면 true 입니다(뷰가 자국을 그린다). */
        bool isSenseActive() const { return _bSenseHeld == SW_TRUE && _shadowWorld.isTransformed(); }

        const hashed_string& getCurrentRegion() const { return _currentRegion; }
        const hashed_string& getRespawnRegion() const { return _campaign.getRespawnRegion(); }
        /** @brief 지금 지역 id 입니다. 디렉터는 씬에 하나라 씬에 둘이면 값이 없다(번호가 작은 쪽을 고르지 않는다, `findUnique`). */
        FUNCTION( Watch = "Adventure.Region", Tooltip = "Region id the adventure player stands in" )
        optional<string> findUniqueCurrentRegion() const;
        /** @brief 쓰러진 뒤 일어설 지역 id 입니다. 씬에 디렉터가 둘이면 값이 없다(`findUniqueCurrentRegion` 과 같다). */
        FUNCTION( Watch = "Adventure.Respawn", Tooltip = "Region id the adventure player rises in after a fall" )
        optional<string> findUniqueRespawnRegion() const;

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateGame( GameSeconds frameTime ) override;
        void               onFlush( GameObjectManager& manager, bool bRespawnViews ) override;
        bool               hasPendingSpawn() const override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 몸의 걸음입니다 — 지구력 행동(질주 · 수영 · 기어오르기 · 활공)을 골라 걷고, 지구력을 쓰고, 높이를 바꿉니다. */
        void updateBody( GameSeconds frameTime, const AdventureRegionCatalog& regions, GameStateComponent& state );
        /**
         * @brief 이동 축 @p move 로 걷습니다. 지역 밖(전투 중이면 그 지역 밖)으로는 가지 않는다.
         * @return 바위 · 얼음 기둥에 막혀 그 자리면 true 입니다(기어오른다).
         */
        [[nodiscard]] bool movePlayer( const float2& move, float32 deltaTime, const AdventureRegionCatalog& regions, GameStateComponent& state );
        /** @brief 걷기와 같은 벽 · 지역 판정으로 @p offset 만큼 옮깁니다(보는 쪽은 그대로). `movePlayer` 와 같은 반환입니다. */
        [[nodiscard]] bool movePlayerBy( const float2& offset, const AdventureRegionCatalog& regions, GameStateComponent& state );
        /** @brief 평면 자리 @p position 이 물(씬의 못 · 원소 격자의 물 칸)인지입니다. */
        bool isWaterAt( const float2& position ) const;
        /** @brief 플레이어를 @p position 에 내려놓습니다(시작 · 귀환 · 일어서기 · 불러온 판 옮기기). */
        void placePlayer( const float2& position );
        /** @brief 지금 자리의 지역이 바뀌었으면 진입을 처리합니다. */
        void updateRegion( const AdventureRegionCatalog& regions, GameStateComponent& state, QuestLog& questLog );
        /** @brief 틈 곁이면(`_bUseCrossesPortal`) 겹을 넘고, 아니면 곁의 봉화를 켜거나 야영지에서 쉽니다. */
        void interactWithSite( const AdventureRegionDef& region, GameStateComponent& state, QuestLog& questLog );
        /** @brief 곁의 야영지 냄비에서 가방의 재료로 요리하고 바로 먹습니다(회복 + 효과). */
        void cookAtCamp( const AdventureRegionDef& region );
        /** @brief 요리 효과의 남은 시간을 줄이고 끝나면 지웁니다. */
        void updateDish( float32 deltaTime );
        /** @brief 풀밭 격자를 설정과 지역의 `<Cell>` 로 짓습니다. 설정이 범위 밖이거나 칸이 격자 밖이면 비어 있습니다(오류를 남긴다). */
        [[nodiscard]] optional<AdventureElementGrid> makeElementGrid() const;
        /** @brief 평면 자리 @p position 이 든 풀밭 칸입니다. 풀밭 밖이면 비어 있습니다. */
        [[nodiscard]] optional<int2> findElementCell( const float2& position ) const;
        /** @brief 바라보는 앞 칸에 불을 붙입니다. */
        void torchAhead();
        /** @brief 고른 유물 능력을 쓰고, 판 상태 밖에 미치는 결과(불 · 물 · 피해 · 귀환 · 겹 넘기)를 적용합니다. 부적 없이 어둠에 들어온 모습은 거울만 씁니다. */
        void usePower( const AdventureRegionCatalog& regions, GameStateComponent& state );
        /** @brief 겹세계의 걸음 — 닿은 조각을 모으고(다 모으면 부적 깃발), 어둠의 공기 피해를 주고, 어둠 깃발(`_shadowFlag`)을 지금 겹에 맞춥니다. */
        void updateShadowWorld( float32 deltaTime, GameStateComponent& state );
        /** @brief 겹을 넘고 결과를 로그에 남깁니다(거울 능력 · 틈에서의 쓰기). */
        void shiftWorld( const GameStateComponent& state );
        /** @brief 유물의 걸음(벼락 · 시간 순환)과 발판 퍼즐을 적용합니다. */
        void updateRelicState( float32 deltaTime, const AdventureRegionCatalog& regions, GameStateComponent& state );
        /** @brief 곁의 주민에게 말을 겁니다. 곁에 없으면 false 입니다. */
        [[nodiscard]] bool greetNPC();
        /** @brief 주민 일정을 유물 시각에 맞춥니다. 시각이 되돌아갔으면(곡 · 불러오기) 처음부터 다시 세웁니다. */
        void updateVillagers();
        /** @brief 지금 유물 시각에서 일정을 새로 세웁니다. */
        [[nodiscard]] bool restartVillagers();
        /** @brief 바라보는 쪽의 단위 벡터입니다. */
        float2 computeForward() const;
        /** @brief 가방에 `Metal` 태그 아이템이 있으면 true 입니다(넣어 두었는지는 `AdventureRelicState` 가 본다). */
        bool hasMetalGear() const;
        /** @brief 격자를 시간만큼 진행하고 알림을 비웁니다. 타거나 전기가 흐르는 칸에 선 플레이어는 걸음마다 피해를 입습니다. */
        void updateElements( GameSeconds frameTime );
        /** @brief 탑 · 사당 진행과 던전 진행을 공유 에셋에서 새로 짓습니다(처음 판과 저장을 읽을 때). 에셋 자체는 바꾸지 않는다. */
        [[nodiscard]] optional<AdventureWorldMap>     makeWorldMap() const;
        [[nodiscard]] optional<AdventureDungeonState> makeDungeonState() const;
        /** @brief 서 있는 자리의 방을 처음 들어서면 방문합니다(방문 · 이웃 방 발견). 방은 지역 안에서도 나뉘므로 걸음마다 본다. */
        void visitArea();
        /** @brief 들어선 지역이 사당이면 찾습니다. */
        void discoverRegionShrine( const AdventureRegionDef& region );
        /** @brief 야영지에서 쉴 때 증표를 고른 그릇(`_orbReward`)으로 바꿉니다. */
        void exchangeOrbsAtCamp();
        /** @brief 전투를 깬 지역이 사당이면 마치고 증표를 받습니다. */
        void completeShrine( const AdventureRegionDef& region );
        /** @brief 전투를 깬(또는 전투 없는) 지역에서 같은 id 의 던전의 곁 장치를 쓰거나, 곁에 장치가 없으면 닫힌 상자를 하나 엽니다. */
        void searchRuins( const AdventureRegionDef& region, GameStateComponent& state );
        /** @brief 던전의 장치 회로를 시간만큼 돌리고(풀린 장치의 플래그가 켜진다) 알림을 비웁니다. */
        void updateDungeonState( GameSeconds frameTime, GameStateComponent& state );
        /** @brief 쌓인 퀘스트 알림을 보상으로 바꿉니다. */
        void applyQuestEvents( QuestLog& questLog, WalletComponent& wallet );
        /** @brief 쓰러졌습니다. 전투를 닫고 일어설 지역의 자리에서 일어섭니다. */
        void handlePlayerDowned( const AdventureRegionCatalog& regions );
        /** @brief 불러온 판이 지금 표에 없는 지역을 가리키면 일어설 자리로 옮깁니다. */
        void reconcileWithRegions( const AdventureRegionCatalog& regions );
        /** @brief 씬의 디렉터가 이것 하나뿐이면 true 입니다(둘이면 `findUnique` 가 오류를 남긴다). */
        bool isUniqueInScene() const;

    private:
        PROPERTY( Category = "Start", DisplayName = "Start Region", Tooltip = "Region id (*.regions.xml) a new game starts in, at its respawn point" )
        CatalogKey<AdventureRegionDef> _startRegion{};
        PROPERTY( Category = "Player", DisplayName = "Move Speed", Min = 0.0, Units = "m/s" )
        float32 _moveSpeed{ 6.0f };
        PROPERTY( Category = "Player", DisplayName = "Sprint Speed Scale", Tooltip = "Walking speed multiplier while sprinting; sprinting spends stamina", Min = 1.0 )
        float32 _sprintSpeedScale{ 1.5f };
        PROPERTY( RuntimeState )
        float32 _moveSpeedScale{ 1.0f };
        PROPERTY( Category = "Player", DisplayName = "Use Radius", Tooltip = "How near a beacon or camp the use command reaches", Min = 0.1, Units = m )
        float32 _useRadius{ 1.5f };
        PROPERTY( Category = "Player", DisplayName = "Vitals" )
        AdventureVitalsRules _vitalsSettings{};
        PROPERTY( Category = "Player", DisplayName = "Fall Flag", Tooltip = "Flag that goes up by one each time the player falls; empty counts nothing (a Match Goal Game Mode can lose on it)" )
        FlagName _fallFlag{};
        PROPERTY( Required, Category = "Cooking", DisplayName = "Guard Effect", Tooltip = "Dish effect id (*.cooking.xml) that lowers the damage the player takes by its tier, down to one quarter heart" )
        hashed_string _guardEffect{};
        PROPERTY( Required, Category = "Elements", DisplayName = "Grass Min", Tooltip = "Plane corner (x, z) of the grass patch a spark sets on fire", Units = m )
        float2 _grassMin{};
        PROPERTY( Required, Category = "Elements", DisplayName = "Grass Max", Tooltip = "Opposite plane corner of the grass patch; its size is a whole number of cells", Units = m )
        float2 _grassMax{};
        PROPERTY( Category = "Elements", DisplayName = "Cell Size", Min = 0.1, Units = m )
        float32 _elementCellSize{ 1.0f };
        PROPERTY( Required, Category = "Elements", DisplayName = "Element Table", Tooltip = "Element rules of the grass patch (*.elements.xml): burn and spread steps, melting and conduction" )
        AssetRef<ElementRuleCatalog> _elementTablePath;
        PROPERTY( Category = "Elements", DisplayName = "Wind X", Tooltip = "Fire spreads toward this side of the grid (-1, 0, 1); 0 on both axes means no wind", Min = -1, Max = 1 )
        int32 _windX{ 0 };
        PROPERTY( Category = "Elements", DisplayName = "Wind Z", Min = -1, Max = 1 )
        int32 _windZ{ 0 };
        PROPERTY( Category = "Elements", DisplayName = "Burn Damage", Tooltip = "Quarter hearts a player standing in a burning cell loses each grid step", Min = 0 )
        int32 _burnQuarters{ 1 };
        PROPERTY( Category = "Relics", DisplayName = "Relic Rules" )
        AdventureRelicRules _relicRules{};
        PROPERTY( Category = "Relics", DisplayName = "Water Min", Tooltip = "Plane corner (x, z) of the pond ice pillars rise from; equal corners mean no water", Units = m )
        float2 _waterMin{ 0.0f, 0.0f };
        PROPERTY( Category = "Relics", DisplayName = "Water Max", Tooltip = "Opposite corner of the pond", Units = m )
        float2 _waterMax{ 0.0f, 0.0f };
        PROPERTY( Category = "Shadow World", DisplayName = "Shadow World Rules", Tooltip = "Portals, lamps and one-layer walls of the light and shadow worlds; no portals means the mirror does nothing" )
        AdventureShadowWorldRules _shadowRules{};
        PROPERTY( Required, Category = "World", DisplayName = "Area Data", Tooltip = "Area graph of the rooms (areas.xml), rectangles on the plane in meters" )
        AssetRef<AreaGraph> _areaDataPath;
        PROPERTY( Required, Category = "World", DisplayName = "World Map Data", Tooltip = "Towers and shrines (worldmap.xml): a tower is a beacon id, a shrine is an encounter region id" )
        AssetRef<AdventureWorldMap> _worldMapPath;
        PROPERTY( Required, Category = "World", DisplayName = "Dungeon Data", Tooltip = "Dungeons (dungeons.xml): a dungeon is opened in the encounter region with its id" )
        AssetRef<AdventureDungeonCatalog> _dungeonPath;
        PROPERTY( Required, Category = "World", DisplayName = "Villager Schedule", Tooltip = "Daily schedule of the villagers (*.schedules.xml), driven by the relic clock" )
        AssetRef<ScheduleCatalog> _villagerSchedulePath;
        PROPERTY( Required, Category = "Sound", DisplayName = "HealthEventType Sounds", Tooltip = "Sound event per HealthEventType; an empty value is silent (every key must be written)" )
        EnumArray<HealthEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Coin Sound" )
        hashed_string _coinSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Quest Sound" )
        hashed_string _questSound;

        BoundAssetRef<AdventureRegionCatalog>  _pRegions;
        BoundAssetRef<AdventureCooking>        _pCooking;
        BoundAssetRef<RecipeCatalog>           _pRecipes;
        BoundAssetRef<AreaGraph>               _pAreas;    ///< 방 정의(방문 · 발견은 `_graph` 사본이 가진다)
        BoundAssetRef<AdventureWorldMap>       _pWorldMap; ///< 탑 · 사당 정의(진행은 `_worldMap` 사본이 가진다)
        BoundAssetRef<AdventureDungeonCatalog> _pDungeonCatalog;
        BoundAssetRef<ScheduleCatalog>         _pVillagerCatalog;
        BoundAssetRef<ElementRuleCatalog>      _pElementTable;
        PROPERTY( Transient )
        ScheduleSimulation _villagers; ///< `_pVillagerCatalog` 를 빌린다 — 그 뒤에 선언한다. 상태는 유물 시각에서 다시 세우므로 저장하지 않는다
        PROPERTY( CustomState )
        AreaGraph _graph; ///< 이 판의 방문 · 발견. 공유 에셋의 사본이라 `resetState` 로 비우고 `serializeGameState` 가 방문 · 발견 방을 싣는다
        PROPERTY( CustomState )
        optional<AdventureWorldMap> _worldMap; ///< `serializeGameState` 가 싣는다
        PROPERTY( CustomState )
        optional<AdventureDungeonState> _dungeonState; ///< `_pDungeonCatalog` 를 빌린다 — 그 뒤에 선언한다(먼저 소멸한다). `serializeGameState` 가 싣는다
        PROPERTY( Transient )
        optional<Crafter> _crafter; ///< 냄비의 제작기. 처음부터 아는 레시피(`known`)만 쓰므로 판 상태가 없고 `startGame` 이 새로 둔다
        PROPERTY( CustomState )
        optional<AdventureElementGrid> _elements; ///< 풀밭 격자. 칸 · 바람은 `serializeGameState` 가 싣고 설정에서 짓는다
        shared_ptr<const QuestCatalog> _pQuests;  ///< 일지가 처음 열 때의 판을 계속 빌린다(`QuestLogComponent::initialize` 는 첫 호출만 듣는다) — 그 판을 쥔다
        PROPERTY( RuntimeState )
        AdventureCampaign _campaign{};
        PROPERTY( RuntimeState )
        AdventureRelicState _relicState{};
        PROPERTY( RuntimeState )
        AdventureShadowWorld _shadowWorld{};
        PROPERTY( RuntimeState )
        float2 _playerPosition{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _commandMove{ 0.0f, 0.0f }; ///< 마지막 입력 명령의 이동 축(다음 걸음이 덮기 전에 읽는다)
        PROPERTY( RuntimeState )
        float2 _shorePosition{ 0.0f, 0.0f }; ///< 물 밖에 마지막으로 선 자리. 물에 빠지면 여기로 돌아온다
        PROPERTY( RuntimeState )
        AdventureOrbReward _orbReward{ AdventureOrbReward::HeartContainer }; ///< 야영지에서 증표로 받을 그릇
        PROPERTY( RuntimeState )
        FacingDirection _facing{ FacingDirection::Right };
        PROPERTY( RuntimeState )
        hashed_string _currentRegion{}; ///< 지금 서 있는 지역(비면 다음 틱이 진입을 처리한다)
        PROPERTY( RuntimeState )
        hashed_string _pendingEncounter{}; ///< 지금 지역에 들어서며 기다리게 된 전투(열리면 비운다)
        PROPERTY( RuntimeState )
        hashed_string _encounterRegion{}; ///< 전투가 열린 지역(탐험 중이면 비었다)
        PROPERTY( Transient )
        hashed_string _pendingArea; ///< 게임 스레드에서 자동 저장에 알릴 지역 이동 — 아래 둘과 함께 같은 프레임의 `onFlush` 가 비우는 알림이라 싣지 않는다
        PROPERTY( Transient )
        hashed_string _pendingBoss; ///< 보스 앞
        PROPERTY( Transient )
        hashed_string _pendingCheckpoint; ///< 체크포인트(야영지)
        PROPERTY( Transient )
        vector<QuestEvent> _listQuestEvent; ///< 프레임마다 비워 다시 쓰는 알림 그릇(할당을 되풀이하지 않는다)
        PROPERTY( Transient )
        vector<AdventureElementEvent> _listElementEvent;
        PROPERTY( Transient )
        vector<AdventureDungeonEvent> _listDungeonEvent;
        PROPERTY( Transient )
        vector<WalletEvent> _listWalletEvent;
        PROPERTY( Transient )
        vector<HealthEvent> _listHealthEvent;
        PROPERTY( RuntimeState, Min = 0 )
        int32 _fallCount{ 0 };
        PROPERTY( RuntimeState, Min = 0, Watch = "Adventure.Treasures", Tooltip = "Dungeon chests opened this game" )
        int32 _openedTreasureCount{ 0 };
        PROPERTY( RuntimeState )
        hashed_string _dishEffect{}; ///< 먹은 요리의 효과 id(요리 카탈로그 `<Effect>`)
        PROPERTY( RuntimeState, Min = 0, Max = 3, Watch = "Adventure.DishTier", Tooltip = "Tier (0 none, 1-3) of the cooked dish effect still working" )
        int32 _dishTier{ 0 }; ///< 0 이면 효과가 없다
        PROPERTY( RuntimeState )
        Countdown _dishRemaining{}; ///< 효과가 남은 시간
        PROPERTY( RuntimeState )
        uint8 _bUseQueued : 1; ///< 다음 걸음이 쓸 쓰기 누름
        PROPERTY( RuntimeState )
        uint8 _bCookQueued : 1; ///< 다음 걸음이 쓸 요리 누름
        PROPERTY( RuntimeState )
        uint8 _bTorchQueued : 1; ///< 다음 걸음이 쓸 횃불 누름
        PROPERTY( RuntimeState )
        uint8 _bPowerNextQueued : 1; ///< 다음 걸음이 쓸 능력 넘기기 누름
        PROPERTY( RuntimeState )
        uint8 _bPowerUseQueued : 1; ///< 다음 걸음이 쓸 능력 누름
        PROPERTY( RuntimeState )
        uint8 _bStowQueued : 1; ///< 다음 걸음이 쓸 장비 넣기 · 꺼내기 누름
        PROPERTY( RuntimeState )
        uint8 _bSwapOrbRewardQueued : 1; ///< 다음 걸음이 쓸 증표 보상 바꾸기 누름
        PROPERTY( RuntimeState )
        uint8 _bSprintHeld : 1; ///< 마지막 입력 명령에서 질주를 누르고 있다
        PROPERTY( RuntimeState )
        uint8 _bSenseHeld : 1; ///< 마지막 입력 명령에서 감각(쓰기)을 누르고 있다

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<AdventureGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
