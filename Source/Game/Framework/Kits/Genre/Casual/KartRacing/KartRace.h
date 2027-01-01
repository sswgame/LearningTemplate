/**
 * @file KartRace.h
 * @brief 카트 경기 한 판의 규칙을 구현합니다.
 * @details 출발 격자와 카운트다운을 처리하고, 체크포인트를 순서대로 지나야 한 바퀴로 인정한다(지름길 방지). 바퀴 수와 중심선 진행 거리로 실시간 순위를 구하고,
 *          역주행을 감지하며, 랩 타임과 최고 기록을 남기고, 결승과 순위를 확정한다. 아이템 상자, 순위 가중 뽑기, 아이템 효과(바나나, 껍질, 유도, 부스터, 방어막, 1등 공격),
 *          맞았을 때의 회전과 감속, AI 운전과 러버밴딩, 고스트 기록도 이 클래스가 다룬다.
 *          차는 기반 `KinematicVehicleMotor` 이고 트랙이 그 차의 땅이다. 경기는 고정 걸음(`FixedTimestep`)으로 돌고 난수는 시드를 고정(`DeterministicRandom32`)하므로
 *          같은 입력이면 같은 경기가 나온다(리플레이, 락스텝). 차끼리의 충돌은 처리하지 않으며, 게임(물리)이 `KinematicVehicleMotor::addImpulse` 로 넣는다.
 *
 *          한 바퀴: 결승선(문 0)을 앞으로 지날 때 그 바퀴의 체크포인트(문 1..)를 모두 차례로 지났으면 바퀴가 오른다. 체크포인트를 뒤로 지나면 그 통과가
 *          취소되고, 결승선을 뒤로 넘으면 바퀴가 내려간다. 그 바퀴 기록도 지우므로 앞뒤로 넘나들며 짧은 랩 타임을 만들 수 없다.
 *          출발 격자는 결승선 뒤에 있으므로 처음 결승선을 지나면 1바퀴째가 시작된다. `getLapCount()` 바퀴를 마치면 결승이다.
 *
 *          순위 진행값은 (바퀴 - 1) x 길이 + 중심선 거리이다. 거리는 지금 사이에 있는 두 문의 거리로 잘라, 문을 건너뛴 차가 앞선 것처럼 보이지 않게 한다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Event/EventBuffer.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/Math.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/FixedTimestep.h"
#include "Core/Time/StepCount.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartAIDriver.h"
#include "Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalog.h"
#include "Game/Framework/Runtime/Character/Combat/Projectile/ProjectileSimulation.h"
#include "Game/Framework/Runtime/Character/Movement/KinematicVehicleMotor.h"
#include "Game/Framework/Runtime/Gameplay/Match/MatchPhase.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class BitWriter;
    class ItemCatalog;
    class KartTrack;

    struct KartStepTag;
    /** @brief 카트 경기의 고정 걸음 수입니다. 경기 시각 · 랩 · 첫 결승과 차마다의 이어진 시간(역주행 · 아이템 든 시간)을 센다. */
    using KartStepCount = StepCount<KartStepTag>;

    /** @brief 고스트 한 걸음(`KartGhost::Frame::_buttons`)의 버튼 비트입니다. 파일에 싣는 값이라 자리를 바꾸지 않습니다. */
    ENUM( Flags )
    enum class KartGhostButton : uint8
    {
        None    = 0,
        Drift   = 1u << 0,
        Boost   = 1u << 1,
        Jump    = 1u << 2,
        UseItem = 1u << 3
    };

    /**
     * @class KartGhost
     * @brief 한 번의 주행 기록입니다. 출발 위치, 방향, 걸음 크기와 걸음마다의 입력을 가집니다.
     */
    REFLECT( DevReflect )
    class SW_KIT_API KartGhost
    {
    public:
        /** @brief 한 걸음의 양자화한 입력입니다. */
        struct Frame
        {
            int8            _throttle{ 0 }; ///< -127..127 이 -1..1 에 대응한다
            int8            _steer{ 0 };
            KartGhostButton _buttons{ KartGhostButton::None };
        };

        /** @brief 입력에서 나오지 않는 부스트(출발 · 슬립스트림 · 맞닿음 · 아이템) 하나입니다. `_frame` 걸음의 차를 움직이기 전에 겁니다. */
        struct Boost
        {
            int32    _frame{ 0 };
            Duration _duration{};
        };

        REFLECT_BODY( DevReflect );
        static constexpr StateFormatDesc kFormat{ "KGHT" };
        /** @brief 읽어 받는 가장 작은 걸음 크기(초)입니다. 경기 설정 `KartRaceRules::_step` 의 Min 과 같다. 더 작으면 재생의 `FixedTimestep::consume` 가 한 프레임에 수십억 걸음을 돈다. */
        static constexpr float32 kMinStep = 0.001f;

        KartGhost();

        static KinematicVehicleInput decodeInput( const Frame& frame );
        /** @brief 기록했다가 되돌린 것과 똑같은 입력을 반환합니다. 기록하는 차는 이 입력으로 달립니다. */
        static KinematicVehicleInput quantizeInput( const KinematicVehicleInput& input ) { return decodeInput( encodeInput( input ) ); }

        /** @brief 기록을 비우고 출발 위치, 방향(라디안), 걸음 크기를 설정합니다. */
        void begin( const float3& startPosition, float32 startYaw, float32 step );
        void record( const KinematicVehicleInput& input, bool bUseItem = false );
        /** @brief 다음에 기록할 걸음의 차를 움직이기 전에 걸 부스트를 적습니다. */
        void recordBoost( Duration duration );
        void setFinishTime( float32 finishTime ) { _finishTime = finishTime; }

        /** @brief 바이트로 씁니다(세이브와 서버 순위표용). 프레임 하나라도 쓰지 못하면(`writeFrame`) false 이고 @p outBuffer 는 쓰면 안 됩니다. */
        [[nodiscard]] bool serialize( vector<uint8>& outBuffer ) const;
        /** @brief 바이트를 읽습니다. 형식이 다르거나 잘렸거나 걸음 크기(`kMinStep` 아래) · 기록이 범위 밖이면 false 를 반환하고 상태는 그대로입니다. */
        [[nodiscard]] bool deserialize( const uint8* pData, int32 byteCount );

        const vector<Frame>& getFrames() const { return _listFrame; }
        const vector<Boost>& getBoostList() const { return _listBoost; }
        int32                getFrameCount() const { return static_cast<int32>( _listFrame.size() ); }
        const float3&        getStartPosition() const { return _startPosition; }
        float32              getStartYaw() const { return _startYaw; }
        float32              getStep() const { return _step; }
        float32              getFinishTime() const { return _finishTime; }

    private:
        FUNCTION( TestCallable )
        static Frame encodeInput( const KinematicVehicleInput& input, bool bUseItem = false );
        /** @brief 프레임 하나를 씁니다. 축이 -127..127 밖이면(-128) 아무것도 쓰지 않고 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool writeFrame( BitWriter& writer, const Frame& frame );
        /** @brief 프레임 하나를 읽습니다. 비트가 모자라거나 축이 범위 밖이면 false 입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool readFrame( BitReader& reader, Frame& outFrame );

    private:
        vector<Frame> _listFrame;
        vector<Boost> _listBoost; ///< `_frame` 순서다
        float3        _startPosition;
        float32       _startYaw;
        float32       _step;
        float32       _finishTime; ///< 0 이면 끝까지 달리지 않은 기록이다
    };

    /**
     * @class KartGhostPlayer
     * @brief 고스트를 자기 차로 다시 돌립니다. 트랙의 땅과 부스트 패드를 기록할 때와 같이 씁니다(고스트와 트랙은 빌려 쓴다).
     */
    REFLECT( DevReflect )
    class SW_KIT_API KartGhostPlayer
    {
    public:
        REFLECT_BODY( DevReflect );

        KartGhostPlayer();

        /** @brief @p ghost 를 @p track 위에서 처음부터 돌릴 준비를 합니다. */
        void initialize( const KartGhost& ghost, const KinematicVehicleSettings& settings, const KartTrack& track );
        /** @brief 프레임 시간만큼(고정 걸음으로 나눠) 진행하고, 진행한 걸음 수를 반환합니다. */
        int32 advance( GameSeconds frameTime );

        const KinematicVehicleMotor& getMotor() const { return _motor; }

    private:
        FUNCTION( TestCallable )
        bool isFinished() const;
        /** @brief 한 걸음 진행합니다. 기록이 끝났으면 false 를 반환합니다. */
        FUNCTION( TestCallable )
        bool step();

    private:
        KinematicVehicleMotor _motor;
        FixedTimestep         _timestep;
        int32                 _boostIndex;
        const KartGhost*      _pGhost;
        const KartTrack*      _pTrack;
        PROPERTY( NoSave )
        int32                    _frameIndex;
        int32                    _lastBoostPad;
        KinematicVehicleSettings _baseSettings;
        int32                    _coinCount;
        int32                    _lastCoin;
    };

    class Archive;
    class ProjectileCatalog;
    struct ProjectileDef;

    /** @brief 경기 설정입니다. 값은 데이터(디렉터의 `_raceSettings`)에 있고 코드에는 기본값이 없다 — 디렉터가 그대로 넘긴다. */
    REFLECT()
    struct SW_KIT_API KartRaceRules
    {
        REFLECT_BODY();
        PROPERTY( Required )
        KartAIRules _ai{}; ///< AI 가 모는 차의 운전 수치. 비면 `KartRace::initialize` 가 거절한다
        PROPERTY( Required, Min = 0.001, Units = s )
        float32 _step{ 0.0f }; ///< 고정 걸음
        PROPERTY( Required, Min = 0.0 )
        float32 _wrongWaySpeed{ 0.0f }; ///< 트랙 방향 속도가 이보다 크게 음수이면 거꾸로 달리는 것이다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _countdown{};
        PROPERTY( Required, Min = 0.0, Tooltip = "Time after the first finish before the rest is ranked as it stands", Units = s )
        Duration _finishTimeout{}; ///< 1등이 들어온 뒤 이 시간(초)이 지나면 남은 차를 지금 순위로 끝낸다
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _gridFirstDistance{ 0.0f }; ///< 결승선 뒤 첫 줄까지의 거리(m)
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _gridRowSpacing{ 0.0f }; ///< 줄 간격(m)이다. 한 줄에 두 대가 선다
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _wrongWayDelay{}; ///< 이 시간(초) 동안 거꾸로 달리면 역주행으로 본다
        PROPERTY( Required, Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _kartRadius{ 0.0f }; ///< 아이템과 상자에 맞는 차의 반지름
        PROPERTY( Required, Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _itemBoxRadius{ 0.0f };
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _itemBoxRespawn{};
        PROPERTY( Required, Min = 0.0, Units = s )
        Duration _ownerGrace{}; ///< 쏜 차는 이 시간(초) 동안 자기 껍질에 맞지 않는다
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _dropBehindDistance{ 0.0f }; ///< 바나나를 놓는 거리(차 뒤쪽)
        PROPERTY( Required, Min = 0.0, Units = m, Meta = "Shape=None" )
        float32 _projectionRange{ 0.0f }; ///< 지난 거리 앞뒤로 이만큼 안에서만 중심선을 찾는다(트랙이 겹치는 경우를 위해서이다)
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _rubberBandDistance{ 0.0f }; ///< 1등과 이만큼 벌어지면 보너스가 최대가 된다
        PROPERTY( Required, Min = 0.0 )
        float32 _rubberBandMaxBonus{ 0.0f }; ///< AI 최고 속도 보너스이다(0.15 는 +15 %)
        PROPERTY( Required, Min = 0.0 )
        float32 _rubberBandLeadPenalty{ 0.0f }; ///< 사람보다 앞선 AI 1등의 최고 속도 감소량
        PROPERTY( Required, Min = 0.0, Units = m )
        float32 _redShellLockDistance{ 0.0f };
        PROPERTY( Required, Meta = "Shape=None" ) // 글은 도(Radians 칸)
        Radians _redShellLockAngle{};
        PROPERTY( Min = 0.0, Tooltip = "A kart this close behind another in its line builds a slipstream (0: no slipstream)", Units = m )
        float32 _slipstreamDistance{ 0.0f };
        PROPERTY( Min = 0.0, Tooltip = "Time in the slipstream before the boost", Units = s )
        Duration _slipstreamTime{};
        PROPERTY( Min = 0.0, Tooltip = "Boost given by a full slipstream", Units = s )
        Duration _slipstreamBoost{};
        PROPERTY( Min = 0.0, Tooltip = "Pressing the throttle this late in the countdown gives a start boost (0: none)", Units = s )
        Duration _startWindow{};
        PROPERTY( Min = 0.0, Tooltip = "Start boost length", Units = s )
        Duration _startBoost{};
        PROPERTY( Required )
        uint32 _seed{ 0 };
        PROPERTY( Required )
        bool _bRubberBand{ false };
        PROPERTY( Required, Tooltip = "Races with item boxes; off is the only way to race without items" )
        bool _bItems{ false }; ///< 아이템 상자가 있는 경기다 — 켜면 카탈로그가 필요하다(`KartRace::initialize`)
        PROPERTY( Min = 0, Tooltip = "Balloons per kart in a battle; 0 is a lap race" )
        int32 _balloonCount{ 0 }; ///< 0 보다 크면 배틀이다 — 맞을 때마다 풍선을 잃고 다 잃으면 빠진다. 아이템이 켜져 있어야 한다
        PROPERTY( Min = 0.0, Tooltip = "Battle time limit (needed when balloons are on)", Units = s )
        Duration _battleTime{};
    };

    /** @brief 사람 차가 한 걸음에 받는 입력입니다. 눌림(`_bBoostPressed`, `_bJumpPressed`, `_bUseItem`)은 다음 걸음 하나에만 반영합니다. */
    struct KartRacerInput
    {
        KinematicVehicleInput _vehicle{};
        uint8                 _bUseItem{ SW_FALSE };
        uint8                 _bGuardItem{ SW_FALSE }; ///< 누르고 있는 동안 든 아이템을 뒤에 끌어 다음 맞음을 막는다
    };

    /** @brief `KartRaceEvent` 의 종류입니다(`KartRaceEvent::Type`). 사건별 소리 표(`EnumArray`)의 키라 리플렉션합니다. */
    ENUM()
    enum class KartRaceEventType : uint8
    {
        RaceStarted = 0,
        CheckpointMissed, ///< 결승선을 지났지만 체크포인트가 모자라다. `_value` 는 지난 수이다
        LapCompleted,     ///< `_value` 는 마친 바퀴이고 `_time` 은 랩 타임이다
        LapRevoked,       ///< 결승선을 뒤로 넘었다. `_value` 는 돌아간 바퀴이다
        FinalLap,
        NewBestLap,   ///< 경기 전체의 최고 기록이며 `_time` 을 쓴다
        Finished,     ///< `_value` 는 순위이고 `_time` 은 기록이다
        WrongWay,     ///< `_value` 가 1 이면 시작, 0 이면 끝이다
        PlaceChanged, ///< `_value` 는 새 순위이다
        ItemBoxTaken, ///< `_value` 는 상자 번호이고 `_itemID` 는 받은 아이템이다(비어 있으면 이미 들고 있었다)
        ItemUsed,
        Hit,           ///< `_racer` 는 맞은 차이고 `_other` 는 쏜 차이다
        ShieldBlocked, ///< `_racer` 는 막은 차이다
        BoostPad,
        DriftCharged, ///< 드리프트가 미니터보 단계에 올랐다. `_value` 는 단계이다
        MiniTurbo,    ///< 드리프트를 풀어 부스트했다. `_value` 는 단계이다
        Landed,       ///< 뛰었다가 땅에 닿았다
        RaceEnded,
        Count,
    };

    /** @brief 경기에서 일어난 일을 알리는 이벤트입니다. */
    struct KartRaceEvent
    {
        using Type = KartRaceEventType; ///< 사건별 소리 표(`EnumArray`)의 키라 리플렉션하는 `KartRaceEventType` 이다
        hashed_string   _itemID{};
        float32         _time{ 0.0f };
        optional<int32> _racer{};
        optional<int32> _other{};
        int32           _value{ 0 };
        Type            _type{ Type::RaceStarted };
    };

    class KartProjectileQuery;

    /**
     * @class KartRace
     * @brief 한 경기를 진행합니다. 트랙과 아이템 · 탄 카탈로그는 빌려 쓰므로 경기보다 오래 살아야 합니다.
     * @details 카탈로그는 생성 인자로 받는다(기체 대전과 같은 길 — 경기가 게임 서비스를 찾지 않아 테스트 · 리플레이 · 서버가 같은 판을 그대로 연다).
     * @code
     *     if ( race.initialize( settings, track, &items, &projectiles ) == false ) { ... } // 아이템의 탄이 탄 카탈로그에 없다
     *     (void)race.addRacer( kartSettings, false ); // 사람
     *     (void)race.addRacer( kartSettings, true );  // AI
     *     race.start();
     *     // 매 프레임: race.setInput( 0, input ); race.update( deltaTime ); race.pollEvents( listEvent );
     * @endcode
     */
    REFLECT()
    class SW_KIT_API KartRace
    {
        friend class KartProjectileQuery;

    public:
        /** @brief 차 한 대의 경기 상태입니다. */
        REFLECT( DevReflect )
        struct Racer
        {
            REFLECT_BODY( DevReflect );
            KinematicVehicleMotor    _motor{};
            KartAIDriver             _ai{};
            KinematicVehicleSettings _baseSettings{};
            KartRacerInput           _input{};
            vector<uint64>           _listLapStepCount{}; ///< 마친 바퀴마다 걸린 걸음 수(초는 `KartRace::toSeconds`)
            hashed_string            _itemID{};           ///< 들고 있는 아이템이다(비어 있으면 없다)
            float3                   _previousPosition{};
            float32                  _distance{ 0.0f };   ///< 중심선 거리
            float32                  _progress{ 0.0f };   ///< 순위 진행값
            float32                  _speedScale{ 1.0f }; ///< 러버밴딩 배율
            KartStepCount            _lapStartStep{};
            optional<float32>        _bestLapTime{}; ///< 마친 바퀴가 없으면 비어 있다
            optional<float32>        _finishTime{};  ///< 결승 전이거나 들어오지 못했으면(남은 차를 순위대로 끝냄) 비어 있다
            Countdown                _spinTime{};    ///< 남아 있으면 맞아서 도는 중이다(조작 불가)
            Countdown                _shieldTime{};
            optional<KartStepCount>  _wrongWaySince{};      ///< 이어서 거꾸로 달리기 시작한 걸음. 앞으로 달리거나 멈추면 비운다
            optional<KartStepCount>  _itemTakenStep{};      ///< 지금 든 아이템을 받은 걸음(빈 손이면 비어 있다)
            float32                  _draftTime{ 0.0f };    ///< 앞차 뒤에 이어서 붙어 있는 시간
            float32                  _throttleTime{ 0.0f }; ///< 카운트다운 중 가속을 이어서 누른 시간
            int32                    _slipstreamCount{ 0 }; ///< 뒤 바람 부스트를 받은 횟수
            int32                    _startBoostCount{ 0 }; ///< 출발 부스트를 받은 횟수(0 또는 1)
            int32                    _spinBoostCount{ 0 };  ///< 반중력 구간에서 맞닿아 부스트를 받은 횟수
            float32                  _coinScale{ 1.0f };    ///< 코인이 올린 최고 속도 배율
            int32                    _coinCount{ 0 };
            int32                    _lastCoin{ constant::InvalidIndex::kInt32 };
            int32                    _guardCount{ 0 };     ///< 끌던 아이템으로 맞음을 막은 횟수
            int32                    _lap{ 0 };            ///< 지금 바퀴이다(0 은 출발선 전)
            int32                    _nextCheckpoint{ 0 }; ///< 이번 바퀴에 지난 체크포인트 수
            int32                    _place{ 0 };
            int32                    _finishPlace{ 0 };  ///< 확정 순위이다(0 은 아직 정해지지 않음)
            int32                    _balloonCount{ 0 }; ///< 배틀에서 남은 풍선(레이스는 0)
            int32                    _lastBoostPad{ constant::InvalidIndex::kInt32 };
            uint8                    _bAI{ SW_FALSE };
            uint8                    _bFinished{ SW_FALSE };
            uint8                    _bWrongWay{ SW_FALSE };
            uint8                    _bEliminated{ SW_FALSE }; ///< 탈락 경주 · 배틀에서 떨어졌다(`_bFinished` 도 켠다, 기록은 없다)

            /** @brief 러버밴딩 배율 `_speedScale` 을 기본 설정의 최고 속도에 걸어 모터에 넣습니다. */
            void applySpeedScale()
            {
                KinematicVehicleSettings settings = _baseSettings;
                settings._maxSpeed *= _speedScale * _coinScale;
                _motor.setSettings( settings );
            }
        };

        REFLECT_BODY();

        KartRace();

        /**
         * @brief 경기를 엽니다. 아이템은 설정(`KartRaceRules::_bItems`)으로만 끕니다. 꺼진 경기만 세 카탈로그가 nullptr 이어도 됩니다.
         * @param pItemCatalog 공통 아이템 카탈로그(아이템의 `KartItem` 조각)
         * @param pRankTableCatalog 순위별 뽑기 표(`.kartitems.xml`)
         * @return 아이템을 켠 채 카탈로그를 주지 않으면 오류를 남기고 false 이며 경기는 그대로입니다. 뽑기 표의 아이템에 `KartItem` 조각이 없거나,
         *         날거나 놓이는 아이템의 탄(`KartItemFragment::_projectileID`)이 탄 카탈로그에 없어도 오류와 false 이고, 그 아이템은 써도 나가지 않습니다.
         */
        [[nodiscard]] bool initialize( const KartRaceRules& settings, const KartTrack& track, const ItemCatalog* pItemCatalog, const KartItemCatalog* pRankTableCatalog,
                                       const ProjectileCatalog* pProjectileCatalog );
        /** @brief 차를 추가하고 차 번호를 반환합니다(`Waiting` 단계에서만 가능합니다). 대기 단계가 아니거나 트랙이 없으면 이유를 돌려줍니다. 반환한 `Racer` 포인터는 다음 `addRacer` 까지만 유효합니다. */
        [[nodiscard]] expected<int32> addRacer( const KinematicVehicleSettings& vehicleSettings, bool bAI );
        /** @brief 차 @p racer 를 누가 모는지 바꿉니다(@p bAI 면 AI). 경기 중에도 바꿀 수 있고, 같으면 아무것도 하지 않습니다. */
        void setRacerAIControlled( int32 racer, bool bAI );
        /** @brief 차를 출발 격자에 세우고 카운트다운을 시작합니다. 차가 없으면 아무것도 하지 않습니다. */
        void start();
        /**
         * @brief 탈락 경주(마리오 카트 월드 녹아웃 투어)를 켭니다. 선두 무리가 단계를 넘을 때마다 뒤의 @p countPerCut 대가 떨어지고 마지막 단계는 순위로 끝냅니다.
         *        단계는 바퀴이고, 트랙이 `checkpointKnockout` 이면 체크포인트 사이 구간입니다.
         * @details 출발 전(`Waiting` · `Warmup`)에만 바꾸고 아니면 false 입니다. 풍선 배틀에도 false 입니다. 0 은 끕니다. 남는 차는 한 대 아래로 줄지 않습니다.
         */
        [[nodiscard]] bool setKnockoutPerCut( int32 countPerCut );
        int32              getEliminatedCount() const { return _eliminatedCount; }

        void setInput( int32 racer, const KartRacerInput& input );
        /** @brief 프레임 시간만큼 고정 걸음으로 진행하고, 진행한 걸음 수를 반환합니다. */
        int32 update( GameSeconds frameTime );

        /**
         * @brief 차를 멈춰 세운 채 옮깁니다(코스 밖이나 낙사 구조, 테스트용). 옮겨도 문을 지난 것으로 치지 않습니다.
         * @details 드리프트는 보상 없이 끊고, 부스트와 니트로는 남긴다(`KinematicVehicleMotor::reset` 은 니트로까지 비운다).
         */
        void placeRacer( int32 racer, const float3& position, float32 yaw );
        /** @brief 차 @p racer 의 입력을 @p ghost 에 기록합니다(빌려 쓴다). 출발 위치에서 기록을 시작하고 결승에서 멈춥니다. */
        void startGhostRecording( int32 racer, KartGhost& ghost );
        /** @brief 아이템을 쥐여 줍니다(테스트와 이벤트용). 들고 있던 아이템은 바뀝니다. */
        void giveItem( int32 racer, const hashed_string& itemID );

        /**
         * @brief 차마다 차체, 드리프트 상태, 받아 둔 입력, 랩 기록, 아이템, 진행, 타이머, 순위를 쓰고, 이어서 투사체, 아이템 상자 타이머, 순위 순서, 난수, 고정 걸음, 시간, 단계를 씁니다.
         *        설정, 트랙, 아이템 카탈로그, 고스트(빌린 기록기)와 차마다의 기본 차 설정, AI 설정, 사람과 AI 의 구분(`addRacer` 와 `setRacerAIControlled` 가 정한 값)은 저장하지 않는다.
         *        이벤트는 읽을 때 비운다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 차 수나 상자 수가 다르거나, 모르는 아이템 id 이거나, 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다.
         */
        SW_DECLARE_STATE_IO();

        /** @brief 단계입니다. `Waiting` 은 차를 더하는 때, `Warmup` 은 카운트다운(차가 서 있다), `InProgress` 는 경기 중이고 `Ended` 는 끝입니다(장르 공통 `MatchPhase`). */
        MatchPhase getPhase() const { return _phase; }
        float32    getCountdown() const { return _countdown.getRemaining(); }
        int32      getRacerCount() const { return static_cast<int32>( _listRacer.size() ); }
        /** @brief 풍선 배틀이면 true 입니다(`KartRaceRules::_balloonCount`). */
        bool isBattle() const { return _settings._balloonCount > 0; }
        /** @brief 순위가 확정된 차 수입니다(결승한 차, 시한에 끝낸 차, 탈락한 차). */
        int32        getFinishedCount() const { return _finishedCount + _eliminatedCount; }
        const Racer* findRacer( int32 racer ) const;
        /** @brief 사람이 막기를 누른 채 뒤에 끌 수 있는 아이템(바나나 · 초록 껍질 · 빨간 껍질)을 들고 있으면 true 입니다. */
        bool isGuarding( const Racer& kart ) const;
        /** @brief 날아가거나 놓인 아이템입니다(공통 발사체. 운동 값은 아이템의 탄 정의이고, 정의 id 는 반응을 찾는 아이템 id 다). 평면(XZ)에서 돌고 높이는 트랙을 따른다. */
        const vector<ProjectileState>& getProjectiles() const { return _projectiles.getProjectiles(); }
        bool                           isItemBoxActive( int32 boxIndex ) const;
        void                           pollEvents( vector<KartRaceEvent>& outListEvent );

    private:
        FUNCTION( TestCallable )
        float32 toSeconds( KartStepCount steps ) const { return steps.getElapsed( StepSeconds{ _settings._step } ).count(); }
        /// 아이템에 쓰는 세 카탈로그입니다(빌린다). 아이템 없는 경기는 이 묶음 자체가 없어, 카탈로그마다 널을 검사하지 않는다.
        struct ItemSources
        {
            const ItemCatalog*       _pItems;
            const KartItemCatalog*   _pRankTable;
            const ProjectileCatalog* _pProjectiles;
        };

        bool isKnownItem( const hashed_string& itemID ) const; ///< 빈 id 이거나 `KartItem` 조각이 붙은 아이템인지 반환한다(상태 읽기에서 쓴다)
        /** @brief 아이템 @p itemID 의 `KartItem` 조각입니다. 아이템 카탈로그가 없거나 조각이 없으면 nullptr 입니다. */
        const KartItemFragment* findKartItem( const hashed_string& itemID ) const;
        /** @brief 날거나 놓이는 아이템 @p item 의 탄 정의입니다. 그 탄이 없거나 탄을 쓰지 않는 종류면 nullptr 입니다. `findKartItem` 이 준 조각에만 부른다(아이템 있는 경기). */
        const ProjectileDef*  findItemProjectile( const KartItemFragment& item ) const;
        KinematicVehicleInput resolveInput( int32 racer, bool& outbUseItem );
        /** @brief 차가 이번 걸음에 낸 일 가운데 경기가 알릴 것을 경기 알림으로 옮깁니다. */
        void pushVehicleEvents( int32 racer );
        void updateProgress( int32 racer );
        void finishLap( int32 racer );
        void finishRacer( int32 racer );
        /** @brief 차가 마친 탈락 단계 수입니다(출발선을 넘기 전에는 0 보다 작다). */
        int32 computeKnockoutStage( const Racer& kart ) const;
        /** @brief 단계 @p completedStage 를 남을 차만큼 마쳤으면 뒤에 처진 차를 탈락시킵니다. */
        void applyKnockout( int32 completedStage );
        /** @brief 차를 남은 순위의 꼴찌로 빼냅니다(탈락 경주에서 처진 차 · 배틀에서 풍선을 다 잃은 차). */
        void    eliminateRacer( int32 racer );
        float32 computeProgress( const Racer& kart ) const;
        void    updateItemBoxes( StepSeconds step );
        /** @brief 반중력 구간에서 맞닿은 두 차에 부스트를 겁니다(구간의 `_spinBoost`). 부스트 중인 차는 건너뛰어 맞닿아 있어도 한 번만 겁니다. */
        void updateSpinBoost();
        /** @brief 차에 부스트를 겁니다. 기록하는 차면 고스트에도 적습니다. 입력과 부스트 패드 밖의 부스트는 모두 이 함수를 지납니다. */
        void boostKart( Racer& kart, Duration duration );
        void updateProjectiles( float32 deltaTime );
        /** @brief 1등 공격이 터집니다. 범위는 탄의 폭발 반지름(`ProjectileState::_blastRadius`)이고 맞은 차의 반응은 @p item 입니다. */
        void explode( const ProjectileState& projectile, const KartItemFragment& item );
        /** @brief 빨간 등껍질이 쫓을 차입니다. 원뿔 안에 없으면 비어 있습니다(곧게 나간다). */
        optional<int32> pickHomingShellTarget( int32 owner ) const;
        /** @brief 아직 들어오지 않은 차 중 가장 앞선 차의 번호를 반환합니다. 없으면 비어 있습니다. */
        optional<int32> findLeaderInRace() const;
        void            updatePlaces();
        void            updateRubberBand( int32 racer );
        /** @brief 카운트다운 중 가속을 누른 시간을 셉니다. */
        void updateThrottleTime( StepSeconds step );
        /** @brief 출발 순간, 늦게 누르기 시작해 누르고 있는 차에 부스트를 줍니다(일찍부터 누르면 없다). */
        void applyStartBoost();
        /** @brief 진행 방향 앞 가까이에 다른 차가 있는 시간을 쌓아 다 차면 부스트를 줍니다. */
        void updateSlipstream( StepSeconds step );
        void resolveRaceEnd();
        void pushEvent( KartRaceEvent::Type type, optional<int32> racer, optional<int32> other, int32 value, float32 time );
        /** @brief 걸음 수 @p steps 를 초로 바꿉니다(경기의 고정 걸음). 랩 기록(`Racer::_listLapStepCount`)을 화면에 낼 때 쓴다. */
        /** @brief 들고 있는 아이템을 씁니다. 없거나, 경기 중이 아니거나, 이미 들어온 차면 false 를 반환합니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool useItem( int32 racer );
        /** @brief 아이템 @p itemID 에 맞습니다(게임 쪽 함정과 테스트용). 반응은 @p def 이고 알림에는 @p itemID 를 싣습니다. 방어막이 막으면 false 를 반환합니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        bool applyHit( int32 victim, int32 attacker, const hashed_string& itemID, const KartItemFragment& def );
        /** @brief 러버밴딩 최고 속도 배율을 반환합니다(사람이거나 꺼져 있으면 1). */
        FUNCTION( TestCallable )
        float32 computeRubberBandScale( int32 racer ) const;
        FUNCTION( TestCallable )
        float32 getRaceTime() const { return toSeconds( _raceStep ); }
        /** @brief @p place 등(1부터)인 차의 번호를 반환합니다. 없으면 비어 있습니다. */
        FUNCTION( TestCallable )
        optional<int32> findRacerAtPlace( int32 place ) const;
        /** @brief 한 걸음 진행합니다. */
        FUNCTION( TestCallable )
        void step();

    private:
        /// 차마다 Runtime 형식(KinematicVehicleMotor · KartAIDriver)과 트랙에 묶인 검사(체크포인트 수)를 가져 손 본문이 싣는다. 차 수는 설정이 정한다(expect).
        PROPERTY( CustomSave )
        vector<Racer> _listRacer;
        PROPERTY( NoSave )
        NotificationBuffer<KartRaceEvent> _eventBuffer;
        PROPERTY( NoSave )
        vector<KinematicVehicleEvent> _listVehicleEvent; ///< `pushVehicleEvents` 의 임시 목록(용량만 넘긴다)
        PROPERTY( NoSave )
        KartRaceRules _settings;
        PROPERTY( NoSave )
        const KartTrack* _pTrack;
        PROPERTY( NoSave )
        optional<ItemSources> _items; ///< 아이템을 켠 경기만 있다(`initialize` 가 세 카탈로그가 함께 올 때만 만든다)
        KartGhost*            _pGhost;
        PROPERTY( RuntimeState )
        KartStepCount _raceStep{}; ///< 출발 뒤 경기 중에 돈 걸음 수
        PROPERTY( RuntimeState, Min = 0 )
        int32 _finishedCount{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _eliminatedCount{ 0 }; ///< 탈락 순위는 꼴찌부터 채운다
        PROPERTY( RuntimeState, Min = 0 )
        int32 _knockoutPerCut{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        int32 _knockoutStage{ 0 }; ///< 탈락을 이미 정한 마지막 단계
        PROPERTY( RuntimeState, Min = 0 )
        optional<float32> _bestLapTime{}; ///< 아무도 바퀴를 마치지 않았으면 비어 있다
        PROPERTY( RuntimeState )
        optional<KartStepCount> _firstFinishStep{}; ///< 1 등이 들어온 걸음. 아직 아무도 들어오지 않았으면 비어 있다
        PROPERTY( RuntimeState )
        vector<Countdown> _listItemBoxTimer{}; ///< 끝나 있으면 상자가 놓여 있는 것이다. 수는 트랙의 상자 수다
        PROPERTY( RuntimeState, Min = 0 )
        vector<int32> _listPlaceOrder{}; ///< 순위 순서로 나열한 차 번호(비었거나 차 수만큼)
        PROPERTY( RuntimeState )
        DeterministicRandom32 _random{};
        PROPERTY( RuntimeState )
        FixedTimestep _timestep{};
        PROPERTY( RuntimeState )
        Countdown _countdown{};
        PROPERTY( NoSave )
        int32 _ghostRacer;
        PROPERTY( RuntimeState )
        MatchPhase _phase{ MatchPhase::Waiting }; ///< 리플렉션 열거라 열거자 밖 값을 칸이 거절한다
        /// 값 코덱(`ProjectileSimulation::serializeState`)이 싣는다. 탄마다 아이템 · 쏜 차 · 대상 번호를 차 수와 견주는 검사는 손 본문이 반사 블록 뒤에 한다(차 수는 설정이 정한다).
        PROPERTY( RuntimeState )
        ProjectileSimulation _projectiles{};
    };
} // namespace sw
