/**
 * @file SRPGGameModeComponent.h
 * @brief 택틱스 SRPG 키트(`Game_TacticsSRPG`)의 디렉터 — 전투 한 판을 진행합니다. 키트의 전장(`SRPGBattlefield` — 전투 계산 포함) · 적 AI(`SRPGCommanderAI`)를
 *        씬 데이터로 열고, 아군 페이즈는 명령(`confirmCell` · `endPlayerPhase`)으로, 적 · 제3세력 페이즈는 AI 로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 커서 · 모습은 클라이언트 모듈
 *          (`Game_Client_TacticsSRPG` 의 `SRPGCursorComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          승패는 씬의 작전 규칙(`SRPGMissionRule`: 전멸 · 지휘관 격파 · 지점 도달 · 턴 버티기 · 턴 제한)이 정한다(기본은 적 전멸 승리, 아군 전멸 패배).
 *          전장 크기 · 지형(기본 + 칠하는 사각형) · 유닛 배치(지휘관 표시 포함)는 씬 데이터, 수치는 카탈로그다.
 *          장르 완결 루프 시나리오: `game/testbed/automation/kitdemo_tactics.scenario.xml`.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCampaign.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCommanderAI.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/GrowthLog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 판을 열 때 놓는 유닛 하나입니다(종과 칸을 한 줄에 둔다). */
    REFLECT()
    struct SW_KIT_API SRPGUnitPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Unit id in the SRPG catalog" )
        CatalogKey<SRPGUnitDef> _unitID{};
        PROPERTY( Required, Tooltip = "Cell the unit starts on" )
        int2 _cell{ 0, 0 };
        PROPERTY( Min = 0, Max = 1, Tooltip = "1 = commander: the mission rule's commander objective and commander loss read it, and the AI weighs hits on it" )
        uint8 _bCommander{ SW_FALSE };
    };

    /** @brief 판을 열 때 사각형(양 끝 포함) 하나를 한 지형으로 칠하는 줄입니다. 기본 지형 위에 덮는다. */
    REFLECT()
    struct SW_KIT_API SRPGTerrainPatch
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Terrain id painted over the rectangle" )
        CatalogKey<SRPGTerrainDef> _terrainID{};
        PROPERTY( Required, Tooltip = "One corner of the rectangle (inclusive)" )
        int2 _from{ 0, 0 };
        PROPERTY( Required, Tooltip = "The opposite corner of the rectangle (inclusive)" )
        int2 _to{ 0, 0 };
    };

    /**
     * @class SRPGGameModeComponent
     * @brief 배치 → 아군 페이즈(명령: 고르기 · 이동 · 공격 · 대기 · 페이즈 끝) ↔ 적 페이즈(AI) → 승패를 진행합니다.
     */
    REFLECT( Category = "TacticsSRPG", DisplayName = "SRPG Game Mode", Tooltip = "Runs one TacticsSRPG battle: player phase from commands, enemy phase by the commander AI, to victory or defeat" )
    class SW_KIT_API SRPGGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        SRPGGameModeComponent();
        ~SRPGGameModeComponent() override;

        // ---- 명령(아군 페이즈에만 받는다, 게임 스레드) ----
        /**
         * @brief 칸 @p cell 을 확정합니다. 고른 유닛이 없으면 그 칸의 아군을 고르고, 고른 유닛의 칸이면 대기(행동 끝), 적이면 닿는 첫 무기로 공격, 빈 칸이면 이동합니다.
         * @return 판이 바뀌었으면(고르기 · 대기 · 공격 · 이동) true 입니다. 명령을 받지 않는 때(`isAwaitingCommand`)이거나 할 수 없는 일이면 false 입니다.
         */
        [[nodiscard]] bool confirmCell( int2 cell );
        /** @brief 아군 페이즈를 끝냅니다(고른 것을 놓는다). 명령을 받지 않는 때면 false 입니다. */
        [[nodiscard]] bool endPlayerPhase();
        /** @brief 고른 유닛을 개발합니다(개발 분기 중 첫 번째, 행동은 쓰지 않는다). 고른 유닛이 없거나 기체 레벨이 모자라 갈 분기가 없으면 false 입니다. */
        [[nodiscard]] bool developSelected();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 열린 판의 전장입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(`requireField`, 클라이언트 뷰는 열린 판에서만 돈다). */
        const SRPGBattlefield& getField() const { return requireField(); }
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const SRPGCatalog* findCatalog() const { return _pCatalog.get(); }
        const GrowthLog&   getGrowthLog() const { return _growthLog; }
        /** @brief 판이 열렸고 진행 중이며 아군 페이즈라 명령을 받으면 true 입니다. */
        bool isAwaitingCommand() const;
        bool isAcceptingInput() const override { return isAwaitingCommand(); }
        /** @brief 아래 감시 값은 판이 열리기 전이면 빈 값입니다(전장이 아직 없다). */
        FUNCTION( Watch = "SRPG.PhaseTeam", Tooltip = "Team number whose phase it is (0 player, 1 enemy, 2 third)" )
        optional<int32> findPhaseTeam() const { return _field.has_value() ? optional<int32>( _field->getPhaseTeam() ) : nullopt; }
        FUNCTION( Watch = "SRPG.Turn", Tooltip = "Battle turn (1 = first)" )
        optional<int32> findTurn() const { return _field.has_value() ? optional<int32>( _field->getTurn() ) : nullopt; }
        int32           getSelectedUnit() const { return _selectedUnit; }
        FUNCTION( Watch = "SRPG.EnemiesAlive", Tooltip = "Living enemy units" )
        optional<int32> findEnemiesAlive() const { return _field.has_value() ? optional<int32>( _field->countAlive( kSRPGEnemyTeam ) ) : nullopt; }
        FUNCTION( Watch = "SRPG.PlayersAlive", Tooltip = "Living player units" )
        optional<int32> findPlayersAlive() const { return _field.has_value() ? optional<int32>( _field->countAlive( kSRPGPlayerTeam ) ) : nullopt; }
        /** @brief 성장 기록에 남은 레벨 오름 수입니다. */
        FUNCTION( Watch = "SRPG.LevelUps", Tooltip = "Level-ups left in the battle growth log (pilot and unit)" )
        int32 getLevelUps() const { return static_cast<int32>( _growthLog.countKind( GrowthEventKind::LevelUp ) ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 전장입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const SRPGBattlefield& requireField() const
        {
            if ( _field.has_value() == false )
                ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_field;
        }
        SRPGBattlefield& requireField()
        {
            if ( _field.has_value() == false )
                ::sw::internal::reportContractViolation( SW_FUNCTION_SIGNATURE );
            return *_field;
        }
        /** @brief 씬 데이터로 전장을 열고 유닛을 놓습니다. 한 편이 비었거나 놓을 수 없는 유닛이 있으면 오류를 남기고 빈 값입니다. 카탈로그는 이미 받은 뒤여야 한다. */
        [[nodiscard]] optional<SRPGBattlefield> makeField() const;
        /** @brief 고른 유닛이 적(@p targetIndex)을 칠 수 있는 첫 무기로 칩니다. MAP 병기는 적의 칸을 겨눈다. 칠 수 없으면 false 입니다. */
        [[nodiscard]] bool attackTarget( int32 targetIndex );
        /** @brief 적 · 제3세력 페이즈를 AI 가 끝냅니다. 움직일 유닛이 없으면 페이즈를 넘깁니다. */
        void runAIPhase();
        /** @brief 이벤트를 로그로 내고 승패를 정합니다. */
        void settle();

    private:
        PROPERTY( Category = "Field", DisplayName = "Width", Min = 1 )
        int32 _width{ 6 };
        PROPERTY( Category = "Field", DisplayName = "Height", Min = 1 )
        int32 _height{ 3 };
        PROPERTY( Category = "Field", DisplayName = "Terrain", Tooltip = "Terrain id every cell starts with" )
        CatalogKey<SRPGTerrainDef> _defaultTerrain{};
        PROPERTY( Category = "Field", DisplayName = "Seed" )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Field", DisplayName = "Terrain Patches", Tooltip = "Rectangles painted over the default terrain when the battle opens, in order" )
        vector<SRPGTerrainPatch> _listTerrainPatch{};
        PROPERTY( Category = "Rules", DisplayName = "Mission Rule", Tooltip = "Win and loss conditions: objective, turn limit, goal cells, commander loss (default: defeat every enemy)" )
        SRPGMissionRule _missionRule{};
        PROPERTY( Category = "Units", DisplayName = "Player Units", Tooltip = "Unit and starting cell of each player unit" )
        vector<SRPGUnitPlacement> _listPlayerPlacement{};
        PROPERTY( Category = "Units", DisplayName = "Enemy Units", Tooltip = "Unit and starting cell of each enemy unit" )
        vector<SRPGUnitPlacement> _listEnemyPlacement{};
        PROPERTY( Category = "Units", DisplayName = "Pilot", Tooltip = "Pilot id (catalog) every unit flies with" )
        CatalogKey<SRPGPilotDef> _pilot{};
        PROPERTY( Required, Category = "AI", DisplayName = "Commander AI", Tooltip = "Score weights of the computer commander; every value is required" )
        SRPGCommanderAIRules _aiSettings{};
        PROPERTY( Required, Category = "Sound", DisplayName = "SRPGEventKind Sounds", Tooltip = "Sound event per SRPGEventKind; an empty value is silent (every key must be written)" )
        EnumArray<SRPGEventKind, hashed_string> _arrEventSound;

        BoundAssetRef<SRPGCatalog> _pCatalog;
        PROPERTY( CustomState )
        optional<SRPGBattlefield> _field; ///< 열린 판의 전장(열리지 않았으면 비어 있다). 카탈로그 없는 전장이 형식으로 없다
        PROPERTY( Transient )
        SRPGCommanderAI _ai; ///< 설정뿐이라 실을 상태가 없다(계획은 부를 때마다 전장에서 세운다)
        ConsumerLease   _eventLease;
        PROPERTY( Transient )
        vector<SRPGEvent> _listEvent;
        PROPERTY( RuntimeState, Min = -1, Watch = "SRPG.Selected", Tooltip = "Selected unit slot (-1 = none)" )
        int32 _selectedUnit{ constant::invalid_index::kInt32 };
        PROPERTY( Transient )
        GrowthLog _growthLog; ///< 레벨 오름과 그 출처(명중 · 격파) — 표시용이라 저장하지 않는다
    };
} // namespace sw
