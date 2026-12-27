/**
 * @file ParkGameModeComponent.h
 * @brief 테마파크 키트(`Game_ThemePark`)의 디렉터 — 배치 데이터로 공원을 열고 시뮬레이션 · 코스터 열차 · 건설 · 자동 건설을 돌립니다.
 * @details 언리얼의 GameMode/GameState 에 해당합니다. 씬에 하나만 둡니다. 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다.
 *          손님, 대기줄, 티켓, 평점은 `ThemeParkSimulation` 이, 코스터 트랙, 물리, 평가는 `CoasterTrackBuilder`, `CoasterTrain`, `CoasterRideStats` 가 맡는다.
 *          손님 · 놀이기구 · 레일 모습과 입력, 코스터 탑승 시점은 클라이언트 모듈(`Game_Client_ThemePark` 의 `ParkViewComponent`)이 이 디렉터의 명령 · 읽기 API 로만
 *          다룬다 — 전용 서버는 그 모듈을 짓지 않는다.
 *          배치 데이터의 자리는 공원 원점 기준이고 원점은 이 오브젝트의 씬 컴포넌트다 — 하위 레벨로 얹은 공원(`SceneSubLevelSubsystem` 의 앵커)이 얹은 자리에서 열린다.
 *          시뮬레이션과 트랙은 월드 좌표로 돈다.
 *
 *          틱 규칙, 상태 바이트 보류는 베이스 `GameModeComponent` 가 맡는다. 디렉터는 `PrePhysics` 에서 상태를 쓰고, 뷰와 카메라 리그는 그 뒤에 읽는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Reference/DataPath.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrain.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"
#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ThemeParkSimulation.h"
#include "Game/Framework/Runtime/Base/GameMode/GameModeComponent.h"
#include "Game/Framework/Runtime/Base/Minigame/IMinigameResultSource.h"
#include "Game/Framework/Runtime/Character/Navigation/NavGrid.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/Wallet.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;

    /**
     * @class ParkGameModeComponent
     * @brief 공원 한 판을 진행합니다. 플레이가 시작되면 데이터를 읽고 시뮬레이션을 열어, 처음 두 개(가장 싼 평지 놀이기구와 코스터)를 건설합니다.
     * @details 시뮬레이션, 건설한 것, 열차 위치는 PROPERTY 가 아니라 `writeState` 로 게임 상태 스냅샷의 컴포넌트 섹션에 실려 핫 리로드와 세이브를 넘긴다.
     *          코스터 트랙은 배치 데이터에서 다시 만든다.
     */
    REFLECT( Category = "ThemePark", DisplayName = "Park Game Mode", Tooltip = "Runs the park simulation, the coaster trains and building; the park layout is placed at this object's scene component" )
    class SW_KIT_API ParkGameModeComponent : public GameModeComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 건설할 수 있는 놀이기구 하나입니다. 키트의 배치 정의(자리는 월드로 옮겼다)에 건설한 뒤의 번호를 더합니다. */
        struct RidePlacement : ParkRidePlacement
        {
            int32 _rideIndex{ constant::invalid_index::kInt32 }; ///< 건설했으면 시뮬레이션의 놀이기구 번호.
        };

        explicit ParkGameModeComponent( GameObject& owner );
        ~ParkGameModeComponent() override;

        // ---- 명령(판이 열린 동안만 받는다, 게임 스레드) ----
        /** @brief 배치 하나를 건설합니다. 판이 열리지 않았거나 없는 번호 · 이미 지은 것 · 돈 부족 · 테스트 운행 실패면 false 입니다. */
        [[nodiscard]] bool submitBuild( int32 placementIndex );
        /** @brief 아직 건설하지 않은 것 중 가장 싼 것을 건설합니다. 남은 것이 없거나 돈이 모자라면 false 입니다. */
        [[nodiscard]] bool submitBuildCheapest();
        /** @brief 지은 놀이기구를 닫거나 엽니다. 없는 번호면 false 입니다. */
        [[nodiscard]] bool submitToggleRideOpen( int32 rideIndex );
        /** @brief 지은 놀이기구의 표값을 @p delta 만큼 바꿉니다. 없는 번호면 false 입니다. */
        [[nodiscard]] bool submitRidePriceChange( int32 rideIndex, int32 delta );
        /** @brief 입장료를 @p delta 만큼 바꿉니다(0 아래로는 내려가지 않는다). 판이 열리지 않았으면 false 입니다. */
        [[nodiscard]] bool submitEntryFeeChange( int32 delta );
        /** @brief 직원을 고용합니다. 판이 열리지 않았거나 상한이면 false 입니다. */
        [[nodiscard]] bool submitHireStaff( ParkStaffRole role );
        /** @brief 아직 짓지 않은 동물 우리 중 가장 싼 것을 짓습니다. 남은 것이 없거나 돈이 모자라면 false 입니다. */
        [[nodiscard]] bool submitBuildExhibit();
        /** @brief 적합도가 가장 낮은 우리의 구성을 한 단계 고칩니다. 우리가 없거나, 이미 맞거나, 돈이 없으면 false 입니다. */
        [[nodiscard]] bool submitImproveExhibit();

        // ---- 읽기(클라이언트 모듈. 디렉터는 틱 뒤에만 쓴다) ----
        const ThemeParkSimulation& getSimulation() const { return _simulation; }
        FUNCTION( Watch = "ThemePark.GuestCount", Tooltip = "Guests in the park of the first park game mode" )
        uint32 getGuestCount() const { return _simulation.getGuestCount(); }
        FUNCTION( Watch = "ThemePark.AverageHappiness", Tooltip = "Average happiness (0..1) of the guests in the first park game mode" )
        float32 getAverageHappiness() const { return _simulation.getAverageHappiness(); }
        /** @brief 지금까지 난 놀이기구 고장 수입니다. */
        FUNCTION( Watch = "ThemePark.BreakdownCount", Tooltip = "Ride breakdowns so far in the first park game mode" )
        uint32 getBreakdownCount() const;
        FUNCTION( Watch = "ThemePark.StaffCount", Tooltip = "Hired staff in the first park game mode" )
        uint32 getStaffCount() const { return static_cast<uint32>( _simulation.getStaff().size() ); }
        FUNCTION( Watch = "ThemePark.LitterCleaned", Tooltip = "Litter pieces cleaned by handymen" )
        uint32 getLitterCleanedCount() const { return _simulation.getLitterCleanedCount(); }
        FUNCTION( Watch = "ThemePark.AccidentCount", Tooltip = "Ride accidents so far" )
        uint32 getAccidentCount() const { return _simulation.getAccidentCount(); }
        FUNCTION( Watch = "ThemePark.EscapeCount", Tooltip = "Animal escapes so far" )
        uint32 getEscapeCount() const { return _simulation.getEscapeCount(); }
        /** @brief 우리 안의 동물 수(탈출한 것은 빼고)입니다. */
        FUNCTION( Watch = "ThemePark.AnimalCount", Tooltip = "Animals inside exhibits" )
        uint32 getAnimalCount() const;
        FUNCTION( Watch = "ThemePark.BirthCount", Tooltip = "Animals born so far" )
        uint32 getBirthCount() const { return _simulation.getBirthCount(); }
        FUNCTION( Watch = "ThemePark.RepairCount", Tooltip = "Broken rides a mechanic has reached so far" )
        uint32 getMechanicRepairCount() const { return _simulation.getMechanicRepairCount(); }
        FUNCTION( Watch = "ThemePark.RideCount", Tooltip = "Built rides and exhibits" )
        uint32 getRideCount() const { return static_cast<uint32>( _simulation.getRides().size() ); }
        FUNCTION( Watch = "ThemePark.ParkRating", Tooltip = "Park rating" )
        int32 getParkRating() const { return _simulation.getParkRating(); }
        FUNCTION( Watch = "ThemePark.EntryFee", Tooltip = "Entry fee a guest pays at the gate" )
        int32 getEntryFee() const { return _simulation.getSettings()._entryFee; }
        FUNCTION( Watch = "ThemePark.Cash", Tooltip = "Money in the park bank" )
        int64 getCash() const { return _wallet.getBalance( _settings._currency ); }
        /** @brief 지은 놀이기구 @p rideID(코스터는 설계 id)의 표값입니다. 짓지 않았으면 값이 없습니다. */
        FUNCTION( Watch = "ThemePark.TicketPrice", Tooltip = "Ticket price of the built ride whose id is key" )
        optional<int32> findTicketPrice( const hashed_string& rideID ) const;
        /** @brief 지은 놀이기구 @p rideID 에 줄 선 손님 수입니다. 짓지 않았으면 값이 없습니다. */
        FUNCTION( Watch = "ThemePark.QueueLength", Tooltip = "Guests in the queue of the built ride whose id is key" )
        optional<int32>              findQueueLength( const hashed_string& rideID ) const;
        const vector<RidePlacement>& getPlacements() const { return _listPlacement; }
        /** @brief 공원 원점의 요(라디안)입니다 — 놀이기구 모습이 공원과 함께 돈다. */
        float32 getParkYaw() const { return _parkYaw; }
        /** @brief 코스터 번호의 열차를 반환합니다. 없으면 nullptr 입니다. */
        const CoasterTrain* findCoasterTrain( int32 coasterIndex ) const;
        /** @brief 배치 @p placementIndex 에 건설한 코스터의 번호입니다. 코스터가 아니거나 건설 전이면 nullopt 입니다. */
        [[nodiscard]] optional<int32> findCoasterIndex( int32 placementIndex ) const;
        /** @brief 공원이 새로 열리거나 복원될 때마다 오르는 번호입니다(열린 판은 1 이상) — 뷰는 이 값이 바뀌면 모습을 모두 다시 세운다. 건설은 올리지 않는다. */
        uint32 getParkRevision() const { return _parkRevision; }
        /** @brief 손님이 @p from 에서 @p to 로 걷는 길의 점(시작은 뺀다)입니다 — 뷰가 그 자리에 길을 깐다. */
        void findGuestRoute( const float3& from, const float3& to, vector<float3>& outListPoint ) const;
        /** @brief 공원과 놀이기구의 지금 상태를 로그로 남깁니다. */
        void logStatus() const override;
        void collectMinigameResult( vector<MinigameResultValue>& outListValue ) const;

    protected:
        /** @brief 배치 데이터를 읽고 공원을 열어 처음 두 개(가장 싼 평지 놀이기구와 코스터)를 건설합니다. */
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               updateGame( GameSeconds frameTime ) override;
        /** @brief 공원 상태(시뮬레이션, 건설한 배치, 열차 위치)를 씁니다. 금고는 상태 칸이다. `ComponentStateCodec::captureObject` 가 부릅니다. */
        void serializeGameState( StateIO& io ) override;

    private:
        /** @brief 건설한 코스터 하나입니다. 트랙은 열차가 가리키므로 힙에 둡니다(목록이 자라도 주소가 그대로입니다). */
        struct CoasterState
        {
            unique_ptr<CoasterTrack> _pTrack{};
            CoasterTrain             _train{};
            int32                    _placementIndex{ constant::invalid_index::kInt32 };
        };

    private:
        /** @brief 배치 데이터(공원 원점 기준)를 월드 자리로 옮겨 놀이기구 목록을 만들고 정문을 정합니다. 이 오브젝트에 씬 컴포넌트가 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool placeLayout( const ParkLayout& layout );
        /** @brief 손님이 걷는 격자를 세우고 막는 오브젝트(정적 바디)와 평지 놀이기구의 땅을 막습니다. 막는 오브젝트에 정적 바디가 없으면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool rebuildWalkGrid();
        /** @brief 씬의 열린 월드 상태(하위 레벨이라 바탕 씬의 것)에 공유 땅이 있으면 @p simulation 이 그 땅을 빌립니다(이후 지은 놀이기구의 영역이 남의 셀과 겹치면 건설이 거절된다). 땅이 없으면 단독입니다(선택 연동). */
        void bindSharedLand( ThemeParkSimulation& simulation ) const;
        /**
         * @brief 배치의 코스터(트랙, 열차)를 만듭니다. 배치나 설계가 없으면 nullptr 을 반환합니다.
         * @details 건설(`buildPlacement`)과 복원이 같은 트랙을 만든다. 테스트 운행은 건설만 돈다. 열차는 트랙을 가리키므로 트랙째 힙에 둔다.
         */
        unique_ptr<CoasterState> createCoaster( int32 placementIndex ) const;
        /** @brief 설계도 하나를 건설합니다(돈이 모자라면 false). 모습은 클라이언트 뷰가 세웁니다. */
        bool buildPlacement( int32 placementIndex );
        /** @brief 아직 건설하지 않은 것 중 가장 싼 것을 건설합니다. */
        bool buildCheapestRemaining();
        /** @brief 아직 건설하지 않고 @p predicate 가 받는 배치 중 가장 싼 것의 번호입니다. 없으면 비어 있습니다. */
        template <typename TPredicate>
        [[nodiscard]] optional<int32> findCheapestPending( TPredicate predicate ) const;
        /** @brief 판이 열렸고 지은 놀이기구 번호면 true 입니다. */
        [[nodiscard]] bool hasRide( int32 rideIndex ) const;

    private:
        PROPERTY( Category = "Data", DisplayName = "Park Layout", Tooltip = "Gate, cash and ride placement XML" )
        DataPath _parkDataPath{};
        PROPERTY( Category = "Scene", DisplayName = "Gate", Tooltip = "Object whose position is the park gate; empty uses the park layout" )
        GameObjectHandle _gate{};
        PROPERTY( Category = "Park", DisplayName = "Walk Blockers", Tooltip = "Scene objects with a static body (stalls, benches, bins) that guests and paths go around" )
        vector<GameObjectHandle> _listWalkBlocker{};
        PROPERTY( Category = "Park", DisplayName = "Walk Cell Size", Tooltip = "Edge of one cell of the guest walk grid", Min = 0.1, Units = m )
        float32 _walkCellSize{ 1.0f };
        PROPERTY( Category = "Park", DisplayName = "Walk Clearance", Tooltip = "Guests keep this far from blockers and ride lots (half the path width)", Min = 0.0, Units = m )
        float32 _walkClearance{ 1.2f };
        PROPERTY( Category = "Build", DisplayName = "Auto Build Interval", Tooltip = "Time between automatic builds when auto play is on", Min = 1.0, Units = s )
        Duration _autoBuildInterval{ Duration::fromSeconds( 20 ) };
        PROPERTY( Category = "Debug", DisplayName = "Status Log Interval", Tooltip = "Time between status log lines", Min = 0.1, Units = s )
        Duration _statusLogInterval{ Duration::fromSeconds( 10 ) };
        PROPERTY( Required, Category = "Sound", DisplayName = "Blocked Sound" )
        hashed_string _blockedSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Built Sound" )
        hashed_string _builtSound;

        PROPERTY( Transient )
        NavGrid _walkGrid; ///< 시뮬레이션이 빌린다(먼저 만들고 나중에 사라진다). 배치 데이터로 `startGame` 이 다시 세워 싣지 않는다
        PROPERTY( CustomState )
        ThemeParkSimulation _simulation; ///< 리플렉션 읽기 뒤 `valueInitialized` 가 설정으로 연 다음에 읽는다
        PROPERTY( RuntimeState )
        Wallet _wallet{}; ///< 공원 금고. 한 판 임시 상태라 디렉터가 보관하고 빌려 준다(디렉터 계약 ③). 시뮬레이션은 빌리기만 한다
        PROPERTY( Transient )
        int32                                  _startingCash;   ///< 이 판을 연 돈(배치 데이터) — 나갈 때 번 돈을 센다
        shared_ptr<const CoasterLayoutCatalog> _pLayoutCatalog; ///< 연 배치가 쥔 판 그대로(다시 읽힌 판은 다음 판이 쓴다)
        PROPERTY( Transient )
        ThemeParkRules _settings; ///< 배치 데이터의 규칙이라 싣지 않는다(입장료는 시뮬레이션이 싣는다)
        PROPERTY( CustomState )
        vector<RidePlacement> _listPlacement; ///< 배치 데이터로 서고, 손 본문은 건설한 놀이기구 번호만 싣는다
        PROPERTY( CustomState )
        vector<unique_ptr<CoasterState>> _listCoaster; ///< 트랙은 배치에서 다시 만들고 열차 거리 · 속도만 손으로 싣는다
        PROPERTY( RuntimeState )
        Countdown _autoBuildTimer{}; ///< 다음 자동 건설까지 남은 시간
        PROPERTY( Transient )
        float32 _parkYaw; ///< `getParkYaw`
        PROPERTY( Transient )
        uint32 _parkRevision; ///< `getParkRevision`. 열 때 · 읽을 때마다 오르는 화면용 값이라 싣지 않는다

        PROPERTY( Interface = IMinigameResultSource )
        MinigameResultPort<ParkGameModeComponent> _minigameResultPort{ *this };
    };
} // namespace sw
