#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/BattleRoyale/BattleRoyaleField.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Game/Framework/Runtime/Character/Combat/Weapon/Ballistics.h"

namespace sw
{
    namespace
    {
        struct BattleRoyaleFieldInternal
        {
            static constexpr float32 kStandingTolerance = 0.5f; ///< 선 표적의 반높이(m) — 이보다 덜 떨어지면 낙차가 없는 것과 같다
            static constexpr float32 kProneTolerance    = 0.2f;
        };
    } // namespace

    BattleRoyaleHazard BattleRoyaleField::makeThrown( const BattleRoyaleThrowableDef& def, const float2& target, int32 owner )
    {
        BattleRoyaleHazard hazard;
        hazard._kind     = def._kind;
        hazard._position = target;
        hazard._radius   = def._radius;
        hazard._damage   = def._damage;
        hazard._delay    = def._fuse;
        hazard._lifetime = def._duration;
        hazard._owner    = owner;
        return hazard;
    }

    BattleRoyaleHazard BattleRoyaleField::makeBombing( const BattleRoyaleBombingDef& def, const float2& center )
    {
        BattleRoyaleHazard hazard;
        hazard._kind        = BattleRoyaleHazardKind::Bombing;
        hazard._position    = center;
        hazard._radius      = def._radius;
        hazard._damage      = def._damage;
        hazard._delay       = def._warning;
        hazard._lifetime    = def._duration;
        hazard._interval    = def._interval;
        hazard._blastRadius = def._blastRadius;
        return hazard;
    }

    void BattleRoyaleField::step( vector<BattleRoyaleHazard>& inoutListHazard, float32 deltaTime, DeterministicRandom32& random, vector<BattleRoyaleBlast>& outListBlast )
    {
        const Duration elapsed = Duration::fromSeconds( deltaTime );
        for ( BattleRoyaleHazard& hazard : inoutListHazard )
        {
            if ( hazard.isWaiting() )
            {
                hazard._delay -= elapsed;
                const bool bSingleBurst = hazard._kind == BattleRoyaleHazardKind::Frag || hazard._kind == BattleRoyaleHazardKind::Flash;
                if ( hazard.isWaiting() || bSingleBurst == false )
                    continue;
                const Duration duration = hazard._kind == BattleRoyaleHazardKind::Flash ? hazard._lifetime : Duration::zero();
                outListBlast.push_back( BattleRoyaleBlast{ hazard._position, hazard._radius, hazard._damage, duration, hazard._owner, hazard._kind } );
                hazard._lifetime = Duration::zero(); // 한 번 터지고 끝난다
                continue;
            }
            hazard._lifetime -= elapsed;
            if ( hazard._kind == BattleRoyaleHazardKind::Fire )
            {
                outListBlast.push_back( BattleRoyaleBlast{ hazard._position, hazard._radius, hazard._damage * deltaTime, Duration::zero(), hazard._owner, hazard._kind } );
            }
            else if ( hazard._kind == BattleRoyaleHazardKind::Bombing )
            {
                hazard._sinceBlast += elapsed;
                if ( hazard._sinceBlast < hazard._interval )
                    continue;
                hazard._sinceBlast -= hazard._interval;
                const float32 angle    = random.nextRange( 0.0f, MathUtil::kTwoPi );
                const float32 distance = hazard._radius * MathUtil::sqrt( random.nextRange( 0.0f, 1.0f ) ); // 원 안에 고르게
                const float2  point    = hazard._position + computeForward( angle ) * distance;
                outListBlast.push_back( BattleRoyaleBlast{ point, hazard._blastRadius, hazard._damage, Duration::zero(), hazard._owner, hazard._kind } );
            }
        }
        (void)VectorUtil::removeIf( inoutListHazard, []( const BattleRoyaleHazard& hazard )
        { return hazard.isWaiting() == false && hazard._lifetime <= Duration::zero(); } );
    }

    bool BattleRoyaleField::isSightBlocked( const vector<BattleRoyaleHazard>& listHazard, const float2& from, const float2& to )
    {
        const float2  segment       = to - from;
        const float32 lengthSquared = float2::getDistanceSquared( from, to );
        for ( const BattleRoyaleHazard& hazard : listHazard )
        {
            if ( hazard._kind != BattleRoyaleHazardKind::Smoke || hazard.isWaiting() )
                continue;
            const float2  offset = hazard._position - from;
            const float32 along  = lengthSquared > 0.0f ? MathUtil::saturate( ( offset._x * segment._x + offset._y * segment._y ) / lengthSquared ) : 0.0f;
            if ( float2::getDistance( from + segment * along, hazard._position ) <= hazard._radius )
                return true;
        }
        return false;
    }

    float2 BattleRoyaleField::computeForward( float32 yaw )
    {
        return float2{ MathUtil::sin( yaw ), MathUtil::cos( yaw ) };
    }

    float2 BattleRoyaleField::computeRight( float32 yaw )
    {
        return float2{ MathUtil::cos( yaw ), -MathUtil::sin( yaw ) };
    }

    float32 BattleRoyaleField::computeYaw( const float2& direction )
    {
        return MathUtil::atan2( direction._x, direction._y );
    }

    float32 BattleRoyaleField::computeBallisticScale( float32 distance, float32 speed, float32 gravityScale, float32 zeroDistance, bool bTargetProne )
    {
        using Internal = BattleRoyaleFieldInternal;
        if ( speed <= 0.0f || distance <= 0.0f )
            return 1.0f;
        float32 error = Ballistics::computeDrop( distance, speed, gravityScale );
        if ( zeroDistance > 0.0f ) // 영점: 조준선을 영점 거리의 낙차만큼 올린다(거리에 비례한다)
            error -= Ballistics::computeDrop( zeroDistance, speed, gravityScale ) * distance / zeroDistance;
        error                   = MathUtil::abs( error );
        const float32 tolerance = bTargetProne ? Internal::kProneTolerance : Internal::kStandingTolerance;
        return error <= tolerance ? 1.0f : tolerance / error;
    }

    const utf8* BattleRoyaleField::computeCompass( const float2& from, const float2& to )
    {
        static constexpr const utf8* kArrName[] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
        const int32                  count      = static_cast<int32>( SW_COUNT_OF( kArrName ) );
        const float32                sector     = MathUtil::kTwoPi / static_cast<float32>( count );
        const int32                  index      = static_cast<int32>( MathUtil::floor( computeYaw( to - from ) / sector + 0.5f ) );
        return kArrName[( index % count + count ) % count];
    }
} // namespace sw
