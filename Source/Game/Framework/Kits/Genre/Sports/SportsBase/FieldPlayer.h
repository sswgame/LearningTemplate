/**
 * @file FieldPlayer.h
 * @brief 경기장을 뛰는 선수 한 명의 몸입니다. 가속 · 방향 전환, 서로 겹치지 않기, 경기장 경계를 고정 걸음으로 셉니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/Time/TimeSeconds.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 선수 몸의 수치입니다(종목 카탈로그가 읽는다). 최고 속력은 선수마다 달라 걸음이 인자로 받는다. */
    REFLECT()
    struct SW_KIT_BASE_API FieldPlayerRules
    {
        REFLECT_BODY();

        PROPERTY( Required, Min = 0.1 )
        float32 _acceleration{ 0.0f }; ///< m/s². 멈추고 돌 때도 이 값이다
        PROPERTY( Required, Min = 0.05 )
        float32 _bodyRadius{ 0.0f };
    };

    /** @brief 땅(XZ)의 네모 경계입니다. */
    REFLECT()
    struct SW_KIT_BASE_API FieldBounds
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float2 _min{};
        PROPERTY( Required )
        float2 _max{};

        /** @brief 경계 안(높이는 보지 않는다)이면 true 입니다. */
        bool contains( const float3& position ) const;
        /** @brief 땅 자리를 경계에서 @p margin 만큼 안으로 당긴 자리입니다. */
        float3 clampInside( const float3& position, float32 margin ) const;
    };

    /** @brief 대형의 자리 하나입니다. */
    REFLECT()
    struct SW_KIT_BASE_API FieldSpotDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        float2 _position{}; ///< 땅(XZ)
    };

    /**
     * @struct FieldPlayer
     * @brief 선수의 자리 · 속도 · 바라보는 쪽입니다. 높이는 늘 땅이다(뛰어오름은 종목 규칙이 든다).
     */
    REFLECT()
    struct SW_KIT_BASE_API FieldPlayer
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _position{};
        PROPERTY()
        float3 _velocity{};
        PROPERTY()
        float3 _facing{ 0.0f, 0.0f, 1.0f };

        /**
         * @brief 한 걸음 뜁니다.
         * @param move 땅 위의 가려는 쪽. 길이 0 .. 1 이 최고 속력의 비율이다(넘으면 1 로 자른다)
         */
        void step( const float3& move, float32 maxSpeed, const FieldPlayerRules& rules, const FieldBounds& bounds, StepSeconds stepTime );
        /** @brief 겹친 두 몸을 반씩 떼어 놓습니다. */
        static void resolveOverlap( FieldPlayer& inoutFirst, FieldPlayer& inoutSecond, const FieldPlayerRules& rules );
    };

    /**
     * @struct FieldPlayerSearch
     * @brief 종목의 선수 목록에서 [`first`, `first + count`) 가운데 한 명을 고르는 계산입니다. 목록의 원소는 몸을 `_body` 로 든다. 같으면 앞 번호다.
     */
    struct FieldPlayerSearch
    {
        /** @brief @p point 에 가장 가까운 선수입니다. 땅 위 거리를 @p outDistance 에 담습니다. @p count 는 1 이상이다. */
        template <typename TPlayer>
        static int32 findNearest( const vector<TPlayer>& listPlayer, int32 first, int32 count, const float3& point, float32& outDistance )
        {
            int32 nearest = first;
            outDistance   = MathUtil::kMaxFloat;
            for ( int32 player = first; player < first + count; ++player )
            {
                const float32 distance = float3::getHorizontalDistance( listPlayer[player]._body._position, point );
                if ( distance >= outDistance )
                    continue;
                nearest     = player;
                outDistance = distance;
            }
            return nearest;
        }

        /** @brief 선수 @p from 이 볼 때 @p direction 쪽에 가장 맞는 다른 선수입니다(패스 받을 사람). 방향이 없으면 바라보는 쪽이다. @p count 는 2 이상이다. */
        template <typename TPlayer>
        static int32 findToward( const vector<TPlayer>& listPlayer, int32 first, int32 count, int32 from, const float3& direction )
        {
            const FieldPlayer& origin  = listPlayer[from]._body;
            const float3       facing  = direction.normalizedOr( origin._facing, MathUtil::kLooseEpsilon );
            int32              best    = from;
            float32            bestFit = -MathUtil::kMaxFloat;
            for ( int32 player = first; player < first + count; ++player )
            {
                const float3  toward = ( listPlayer[player]._body._position - origin._position ).getHorizontal();
                const float32 fit    = toward.normalizedOr( facing, MathUtil::kLooseEpsilon ).dot( facing );
                if ( player == from || fit <= bestFit )
                    continue;
                best    = player;
                bestFit = fit;
            }
            return best;
        }
    };
} // namespace sw
