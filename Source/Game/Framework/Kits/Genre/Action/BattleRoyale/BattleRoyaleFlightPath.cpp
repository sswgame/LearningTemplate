#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleFlightPath.h"

#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleCatalog.h"
#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"

namespace sw
{
    namespace
    {
        struct BattleRoyaleFlightPathInternal
        {
            /** @brief 경로를 자르기 전에 맵 변의 이 배수만큼 양쪽으로 뻗는다 — 어느 방향에서도 맵 밖에서 시작한다. */
            static constexpr float32 kClipReach = 4.0f;

            /** @brief 한 축의 슬랩 [0, size] 로 선분 범위 [inoutMin, inoutMax] 를 좁힙니다. */
            static void clipAxis( float32 origin, float32 direction, float32 size, float32& inoutMin, float32& inoutMax )
            {
                if ( MathUtil::abs( direction ) < MathUtil::kEpsilon )
                    return;
                float32 enter = ( 0.0f - origin ) / direction;
                float32 leave = ( size - origin ) / direction;
                if ( enter > leave )
                {
                    const float32 swapValue = enter;
                    enter                   = leave;
                    leave                   = swapValue;
                }
                inoutMin = MathUtil::max( inoutMin, enter );
                inoutMax = MathUtil::min( inoutMax, leave );
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool BattleRoyaleFlightPath::tryMakeRandom( const BattleRoyaleFlightDef& settings, float32 mapSize, uint32 seed, BattleRoyaleFlightPath& outPath )
    {
        if ( ConfigRangeUtil::acceptRanges( settings, "BattleRoyaleFlightPath" ) == false )
            return false;
        if ( mapSize < 1.0f )
        {
            SW_LOG_ERROR_ID( "BattleRoyaleDrop.BattleRoyaleFlightPathRefusedMapSize", "BattleRoyaleFlightPath: refused map size %# (needs >= 1)", mapSize );
            return false;
        }
        DeterministicRandom32 random{ seed };
        const float32         size      = mapSize;
        const float32         half      = size / 2;
        const float32         angle     = random.nextFloat() * MathUtil::kTwoPi;
        const float32         offset    = random.nextRange( -1.0f, 1.0f ) * settings._offsetRatio * half;
        const float2          direction = float2{ MathUtil::cos( angle ), MathUtil::sin( angle ) };
        const float2          origin    = float2{ half - direction._y * offset, half + direction._x * offset };
        float32               minT      = -size * BattleRoyaleFlightPathInternal::kClipReach;
        float32               maxT      = size * BattleRoyaleFlightPathInternal::kClipReach;
        BattleRoyaleFlightPathInternal::clipAxis( origin._x, direction._x, size, minT, maxT );
        BattleRoyaleFlightPathInternal::clipAxis( origin._y, direction._y, size, minT, maxT );

        outPath                 = BattleRoyaleFlightPath{};
        outPath._start          = float2{ origin._x + direction._x * minT, origin._y + direction._y * minT };
        outPath._end            = float2{ origin._x + direction._x * maxT, origin._y + direction._y * maxT };
        outPath._speed          = settings._speed;
        outPath._altitude       = settings._altitude;
        outPath._jumpStartRatio = settings._jumpStartRatio;
        outPath._jumpEndRatio   = settings._jumpEndRatio;
        return true;
    }

    float32 BattleRoyaleFlightPath::computeLength() const
    {
        return float2::getDistance( _start, _end );
    }

    Duration BattleRoyaleFlightPath::computeDuration() const
    {
        return Duration::fromSeconds( computeLength() / MathUtil::max( 1.0f, _speed ) );
    }

    float2 BattleRoyaleFlightPath::computePosition( float32 time ) const
    {
        const float32 duration = computeDuration().toSecondsFloat32(); // 비행 시각이 float 초다
        const float32 ratio    = duration > 0.0f ? MathUtil::saturate( time / duration ) : 1.0f;
        return float2::lerp( _start, _end, ratio );
    }

    bool BattleRoyaleFlightPath::canJump( float32 time ) const
    {
        return computeJumpOpenTime() <= time && time <= computeJumpCloseTime();
    }
} // namespace sw
