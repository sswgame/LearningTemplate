/**
 * @file LockOnSelector.h
 * @brief 록온입니다. 시야 안 후보를 거리, 화면 가운데에서 벗어난 각, 우선도로 점수를 매겨 고릅니다.
 * @details 좌우 입력으로 다음 대상으로 넘기고, 멀어지거나 가려지면 해제합니다.
 * @details 젤다의 주목(Z 주목), 소울라이크 · 위쳐의 대상 고정, 기체 대전의 록온, 카트 유도 아이템의 목표 고르기가 같은 계산입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class Archive;

    /** @brief 후보 하나입니다. id 는 게임의 것(오브젝트 핸들의 묶은 값 등)입니다. */
    struct LockOnCandidate
    {
        float3  _position{};
        uint64  _id{ 0 };
        float32 _priority{ 0.0f };    ///< 클수록 먼저(보스 · 위협)
        uint8   _bVisible{ SW_TRUE }; ///< 가려지지 않았다(시선 판정은 게임이)
    };

    /** @brief 록온 설정입니다. 씬 · 데이터에 적지 않은 칸은 기본값입니다. */
    REFLECT()
    struct SW_GAME_API LockOnRules
    {
        REFLECT_BODY();

        static constexpr Radians kAllAngles = Radians::fromDegrees( 180.0f ); ///< `_maxAngle` 이 이 값이면 방향을 가리지 않는다

        PROPERTY( Min = 0.0, Units = "m" )
        float32 _maxDistance{ 25.0f }; ///< 눈에서 대상까지의 3D 거리. 공중 대상을 위해 높이 차도 넣는다
        PROPERTY( Min = 0.0, Units = "m" )
        float32 _breakDistance{ 32.0f }; ///< 잡은 뒤에는 이만큼까지 유지
        PROPERTY( Min = 0.0, Max = 180.0 )
        Radians _maxAngle{ Radians::fromDegrees( 60.0f ) }; ///< 앞에서 이 각 안만 새로 잡는다
        PROPERTY( Min = 0.0 )
        float32 _centerWeight{ 1.0f }; ///< 점수는 거리 비 + 각 비 × 이 값 - 우선도다
        PROPERTY( Min = 0.0, Units = s )
        Duration _lostSightGrace{ Duration::fromSeconds( 1 ) }; ///< 가려진 뒤 이 시간까지는 유지
        bool     _bHiddenWhenNoneVisible{ false };              ///< 보이는 후보가 없으면 가려진 후보에서 고른다(AI 가 다가갈 대상)

        /** @brief 방향을 가리지 않고 @p maxDistance 안에서 가장 가까운 것을 고르는 설정입니다(AI 의 대상 고르기). 거리는 유한해야 순위가 선다. */
        static LockOnRules makeNearest( float32 maxDistance )
        {
            LockOnRules rules;
            rules._maxDistance            = maxDistance;
            rules._breakDistance          = maxDistance;
            rules._maxAngle               = kAllAngles;
            rules._centerWeight           = 0.0f;
            rules._bHiddenWhenNoneVisible = true;
            return rules;
        }
    };

    /**
     * @class LockOnSelector
     * @brief 대상 하나를 쥡니다. 매 틱 `update` 로 유지 여부를 보고, `pickBest` · `cycle` 로 고릅니다. 좌표는 +Y 위입니다.
     */
    REFLECT()
    class SW_GAME_API LockOnSelector
    {
    public:
        REFLECT_BODY();

        void setSettings( const LockOnRules& settings ) { _settings = settings; }

        /**
         * @brief @p rules 로 가장 좋은 후보의 id 를 고릅니다(없으면 0). 아무것도 쥐지 않는 계산이라 록온 · 자동 사냥 · 게임의 자동 플레이 AI 가 함께 씁니다.
         * @details 점수가 같으면 목록에서 앞선 쪽입니다.
         */
        static uint64 findBest( const LockOnRules& rules, const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate );

        /** @brief 가장 좋은 후보를 잡습니다. 없으면 0 이고 풀립니다. */
        uint64 pickBest( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate );
        /** @brief 지금 대상에서 오른쪽(@p direction 1)이나 왼쪽(-1)으로 가장 가까운 각의 후보로 넘깁니다. 없으면 그대로입니다. */
        uint64 cycle( const float3& eye, const float3& forward, const vector<LockOnCandidate>& listCandidate, int32 direction );
        /** @brief 록온을 유지할지 판정합니다. 사라졌거나 너무 멀거나 오래 가려졌으면 해제합니다. 유지하면 true 입니다. */
        bool update( const float3& eye, const vector<LockOnCandidate>& listCandidate, float32 deltaTime );
        void release();

        uint64 getTarget() const { return _target; }
        bool   hasTarget() const { return _target != 0; }

        /**
         * @brief 표적 · 숨은 시간을 씁니다(리플렉션 상태 칸 — 범위는 칸의 `PROPERTY( Min )`). 설정은 싣지 않습니다.
         *        `writeState` 의 바이트로 바꿉니다. 깨졌으면 false 이고 그대로입니다.
         */
        SW_DECLARE_STATE_IO() { io.reflected( *this ); }

    private:
        /** @brief 앞 방향 기준 가로 각(도, 오른쪽 +)입니다. */
        static float32 computeYawOffset( const float3& eye, const float3& forward, const float3& position );
        /** @brief @p rules 의 거리 · 각 안이면 true 입니다. 각이 180 이상이면 각은 보지 않습니다(정확히 뒤의 후보가 반올림으로 빠지지 않게). */
        static bool isInReach( const LockOnRules& rules, const float3& eye, const float3& forward, const float3& position );

        PROPERTY( NoSave )
        LockOnRules _settings{};
        PROPERTY( RuntimeState )
        uint64 _target{ 0 };
        PROPERTY( RuntimeState, Min = 0 )
        float32 _hiddenTime{ 0.0f };
    };
} // namespace sw
