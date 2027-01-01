/**
 * @file AdventureRelicState.h
 * @brief 액션 어드벤처의 유물 능력과 환경 퍼즐 규칙입니다 — 자석 · 시간 정지 · 되돌리기 · 얼음 기둥 · 원격 폭탄 · 무기 합치기 · 조립해 타기 · 베껴 불러내기 · 곡 · 가면 · 천장 오르기 · 방패 타기 · 겹세계 거울.
 * @details 엔진 오브젝트를 모르는 보통 클래스다. 세계의 물체 · 발판은 지역 표(`*.regions.xml` 의 `<Prop>` · `<Plate>`)가 놓고, 판 상태(자리 · 손에 든 것 · 시각)는 반사 칸으로 저장한다.
 *          화학 격자 · 물 · 피해 · 깃발처럼 판 밖의 것은 결과(`AdventureRelicState::UseResult` · `AdventureRelicState::StepResult`)로 돌려주고 디렉터가 적용한다.
 *          같은 입력 열이면 같은 결과다(난수 없음).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Gameplay/Behavior/FlagName.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureVitals.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class AdventureRegionCatalog;

    /** @brief 지금 고른 능력입니다. 열거 순서가 넘기는 순서다. */
    ENUM()
    enum class AdventurePower : uint8
    {
        Magnet = 0, ///< 금속을 들어 옮긴다
        Stasis,     ///< 물체를 멈추고 때려 모은 힘으로 날린다
        Recall,     ///< 물체가 온 길을 되돌린다
        IcePillar,  ///< 물 위에 얼음 기둥을 세운다
        Bomb,       ///< 원격 폭탄을 놓고 터뜨린다
        Fuse,       ///< 곁의 재료를 무기에 합친다
        Attach,     ///< 두 물체를 붙여 장치를 만들고 올라탄다
        Copy,       ///< 본 물체를 베껴 불러낸다
        Song,       ///< 악기 곡 — 해질녘 · 새벽 · 폭풍 · 귀환을 차례로 연주한다
        Mask,       ///< 가면을 바꿔 쓴다
        Ascend,     ///< 천장을 뚫고 오른다(다시 쓰면 내려온다)
        ShieldSurf, ///< 방패를 타고 미끄러진다
        Mirror,     ///< 세계의 겹을 넘는다 — 빛 세계에서는 틈 곁에서 어둠으로, 어둠에서는 그 자리의 빛 세계로(`AdventureShadowWorld`)
        Count,
    };

    /** @brief 놓인 물체의 재질입니다. */
    ENUM()
    enum class AdventurePropType : uint8
    {
        Metal = 0, ///< 자석이 든다. 벼락이 친다
        Rock,      ///< 길을 막고 폭탄에 부서진다
        Wood,      ///< 붙이고 합치는 재료
        Ice,       ///< 얼음 기둥 — 길을 막고 폭탄에 부서진다
        Ceiling,   ///< 아래에서 뚫고 오르는 천장. 움직이지 않는다
    };

    /** @brief 악기 곡입니다. 연주할 때마다 다음 곡으로 넘어간다. */
    ENUM()
    enum class AdventureSong : uint8
    {
        Dusk = 0,
        Sunrise,
        Storm, ///< 폭풍을 부르거나 걷는다
        Homeward,
        Count,
    };

    /** @brief 가면입니다. */
    ENUM()
    enum class AdventureMask : uint8
    {
        None = 0,
        Swift, ///< 빨라진다
        Stone, ///< 발판을 누를 만큼 무겁고 피해가 준다
        Count,
    };

    /** @brief 능력 한 번의 결과입니다. */
    ENUM()
    enum class AdventureRelicResult : uint8
    {
        NothingInReach = 0,
        Grabbed,
        Dropped,
        Froze,
        Struck,
        Recalling,
        IceRequested, ///< 앞 자리가 물이면 디렉터가 `raisePillar` 를 부른다
        BombPlaced,
        BombBurst,
        Fused,
        Attached,
        Boarded,
        Left,
        Remembered,
        Summoned,
        CopyLimit,
        SongPlayed,
        MaskChanged,
        Ascended,
        Descended,
        Surfing,
        ShieldWorn,
        MirrorRequested, ///< 겹을 넘을지는 디렉터가 `AdventureShadowWorld::shift` 로 정한다
    };

    /** @brief `<Prop id at type/>` 한 줄입니다. */
    REFLECT()
    struct AdventurePropDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Name = "at" )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Required )
        AdventurePropType _type{ AdventurePropType::Metal };
    };

    /** @brief 작은 퍼즐을 푸는 조건입니다. */
    ENUM()
    enum class AdventurePuzzleType : uint8
    {
        Weight = 0, ///< 물체 · 돌 가면으로 누른다
        Burn,       ///< 그 자리의 풀밭 칸을 태운다
        Charge,     ///< 그 자리의 풀밭 칸에 전기가 닿는다(벼락이 친 금속에서 금속 · 물을 따라 온다)
        Race,       ///< 여기서 떠나 `time` 안에 `end` 에 닿는다
    };

    /** @brief `<Plate id at radius flag gold high type end time/>` 한 줄 — 작은 퍼즐과 보상입니다. */
    REFLECT()
    struct AdventurePuzzleDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Name = "at" )
        float2 _position{ 0.0f, 0.0f };
        PROPERTY( Min = 0.1, Units = m )
        float32 _radius{ 1.0f };
        PROPERTY( Required, FlagUse = "ReadSet" )
        FlagName _flag{};
        PROPERTY( Min = 0 )
        int32 _gold{ 0 };
        PROPERTY( Name = "high" )
        bool _bHigh{ false }; ///< 천장 위의 발판 — 오른 플레이어만 누른다
        PROPERTY()
        AdventurePuzzleType _type{ AdventurePuzzleType::Weight };
        PROPERTY( Name = "tool", FlagUse = "Set" )
        FlagName _toolFlag{}; ///< 풀면 얻는 도구의 플래그(`<Barrier needs>` 가 본다). 비면 도구가 없다
        PROPERTY( Name = "end" )
        float2 _end{ 0.0f, 0.0f }; ///< 달리기의 끝 자리
        PROPERTY( Name = "time", Min = 0.0, Units = s )
        Duration _timeLimit{}; ///< 달리기의 제한 시간
    };

    /** @brief 유물 능력의 수치입니다. */
    REFLECT()
    struct AdventureRelicRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.1, Units = m, Meta = "Shape=None" )
        float32 _reach{ 4.0f };
        PROPERTY( Min = 0.1, Units = m )
        float32 _holdDistance{ 1.5f };
        PROPERTY( Min = 0.1, Units = s )
        Duration _stasisDuration{ Duration::fromSeconds( 4 ) };
        PROPERTY( Min = 0.0, Units = "m/s" )
        float32 _strikeSpeed{ 4.0f }; ///< 멈춘 물체를 한 번 때릴 때 모이는 속도
        PROPERTY( Min = 0.1 )
        float32 _drag{ 2.0f }; ///< 날아간 물체가 초당 잃는 속도 비율
        PROPERTY( Min = 0.1, Units = m, Meta = "Shape=None" )
        float32 _bombRadius{ 2.5f };
        PROPERTY( Min = 0 )
        int32 _bombDamageQuarters{ 2 };
        PROPERTY( Min = 0.1, Units = m )
        float32 _attachDistance{ 2.0f };
        PROPERTY( Min = 1.0 )
        float32 _rideSpeedScale{ 1.8f };
        PROPERTY( Min = 1.0 )
        float32 _surfSpeedScale{ 1.6f };
        PROPERTY( Min = 1 )
        int32 _loopDayCount{ 3 }; ///< 이 날수가 지나면 물체가 처음 자리로 돌아간다
        PROPERTY( Min = 0.1, Units = s )
        Duration _surfDuration{ Duration::fromSeconds( 3 ) };
        PROPERTY( Min = 0 )
        int32 _surfCharges{ 3 }; ///< 방패가 버티는 타기 횟수
        PROPERTY( Min = 1.0 )
        float32 _swiftSpeedScale{ 1.3f };
        PROPERTY( Min = 0 )
        int32 _stoneGuardQuarters{ 1 };
        PROPERTY( Min = 0 )
        int32 _maxCopyCount{ 3 };
        PROPERTY( Min = 1.0, Units = s )
        Duration _dayLength{ Duration::fromSeconds( 240 ) };
        PROPERTY( Min = 0.1, Units = s )
        Duration _strikeInterval{ Duration::fromSeconds( 4 ) }; ///< 폭풍의 벼락 간격
        PROPERTY( Min = 0.0, Units = s )
        Duration _strikeWarning{ Duration::fromMilliseconds( 1500 ) }; ///< 금속을 지니면 벼락 이만큼 전부터 불꽃이 튄다(넣을 시간)
        PROPERTY( Min = 0 )
        int32 _lightningQuarters{ 4 };
        PROPERTY( Min = 0 )
        int32 _metalFuseBonus{ 20 };
        PROPERTY( Min = 0 )
        int32 _rockFuseBonus{ 14 };
        PROPERTY( Min = 0 )
        int32 _woodFuseBonus{ 8 };
        PROPERTY( Min = 0.1, Units = m )
        float32 _ascendHeight{ 2.5f }; ///< 천장 윗면의 높이
        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _ascendSpeed{ 10.0f }; ///< 천장을 뚫고 오르내리는 속도. 지구력이 다해 떨어지는 속도이기도 하다
        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _climbSpeed{ 2.0f }; ///< 바위 · 얼음 기둥을 기어오르는 속도
        PROPERTY( Min = 0.1, Units = m )
        float32 _updraftHeight{ 3.0f }; ///< 타는 풀의 상승 기류가 띄우는 높이
        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _updraftSpeed{ 4.0f };
        PROPERTY( Min = 0.1, Units = "m/s" )
        float32 _glideFallSpeed{ 1.0f }; ///< 기류를 벗어나 활공하며 내려오는 속도
    };

    /** @brief 판의 물체 하나입니다. 부서지거나 합쳐지거나 녹은 것은 목록에서 빠진다(기둥은 쓸 때마다 생기므로 남기면 저장이 끝없이 커진다). */
    REFLECT()
    struct AdventurePropState
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _id{};
        PROPERTY()
        float2 _position{ 0.0f, 0.0f };
        PROPERTY()
        float2 _velocity{ 0.0f, 0.0f };
        PROPERTY()
        float2 _offset{ 0.0f, 0.0f }; ///< 붙은 물체가 뿌리에서 떨어진 만큼
        PROPERTY()
        hashed_string _root{}; ///< 붙은 뿌리 물체. 비면 혼자다
        PROPERTY()
        vector<float2> _listTrail{}; ///< 지나온 자리(되돌리기). 맨 앞이 가장 옛 자리
        PROPERTY()
        AdventurePropType _type{ AdventurePropType::Metal };
    };

    /**
     * @class AdventureRelicState
     * @brief 한 판의 유물 능력 상태와 규칙입니다.
     */
    REFLECT()
    class SW_KIT_API AdventureRelicState
    {
    public:
        /** @brief 이번 걸음에 몸이 하는 일입니다(`chooseStaminaAction` 의 입력). */
        struct BodyInput
        {
            bool _bClimbing{ false }; ///< 바위 · 얼음 기둥에 막힌 채 그쪽으로 민다
            bool _bSprint{ false };   ///< 질주를 누르고 걷는다
            bool _bInWater{ false };  ///< 서 있는 자리가 물이다
        };

        /** @brief 높이를 바꾸는 것들입니다(`updateAltitude` 의 입력). */
        struct LiftInput
        {
            bool _bClimbing{ false };
            bool _bUpdraft{ false }; ///< 서 있는 칸에 상승 기류가 있다
            bool _bCanGlide{ true }; ///< 지구력이 남았다. 아니면 기류를 타지 못하고 떨어진다
        };

        /** @brief 능력 한 번의 결과와 그 자리입니다. */
        struct UseResult
        {
            float2               _point{ 0.0f, 0.0f };
            hashed_string        _propID{};
            AdventureRelicResult _result{ AdventureRelicResult::NothingInReach };
        };

        /** @brief 걸음 하나에 일어난 일입니다. */
        struct StepResult
        {
            float2 _groundStrikePoint{ 0.0f, 0.0f };
            bool   _bStruckPlayer{ false }; ///< 금속을 지닌 플레이어에게 벼락이 쳤다
            bool   _bStruckGround{ false }; ///< 놓인 금속에 벼락이 쳤다
            bool   _bLooped{ false };       ///< 시간이 처음 날로 돌아갔다
        };

        REFLECT_BODY();

        /** @brief 지역 표의 물체를 처음 자리에 놓고 상태를 새 판으로 되돌립니다. */
        void reset( const AdventureRegionCatalog& regions, const AdventureRelicRules& rules );
        /** @brief 다음 능력으로 넘깁니다. 베껴 둔 것은 잊습니다. */
        void cyclePower();
        /** @brief 고른 능력을 @p position 에서 @p forward(단위 벡터)를 보고 씁니다. */
        UseResult usePower( const AdventureRelicRules& rules, const float2& position, const float2& forward );
        /** @brief 걸음 하나 — 든 물체 · 탄 장치가 따라오고, 날아가고, 되돌아가고, 시각이 흐릅니다. @p bMetalGear 는 가방에 금속 장비가 있는지입니다. */
        StepResult update( const AdventureRelicRules& rules, const AdventureRegionCatalog& regions, const float2& position, const float2& forward, float32 deltaTime,
                           bool bMetalGear );
        /** @brief 지금 높이와 @p input 으로 이번 걸음의 지구력 행동을 고릅니다. 천장 뚫기는 유물의 힘이라 지구력을 쓰지 않는다. */
        AdventureStaminaAction chooseStaminaAction( const BodyInput& input ) const;
        /** @brief 걸음 하나의 높이입니다 — 천장 오르기 · 기어오르기 · 상승 기류 · 활공 · 떨어지기. 바위 · 얼음 기둥 위로 온 몸은 그 윗면에 선다. */
        void updateAltitude( const AdventureRelicRules& rules, const float2& position, const LiftInput& input, float32 deltaTime );
        /** @brief 땅에 내려섭니다. 자리를 옮긴 쪽(일어서기 · 귀환)이 부른다. */
        void land();
        /** @brief 지닌 장비를 넣거나 꺼냅니다. 넣은 동안은 벼락이 장비를 치지 않고 맨손으로 싸운다. */
        void toggleStow() { _bStowed = _bStowed == SW_TRUE ? SW_FALSE : SW_TRUE; }
        /** @brief 달리기 퍼즐 @p plate 를 이번 자리 @p position 으로 진행합니다. 시간 안에 끝에 닿은 걸음에 true 입니다. */
        [[nodiscard]] bool updateRace( const AdventurePuzzleDef& plate, const float2& position );
        /** @brief @p point(물 위)에 얼음 기둥을 세웁니다. 셋을 넘으면 가장 오래된 것이 녹습니다. */
        void raisePillar( const float2& point );

        /** @brief 발판이 지금 눌렸는지입니다(놓인 물체, 돌 가면 · 천장 위의 플레이어). */
        bool isPlateWeighed( const AdventurePuzzleDef& plate, const float2& playerPosition ) const;
        /** @brief 바위 · 얼음 기둥이 @p from 에서 @p to 로 가는 걸음을 막는지입니다. 이미 겹친 것(날아와 덮친 바위)과 타고 있는 장치는 막지 않는다. */
        bool isBlocked( const float2& from, const float2& to ) const;

        float32 computeSpeedScale( const AdventureRelicRules& rules ) const;
        int32   computeGuardQuarters( const AdventureRelicRules& rules ) const;
        /** @brief 합친 재료가 더하는 무기 피해입니다. */
        int32 computeFuseBonus( const AdventureRelicRules& rules ) const;

        const AdventurePropState*         findProp( const hashed_string& id ) const;
        const vector<AdventurePropState>& getProps() const { return _listProp; }
        AdventurePower                    getPower() const { return _power; }
        AdventureMask                     getMask() const { return _mask; }
        const hashed_string&              getHeldProp() const { return _heldProp; }
        const hashed_string&              getFrozenProp() const { return _frozenProp; }
        const float2*                     findBomb() const { return _bBombSet == SW_TRUE ? &_bomb : nullptr; }
        /** @brief 이번 시간 순환에서 폭탄으로 부순 바위 · 얼음 기둥 수입니다. */
        int32 getBrokenCount() const { return _brokenCount; }
        int32 countPillar() const;
        int32 getCopyCount() const { return _copyCount; }
        int32 getSurfCharges() const { return _surfCharges; }
        int32 getDay() const { return _day; }
        int32 getLoopCount() const { return _loopCount; }
        bool  isNight( const AdventureRelicRules& rules ) const { return _clock >= rules._dayLength.toSecondsFloat32() * 0.5f; }
        bool  isStorming() const { return _bStorm == SW_TRUE; }
        bool  isRiding() const { return _ridingProp.empty() == false; }
        bool  isHigh() const { return _bHigh == SW_TRUE; }
        /** @brief 땅에서 떠 있는 높이(m)입니다. 천장에 다 올라야 `isHigh` 다. */
        float32 getAltitude() const { return _altitude; }
        bool    isGliding() const { return _bGliding == SW_TRUE; }
        bool    isStowed() const { return _bStowed == SW_TRUE; }
        bool    isSparking() const { return _bSparking == SW_TRUE; }
        /** @brief 주민 일정(`ScheduleSimulation`)에 줄 시각(0 일 0:00 부터 센 분)입니다. 날은 6:00 에 시작하고, 시간 순환을 지나도 줄지 않는다. */
        int32 computeScheduleMinute( const AdventureRelicRules& rules ) const;

    private:
        static constexpr float32  kBlockRadius    = 0.6f;
        static constexpr float32  kPropTopHeight  = 1.2f;  ///< 바위 · 얼음 기둥의 윗면 높이(m)
        static constexpr float32  kStillSpeed     = 0.1f;  ///< 이보다 느리면 멈춘 것이다(m/s)
        static constexpr float32  kTrailSpacing   = 0.05f; ///< 지나온 자리를 적는 최소 거리(m)
        static constexpr Duration kTrailInterval  = Duration::fromSeconds( 0.1 );
        static constexpr float32  kRewindStep     = 0.05f; ///< 되돌리기가 자리 하나를 거슬러 가는 시간
        static constexpr int32    kMaxTrail       = 64;
        static constexpr int32    kMaxPillarCount = 3;
        static constexpr int32    kDayStartHour   = 6;

        /** @brief 물체를 목록에서 지웁니다. 그것을 들거나 멈추거나 타거나 되돌리던 것과 붙어 있던 것을 함께 놓는다. */
        void                removeProp( const hashed_string& id );
        bool                isOverSolidProp( const float2& position ) const;
        void                placeProps( const AdventureRegionCatalog& regions );
        AdventurePropState* findMutableProp( const hashed_string& id );
        /** @brief 손이 닿는 가장 가까운 물체입니다. 천장은 뺀다. */
        template <typename TAccept>
        AdventurePropState* findNearest( const float2& position, float32 reach, const TAccept& accept );
        UseResult           useAttach( const AdventureRelicRules& rules, const float2& position );
        UseResult           useCopy( const AdventureRelicRules& rules, const float2& position, const float2& forward );
        UseResult           useBomb( const AdventureRelicRules& rules, const float2& position );
        UseResult           useSong( const AdventureRelicRules& rules );
        void                recordTrail();

    private:
        PROPERTY( RuntimeState )
        vector<AdventurePropState> _listProp{};
        PROPERTY( RuntimeState )
        hashed_string _heldProp{};
        PROPERTY( RuntimeState )
        hashed_string _frozenProp{};
        PROPERTY( RuntimeState )
        hashed_string _recallProp{};
        PROPERTY( RuntimeState )
        hashed_string _ridingProp{};
        PROPERTY( RuntimeState )
        float2 _momentum{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        float2 _bomb{ 0.0f, 0.0f };
        PROPERTY( RuntimeState )
        Countdown _stasisRemaining{};
        PROPERTY( RuntimeState )
        Countdown _surfRemaining{};
        PROPERTY( RuntimeState )
        float32 _clock{ 0.0f }; ///< 오늘 지난 시간(s)
        PROPERTY( RuntimeState )
        float32 _trailElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _rewindElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        float32 _strikeElapsed{ 0.0f };
        PROPERTY( RuntimeState )
        int32 _day{ 0 };
        PROPERTY( RuntimeState )
        int32 _loopCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _copyCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _brokenCount{ 0 };
        PROPERTY( RuntimeState )
        int32 _pillarSerial{ 0 };
        PROPERTY( RuntimeState )
        int32 _surfCharges{ 0 };
        PROPERTY( RuntimeState )
        AdventurePower _power{ AdventurePower::Magnet };
        PROPERTY( RuntimeState )
        AdventureSong _song{ AdventureSong::Dusk };
        PROPERTY( RuntimeState )
        AdventureMask _mask{ AdventureMask::None };
        PROPERTY( RuntimeState )
        AdventurePropType _copiedType{ AdventurePropType::Metal };
        PROPERTY( RuntimeState )
        AdventurePropType _fusedType{ AdventurePropType::Metal };
        PROPERTY( RuntimeState )
        uint8 _bCopied{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bFused{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bBombSet{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bStorm{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bHigh{ SW_FALSE }; ///< 천장에 다 올랐다
        PROPERTY( RuntimeState )
        uint8 _bAscending{ SW_FALSE }; ///< 올라가려 한다(끄면 내려온다)
        PROPERTY( RuntimeState )
        uint8 _bGliding{ SW_FALSE }; ///< 상승 기류로 떴다(내려설 때까지)
        PROPERTY( RuntimeState )
        float32 _altitude{ 0.0f };
        PROPERTY( RuntimeState )
        float2 _ascendAnchor{ 0.0f, 0.0f }; ///< 뚫고 오른 천장의 자리. 손 닿는 거리를 벗어나면 떨어진다
        PROPERTY( RuntimeState )
        uint8 _bStowed{ SW_FALSE };
        PROPERTY( RuntimeState )
        uint8 _bSparking{ SW_FALSE };
        PROPERTY( RuntimeState )
        hashed_string _racePlate{}; ///< 지금 달리는 퍼즐
        PROPERTY( RuntimeState )
        Countdown _raceRemaining{};
    };
} // namespace sw
