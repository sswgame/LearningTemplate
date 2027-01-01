/**
 * @file BallDef.h
 * @brief 스포츠 공 하나의 고정 걸음 물리입니다. 비행(중력 · 제곱 저항 · 회전이 휘는 힘 · 바람), 튕김(반발 · 마찰 · 회전), 구름과 멈춤, 앞날 예측과 골대 통과 판정을 둡니다.
 * @details 단일 발사체 시뮬레이션(`ProjectileSimulation`)은 회전 · 제곱 저항 · 구름이 없고, Jolt 는 같은 입력의 예측을 판 밖에서 다시 돌리는 꼴과 안 맞아 쓰지 않는다.
 *          상태는 값 하나(`BallState`)이고 걸음은 인자만 본다 — 예측은 사본에 같은 걸음을 돌린 것이라 실제와 갈라지지 않는다.
 *          한 걸음은 공이 반지름의 절반보다 멀리 가지 않게 조각내므로 얇은 벽도 뚫지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Duration;
    class IBallWorld;
    struct BallLaunchDesc;

    /** @brief 공이 지금 하는 일입니다. */
    ENUM()
    enum class BallPhase : uint8
    {
        Flight = 0,
        Rolling, ///< 땅에 붙어 구른다
        Rest,    ///< 멈췄다. 다시 차거나 던질 때까지 걸음이 움직이지 않는다
        Held,    ///< 선수가 들었다. 자리는 든 쪽이 정한다
        Count,
    };

    /** @brief 공 하나의 상태입니다. */
    REFLECT()
    struct BallState
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _position{}; ///< 공의 가운데
        PROPERTY()
        float3 _velocity{};
        PROPERTY()
        float3 _spin{}; ///< 회전축 × 라디안/초
        PROPERTY()
        BallPhase _phase{ BallPhase::Rest };
    };

    /** @brief 공의 성질(종목 카탈로그가 읽는다)과 그 성질로 도는 걸음입니다. 거리는 m, 시간은 초입니다. */
    REFLECT()
    struct SW_KIT_BASE_API BallDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.01 )
        float32 _radius{ 0.0f };
        PROPERTY( Required, Min = 0.1 )
        float32 _gravity{ 0.0f };
        PROPERTY( Required, Min = 0.0 )
        float32 _drag{ 0.0f }; ///< 제곱 저항(1/m). 감속 = 이 값 × 속력²
        PROPERTY( Required, Min = 0.0 )
        float32 _spinLift{ 0.0f }; ///< 회전이 휘는 힘(마그누스). 가속 = 이 값 × (회전 × 속도)
        PROPERTY( Required, Min = 0.0 )
        float32 _spinDecay{ 0.0f }; ///< 나는 동안 회전이 줄어드는 정도(/초)
        PROPERTY( Required, Min = 0.0 )
        float32 _bounceSpeed{ 0.0f }; ///< 땅에 이보다 느리게 닿으면 튕기지 않고 구른다
        PROPERTY( Required, Min = 0.0 )
        float32 _restSpeed{ 0.0f }; ///< 이보다 느리게 구르면 멈춘다

        /** @brief 한 걸음 움직입니다. 든 공 · 멈춘 공은 그대로입니다. 나는 동안 무엇에든 닿았으면 true 입니다. */
        bool step( BallState& inoutState, const IBallWorld& world, StepSeconds stepTime ) const;
        /**
         * @brief @p state 를 사본에서 @p horizon 만큼 앞서 돌려 걸음마다의 자리를 @p outListPosition 에 담습니다(0 번이 다음 걸음). 멈추면 거기서 끝납니다.
         * @details 걸음마다 부르지 않는다 — 공을 새로 차거나 튕겼을 때만 부르고 목록을 다시 쓴다.
         */
        void predict( const BallState& state, const IBallWorld& world, StepSeconds stepTime, Duration horizon, vector<float3>& outListPosition ) const;
        /** @brief @p desc 의 두 자리를 잇는 발사 속도입니다. 저항과 회전에 밀리는 만큼을 같은 걸음으로 돌려 보고 고쳐 겨눕니다(바람과 경기장은 보지 않는다). */
        float3 computeLaunchVelocity( const BallLaunchDesc& desc, StepSeconds stepTime ) const;
        /**
         * @brief @p from 을 떠난 공이 @p flightTime 뒤에 @p to 를 지나는 발사 속도입니다. 저항과 @p spin 에 밀리는 만큼을 고쳐 겨눕니다(바람과 경기장은 보지 않는다).
         * @details 꼭대기를 정해 띄우는 `computeLaunchVelocity` 와 달리 시간을 정한다 — 낮고 빠르게 가는 공(축구의 슛)은 꼭대기로 적을 수 없다.
         */
        float3 computeTimedVelocity( const float3& from, const float3& to, const float3& spin, Duration flightTime, StepSeconds stepTime ) const;
    };

    /** @brief 공이 닿는 면의 성질입니다. */
    REFLECT()
    struct SW_KIT_BASE_API BallSurfaceDef
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _restitution{ 0.0f }; ///< 되튀는 속력의 비율
        PROPERTY( Required, Min = 0.0, Max = 1.0 )
        float32 _friction{ 0.0f }; ///< 닿을 때 미끄러짐이 구름으로 바뀌는 비율
        PROPERTY( Required, Min = 0.0 )
        float32 _rollingDrag{ 0.0f }; ///< 구르는 동안의 감속(m/s²)
    };

    /** @brief 공과 경기장이 닿은 곳 하나입니다. */
    struct BallContact
    {
        float3                _normal{};            ///< 면에서 공 쪽
        const BallSurfaceDef* _pSurface{ nullptr }; ///< 경기장이 든 면(빌림). 닿았으면 늘 있다
        float32               _depth{ 0.0f };       ///< 파고든 깊이(m)
    };

    /**
     * @class IBallWorld
     * @brief 공이 부딪히는 경기장입니다. 해석 도형은 `BallShapeWorld`, 높이 지형처럼 도형으로 못 적는 경기장은 종목이 구현합니다.
     */
    class IBallWorld
    {
    public:
        virtual ~IBallWorld() = default;

        /** @brief @p position 에 놓인 반지름 @p radius 의 공이 가장 깊이 파고든 면입니다. 닿은 면이 없으면 false 입니다. */
        [[nodiscard]] virtual bool tryFindContact( const float3& position, float32 radius, BallContact& outContact ) const = 0;
        /** @brief 경기장의 바람(m/s)입니다. */
        virtual float3 getWind() const = 0;
    };

    /** @brief 공이 지나가면 점수인 구멍(농구 림 · 골대)입니다. */
    struct SW_KIT_BASE_API BallOpening
    {
        float3 _center{};
        float3 _direction{};        ///< 들어가는 쪽(단위 길이)
        float3 _halfWidth{};        ///< 가운데에서 옆 끝까지
        float3 _halfHeight{};       ///< 가운데에서 위 끝까지. `_halfWidth` 와 직각이다
        uint8  _bRound{ SW_FALSE }; ///< 참이면 타원, 거짓이면 네모

        /** @brief 앞 걸음 @p from 에서 이번 걸음 @p to 로 가며 공의 가운데가 들어가는 쪽으로 지났으면 true 입니다. 거꾸로 지난 것은 아닙니다. */
        bool isCrossedBy( const float3& from, const float3& to ) const;
    };

    /** @brief 겨눈 곳으로 띄우기 위한 조건입니다. */
    struct BallLaunchDesc
    {
        float3  _from{};
        float3  _to{};
        float3  _spin{};
        float32 _apexClearance{ 0.0f }; ///< 두 자리 가운데 높은 쪽보다 이만큼 더 올라간다(0 초과)
    };
} // namespace sw
