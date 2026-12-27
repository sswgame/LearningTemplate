/**
 * @file ConquestGameModeComponent.h
 * @brief 횡스크롤 정복 키트(`Game_SideScrollConquest`)의 디렉터 — 정복 한 판을 진행합니다. 키트의 판(`ConquestSimulation`)을 카탈로그로 열고 시작 건물을 지은 뒤, 지휘관 이동 · 부대 명령 · 건설 · 훈련을 명령으로 받아 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_SideScrollConquest` 의 `ConquestViewComponent`)이
 *          이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다. 자동 플레이(`isAutoPlayOn`)면 훈련하고 돌격하며 지휘관이 전선을 따라 나아간다.
 *          판의 x 는 절대 자리의 X 다(높이 0, 깊이 0). 거점을 모두 얻으면 `win`(상금), 첫 마을을 잃으면 `lose` 로 미니게임을 끝낸다.
 *          시나리오: `dev/game/automation/side_scroll_conquest/side_scroll_conquest.scenario.xml`.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/ConquestSimulation.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;

    /**
     * @class ConquestGameModeComponent
     * @brief 시작 건물 → 훈련 · 진격 · 점령(명령) → 승패 → 결과를 진행합니다.
     */
    REFLECT( Category = "SideScrollConquest", DisplayName = "Conquest Game Mode", Tooltip = "Runs one side scroll conquest: the commander, squad orders and training from commands, to victory or defeat" )
    class SW_KIT_API ConquestGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( ConquestGameModeComponent );

        explicit ConquestGameModeComponent( GameObject& owner );
        ~ConquestGameModeComponent() override;

        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /** @brief 지휘관의 이동 축(-1..1)입니다. 다음 명령까지 유지된다. 명령을 받지 않는 때(`isAwaitingCommand`)면 false 입니다. */
        [[nodiscard]] bool submitCommanderMove( float32 axis );
        /** @brief 부대에 명령합니다(따르기 · 대기 · 돌격). 명령을 받지 않는 때면 false 입니다. */
        [[nodiscard]] bool submitOrder( ConquestOrder order );
        /** @brief 지휘관에게 가장 가까운 플레이어 거점에 짓는 건물(`_buildBuilding`)을 세웁니다. 비용은 지금 낸다. 명령을 받지 않는 때면 규칙에 묻지 않고 `InvalidBuilding` 입니다. */
        [[nodiscard]] ConquestActionResult submitBuild();
        /** @brief 병사 하나를 훈련합니다. 그 병종을 훈련하는 건물 중 대기열이 가장 짧은 곳이 맡는다(없으면 `CannotTrainHere`). 명령을 받지 않는 때면 규칙에 묻지 않고 `InvalidBuilding` 입니다. */
        [[nodiscard]] ConquestActionResult submitTrain();
        /** @brief 시작 건물에 일꾼 @p delta 명을 더하거나 뺍니다(음수). 건물의 칸 수 안으로 자르고, 남는 일꾼이 모자라면 거절합니다. 명령을 받지 않는 때면 규칙에 묻지 않고 `InvalidBuilding` 입니다. */
        [[nodiscard]] ConquestActionResult submitAssignWorkers( int32 delta );

        // ---- 개발 명령 · 스크립트 ----
        /** @brief 병사 @p count 명을 @p x 에 세웁니다(적은 돌격, 플레이어 병사는 부대에 든다). 판이 열리지 않았거나 모르는 병종 · 팀이면 false 입니다. */
        [[nodiscard]] bool spawnUnits( const hashed_string& unitID, int32 team, int32 count, float32 x );
        /** @brief @p team 의 병사를 @p count 명까지 없애고 없앤 수를 반환합니다. */
        int32 removeUnits( int32 team, int32 count );
        /** @brief 반격 웨이브 하나를 지금 내보냅니다. 판이 열리지 않았거나 내보낼 거점이 없으면 false 입니다. */
        [[nodiscard]] bool spawnWave();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 판이 열렸고 승패가 나지 않았으며 사람이 지휘하면 true 입니다(자동 플레이면 false). */
        bool isAwaitingCommand() const;
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 열린 판입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(`requireSimulation`, 클라이언트 뷰는 열린 판에서만 돈다). */
        const ConquestSimulation& getSimulation() const { return requireSimulation(); }
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const ConquestCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief 판의 x 를 절대 자리로 옮깁니다. */
        static AbsolutePosition makePosition( float32 x );
        /** @brief 열린 판에서만 부른다(열리지 않았으면 멈춘다). 열기 전에도 읽는 곳은 `find…` 다. */
        int32   getTerritory() const { return requireSimulation().computeTerritory(); }
        int32   getSquadSize() const { return requireSimulation().getSquadSize(); }
        float32 getCommanderX() const { return requireSimulation().getCommander()._x; }
        /** @brief 아래 감시 값은 판이 열리기 전이면 빈 값입니다(판이 아직 없다). */
        FUNCTION( Watch = "Conquest.Territory", Tooltip = "Sites the player owns" )
        optional<int32> findTerritory() const { return _simulation.transform( &ConquestSimulation::computeTerritory ); }
        FUNCTION( Watch = "Conquest.Squad", Tooltip = "Soldiers in the commander's squad" )
        optional<int32> findSquadSize() const { return _simulation.transform( &ConquestSimulation::getSquadSize ); }
        FUNCTION( Watch = "Conquest.CommanderX", Tooltip = "Commander X (m)" )
        optional<float32> findCommanderX() const { return _simulation.transformWith( *this, &ConquestGameModeComponent::getCommanderX ); }
        FUNCTION( Watch = "Conquest.Buildings", Tooltip = "Buildings the player has built (the start building counts)" )
        optional<int32> findBuildingCount() const
        {
            return _simulation.transform( []( const ConquestSimulation& world )
            { return static_cast<int32>( world.getBuildings().size() ); } );
        }
        FUNCTION( Watch = "Conquest.StartWorkers", Tooltip = "Workers assigned to the start building" )
        optional<int32> findStartWorkers() const;
        FUNCTION( Watch = "Conquest.FreeWorkers", Tooltip = "Workers of the owned sites not assigned to any building" )
        optional<int32> findFreeWorkers() const { return _simulation.transform( &ConquestSimulation::computeFreeWorkers ); }
        FUNCTION( Watch = "Conquest.PopulationUsed", Tooltip = "Population of the player's soldiers, the ones in training included" )
        optional<int32> findPopulation() const { return _simulation.transform( &ConquestSimulation::computePopulation ); }
        FUNCTION( Watch = "Conquest.PopulationMax", Tooltip = "Population cap of the player" )
        optional<int32> findPopulationCap() const { return _simulation.transform( &ConquestSimulation::computePopulationCap ); }
        FUNCTION( Watch = "Conquest.Morale", Tooltip = "Soldiers fighting under the commander's morale bonus" )
        optional<int32> findMoraleBuffCount() const { return _simulation.transform( &ConquestSimulation::computeMoraleBuffCount ); }
        FUNCTION( Watch = "Conquest.EnemyCount", Tooltip = "Enemy soldiers alive" )
        optional<int32> findEnemyCount() const
        {
            return _simulation.transform( []( const ConquestSimulation& world )
            { return world.computeUnitCount( kConquestEnemyTeam ); } );
        }
        FUNCTION( Watch = "Conquest.CommanderDown", Tooltip = "1 while the commander waits to respawn" )
        optional<bool> findCommanderDown() const
        {
            return _simulation.transform( []( const ConquestSimulation& world )
            { return world.getCommander()._bAlive == SW_FALSE; } );
        }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const ConquestSimulation& requireSimulation() const { return _simulation.value( SW_FUNCTION_SIGNATURE ); }
        ConquestSimulation&       requireSimulation() { return _simulation.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 씬 데이터의 시작 건물을 지을 수 있는지 봅니다(건물이 병사를 훈련하고 거점 · 병종 · 건설 건물이 카탈로그에 있다). 틀렸으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateLayout() const;
        /** @brief 훈련 병종을 훈련하는 건물 중 대기열이 가장 짧은 곳에 병사 하나를 맡깁니다(수동 · 자동 플레이가 같다). 훈련할 건물이 없으면 `CannotTrainHere`. */
        ConquestActionResult trainAtBestBuilding();
        /** @brief 자동 플레이의 한 걸음 — 훈련하고, 돌격을 명령하고, 지휘관을 오른쪽으로 보냅니다. */
        void stepAutoPlay();
        /** @brief 이벤트를 로그로 냅니다. */
        void reportEvents();

    private:
        PROPERTY( Category = "Start", DisplayName = "Start Building", Required, Tooltip = "Building placed at the start site; it trains the soldiers" )
        CatalogKey<ConquestBuildingDef> _startBuilding{};
        PROPERTY( Category = "Start", DisplayName = "Start Site", Required, Tooltip = "Player site the start building stands on" )
        CatalogKey<ConquestSiteDef> _startSite{};
        PROPERTY( Category = "Start", DisplayName = "Trained Unit", Required, Tooltip = "Unit the training command trains" )
        CatalogKey<ConquestUnitDef> _trainUnit{};
        PROPERTY( Category = "Start", DisplayName = "Build Building", Required, Tooltip = "Building the build command puts up on the player site nearest the commander" )
        CatalogKey<ConquestBuildingDef> _buildBuilding{};
        PROPERTY( Required, Category = "Sound", DisplayName = "ConquestEventType Sounds", Tooltip = "Sound event per ConquestEventType; an empty value is silent (every key must be written)" )
        EnumArray<ConquestEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Order Sound" )
        hashed_string _orderSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Refused Sound" )
        hashed_string _refusedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Site Taken Sound" )
        hashed_string _siteTakenSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Site Lost Sound" )
        hashed_string _siteLostSound;

        BoundAssetRef<ConquestCatalog> _pCatalog;
        PROPERTY( CustomState )
        optional<ConquestSimulation> _simulation; ///< 열린 판(열리지 않았으면 비어 있다). 카탈로그 없는 판이 형식으로 없다
        ConsumerToken                _eventToken;
        PROPERTY( Transient )
        vector<ConquestEvent> _listEvent;

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<ConquestGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
