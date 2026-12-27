/**
 * @file SkirmishGameModeComponent.h
 * @brief RTS 키트의 교전 한 판 디렉터입니다(지도 · 플레이어 수는 씬 데이터 `SkirmishMap`). 한 판(`SkirmishMatch`), 속도 · 일시정지를 맡고 사람의 명령을 값(`RTSCommand`)으로 받습니다.
 * @details 언리얼의 GameMode/GameState 에 해당합니다. 씬에 하나만 둡니다. 규칙(채취, 생산, 전투, 안개, AI)은 `RTSSimulation`, `RTSCommanderAI`, `SkirmishMatch` 가 맡는다.
 *          고르기 · 명령 입력(`RTSCommandInputComponent`)과 모습(`RTSBattlefieldViewComponent` · `RTSUnitViewComponent`)은 클라이언트 모듈(`Game_Client_RealTimeStrategy`)의 것이고,
 *          이 디렉터의 명령 · 읽기 API 로만 판을 본다.
 *
 *          사람의 명령은 모두 `submitCommand` 한 곳으로 들어온다. 이 디렉터는 월드에 바로 적용하고, 2 인 대전 디렉터(게임이 락스텝 키트와 섞은 파생)는 판을 여는 자리(`openPlayers`) ·
 *          걸음(`stepMatch`) · 명령을 덮어 명령을 락스텝 입력에 싣는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/Component/RTSGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/SkirmishMatch.h"
#include "Game/Framework/Runtime/Base/Flow/GameSpeedControl.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Character/AI/BehaviorTreeAsset.h"
#include "Game/Framework/Runtime/Character/AI/IBehaviorTreeDebugSource.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    struct RTSCommand;

    /**
     * @class SkirmishGameModeComponent
     * @brief 1 대 1 한 판을 진행합니다. 플레이가 시작되면 유닛 데이터를 읽고 판을 엽니다. 사람(파랑) 대 컴퓨터이며, 자동 플레이면 컴퓨터 대 컴퓨터입니다.
     * @details 판(월드, AI 진행)은 손 본문, 배속 · 판 정체는 리플렉션 상태 칸으로 게임 상태 스냅샷의 컴포넌트 섹션에 실려 핫 리로드와 세이브를 넘긴다.
     *          움직이던 유닛은 앞 명령의 경로를 다시 구한다. 고른 유닛 · 부대는 판 상태가 아니다 — 이 화면 사람의 것이라 클라이언트의 명령 입력 컴포넌트가 자기 구간에 싣는다
     *          (락스텝 체크섬 · 서버의 판 상태에 화면 상태가 섞이지 않는다).
     */
    REFLECT( Category = "RealTimeStrategy", DisplayName = "Skirmish Game Mode", Tooltip = "Runs the one-on-one skirmish match and takes the player commands" )
    class SW_KIT_API SkirmishGameModeComponent : public RTSGameModeComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SkirmishGameModeComponent );

        explicit SkirmishGameModeComponent( GameObject& owner );
        ~SkirmishGameModeComponent() override;

        /** @brief @p manager 의 스커미시 디렉터(씬에 하나)입니다. 없으면 nullptr, 둘 이상이면 오류를 남기고 nullptr 입니다(감시 값 · 개발 명령이 등록 순서로 고르지 않는다). */
        static SkirmishGameModeComponent* findInScene( const GameObjectManager& manager );

        // ---- 읽기(클라이언트 모듈) ----
        const RTSSimulation& getWorld() const override { return _match.getWorld(); }
        const SkirmishMatch& getMatch() const { return _match; }
        /** @brief `IBehaviorTreeDebugSource` 포트의 몸통입니다 — 컴퓨터 상대(`SkirmishMatch::findAI`)마다 실행기 하나를 @p outList 에 더합니다. 행동 트리 창이 `findInterface` 로 찾는다. */
        void collectBehaviorTreeRunners( vector<BehaviorTreeDebugRunner>& outList ) const;
        bool isLocalPlayerHuman() const override { return _match.isReplaying() == false && _match.isHumanPlayer( getLocalPlayer() ); } ///< 리플레이는 구경이다
        /** @brief 두 진영의 유닛 · 건물 수의 합입니다(AI 가 일꾼 · 군대를 늘리는지 본다). */
        FUNCTION( Watch = "Skirmish.UnitCount", Tooltip = "Units and buildings of both players" )
        optional<uint32> findUnitCount() const;
        /** @brief 한 단계 넘게 진급한 살아 있는 유닛 수입니다. 판이 열리기 전이면 값이 없다. */
        FUNCTION( Watch = "Skirmish.VeteranCount", Tooltip = "Living units with at least one veteran rank" )
        optional<uint32> findVeteranCount() const;
        /** @brief 이 화면 플레이어의 모자란 전력(쓰는 양 - 내는 양, 넉넉하면 0)입니다. */
        FUNCTION( Watch = "Skirmish.PowerShortage", Tooltip = "Power the local player is short of (0 when powered)" )
        optional<uint32> findPowerShortage() const;
        /** @brief 이 화면 플레이어가 끝낸 연구 · 시대 · 진영 보너스 수입니다. */
        FUNCTION( Watch = "Skirmish.ResearchCount", Tooltip = "Researches the local player finished" )
        optional<uint32> findResearchCount() const;
        /** @brief 이 화면 플레이어의 충전이 끝난 초무기 수입니다. */
        FUNCTION( Watch = "Skirmish.SuperweaponReadyCount", Tooltip = "Charged superweapons of the local player" )
        optional<uint32> findSuperweaponReadyCount() const;
        /** @brief 이 화면 플레이어의 순찰 중인 유닛 수입니다. */
        FUNCTION( Watch = "Skirmish.PatrolCount", Tooltip = "Local player units on patrol" )
        optional<uint32> findPatrolCount() const;
        /** @brief 이 화면 플레이어의 살아 있는 영웅 수입니다. */
        FUNCTION( Watch = "Skirmish.HeroCount", Tooltip = "Living heroes of the local player" )
        optional<uint32> findHeroCount() const;
        /** @brief 이 화면 플레이어의 건물 · 수송에 타고 있는 유닛 수입니다. */
        FUNCTION( Watch = "Skirmish.GarrisonCount", Tooltip = "Local player units inside buildings or transports" )
        optional<uint32> findGarrisonCount() const;
        /** @brief 이 화면 플레이어의 잔액이 0 보다 큰 자원 종류 수입니다. */
        FUNCTION( Watch = "Skirmish.OwnedResourceCount", Tooltip = "Resources the local player has any of" )
        optional<uint32> findOwnedResourceCount() const;
        /** @brief 명령 없이 서 있는 이 화면 플레이어의 배 수입니다. */
        FUNCTION( Watch = "Skirmish.IdleShipCount", Tooltip = "Local player ships without orders" )
        optional<uint32> findIdleShipCount() const;
        /** @brief 이 화면 플레이어가 가진 건물(성벽 포함) 수입니다. */
        FUNCTION( Watch = "Skirmish.OwnedBuildingCount", Tooltip = "Buildings the local player owns" )
        optional<uint32> findOwnedBuildingCount() const;
        /** @brief 열려 있는 성문 수입니다. */
        FUNCTION( Watch = "Skirmish.OpenGateCount", Tooltip = "Gates standing open" )
        optional<uint32> findOpenGateCount() const;
        /** @brief 첩보원이 전력을 끊어 둔 플레이어 수입니다. */
        FUNCTION( Watch = "Skirmish.BlackoutCount", Tooltip = "Players whose power a spy has cut" )
        optional<uint32> findBlackoutCount() const;
        /** @brief 터진 임무 트리거 수입니다. */
        FUNCTION( Watch = "Skirmish.TriggerCount", Tooltip = "Mission triggers that fired" )
        optional<uint32> findTriggerCount() const;
        /** @brief 리플레이 중이면 1 입니다. */
        FUNCTION( Watch = "Skirmish.Replaying", Tooltip = "1 while a replay runs" )
        optional<uint32> findReplaying() const;
        /** @brief 리플레이에서 아직 내지 않은 명령 수입니다. */
        FUNCTION( Watch = "Skirmish.PendingReplayCount", Tooltip = "Replay commands not issued yet" )
        optional<uint32> findPendingReplayCount() const;
        /** @brief 이 화면 플레이어의 눈에 지금 보이는 적 유닛 · 건물 수입니다(전장의 안개 — `RTSSimulation::isVisibleTo`). */
        FUNCTION( Watch = "Skirmish.VisibleEnemyCount", Tooltip = "Enemy units and buildings the local player sees through the fog of war" )
        optional<uint32> findVisibleEnemyCount() const;
        /** @brief 이 화면 플레이어의 적이 가진 살아 있는 @p defID 유닛 수입니다(짓는 중인 것 포함, 보이는지와 무관). */
        FUNCTION( Watch = "Skirmish.EnemyUnitCount", Tooltip = "Living units of the kind key (unit id) the local player's enemies own, seen or not" )
        optional<uint32> findEnemyUnitCount( const hashed_string& defID ) const;
        /** @brief 이 화면 플레이어의 적이 가진 살아 있는 @p defID 유닛의 체력 합입니다. */
        FUNCTION( Watch = "Skirmish.EnemyHealth", Tooltip = "Summed health of the living units of the kind key (unit id) the local player's enemies own" )
        optional<float32> findEnemyHealth( const hashed_string& defID ) const;
        /** @brief 이 화면 플레이어의 @p defID 유닛 중 가장 큰 X 입니다. 그 유닛이 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.OwnUnitX", Tooltip = "Largest X of the local player's living units of the kind key (unit id)" )
        optional<float32> findOwnUnitX( const hashed_string& defID ) const;
        /** @brief 적의 @p defID 유닛 중 가장 큰 X 입니다. 그 유닛이 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.EnemyUnitX", Tooltip = "Largest X of the living units of the kind key (unit id) the local player's enemies own" )
        optional<float32> findEnemyUnitX( const hashed_string& defID ) const;
        /** @brief 이 화면 플레이어의 유닛 중 지금 명령이 이동이나 공격 이동인 수입니다(고르기 상한과 무관). */
        FUNCTION( Watch = "Skirmish.MovingCount", Tooltip = "Local player units whose current order is a move or an attack-move" )
        optional<uint32> findMovingCount() const;
        /** @brief 이 화면 플레이어 지갑의 자원 @p resource 잔액입니다. */
        FUNCTION( Watch = "Skirmish.Balance", Tooltip = "Local player's balance of the resource key (Minerals, Gas, Crystal)" )
        optional<int64> findBalance( const hashed_string& resource ) const;
        /** @brief 이 화면 플레이어가 끝낸 시대 연구 수입니다(0 = 첫 시대). */
        FUNCTION( Watch = "Skirmish.Age", Tooltip = "Age researches the local player finished (0 = the first age)" )
        optional<int32> findAge() const;
        /** @brief 판 상태(세이브와 같은 바이트)의 해시입니다. 일시정지 중에는 그대로다. */
        FUNCTION( Watch = "Skirmish.StateChecksum", Tooltip = "Hash of the match state bytes (unchanged while the match is paused)" )
        optional<uint32> findStateChecksum() const;
        /** @brief 판을 연 뒤 돈 월드 걸음 수입니다. */
        FUNCTION( Watch = "Skirmish.StepCount", Tooltip = "World steps since the match opened (a replay starts again at 0)" )
        optional<uint64> findStepCount() const;
        /** @brief 지금 배속입니다(1 = 보통). 2 인 대전에서는 쓰지 않아 처음 값 그대로다. */
        FUNCTION( Watch = "Skirmish.TimeScale", Tooltip = "Time scale of the match (1 = normal speed)" )
        float32 getTimeScale() const { return _speed.getTimeScale(); }
        /** @brief 일시정지 중이면 true 입니다. */
        FUNCTION( Watch = "Skirmish.SpeedPaused", Tooltip = "1 while the match is paused" )
        bool isSpeedPaused() const { return _speed.isPaused(); }
        /** @brief 지금 판을 처음부터 다시 돌리며 낸 명령을 그대로 냅니다(구경). 처음부터 적지 못한 판 · 네트워크 대전은 false 입니다. */
        [[nodiscard]] bool startReplay();
        /** @brief 컴퓨터가 맡은 플레이어 수입니다.자동 플레이로 열렸으면 지도의 플레이어 수다. */
        FUNCTION( Watch = "Skirmish.AIPlayerCount", Tooltip = "Players the AI commander plays - every player of the map when the match opened in autoplay" )
        int32 countAIPlayers() const;
        /**
         * @brief 플레이어 @p player 를 맡은 컴퓨터 상대의 행동 트리가 도는 잎(`GatherIdle` · `TrainWorkers` · `Defend` …)이고, 도는 잎이 없으면 `none` 입니다.
         *        그 플레이어를 컴퓨터가 맡지 않았거나 씬에 디렉터가 둘이면(`findInScene`) 값이 없다.
         */
        FUNCTION( Watch = "Skirmish.AITask", Tooltip = "Active behavior tree task of the AI commander playing player key (0 or 1)" )
        optional<string> findAITaskName( int32 player ) const;
        /** @brief 마지막 걸음(`updateGame`)에 나온 알림입니다. 다음 걸음이 비운다(시간이 멈춘 걸음도 비운다). */
        const vector<RTSEvent>& getStepEvents() const { return _listStepEvent; }
        /**
         * @brief 이 판의 정체입니다 — 새 판을 열 때마다 새로 뽑고(0 은 아직 열지 않음) 세이브를 읽으면 그 판의 것이 된다. 유닛 id 를 따로 저장하는 쪽(고르기)이 같은 판의 것인지 견준다.
         * @details 유닛 id(슬롯 · 세대)는 판마다 처음부터 다시 나가 다른 판의 id 와 겹친다. 락스텝 체크섬(판 상태)에는 들지 않는다 — 두 프로세스가 저마다 뽑는다.
         */
        uint64 getMatchID() const { return _matchID; }
        /** @brief 씬이 적은 지도를 고치는 창구입니다(RTS Map 창). 다음 판을 열 때 읽는다. */
        SkirmishMap& getMutableMap() { return _map; }
        /** @brief 판을 바로 고치는 창구입니다(2 인 대전 파생, 판을 꾸미는 개발 명령). 락스텝으로 보내지 않습니다. */
        SkirmishMatch& getMutableMatch() { return _match; }

        // ---- 명령(판이 열려 끝나기 전까지만 받는다, 게임 스레드) ----
        /**
         * @brief 사람의 명령 하나를 냅니다. 이 화면의 플레이어로 월드에 바로 적용해 받은 유닛 수를 반환합니다(2 인 대전 파생은 다음 락스텝 입력에 싣고 -1 — 아직 적용 전).
         * @details 개발 명령(`skirmish.order`)과 입력이 같은 길로 들어온다. 판이 열리기 전이거나 끝났으면 0 입니다.
         */
        virtual int32 submitCommand( RTSCommand&& command );
        /** @brief 속도 · 일시정지 입력 하나를 넘깁니다(눌린 액션마다 한 번). 판이 열리기 전이면 거절하고 false 입니다(2 인 대전 파생도 거절한다 — 두 프로세스가 같은 걸음이어야 한다). */
        [[nodiscard]] virtual bool submitTimeInput( GameSpeedCommand command );

    protected:
        /** @brief 유닛 데이터를 읽고 판을 엽니다. 사람(파랑) 대 컴퓨터이며, 자동 플레이면 컴퓨터 대 컴퓨터입니다. */
        [[nodiscard]] bool startGame() override;
        /** @brief 지난 걸음의 알림을 비우고 베이스 흐름(도는 판이면 `updateMatch`)을 탑니다. 시간이 멈춘 걸음 · 끝난 판도 비워 클라이언트가 같은 알림을 두 번 받지 않는다. */
        void updateGame( GameSeconds frameTime ) override;
        /** @brief 판을 한 걸음 진행하고, 이긴 팀이 나오면 이 화면의 플레이어 쪽에서 본 결과로 `finishMatch` 를 부릅니다. */
        void updateMatch( GameSeconds frameTime ) override;

        /**
         * @brief 새 판에서 사람이 맡을 플레이어 깃발(`SkirmishMatch::kHumanPlayer0` …)입니다. 여기서는 0 번, 자동 플레이면 없음(0)입니다.
         * @details 2 인 대전 파생이 덮어 대전 링크를 열고 두 플레이어를 낸다. 없음(nullopt)이면 판을 열지 않는다 — 까닭은 덮은 쪽이 남긴다.
         */
        [[nodiscard]] virtual optional<uint8> openPlayers( bool bAutoPlay );
        /** @brief 이 판을 다시 열어 리플레이할 수 있는지입니다. 네트워크 대전 파생은 아니라고 답합니다. */
        virtual bool isReplayAllowed() const { return true; }
        /** @brief 한 프레임만큼 판을 진행합니다. 여기서는 일시정지가 아니면 배속대로 한 번이고, 2 인 대전 파생은 모인 락스텝 틱만큼이다. */
        virtual void stepMatch( GameSeconds frameTime );
        /** @brief 씬이 적은 지도입니다(플레이어 수 — 판을 열기 전에도 읽는다). */
        const SkirmishMap& getMap() const { return _map; }
        /** @brief 판(월드, AI 진행)을 씁니다. 배속 · 일시정지는 리플렉션 칸 `_speed` 다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 이번 걸음에 유닛이 부서졌으면 그 자리에서 `_unitDiedSound` 를 한 번 냅니다. */
        void playUnitDiedSound();

    private:
        PROPERTY( Category = "Data", DisplayName = "Commander Tree", Tooltip = "Behavior tree (.bt.xml) of the computer opponent; its task names are the rts.* tasks of the RTS kit" )
        AssetRef<BehaviorTreeAsset> _commanderTreePath;
        PROPERTY( Category = "Map", DisplayName = "Map", Tooltip = "Ground, player starts and first units of the match; required" )
        SkirmishMap _map{};
        PROPERTY( Required, Category = "Rules", DisplayName = "Match", Tooltip = "Rules, AI units and AI styles of the match; every value is required" )
        SkirmishMatchRules _matchSettings{};
        PROPERTY( Category = "Time", DisplayName = "Speed Range", Tooltip = "Slowest and fastest time scale and the factor of one step; required" )
        GameSpeedRange _speedRange{};
        PROPERTY( Category = "Sound", DisplayName = "Unit Died Sound", Tooltip = "Sound event at the place where a unit is destroyed (once a step; empty is silent)" )
        hashed_string _unitDiedSound{};

        BoundAssetRef<BehaviorTreeAsset> _pCommanderTree;
        PROPERTY( Interface = IBehaviorTreeDebugSource )
        BehaviorTreeDebugSourcePort<SkirmishGameModeComponent> _commanderDebugSource{ *this };
        PROPERTY( CustomState )
        SkirmishMatch _match;
        PROPERTY( Transient )
        vector<RTSEvent> _listStepEvent; ///< 이번 걸음의 알림 — 읽으면 비운다
        PROPERTY( RuntimeState )
        GameSpeedControl _speed{}; ///< 배속 · 일시정지(2 인 대전에서는 쓰지 않는다). 읽은 배속의 범위는 그 형식의 읽기 검사가 본다
        PROPERTY( RuntimeState )
        uint64 _matchID{ 0 }; ///< `getMatchID`. 0 은 판이 없다는 뜻이라 읽기가 거절한다
        PROPERTY( Transient )
        uint8                  _bAutoPlayChangeReported : 1; ///< 판이 열린 뒤 자동 플레이가 바뀐 것을 한 번 알렸다
        [[maybe_unused]] uint8 _reserved                : 7;
    };
} // namespace sw
