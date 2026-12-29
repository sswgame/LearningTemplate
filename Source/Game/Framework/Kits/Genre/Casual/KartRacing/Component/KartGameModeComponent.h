/**
 * @file KartGameModeComponent.h
 * @brief 카트 레이싱 키트(`Game_KartRacing`)의 디렉터 — 경기 한 판을 진행합니다. 키트의 트랙(`KartTrack`) · 경기(`KartRace`)를 씬 데이터로 열고, 사람 차는 명령(`submitDriverInput`)으로, 나머지는 AI 로 달립니다.
 * @details 키트 세 갈래의 가운데다: 규칙(키트 루트, 엔진 시계 · 렌더를 모른다)을 들고 씬과 잇는다. 입력 · 모습 · HUD 는 클라이언트 모듈(`Game_Client_KartRacing` 의 `KartRaceViewComponent`)이
 *          이 디렉터의 명령 · 읽기 API 로만 다룬다 — 전용 서버는 그 모듈을 짓지 않는다. 자동 플레이(`isAutoPlayOn`)면 사람 차도 AI 가 몬다.
 *          트랙 좌표는 절대 자리다(씬의 원점이 옮겨져도 경기는 그대로다). 트랙은 게임 기능이 건 카탈로그(`KartTrackCatalog`), 아이템 표 · 차 튜닝은 이 칸들이 고른다.
 *          순위가 정해지면 결과를 잠시 보이고 미니게임을 끝낸다 — 1 등이면 `win`, 아니면 `lose` 이고 순위 상금을 결과 값으로 낸다.
 *          시나리오: `dev/game/automation/kart_racing/kart_racing.scenario.xml`.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartRace.h"
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartTrack.h"
#include "Game/Framework/Runtime/Base/GameData/BoundAssetRef.h"
#include "Game/Framework/Runtime/Base/GameMode/MatchGameModeComponent.h"
#include "Game/Framework/Runtime/Character/Camera/ICameraFocusSource.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileDef.h"
#include "Game/Framework/Runtime/Character/Movement/KinematicVehicleMotor.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;
    struct LocalStoreCompletion;

    /**
     * @class KartGameModeComponent
     * @brief 출발 격자 → 카운트다운 → 바퀴 → 결승 순위 → 결과를 진행합니다.
     */
    REFLECT( Category = "KartRacing", DisplayName = "Kart Race Game Mode", Tooltip = "Runs one KartRacing race: the player kart from driver commands, the rivals by the kart AI, to the finish places" )
    class SW_KIT_API KartGameModeComponent : public MatchGameModeComponent
    {
    public:
        REFLECT_BODY();

        /** @brief 사람 차의 번호입니다 — 늘 먼저 세운다(격자 맨 앞). */
        static constexpr int32 kPlayerRacer = 0;

        explicit KartGameModeComponent( GameObject& owner );
        ~KartGameModeComponent() override;

        void               collectExtraResult( vector<MinigameResultValue>& outListValue ) const override;
        [[nodiscard]] bool tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const;

        // ---- 명령(게임 스레드) ----
        /** @brief 사람 @p player(0 부터, 차 번호와 같다)의 이번 프레임 입력입니다(눌림은 다음 고정 걸음까지 남는다 — `KartRace::setInput`). 그 사람이 몰지 않거나 입력을 받지 않는 때면 false 입니다. */
        [[nodiscard]] bool submitDriverInput( int32 player, const KartRacerInput& input );
        /** @brief 이 판을 탈락 경주로 바꿉니다(`KartRace::setKnockoutPerCut`). 출발 뒤이거나 배틀이면 false 입니다. */
        [[nodiscard]] bool chooseKnockout();

        // ---- 읽기(클라이언트 모듈 · 감시 값) ----
        /** @brief 이 판의 사람 수입니다(화면 분할이면 2). */
        FUNCTION( Watch = "KartRacing.PlayerCount", Tooltip = "Local players in this race (2 is split screen)" )
        int32 getPlayerCount() const { return _playerCount; }
        /** @brief 경기가 열렸고 사람이 모는 차가 하나라도 결승 전이면 true 입니다(자동 플레이면 false). */
        bool             isAcceptingInput() const override;
        const KartRace&  getRace() const { return _race; }
        const KartTrack& getTrack() const { return _track; }
        /** @brief 같은 오브젝트의 길 메시(`SplineRoadComponent`)가 트랙을 그리면 true 입니다. 뷰는 길 조각을 따로 세우지 않는다. */
        bool isRoadDrawnByScene() const;
        /** @brief 차 @p racer 의 절대 자리입니다. 없는 번호면 원점입니다. */
        AbsolutePosition getRacerPosition( int32 racer ) const;
        /** @brief 저장된 최고 기록을 달리는 고스트의 모터입니다. 이 판에 고스트가 없으면(처음 달리거나 기록을 못 읽었다) nullptr 입니다. */
        const KinematicVehicleMotor* findGhostMotor() const { return _bGhostRacing != SW_FALSE ? &_ghostPlayer.getMotor() : nullptr; }
        FUNCTION( Watch = "KartRacing.Phase", Tooltip = "MatchPhase name of the race (Warmup is the countdown)" )
        MatchPhase getPhase() const { return _race.getPhase(); }
        FUNCTION( Watch = "KartRacing.PlayerFinishPlace", Tooltip = "Final place of the player kart (0 = not decided)" )
        int32 getPlayerFinishPlace() const;
        FUNCTION( Watch = "KartRacing.PlayerSpeed", Tooltip = "Forward speed of the player kart (m/s)" )
        float32 getPlayerSpeed() const;
        FUNCTION( Watch = "KartRacing.FinishedCount", Tooltip = "Karts with a final place" )
        int32 getFinishedCount() const;
        FUNCTION( Watch = "KartRacing.AirborneCount", Tooltip = "Karts in the air right now (glide pad or ledge)" )
        int32 getAirborneCount() const;
        FUNCTION( Watch = "KartRacing.Countdown", Tooltip = "Seconds left of the countdown" )
        float32 getCountdown() const { return _race.getCountdown(); }
        FUNCTION( Watch = "KartRacing.SlipstreamCount", Tooltip = "Slipstream boosts given this race" )
        int32 getSlipstreamCount() const { return sumByRacer( &KartRace::Racer::_slipstreamCount ); }
        FUNCTION( Watch = "KartRacing.StartBoostCount", Tooltip = "Karts that got a start boost" )
        int32 getStartBoostCount() const { return sumByRacer( &KartRace::Racer::_startBoostCount ); }
        FUNCTION( Watch = "KartRacing.SpinBoostCount", Tooltip = "Boosts given by karts touching in an anti-gravity zone" )
        int32 getSpinBoostCount() const { return sumByRacer( &KartRace::Racer::_spinBoostCount ); }
        FUNCTION( Watch = "KartRacing.TopSpeedScale", Tooltip = "Highest rubber-band speed scale of the karts right now (1 = no help)" )
        float32 getTopSpeedScale() const;
        FUNCTION( Watch = "KartRacing.PlayerItem", Tooltip = "Item id the player kart holds (empty text when it holds nothing)" )
        optional<hashed_string> findPlayerItem() const;
        FUNCTION( Watch = "KartRacing.PlayerSpinning", Tooltip = "1 while the player kart spins from a hit" )
        bool isPlayerSpinning() const;
        FUNCTION( Watch = "KartRacing.PlayerLap", Tooltip = "Lap the player kart is on (0 before the start line)" )
        int32 getPlayerLap() const;
        FUNCTION( Watch = "KartRacing.PlayerBestLap", Tooltip = "Best lap time of the player kart in seconds (none until a lap is done)" )
        optional<float32> findPlayerBestLap() const;
        FUNCTION( Watch = "KartRacing.PlayerEventCount", Tooltip = "Race events of the player kart so far; key: KartRaceEventType name" )
        optional<int32> findPlayerEventCount( const hashed_string& typeName ) const;
        FUNCTION( Watch = "KartRacing.CoinCount", Tooltip = "Coins the karts hold" )
        int32 getCoinCount() const { return sumByRacer( &KartRace::Racer::_coinCount ); }
        FUNCTION( Watch = "KartRacing.GuardHeldCount", Tooltip = "Drivers holding the guard button" )
        int32 getGuardHeldCount() const;
        FUNCTION( Watch = "KartRacing.GhostRunning", Tooltip = "1 while this race runs the saved best run as a ghost" )
        int32 getGhostRunning() const { return findGhostMotor() != nullptr ? 1 : 0; }
        FUNCTION( Watch = "KartRacing.AntiGravityCount", Tooltip = "Karts in an anti-gravity zone right now" )
        int32 getAntiGravityCount() const { return countByZone( KartZoneType::AntiGravity ); }
        FUNCTION( Watch = "KartRacing.UnderwaterCount", Tooltip = "Karts in an underwater zone right now" )
        int32 getUnderwaterCount() const { return countByZone( KartZoneType::Water ); }
        FUNCTION( Watch = "KartRacing.BalloonLostCount", Tooltip = "Balloons popped so far in a battle" )
        int32 getBalloonLostCount() const;
        FUNCTION( Watch = "KartRacing.EliminatedCount", Tooltip = "Karts knocked out of a knockout race or a battle" )
        int32 getEliminatedCount() const;

        // ---- 개발 명령 ----
        [[nodiscard]] FUNCTION( DevCommand = "kart.giveitem", Tooltip = "Put an item in the hands of a kart (0 is the player)" )
        bool giveRacerItem( int32 racer, const hashed_string& itemID );
        [[nodiscard]] FUNCTION( DevCommand = "kart.place", Tooltip = "Stop a kart and put it on the track: racer, place on the centre line (0..1), offset to the right (m), 1 to face forward or -1 backward" )
        bool placeRacerOnTrack( int32 racer, float32 trackRatio, float32 offset, int32 facing );

    protected:
        [[nodiscard]] bool startGame() override;
        void               onGameStarted() override;
        void               applyAutoPlay( bool bAutoPlay ) override;
        void               updateMatch( GameSeconds frameTime ) override;
        void               serializeGameState( StateIO& io ) override;

    private:
        int32 countByZone( KartZoneType type ) const;
        /** @brief 차마다의 횟수 칸을 더합니다. */
        int32 sumByRacer( int32 KartRace::Racer::* pCount ) const;
        bool  isDriving( int32 player ) const;
        /** @brief 지금 카탈로그로 트랙을 풀고 @p outRace 를 열어 차를 모두 세웁니다(출발은 하지 않는다). 열지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool initializeRace( KartRace& outRace );
        /** @brief 정의 @p def 로 트랙을 풉니다. 스플라인 중심선을 켰으면 같은 오브젝트의 스플라인을 절대 자리로 옮겨 씁니다. 풀지 못하면 false 입니다. */
        [[nodiscard]] bool initializeTrack( const KartTrackDef& def );
        /**
         * @brief 사람 차의 입력을 `_recordedGhost` 에 기록하게 걸고, 이 트랙의 최고 기록(슬롯 `ghost/kart_<트랙>`)을 읽어 달리게 합니다.
         * @details 기록은 카운트다운 동안(`Warmup`)에 도착한 것만 쓴다 — 출발한 뒤에 도착한 고스트는 출발선에서 늦게 떠나 의미가 없다. 첫 판이거나 못 읽으면 고스트 없이 달린다.
         */
        void startGhost();
        /** @brief 이 판의 기록이 저장된 최고 기록보다 빠르면(또는 저장된 것이 없으면) 슬롯에 씁니다. */
        void saveGhostIfBest();
        /** @brief 최고 기록을 읽은 결과를 받습니다. */
        void onBestGhostRead( const LocalStoreCompletion& completion );
        /** @brief 최고 기록을 쓴 결과를 받습니다. */
        void onBestGhostWritten( const LocalStoreCompletion& completion );
        /** @brief 경기 이벤트를 로그로 냅니다. */
        void reportEvents();
        /** @brief 플레이어 차의 알림에 맞는 소리를 쌓습니다. */
        void queuePlayerSound( const KartRaceEvent& event );

    private:
        PROPERTY( Category = "Data", DisplayName = "Track", Required, Tooltip = "Track id in the catalog" )
        CatalogKey<KartTrackDef> _trackID{};
        /**
         * @brief 켜면 같은 오브젝트의 닫힌 `SplineComponent` 가 중심선이고 트랙 정의의 점은 읽지 않습니다. 스플라인이 없거나 열려 있으면 경기를 열지 않습니다.
         * @details 강 어댑터(`SplineRiverPathComponent`)처럼 같은 오브젝트의 스플라인을 읽는다. 카탈로그는 데이터라 씬 오브젝트를 가리키지 않는다.
         *          길 메시(`SplineRoadComponent`)도 같은 스플라인을 읽으므로 그린 길과 달리는 길이 같다.
         */
        PROPERTY( Category = "Data", DisplayName = "Scene Spline", Tooltip = "Use the closed SplineComponent on this object as the centre line (the track points are not read)" )
        uint8 _bSceneSpline : 1;
        PROPERTY( NoSave )
        uint8 _bGhostRacing : 1; ///< `_ghostPlayer` 가 이 판에 달린다
        PROPERTY( Category = "Data", DisplayName = "Items", Tooltip = "Rank table file (required while items are on); the items are KartItem fragments in the item catalog" )
        AssetRef<KartItemCatalog> _itemCatalog;
        PROPERTY( Category = "Data", DisplayName = "Vehicle", Required, Tooltip = "Vehicle tuning every kart drives (*.vehicle.xml)" )
        AssetRef<KinematicVehicleSettings> _vehicleSettings;
        PROPERTY( Category = "Race", DisplayName = "Bots", Tooltip = "Karts driven by the AI", Min = 1, Max = 7 )
        int32 _botCount{ 3 };
        PROPERTY( Category = "Race", DisplayName = "Local Players", Tooltip = "Karts 0 to this minus one are driven by local players; the rest by the AI", Min = 1, Max = 2 )
        int32 _playerCount{ 1 };
        PROPERTY( Category = "Race", DisplayName = "Knockout Count", Tooltip = "Karts dropped at each cut of a knockout race", Min = 1, Max = 7 )
        int32 _knockoutCount{ 1 };
        PROPERTY( Required, Category = "Race", DisplayName = "Race", Tooltip = "Rules of the race and the karts the AI drives; every value is required" )
        KartRaceRules _raceSettings{};
        PROPERTY( Category = "Race", DisplayName = "First Reward", Tooltip = "Money for first place", Min = 0 )
        int32 _firstReward{ 0 };
        PROPERTY( Category = "Race", DisplayName = "Reward Step", Tooltip = "Money less for every place after the first (never below 0)", Min = 0 )
        int32 _rewardStep{ 0 };
        PROPERTY( Required, Category = "Sound", DisplayName = "KartRaceEventType Sounds", Tooltip = "Sound event per KartRaceEventType; an empty value is silent (every key must be written)" )
        EnumArray<KartRaceEventType, hashed_string> _arrEventSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Go Sound" )
        hashed_string _goSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Wrong Way Sound" )
        hashed_string _wrongWaySound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Finish First Sound", Tooltip = "Sound event when the player crosses the line first (the match ends when every kart is in)" )
        hashed_string _finishFirstSound;
        PROPERTY( Required, Category = "Sound", DisplayName = "Finish Behind Sound", Tooltip = "Sound event when the player crosses the line behind the first kart" )
        hashed_string _finishBehindSound;

        BoundAssetRef<KartTrackCatalog>         _pTrackCatalog;
        BoundAssetRef<ItemCatalog>              _pItemCatalog;       ///< `KartItem` 조각(게임 범위의 아이템 카탈로그). 아이템을 끈 경기면 비었다
        BoundAssetRef<KartItemCatalog>          _pRankTableCatalog;  ///< 순위별 뽑기 표. 아이템을 끈 경기면 비었다
        BoundAssetRef<ProjectileCatalog>        _pProjectileCatalog; ///< 아이템이 쏘는 탄(아이템을 끈 경기면 비었다)
        BoundAssetRef<KinematicVehicleSettings> _pVehicle;
        PROPERTY( NoSave )
        KartTrack _track; ///< 경기 · 차가 빌려 쓴다 — 경기보다 먼저 선언한다
        PROPERTY( CustomSave )
        KartRace _race;
        PROPERTY( NoSave )
        KartGhost _recordedGhost; ///< 이 판에서 사람 차가 낸 입력의 기록(`KartRace::startGhostRecording` 이 빌려 쓴다 — 경기보다 오래 산다)
        PROPERTY( NoSave )
        KartGhost _bestGhost; ///< 저장된 최고 기록(읽은 것)
        PROPERTY( NoSave )
        KartGhostPlayer _ghostPlayer; ///< `_bestGhost` 를 이 트랙에서 다시 돌리는 차
        Subscription    _ghostReadRequest;
        Subscription    _ghostWriteRequest;
        PROPERTY( NoSave )
        vector<KartRaceEvent> _listEvent;
        PROPERTY( NoSave )
        EnumArray<KartRaceEventType, int32> _arrPlayerEventCount{}; ///< 사람 차의 알림을 종류마다 센 수

    private:
        PROPERTY( Interface = ICameraFocusSource )
        CameraFocusPort<KartGameModeComponent> _cameraFocusPort{ *this };
    };
} // namespace sw
