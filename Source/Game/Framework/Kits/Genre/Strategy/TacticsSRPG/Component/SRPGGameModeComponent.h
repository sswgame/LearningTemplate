/**
 * @file SRPGGameModeComponent.h
 * @brief 택틱스 SRPG 키트(`Game_TacticsSRPG`)의 디렉터 — 전투 한 판을 진행합니다. 키트의 전장(`SRPGBattlefield` — 전투 계산 포함) · 적 AI(`SRPGCommanderAI`)를
 *        씬 데이터로 열고, 아군 페이즈는 명령(`confirmCell` · `endPlayerPhase`)으로, 적 · 제3세력 페이즈는 AI 로 돌립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 커서 · 모습은 클라이언트 모듈
 *          (`Game_Client_TacticsSRPG` 의 `SRPGCursorComponent`)이 이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          판은 캠페인(`SRPGCampaign` — 작전 지도 · 명단)이다. 작전마다 전장을 열고, 이기면 명단을 되돌려 다음 작전의 전장을 연다.
 *          승패는 작전 전장의 작전 규칙(`SRPGMissionRule`: 전멸 · 지휘관 격파 · 지점 도달 · 턴 버티기 · 턴 제한)이 정한다(기본은 적 전멸 승리, 아군 전멸 패배).
 *          전장 크기 · 지형(기본 + 칠하는 사각형) · 적 배치(지휘관 표시 포함) · 시작 명단은 씬 데이터, 수치는 카탈로그다.
 *          장르 완결 루프 시나리오: `dev/game/automation/kit_demos/kit_demo_tactics.scenario.xml`.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGBattlefield.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCampaign.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCommanderAI.h"
#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/GrowthLog.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunMap.h"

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

    /** @brief 명단 유닛이 서는 칸 하나입니다(씬 데이터의 칸 목록 한 줄). */
    REFLECT()
    struct SW_KIT_API SRPGDeployCell
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Cell a roster unit starts on" )
        int2 _cell{ 0, 0 };
    };

    /** @brief 캠페인 시작 명단의 한 줄입니다. 파일럿은 디렉터의 `Pilot` 이다. */
    REFLECT()
    struct SW_KIT_API SRPGRosterStart
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Unit id in the SRPG catalog" )
        CatalogKey<SRPGUnitDef> _unitID{};
        PROPERTY( Min = 0, Max = 1, Tooltip = "1 = commander: the mission rule's commander loss reads it" )
        uint8 _bCommander{ SW_FALSE };
    };

    /**
     * @brief 지도의 노드 종류(`Type`) 하나가 여는 작전의 전장입니다. 같은 종류가 여럿이면 작전 시드가 하나를 고릅니다.
     * @details 아군은 명단이 나가므로 칸(`Deploy Cells`)만 둔다(앞 명단부터 선다). 적은 유닛과 칸을 함께 둔다.
     */
    REFLECT()
    struct SW_KIT_API SRPGMissionLayout
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Run map node kind that opens this battle" )
        hashed_string _type{};
        PROPERTY( Min = 1 )
        int32 _width{ 6 };
        PROPERTY( Min = 1 )
        int32 _height{ 3 };
        PROPERTY( Tooltip = "Terrain id every cell starts with" )
        CatalogKey<SRPGTerrainDef> _defaultTerrain{};
        PROPERTY( Tooltip = "Rectangles painted over the default terrain when the battle opens, in order" )
        vector<SRPGTerrainPatch> _listTerrainPatch{};
        PROPERTY( Tooltip = "Win and loss conditions: objective, turn limit, goal cells, commander loss (default: defeat every enemy)" )
        SRPGMissionRule _missionRule{};
        PROPERTY( Tooltip = "Cells the roster stands on, the first living roster entry first; at least one" )
        vector<SRPGDeployCell> _listDeployCell{};
        PROPERTY( Tooltip = "Unit and starting cell of each enemy unit; at least one" )
        vector<SRPGUnitPlacement> _listEnemyPlacement{};
    };

    /**
     * @class SRPGGameModeComponent
     * @brief 캠페인(`SRPGCampaign`)의 작전 전장을 차례로 열고, 각 전장을 배치 → 아군 페이즈(명령: 고르기 · 이동 · 공격 · 대기 · 페이즈 끝) ↔ 적 페이즈(AI) → 승패로 진행합니다.
     * @details 작전에 이기면 명단(레벨 · 개발 · 잃음)을 캠페인으로 되돌리고 다음 노드의 전장을 같은 디렉터가 연다. 마지막 노드를 이기거나 지거나 명단을 모두 잃으면 판이 끝난다.
     *          지도는 한 줄(열 하나)이다 — 갈림길을 고르는 입력이 아직 없다(shortcut: 갈림길 입력을 더할 때 열 수를 데이터로 올린다).
     */
    REFLECT( Category = "TacticsSRPG", DisplayName = "SRPG Game Mode", Tooltip = "Runs one TacticsSRPG battle: player phase from commands, enemy phase by the commander AI, to victory or defeat" )
    class SW_KIT_API SRPGGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SRPGGameModeComponent );

        explicit SRPGGameModeComponent( GameObject& owner );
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
        [[nodiscard]] bool upgradeSelected();
        /** @brief 고른 유닛이 칸 @p cell 의 이웃 유닛을 밉니다(`SRPGBattlefield::shoveUnit`, 행동은 끝내지 않는다). 고른 유닛이 없거나 밀 수 없으면 false 입니다. */
        [[nodiscard]] bool shoveCell( int2 cell );
        /** @brief 자금(게임 안 재화)으로 뽑기 한 번을 굴려 나온 기체를 명단에 더합니다(`SRPGCampaign::drawUnit`, 다음 작전부터 나간다). 자금이 모자라거나 뽑기가 없는 카탈로그면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool drawUnit();

        // ---- 자동 · 건너뛰기 · 배속(판이 도는 동안 받는다 — AI 가 도는 페이즈에도) ----
        /** @brief 자동 전투를 켜고 끕니다. 켜면 아군 페이즈도 지휘관 AI 가 돈다(콘텐츠 규칙 `auto_play` 가 끄면 켜도 돌지 않는다). 판이 도는 중이 아니면 false 입니다. */
        [[nodiscard]] bool toggleAutoBattle();
        /** @brief AI 가 도는 지금 페이즈(적 · 제3세력, 자동 전투면 아군)를 걸음 간격을 기다리지 않고 끝까지 돌립니다. 사람의 차례이거나 판이 도는 중이 아니면 false 입니다. */
        [[nodiscard]] bool skipAIPhase();
        /** @brief 배속 · 일시정지 입력 하나입니다(`GameModeInput::submitSpeedActions`). AI 걸음 간격(`_aiStepInterval`)이 없는 판은 배율을 곱할 시간이 없어 거절하고 false 입니다. */
        [[nodiscard]] bool submitTimeInput( GameSpeedCommand command );
        /**
         * @brief 아군 페이즈도 AI 가 도는가입니다. 플레이어가 켠 자동 전투이고 콘텐츠 규칙 `auto_play` 가 막지 않을 때다.
         * @details 씬의 자동 플레이 · 개발 스위치(`-gv_hubAutoPlay`)만으로는 켜지지 않는다. 그 스위치로 도는 부하 시나리오(`kit_round_strategy`)가 전술 시연 판을 세워 둔 채 재는데,
         *          AI 가 아군을 몰면 판이 그 전에 끝나 미니게임이 스스로 나간다.
         */
        FUNCTION( Watch = "SRPG.AutoBattle", Tooltip = "1 while the commander AI also plays the player phase" )
        bool                    isAutoBattleOn() const { return _bAutoBattle == SW_TRUE && isAutoPlayOn( true ); }
        const GameSpeedControl& getSpeed() const { return _speed; }
        FUNCTION( Watch = "SRPG.TimeScale", Tooltip = "Time scale of the AI step pacing (1 = normal speed)" )
        float32 getTimeScale() const { return _speed.getTimeScale(); }
        // ---- 캠페인의 감시 값(판을 열기 전에는 0) ----
        FUNCTION( Watch = "SRPG.Funds", Tooltip = "Campaign funds: challenge rewards earned minus draws paid" )
        int32 getFunds() const { return _campaign.getFunds(); }
        FUNCTION( Watch = "SRPG.RosterSize", Tooltip = "Roster entries of the campaign (start roster, captured and drawn units; lost ones stay listed)" )
        int32 getRosterSize() const { return static_cast<int32>( _campaign.getRoster().size() ); }
        FUNCTION( Watch = "SRPG.Challenges", Tooltip = "Challenge conditions met in the missions won so far" )
        int32 getChallengeCount() const { return _campaign.getChallengeCount(); }
        FUNCTION( Watch = "SRPG.Captures", Tooltip = "Enemy units captured into the roster so far" )
        int32 getCaptureCount() const { return _campaign.getCaptureCount(); }
        /** @brief 고른 유닛의 사기 단계(0 = 단계 없음)입니다. 고른 유닛이 없으면 빈 값입니다. */
        FUNCTION( Watch = "SRPG.SelectedMoraleTier", Tooltip = "Morale tier of the selected unit (0 = none); empty without a selection" )
        optional<int32> findSelectedMoraleTier() const;

        /** @brief MAP 병기가 아군도 치는가입니다. 콘텐츠 규칙 `friendly_fire` 를 선언한 씬은 그 값, 아니면 카탈로그의 `mapFriendlyFire` 다. */
        static bool isMapFriendlyFire( const GameObjectManager* pManager, const SRPGRules& rules );

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 열린 판의 전장입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(`requireField`, 클라이언트 뷰는 열린 판에서만 돈다). */
        const SRPGBattlefield& getField() const { return requireField(); }
        /** @brief 이 판의 카탈로그입니다. 열기 전이면 nullptr 입니다. */
        const SRPGCatalog* findCatalog() const { return _pCatalog.get(); }
        /** @brief 캠페인(명단 · 자금 · 도전 조건 · 노획 · 뽑기 수)입니다. */
        const SRPGCampaign& getCampaign() const { return _campaign; }
        const GrowthLog&    getGrowthLog() const { return _growthLog; }
        /** @brief 판이 열렸고 진행 중이며 사람이 모는 아군 페이즈라 명령을 받으면 true 입니다(자동 전투면 false). */
        bool isAwaitingCommand() const;
        /** @brief 판이 도는 동안 입력을 받습니다. 자동 · 건너뛰기 · 배속은 AI 가 도는 페이즈에도 받고, 커서와 유닛 명령은 뷰가 `isAwaitingCommand` 로 가른다. */
        bool isAcceptingInput() const override { return isMatchInProgress(); }
        /** @brief 아래 감시 값은 판이 열리기 전이면 빈 값입니다(전장이 아직 없다). */
        FUNCTION( Watch = "SRPG.PhaseTeam", Tooltip = "Team number whose phase it is (0 player, 1 enemy, 2 third)" )
        optional<int32> findPhaseTeam() const { return _field.transform( &SRPGBattlefield::getPhaseTeam ); }
        FUNCTION( Watch = "SRPG.Turn", Tooltip = "Battle turn (1 = first)" )
        optional<int32> findTurn() const { return _field.transform( &SRPGBattlefield::getTurn ); }
        /** @brief 지금 작전의 번호(1 = 첫 작전)입니다. 지도의 층 번호 + 1 이다. */
        FUNCTION( Watch = "SRPG.Mission", Tooltip = "Campaign mission being fought (1 = first)" )
        optional<int32> findMission() const;
        int32           getSelectedUnit() const { return _selectedUnit; }
        FUNCTION( Watch = "SRPG.EnemiesAlive", Tooltip = "Living enemy units" )
        optional<int32> findEnemiesAlive() const
        {
            return _field.transform( []( const SRPGBattlefield& field )
            { return field.countAlive( kSRPGEnemyTeam ); } );
        }
        FUNCTION( Watch = "SRPG.PlayersAlive", Tooltip = "Living player units" )
        optional<int32> findPlayersAlive() const
        {
            return _field.transform( []( const SRPGBattlefield& field )
            { return field.countAlive( kSRPGPlayerTeam ); } );
        }
        FUNCTION( Watch = "SRPG.EnemyHP", Tooltip = "Total HP of the living enemy units" )
        optional<int32> findEnemyHP() const
        {
            return _field.transform( []( const SRPGBattlefield& field )
            {
                int32 total = 0;
                for ( const SRPGUnit& unit : field.getUnits() )
                {
                    total += unit._team == kSRPGEnemyTeam && unit._bAlive == SW_TRUE ? unit._hp : 0;
                }
                return total;
            } );
        }
        FUNCTION( Watch = "SRPG.BurningCells", Tooltip = "Cells of the battlefield that are on fire" )
        optional<int32> findBurningCells() const { return _field.transform( &SRPGBattlefield::countBurningCells ); }
        /** @brief 성장 기록에 남은 레벨 오름 수입니다. */
        FUNCTION( Watch = "SRPG.LevelUps", Tooltip = "Level-ups left in the battle growth log (pilot and unit)" )
        int32 getLevelUps() const { return static_cast<int32>( _growthLog.countOfType( GrowthEventType::LevelUp ) ); }

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        /** @brief 열린 판의 전장입니다. 열리지 않았으면 호출 순서의 결함이라 모든 구성에서 멈춘다(0 · false 로 답하지 않는다). */
        const SRPGBattlefield& requireField() const { return _field.value( SW_FUNCTION_SIGNATURE ); }
        SRPGBattlefield&       requireField() { return _field.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief 씬 데이터가 캠페인을 열 수 있는지 봅니다(층 · 명단 · 모든 노드 종류의 전장). 틀렸으면 오류를 남기고 false 입니다. 카탈로그는 이미 받은 뒤여야 한다. */
        [[nodiscard]] bool validateCampaignData() const;
        /** @brief 노드 종류에 맞는 전장 데이터입니다. 같은 종류가 여럿이면 작전 시드가 고릅니다. 없으면 nullptr 입니다. */
        const SRPGMissionLayout* findMissionLayout( const SRPGCampaign& campaign ) const;
        /** @brief @p layout 의 전장을 열고 명단 · 적을 놓습니다. 놓을 수 없는 유닛이 있으면 오류를 남기고 빈 값입니다. 카탈로그는 이미 받은 뒤여야 한다. */
        [[nodiscard]] optional<SRPGBattlefield> makeField( const SRPGMissionLayout& layout ) const;
        /** @brief 지도의 노드 @p nodeIndex 로 가서 그 전장을 엽니다(첫 작전이면 이벤트 표도 받는다). 열지 못하면 false 입니다. */
        [[nodiscard]] bool openMission( int32 nodeIndex );
        /** @brief 같은 오브젝트에 열린 판 상태의 공유 땅이 있으면 전장을 빌립니다. 땅이 없으면 단독으로 돕니다. 빌릴 수 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool claimFieldLand();
        /** @brief 고른 유닛이 적(@p targetIndex)을 칠 수 있는 첫 무기로 칩니다. MAP 병기는 적의 칸을 겨눈다. 칠 수 없으면 false 입니다. */
        [[nodiscard]] bool attackTarget( int32 targetIndex );
        /** @brief 지금 페이즈를 AI 가 돌리면(적 · 제3세력, 자동 전투의 아군) true 입니다. */
        bool isAITurn() const;
        /** @brief 지금 페이즈 팀의 유닛 하나를 AI 가 움직입니다. 움직일 유닛이 없으면 페이즈를 넘깁니다. */
        void runAIPhase();
        /** @brief 이벤트를 로그로 내고 승패를 정합니다. */
        void settle();

    private:
        PROPERTY( Category = "Campaign", DisplayName = "Seed", Min = 1, Tooltip = "Campaign seed: the run map and every battle seed derive from it" )
        uint32 _seed{ 7 };
        PROPERTY( Category = "Campaign", DisplayName = "Floors", Min = 2, Tooltip = "Missions in the campaign (the run map is one column wide)" )
        int32 _floorCount{ 2 };
        PROPERTY( Category = "Campaign", DisplayName = "Node Types", Tooltip = "Run map node kinds with the floors they can appear on (minFloor / maxFloor); at least one" )
        vector<RunNodeRule> _listNodeRule{};
        PROPERTY( Category = "Campaign", DisplayName = "Roster", Tooltip = "Units the campaign starts with; at least one" )
        vector<SRPGRosterStart> _listRosterStart{};
        PROPERTY( Category = "Campaign", DisplayName = "Missions", Tooltip = "Battle of each run map node kind; every node kind needs one" )
        vector<SRPGMissionLayout> _listMission{};
        PROPERTY( Category = "Campaign", DisplayName = "Pilot", Tooltip = "Pilot id (catalog) every unit flies with" )
        CatalogKey<SRPGPilotDef> _pilot{};
        PROPERTY( Required, Category = "AI", DisplayName = "Commander AI", Tooltip = "Score weights of the computer commander; every value is required" )
        SRPGCommanderAIRules _aiSettings{};
        PROPERTY( Category = "AI", DisplayName = "AI Step Interval", Tooltip = "Time between two AI unit actions; 0 moves one unit every frame and leaves no speed control", Min = 0.0, Units = s )
        Duration _aiStepInterval{};
        PROPERTY( Category = "AI", DisplayName = "Speed Range", Tooltip = "Slowest and fastest time scale of the AI step pacing and the factor of one step; required when the AI step interval is set" )
        GameSpeedRange _speedRange{};
        PROPERTY( Required, Category = "Sound", DisplayName = "SRPGEventType Sounds", Tooltip = "Sound event per SRPGEventType; an empty value is silent (every key must be written)" )
        EnumArray<SRPGEventType, hashed_string> _arrEventSound;

        BoundAssetRef<SRPGCatalog> _pCatalog;
        PROPERTY( CustomState )
        SRPGCampaign _campaign; ///< 지도 · 명단 · 판 결과. 상태는 전장과 함께 쓴다(`serializeGameState`)
        PROPERTY( CustomState )
        optional<SRPGBattlefield> _field; ///< 열린 판의 전장(열리지 않았으면 비어 있다). 카탈로그 없는 전장이 형식으로 없다
        PROPERTY( Transient )
        SRPGCommanderAI _ai; ///< 설정뿐이라 실을 상태가 없다(계획은 부를 때마다 전장에서 세운다)
        ConsumerToken   _eventToken;
        PROPERTY( Transient )
        vector<SRPGEvent> _listEvent;
        PROPERTY( RuntimeState, Min = -1, Watch = "SRPG.Selected", Tooltip = "Selected unit slot (-1 = none)" )
        int32 _selectedUnit{ constant::invalid_index::kInt32 };
        PROPERTY( RuntimeState )
        GameSpeedControl _speed{}; ///< AI 걸음 간격에 곱하는 배속과 일시정지. 읽은 배속의 범위는 그 형식의 읽기 검사가 본다
        PROPERTY( RuntimeState )
        Countdown _aiStepTimer{}; ///< 다음 AI 유닛이 움직이기까지 남은 시간(`_aiStepInterval` 이 0 이면 쓰지 않는다)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bAutoBattle{ SW_FALSE }; ///< 플레이어가 켠 자동 전투
        PROPERTY( Transient )
        GrowthLog _growthLog; ///< 레벨 오름과 그 출처(명중 · 격파) — 표시용이라 저장하지 않는다
    };
} // namespace sw
