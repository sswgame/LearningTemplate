/**
 * @file DefenseState.h
 * @brief 공용 방어 판정입니다. 가드, 저스트 가드, 패리, 방향, 가드 불가 공격, 가드 게이지와 가드 브레이크, 받아치기, 상대 경직, 투사체 반사를 피해를 적용하기 전 여기 한 곳에서 정합니다.
 * @details 규칙(`DefenseRules`)은 데이터이고 상태(`DefenseState`)는 전투원마다 하나입니다. 플레이어와 AI 가 같은 입구(`pressGuard` · `setStance` · `resolve`)를 씁니다.
 *          판정은 최종 피해를 셈하지 않고 결과와 배율만 냅니다(격투의 기술별 칩 피해, JRPG 의 정수 반올림은 키트의 몫).
 *          언리얼 GAS 의 태그 · 실행 계산 대신 격투 게임의 가드 자세 · 창 방식을 씁니다: 롤백 · 리플레이가 상태 바이트만으로 결정적이어야 합니다.
 *          서버가 있는 게임은 누름 · 자세를 입력 명령으로 받아 서버의 시뮬레이션에서 판정합니다(이 형식은 클라이언트 시각을 받지 않습니다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"
#include "Core/Time/TimeSeconds.h"

#include "Game/Framework/Runtime/Character/Combat/MoveFrameData.h"
#include "Game/Framework/Runtime/Character/Input/TimingJudge.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class RegenGauge;
    class ValidationContext;
    class XMLNode;
    struct ProjectileState;

    /** @brief 맞는 쪽의 가드 자세입니다. */
    ENUM()
    enum class DefenseStance : uint8
    {
        None = 0,  ///< 가드하지 않는다(공격 중, 후딜 중, 앞으로 걷는 중)
        Standing,  ///< 서서 가드(상단 · 중단을 막는다)
        Crouching, ///< 앉아 가드(하단을 막고 상단 · 잡기를 피한다)
    };

    /** @brief 공격을 받은 결과입니다. */
    ENUM()
    enum class DefenseType : uint8
    {
        Hit = 0,     ///< 맞았다
        Evaded,      ///< 높이 때문에 헛쳤다
        Blocked,     ///< 막았다
        JustBlocked, ///< 저스트 가드(게이지를 쓰지 않는다)
        Parried,     ///< 패리(피해가 없고 반격 창이 열린다)
        GuardBroken, ///< 게이지가 모자라 가드가 깨졌다(그대로 맞는다)
        Ignored,     ///< 죽었거나 무적이라 아무 일도 없다
        Countered,   ///< 위험 공격을 정해진 움직임으로 되받았다(피해가 없고 반격 창이 열린다)
        Count,
    };

    /** @brief 맞는 쪽에서 본 공격 방향입니다. 방향 방어(`DefenseRules::_bDirectionalGuard`)는 가드 방향이 같아야 받아냅니다. */
    ENUM()
    enum class AttackDirection : uint8
    {
        None = 0, ///< 방향이 없는 공격(어느 가드 방향으로도 받아낸다)
        Up,
        Left,
        Right,
    };

    /**
     * @brief 위험 공격을 되받는 움직임입니다(세키로: 찌르기는 파고들어 밟고, 하단 쓸기는 뛰어넘어 밟는다).
     * @details 표시 이름은 그 움직임을 부르는 위험 공격의 화면 안내 글이다(`LocalizedText::makeEnumKey`).
     */
    ENUM()
    enum class CounterMove : uint8
    {
        None   ENUMERATOR( Hidden ) = 0,                                      ///< 되받는 움직임이 없다(평범한 공격 · 가만히 있는 전투원)
        StepIn ENUMERATOR( DisplayName = "Danger: a thrust - roll into it" ), ///< 공격자 쪽으로 파고드는 회피
        Jump   ENUMERATOR( DisplayName = "Danger: a sweep - jump over it" ),  ///< 뛰어오름
    };

    /** @brief `DefenseState::resolve` 의 결과입니다. 피해 · 강인도 피해에 배율을 곱해 씁니다. */
    struct DefenseResult
    {
        hashed_string _grade{}; ///< 걸린 창의 등급(Parried · JustBlocked)
        float32       _damageScale{ 1.0f };
        float32       _poiseScale{ 1.0f };
        DefenseType   _type{ DefenseType::Hit };
    };

    /** @brief 결과 하나의 연출입니다(`<Cue type="Parried" hitstop="0.1" sound="..." shake="0.2" shakeDuration="0.15"/>`). */
    REFLECT()
    struct DefenseCueDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        DefenseType _type{ DefenseType::Hit };
        PROPERTY( Min = 0.0 )
        float32 _shake{ 0.0f }; ///< 카메라 흔들림 크기(m)
        PROPERTY( Min = 0.0, Units = s )
        Duration _hitstop{}; ///< 세상을 멈추는 시간
        PROPERTY()
        hashed_string _sound{}; ///< 오디오 이벤트(키트의 소리 줄이 낸다)
        PROPERTY()
        hashed_string _prefab{}; ///< 맞은 자리에 띄울 VFX 프리팹
        PROPERTY( Min = 0.0, Units = s )
        Duration _shakeDuration{};
    };

    /**
     * @brief 방어 규칙입니다(`<Defense>` 원소 하나). 창 · 배율 · 연출은 모두 여기 데이터입니다.
     * @details 속성은 아래 칸, 자식은 `<Parry>` · `<JustGuard>`(각각 `<Window grade early late/>` 목록)와 `<Cue/>` 입니다. 창이 없으면 그 판정은 없습니다.
     */
    REFLECT()
    struct SW_GAME_API DefenseRules
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Max = 360.0 )
        float32 _guardArc{ 360.0f }; ///< 막거나 패리할 수 있는 정면 각도(도)
        PROPERTY( Min = 0.0 )
        float32 _guardCost{ 0.0f }; ///< 막은 피해 1 당 가드 게이지 비용(0 이면 게이지를 쓰지 않는다)
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _guardChip{ 0.0f }; ///< 막았을 때 들어오는 피해 비율
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _guardPoise{ 0.5f }; ///< 막았을 때 들어오는 강인도 피해 비율
        PROPERTY( Min = 0.0, Units = s )
        Duration _guardBreakTime{}; ///< 가드가 깨진 뒤 다시 막을 수 없는 시간
        PROPERTY( Min = 0.0, Max = 1.0 )
        float32 _justGuardChip{ 0.0f }; ///< 저스트 가드에 들어오는 피해 비율
        PROPERTY()
        bool _bJustGuardNeedsGuard{ true }; ///< false 면 가드 자세가 아니어도 창 안 누름이 저스트 가드다(턴제 타이밍 방어). 그때 가드 중이면 두 비율이 곱해진다
        PROPERTY()
        bool _bDirectionalGuard{ false }; ///< true 면 방향 있는 공격은 가드 방향이 같아야 패리 · 저스트 가드 · 가드가 된다
        PROPERTY( Min = 1.0 )
        float32 _riposteMultiplier{ 1.0f }; ///< 패리하거나 되받은 뒤 반격 한 번의 피해 배율
        PROPERTY( Min = 0.0, Units = s )
        Duration _riposteTime{}; ///< 반격 창 길이
        PROPERTY( Min = 0.0, Units = s )
        Duration _parryStagger{}; ///< 패리당한 공격자가 경직하는 시간
        PROPERTY( Min = 0.0 )
        float32 _counterPoise{ 0.0f }; ///< 위험 공격을 되받힌 공격자가 입는 강인도 피해
        PROPERTY( Min = 0.0 )
        float32 _reflectRadius{ 0.0f }; ///< 반사 창 동안 이 거리 안의 적 투사체를 되받아친다
        PROPERTY( Min = 0.0, Units = s )
        Duration _reflectTime{}; ///< 누른 뒤 반사 창 길이
        PROPERTY( Min = 0.0 )
        float32 _reflectSpeed{ 1.0f }; ///< 되받아친 탄의 속도 배율
        PROPERTY( Min = 0.0 )
        float32 _reflectDamage{ 1.0f }; ///< 되받아친 탄의 피해 배율

        TimingJudge           _parry{};     ///< 목표 시각은 공격이 닿는 순간이다
        TimingJudge           _justGuard{}; ///< 패리 창보다 넓게 둔다
        vector<DefenseCueDef> _listCue{};

        /** @brief `<Defense>` 를 읽습니다. 깨진 값이면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool load( const XMLNode& node, ValidationContext& context );
        /** @brief @p type 의 연출입니다. 적지 않았으면 nullptr 입니다. */
        const DefenseCueDef* findCue( DefenseType type ) const;
        /** @brief @p type 의 VFX · 카메라 흔들림을 @p position 에 냅니다. 전용 서버는 연출 창구가 없어 아무 일도 없습니다(소리 · 히트스톱은 키트가 `findCue` 로 낸다). */
        void presentCue( DefenseType type, const GameObjectManager& manager, const float3& position ) const;
    };

    /**
     * @class DefenseState
     * @brief 전투원 하나의 방어 상태입니다. 자세, 누른 뒤 시간, 반사 · 반격 · 가드 브레이크 창과 장비 · 성장이 바꾸는 배율을 듭니다.
     */
    REFLECT( ReadValidate = validateRead )
    class SW_GAME_API DefenseState
    {
    public:
        /** @brief 들어오는 공격 하나입니다. */
        struct Attack
        {
            float32         _damage{ 0.0f };    ///< 가드 게이지 비용의 근거
            float32         _facingDot{ 1.0f }; ///< 맞는 쪽이 바라보는 방향과 공격자 쪽 방향의 내적(1 = 정면, -1 = 등 뒤)
            AttackHeight    _height{ AttackHeight::Mid };
            uint8           _bUnblockable{ SW_FALSE }; ///< 가드 · 저스트 가드 불가(높이로 피하기와 패리는 된다)
            AttackDirection _direction{ AttackDirection::None };
            CounterMove     _counter{ CounterMove::None }; ///< 이 공격을 되받는 움직임(None 이면 되받을 수 없는 공격)
            CounterMove     _move{ CounterMove::None };    ///< 맞는 쪽이 지금 하는 움직임. 방향은 부르는 쪽이 본다(공격자 쪽 회피만 StepIn)

            /** @brief 맞는 쪽의 움직임이 이 공격을 되받는 것이면 true 입니다. 회피의 무적이 공격을 흘리기 전에 물어봅니다. */
            bool isCountered() const { return _counter != CounterMove::None && _move == _counter; }
        };

        REFLECT_BODY();

        /**
         * @brief 가드 버튼을 누릅니다(패리 · 저스트 가드 · 반사 창이 여기서 시작합니다).
         * @param elapsed 누른 때가 지금보다 이만큼 앞이라는 뜻입니다. 음수면 늦게 누른 것입니다(턴제의 타이밍 입력).
         */
        void          pressGuard( const DefenseRules& rules, float32 elapsed = 0.0f );
        void          setStance( DefenseStance stance ) { _stance = stance; }
        DefenseStance getStance() const { return _stance; }
        /** @brief 방향 방어에서 지금 막는 쪽입니다. */
        void            setGuardDirection( AttackDirection direction ) { _guardDirection = direction; }
        AttackDirection getGuardDirection() const { return _guardDirection; }
        /** @brief 장비 · 성장의 수치 입구입니다. 창 길이와 가드 게이지 비용에 곱합니다. */
        void setModifiers( float32 windowScale, float32 guardCostScale );
        /** @brief 시간을 흘립니다(누름 만료, 반사 · 반격 · 브레이크 창). */
        void update( const DefenseRules& rules, GameSeconds frameTime );

        /**
         * @brief 공격이 지금 닿았음을 알립니다. 위험 공격 되받기, 높이 회피, 패리, 저스트 가드, 가드(게이지), 맞음의 순서로 판정합니다.
         * @param pGuardGauge 가드 게이지입니다. nullptr 이면 게이지 없이 막습니다. 깨지면 남은 게이지를 모두 비웁니다.
         */
        DefenseResult resolve( const DefenseRules& rules, const Attack& attack, RegenGauge* pGuardGauge );
        /** @brief 반사 창이 열려 있고 @p projectile 이 @p center 의 반경 안이면 편을 @p team 으로 바꿔 되받아치고 true 입니다. */
        bool tryReflect( const DefenseRules& rules, ProjectileState& projectile, const float3& center, int32 team ) const;
        /** @brief 반격 창이 열려 있으면 닫고 배율을, 아니면 1 을 돌려줍니다. */
        float32 takeRiposte( const DefenseRules& rules );

        bool isReflectActive() const { return _reflectSpan.isActive(); }
        bool isRiposteReady() const { return _riposteSpan.isActive(); }
        bool isGuardBroken() const { return _brokenSpan.isActive(); }

        /** @brief 읽기 검사입니다(누른 뒤 시간은 음수가 아니다 — 늦은 누름은 그 자리에서 판정하고 저장하지 않는다). */
        void validateRead( ValidationContext& context ) const;

    private:
        PROPERTY( RuntimeState )
        optional<float32> _sincePress{}; ///< 누른 뒤 지난 시간. 썼거나 어느 창도 닿지 않게 되면 비어 있다(판 시각을 쌓지 않아 float 해상도를 잃지 않는다)
        PROPERTY( RuntimeState )
        Countdown _reflectSpan{};
        PROPERTY( RuntimeState )
        Countdown _riposteSpan{};
        PROPERTY( RuntimeState )
        Countdown _brokenSpan{};
        PROPERTY( RuntimeState, Min = 0.01 )
        float32 _windowScale{ 1.0f };
        PROPERTY( RuntimeState, Min = 0.0 )
        float32 _guardCostScale{ 1.0f };
        PROPERTY( RuntimeState )
        DefenseStance _stance{ DefenseStance::None };
        PROPERTY( RuntimeState )
        AttackDirection _guardDirection{ AttackDirection::None };
    };
} // namespace sw
