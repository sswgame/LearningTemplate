/**
 * @file SkirmishMatch.h
 * @brief RTS 교전 한 판의 규칙입니다. 지도 데이터(`SkirmishMap`: 절벽 · 시작 지점 · 처음 놓이는 유닛과 자원)로 판을 열고, 컴퓨터 상대(`RTSCommanderAI`), 정리 사냥, 상태 · 승패 로그를 맡습니다.
 *
 * @details 화면 · 입력을 모르는 순수 규칙이라 엔진 밖 하네스에서 그대로 돌려 볼 수 있습니다(`RTSSimulation` · `RTSCommanderAI` 만 씁니다).
 *          사람 자리(`kHumanPlayer0` · `kHumanPlayer1` 깃발)는 혼자 하면 0 번만, 2 인 락스텝이면 둘 다입니다. 자동 플레이는 그 자리를 지금 누가 모는지만 바꾸는 실행 설정이라
 *          판의 구성이 아니고 세이브를 가르지 않습니다. 사람이 모는 자리에는 AI 가 없습니다.
 *          모두 AI 면 시작 지점마다 적은 성향(`SkirmishAIRole`)으로 돕니다 — 같은 AI 끼리면 대칭이라
 *          가운데서 서로 지우기만 하고 끝나지 않는다.
 */
#pragma once
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/TileMap/TileMapData.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommand.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCommanderAI.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"
#include "Game/Framework/Runtime/Gameplay/Match/TeamAttitude.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BehaviorTreeAsset;

    /** @brief 모두 컴퓨터인 판에서 그 자리가 쓰는 성향입니다(사람과 붙는 컴퓨터는 상대 성향 `_opponentAI` 다). */
    ENUM()
    enum class SkirmishAIRole : uint8
    {
        Rush,
        Macro,
    };

    /** @brief 플레이어 하나의 시작 지점입니다. 목록의 순서가 플레이어 번호입니다. */
    REFLECT()
    struct SW_KIT_API SkirmishPlayerStart
    {
        REFLECT_BODY();
        PROPERTY( Required, Min = 0, Tooltip = "Team of the player; different teams are enemies" )
        int32 _team{ 0 };
        PROPERTY( Required, Tooltip = "World X, Z of the start (base center): workers start on the nearest minerals and the enemy army attacks here" )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Required, Tooltip = "AI style of the player when every player is AI" )
        SkirmishAIRole _aiRole{ SkirmishAIRole::Rush };
        PROPERTY( Tooltip = "Faction of the player (units with a faction attribute; a Research with this id is the start bonus); empty = none" )
        hashed_string _faction{};
    };

    /** @brief 처음 놓이는 유닛 · 건물 · 자원 하나입니다. 목록의 순서대로 놓습니다(유닛 id 가 그 순서다). */
    REFLECT()
    struct SW_KIT_API SkirmishUnitPlacement
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Unit id in the unit catalog" )
        CatalogKey<RTSUnitDef> _unitID{};
        PROPERTY( Required, Min = -1, Tooltip = "Player index, -1 = nobody (resources)" )
        int32 _owner{ RTSSimulation::kNoOwner };
        PROPERTY( Required, Tooltip = "Cell; the lower-left cell of buildings and resources" )
        int2 _cell{ 0, 0 };
    };

    /** @brief 임무 트리거가 무엇을 기다리는지입니다. */
    ENUM()
    enum class SkirmishTriggerCondition : uint8
    {
        Elapsed, ///< 판을 연 뒤 `_delay` 가 지났다
        AtLeast, ///< `_player` 의 다 지어진 `_unitID` 가 `_count` 개 이상이다
        AtMost,  ///< `_player` 의 다 지어진 `_unitID` 가 `_count` 개 이하다
    };

    /**
     * @struct SkirmishTrigger
     * @brief 캠페인 임무 트리거 하나입니다(씬 데이터, 스타크래프트의 트리거). 조건이 처음 맞으면 한 번만 글 · 증원 · 승리를 냅니다.
     * @details 0 번 플레이어를 사람이 맡은 판(임무)에서만 돕니다. AI 끼리 관전하는 판은 임무가 없다.
     */
    REFLECT()
    struct SW_KIT_API SkirmishTrigger
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Name of the trigger, written to the log when it fires" )
        hashed_string _id{};
        PROPERTY( Required )
        SkirmishTriggerCondition _condition{ SkirmishTriggerCondition::Elapsed };
        PROPERTY( Min = 0, Tooltip = "AtLeast, AtMost: whose units are counted" )
        int32 _player{ 0 };
        PROPERTY( Units = s, Tooltip = "Elapsed: game time after the match opened" )
        Duration _delay{};
        PROPERTY( Tooltip = "AtLeast, AtMost: unit id that is counted" )
        CatalogKey<RTSUnitDef> _unitID{};
        PROPERTY( Min = 0 )
        int32 _count{ 1 };
        PROPERTY( Tooltip = "Center of the area in world X, Z" )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Min = 0, Tooltip = "Radius of the area the units are counted in; 0 = anywhere" )
        float32 _radius{ 0.0f };
        PROPERTY( Tooltip = "Mission text written when the trigger fires", Meta = "Localizable" )
        string _message{};
        PROPERTY( Tooltip = "Units that appear when the trigger fires" )
        vector<SkirmishUnitPlacement> _listSpawn;
        PROPERTY( Min = -1, Tooltip = "Team that wins when the trigger fires; -1 = the match goes on" )
        int32 _winningTeam{ kNoTeam };
    };

    /**
     * @struct SkirmishMap
     * @brief 교전 지도 하나입니다(씬 데이터). 크기와 절벽은 타일맵 에셋의 데이터 레이어이고, 시작 지점과 배치는 목록이다 — 지도를 바꾸거나 더하는 일에 C++ 가 없다.
     * @details 대칭은 규칙이 아니라 데이터다(양쪽 자리를 모두 적는다). 타일맵의 (x, y) 칸이 그대로 월드의 (x, z) 칸이다.
     */
    REFLECT()
    struct SW_KIT_API SkirmishMap
    {
        REFLECT_BODY();

        /** @brief 절벽 레이어의 이름입니다 — 0 이 아닌 칸이 막힌 땅이다. 타일맵에 없으면 판을 열지 않는다. */
        static constexpr const utf8* kCliffLayer = "cliff";
        static constexpr const utf8* kWaterLayer = "water";

        PROPERTY( DisplayName = "Tile Map", Tooltip = "Tile map (.tilemap.xml): its size is the map size, its data layer 'cliff' blocks the ground and the optional 'water' layer is where ships sail (non-zero)" )
        AssetRef<TileMapData> _tileMapPath;
        PROPERTY( DisplayName = "Player Starts", Tooltip = "One entry per player, in player order" )
        vector<SkirmishPlayerStart> _listPlayerStart;
        PROPERTY( DisplayName = "Placements", Tooltip = "Units, buildings and resources the match opens with, in spawn order" )
        vector<SkirmishUnitPlacement> _listPlacement;
        PROPERTY( DisplayName = "Mission Triggers", Tooltip = "Fire once each, only when a human plays player 0" )
        vector<SkirmishTrigger> _listTrigger;
    };

    /** @brief 진영 하나의 컴퓨터 상대가 쓰는 유닛입니다(비대칭 진영 — 진영마다 일꾼 · 병영 · 병력이 다르다). */
    REFLECT()
    struct SW_KIT_API SkirmishFactionUnits
    {
        REFLECT_BODY();
        PROPERTY( Required, Tooltip = "Faction id of the player starts" )
        hashed_string _faction{};
        PROPERTY( Required, DisplayName = "AI Units" )
        RTSCommanderUnits _units{};
    };

    /** @brief 한 판의 규칙 수치입니다. 값은 데이터(디렉터의 `_matchSettings`)에 있고 코드에는 기본값이 없다 — 디렉터가 그대로 넘긴다. */
    REFLECT()
    struct SW_KIT_API SkirmishMatchRules
    {
        REFLECT_BODY();
        PROPERTY( Required, DisplayName = "Hunt Interval", Tooltip = "Time between sending idle army at the enemy start to the nearest enemy building", Min = 0.1, Units = s )
        Duration _huntInterval{}; ///< 적 시작 지점에 닿아 노는 병력을 남은 적 건물로 보내는 주기
        PROPERTY( Required, DisplayName = "Arrived Radius", Tooltip = "Army within this distance of the enemy start counts as arrived", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _arrivedRadius{ 0.0f }; ///< 적 시작 지점에서 이 안이면 "닿았다"(m)
        PROPERTY( Required, DisplayName = "Start Mineral Radius", Tooltip = "Workers are sent at the start to the nearest minerals within this distance of their start", Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _startMineralRadius{ 0.0f }; ///< 시작할 때 일꾼을 보내는 광물을 시작 지점에서 찾는 반경(m)
        PROPERTY( Required, DisplayName = "Status Log Interval", Tooltip = "Time between match status log lines", Min = 0.1, Units = s )
        Duration _statusInterval{}; ///< 판 상황 로그 주기
        PROPERTY( Required, DisplayName = "AI Units" )
        RTSCommanderUnits _units{};
        PROPERTY( DisplayName = "Faction AI Units", Tooltip = "AI units of factions that build other things than AI Units" )
        vector<SkirmishFactionUnits> _listFactionUnits;
        // 컴퓨터 상대의 성향 — 모두 AI 면 시작 지점이 적은 성향(러시 · 운영), 사람과 붙으면 상대 성향이다.
        PROPERTY( Required, DisplayName = "Rush AI", Tooltip = "Player 0 when both players are AI: few workers, early small attacks" )
        RTSCommanderAIRules _rushAI{};
        PROPERTY( Required, DisplayName = "Macro AI", Tooltip = "Player 1 when both players are AI: more workers and production, later big attacks" )
        RTSCommanderAIRules _macroAI{};
        PROPERTY( Required, DisplayName = "Opponent AI", Tooltip = "The computer player against a human" )
        RTSCommanderAIRules _opponentAI{};
        /** @brief 진영 @p faction 의 컴퓨터 상대가 쓰는 유닛입니다. 진영 줄이 없으면 `_units` 입니다. */
        const RTSCommanderUnits& findUnitsOf( const hashed_string& faction ) const
        {
            const SkirmishFactionUnits* const pEntry = VectorUtil::findBy<&SkirmishFactionUnits::_faction>( _listFactionUnits, faction );
            return pEntry != nullptr ? pEntry->_units : _units;
        }
    };

    /**
     * @class SkirmishMatch
     * @brief 교전 한 판입니다. 크기 · 절벽 · 플레이어 수 · 시작 지점 · 처음 놓이는 것은 지도(`SkirmishMap`)가 정합니다.
     *        시계 · 끝 알림은 리플렉션 상태 칸(`StateIO::reflected`)이고, 월드 · 지갑 · AI 는 손 본문이 그 형식의 `serializeState` 로 싣는다.
     */
    REFLECT()
    class SW_KIT_API SkirmishMatch
    {
    public:
        /** @brief 한 플레이어의 지금 형편입니다(로그 · 화면 글). */
        struct PlayerSummary
        {
            int32 _workers{ 0 };
            int32 _army{ 0 };
            int32 _buildings{ 0 };
            int32 _primaryBalance{ 0 }; ///< 기본 자원(첫 줄) 잔액
            int32 _supplyUsed{ 0 };
            int32 _supplyCap{ 0 };
        };

        /** @brief 리플레이 한 줄입니다. 월드가 `_step` 걸음을 돈 뒤에 `_player` 가 낸 명령입니다. */
        struct ReplayEntry
        {
            uint64     _step{ 0 };
            int32      _player{ 0 };
            RTSCommand _command{};
        };

        REFLECT_BODY();

        static constexpr int32 kMinPlayerCount  = 2;
        static constexpr int32 kMaxTriggerCount = 64;      ///< 터진 트리거 비트(uint64)의 수
        static constexpr int32 kMaxPlayerCount  = 8;       ///< 사람 깃발(uint8)의 비트 수
        static constexpr uint8 kHumanPlayer0    = 1u << 0; ///< 사람 깃발 - 0 번을 사람이 맡는다
        static constexpr uint8 kHumanPlayer1    = 1u << 1;

        SkirmishMatch();

        SkirmishMatch( const SkirmishMatch& )            = delete;
        SkirmishMatch& operator=( const SkirmishMatch& ) = delete;

        /**
         * @brief 지도를 칠하고 플레이어와 배치를 놓습니다.
         * @param tileMap @p map 이 가리키는 타일맵을 읽은 것입니다(크기 · 절벽 레이어).
         * @param humanSeatMask 사람 자리 깃발(`kHumanPlayer0` · `kHumanPlayer1`, 0 이면 모두 AI). 판을 닫을 때까지 그대로이고, 처음에는 모두 사람이 몬다(자동 플레이는 `setHumanMask`). 사람 쪽 일꾼도 처음에는 광물을 캐러 간다.
         * @param startMinerals 플레이어마다 시작 광물입니다.
         * @param pCommanderTree 컴퓨터 상대의 행동 트리입니다. AI 마다 트리를 복사해 쥐어 판은 받은 때의 트리로 끝까지 돈다. 모두 사람이면 nullptr 입니다.
         * @return 지도가 틀렸거나(절벽 레이어 없음 · 플레이어 수 · 맵 밖 시작 지점 · 놓을 수 없는 배치) 월드(`RTSSimulation::tryEmplace`)가 거절하면 까닭을 남기고 false 입니다. 그러면 판을 시작하지 않는다.
         */
        [[nodiscard]] bool initialize( const RTSCatalog& catalog, const SkirmishMap& map, const TileMapData& tileMap, uint8 humanSeatMask, const SkirmishMatchRules& matchSettings,
                                       int32 startMinerals, const BehaviorTreeAsset* pCommanderTree );
        /** @brief 월드를 배속 @p timeScale 로 걸음마다 돌리고, 걸음마다 AI 를 돌려 알림을 넘기고 사냥을 판정합니다. 상태는 간격마다, 승패는 한 번 로그로 남깁니다. */
        void update( GameSeconds frameTime, float32 timeScale );
        /**
         * @brief 플레이어의 명령을 월드에 넣고 리플레이에 적습니다. 리플레이 중에는 받지 않고 0 입니다.
         * @details 컴퓨터 상대의 명령은 적지 않는다 — 같은 시작 상태와 같은 입력이면 AI 가 같은 명령을 다시 낸다.
         */
        int32 applyCommand( int32 player, const RTSCommand& command );
        /** @brief 판을 처음부터 적었으면 true 입니다(세이브를 읽은 판은 앞부분이 없다). */
        bool canReplay() const { return isOpen() && _bLogComplete != SW_FALSE; }
        /** @brief 적어 둔 명령 목록을 내줍니다(리플레이를 시작할 때). */
        vector<ReplayEntry> takeReplayLog() { return std::move( _listReplay ); }
        /** @brief 새 판을 열지 못했을 때 `takeReplayLog` 로 꺼낸 기록을 되돌려, 다음에 다시 리플레이할 수 있게 합니다. */
        void restoreReplayLog( vector<ReplayEntry>&& listEntry );
        /** @brief 방금 연 판에서 @p listEntry 를 같은 걸음에 다시 냅니다. `initialize` 바로 뒤에 부릅니다. */
        void playReplay( vector<ReplayEntry>&& listEntry );
        bool isReplaying() const { return _bReplaying != SW_FALSE; }
        /** @brief 리플레이에서 아직 내지 않은 명령 수입니다. */
        int32 countPendingReplay() const { return isReplaying() ? static_cast<int32>( _listReplay.size() - _replayCursor ) : 0; }
        /** @brief 이번까지 쌓인 월드 알림(화면용 사본)을 꺼냅니다. */
        void pollEvents( vector<RTSEvent>& outListEvent );

        /** @brief 열린 판의 월드입니다. 판을 열기 전에는 계약 위반으로 멈춥니다(`isOpen` 으로 먼저 거른다). */
        RTSSimulation&       getWorld() { return _world.value( SW_FUNCTION_SIGNATURE ); }
        const RTSSimulation& getWorld() const { return _world.value( SW_FUNCTION_SIGNATURE ); }
        /** @brief `initialize` 가 월드를 열었는지입니다. */
        bool isOpen() const { return _world.has_value(); }
        /** @brief 지금 사람이 모는 플레이어 깃발입니다(사람 자리 가운데 자동 플레이가 아닌 곳). */
        uint8 getHumanMask() const { return _humanMask; }
        /**
         * @brief 사람이 모는 자리를 열린 판에서 바꿉니다(자동 플레이를 켜고 끌 때). 사람 자리가 아닌 깃발은 버립니다. 컴퓨터 상대를 바뀐 깃발로 다시 세웁니다. 같으면 아무것도 하지 않습니다.
         * @details 걸음이 돈 뒤에 바꾼 판은 처음 자리로 다시 돌려 같은 결과를 낼 수 없어 리플레이하지 않습니다(`canReplay`).
         * @param pCommanderTree 컴퓨터 상대가 생기면 쓰는 행동 트리입니다. 모두 사람이면 nullptr 입니다.
         */
        void setHumanMask( uint8 humanMask, const BehaviorTreeAsset* pCommanderTree );
        bool hasHumanPlayer() const { return _humanMask != 0; }
        bool isHumanPlayer( int32 player ) const { return 0 <= player && player < getPlayerCount() && ( _humanMask & ( 1u << player ) ) != 0; }
        /** @brief 이번 판에 터진 임무 트리거 수입니다. */
        int32 countFiredTriggers() const;
        /** @brief 플레이어 수(지도의 시작 지점 수)입니다. 판을 열기 전에는 0 입니다. */
        int32 getPlayerCount() const { return static_cast<int32>( _listPlayer.size() ); }
        /** @brief 판 상태(세이브와 같은 바이트)의 해시입니다. 락스텝 두 프로세스가 같은 틱에 같은 값을 내야 합니다. */
        uint32 computeChecksum() const;
        /** @brief 판을 연 뒤 돈 월드 걸음 수입니다. 리플레이의 같은 걸음을 견줄 때 읽습니다. */
        uint64        getStepIndex() const { return _stepIndex; }
        PlayerSummary makeSummary( int32 player ) const;
        /** @brief 플레이어 @p player 를 맡은 컴퓨터 상대입니다. 사람이 맡았거나 범위 밖이면 nullptr 입니다(자동화 감시 값 `Skirmish.AITask`). */
        const RTSCommanderAI* findAI( int32 player ) const
        {
            const bool bKnown = 0 <= player && player < getPlayerCount();
            return bKnown ? _listPlayer[static_cast<size_t>( player )]._pAI.get() : nullptr;
        }
        /** @brief 플레이어마다 `[Skirmish] t=.. p0 workers .. army ..` 한 줄을 남깁니다. */
        void logStatus() const;

        /**
         * @brief 월드 · AI 진행 · 시계를 씁니다(핫 리로드 · 세이브).
         *        `writeState` 의 바이트로 바꿉니다. 같은 카탈로그 · 같은 사람 자리로 `initialize` 한 뒤에 부릅니다. 자동 플레이는 달라도 되고 지금 값을 지킵니다.
         *        @return 사람 자리가 다르거나 깨졌으면 false 입니다. 월드를 읽은 뒤 뒤가 깨지면 월드만 바뀐 채로 남으므로, 부르는 쪽은 실패하면 다시 `initialize` 합니다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

    private:
        /** @brief 플레이어 하나입니다. 컴퓨터 상대는 사람이 맡은 자리에 없습니다. */
        REFLECT( DevReflect )
        struct Player
        {
            REFLECT_BODY( DevReflect );
            Wallet                     _wallet; ///< 광물 · 가스 — 키트 하나만 쓰는 게임이라 매치가 들고 월드에 빌려 준다
            unique_ptr<RTSCommanderAI> _pAI;
            SkirmishPlayerStart        _start;
        };

        /** @brief 지도가 이 카탈로그로 열 수 있는지 봅니다. 틀린 것을 모두 남깁니다. */
        [[nodiscard]] bool validateMap( const RTSCatalog& catalog, const SkirmishMap& map, const TileMapData& tileMap ) const;
        /** @brief 배치를 목록 순서대로 놓습니다. 놓지 못한 것이 있으면 까닭을 남기고 false 입니다. */
        [[nodiscard]] bool placeUnits( const SkirmishMap& map );
        /** @brief 사람이 맡지 않은 자리마다 컴퓨터 상대를 새로 세웁니다(성향은 지금 사람 깃발이 정한다). 사람 자리에는 두지 않습니다. */
        void assignCommanders( const BehaviorTreeAsset* pCommanderTree );
        /** @brief 플레이어 @p player 의 일꾼을 시작 지점에서 가까운 광물로 보냅니다(사람 쪽 일꾼도 처음에는 놀지 않는다). */
        void sendWorkersToMinerals( int32 player );
        /** @brief 적 @p enemy 의 시작 지점에 닿아 놀고 있는 @p player 의 병력을 그 적의 가장 가까운 남은 건물로 보냅니다(멀리 지은 보급고가 남아 판이 끝나지 않는 일을 막는다). */
        void huntRemaining( int32 player, int32 enemy );
        /** @brief 아직 터지지 않은 임무 트리거의 조건을 보고, 맞으면 터뜨립니다. */
        void updateTriggers();
        bool isTriggerMet( const SkirmishTrigger& trigger ) const;
        void fireTrigger( const SkirmishTrigger& trigger );
        /** @brief 지금 걸음에 낼 리플레이 명령을 냅니다. */
        void applyReplayEntries();
        /** @brief 월드 걸음 하나(@p worldDelta) 뒤의 AI · 알림 · 승패 로그 · 사냥 · 상태 타이머입니다. */
        void updateAfterWorldStep( GameSeconds worldDelta );
        FUNCTION( TestCallable )
        bool isMatchEnded() const { return getWorld().isMatchEnded(); }

    private:
        PROPERTY( CustomSave )
        optional<RTSSimulation> _world;      ///< 열린 판에만 있다(경로 풀이가 같은 객체의 격자를 참조해 옮길 수 없어 제자리에 짓는다)
        ConsumerToken           _eventToken; ///< 월드의 이벤트를 꺼내는 표(이 매치 하나만 꺼낸다)
        PROPERTY( CustomSave )
        vector<Player> _listPlayer; ///< 판을 열 때 크기를 정한다 — 월드가 지갑의 주소를 쥔다
        PROPERTY( NoSave )
        vector<RTSEvent> _listEvent; ///< 화면이 꺼내 갈 사본
        PROPERTY( NoSave )
        vector<RTSEvent> _listFrameEvent;
        PROPERTY( NoSave )
        SkirmishMatchRules _settings;
        // 리플레이 기록은 싣지 않는다 — 읽은 판은 앞부분의 명령이 없어 `serializeState` 가 비운다.
        PROPERTY( NoSave )
        vector<ReplayEntry> _listReplay{}; ///< 적는 중이면 낸 명령, 리플레이 중이면 낼 명령
        PROPERTY( NoSave )
        size_t _replayCursor{ 0 }; ///< 리플레이에서 다음에 낼 줄
        PROPERTY( NoSave )
        uint64 _stepIndex{ 0 }; ///< 판을 연 뒤 돈 월드 걸음 수
        PROPERTY( NoSave )
        uint8 _bReplaying{ SW_FALSE };
        PROPERTY( NoSave )
        uint8 _bLogComplete{ SW_TRUE };
        PROPERTY( RuntimeState )
        Countdown _statusTimer{}; ///< 다음 상태 로그까지 남은 시간
        PROPERTY( NoSave )
        vector<SkirmishTrigger> _listTrigger; ///< 판을 열 때 지도에서 받는다
        PROPERTY( RuntimeState )
        uint64 _firedTriggers{ 0 }; ///< 터진 트리거 비트(목록 순서)
        PROPERTY( RuntimeState )
        Countdown _huntTimer{}; ///< 다음 정리 사냥까지 남은 시간
        PROPERTY( CustomSave )
        uint8 _humanSeatMask; ///< 사람 자리 깃발(`kHumanPlayer0` · `kHumanPlayer1`) — 판을 열 때 정한 구성이다
        PROPERTY( CustomSave )
        uint8 _humanMask; ///< 지금 사람이 모는 자리 깃발(`_humanSeatMask` 안)
        PROPERTY( RuntimeState, Min = 0, Max = 1 )
        uint8 _bReportedOver{ SW_FALSE };
    };
} // namespace sw
