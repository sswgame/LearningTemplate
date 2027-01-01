#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCourse.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Kits/Genre/Sports/Golf/GolfCatalog.h"

namespace sw
{
    namespace
    {
        constexpr float32 kSlopeFactor = 4.0f; ///< height × (1 - r²)² 를 자리로 미분한 계수
    } // namespace

    GolfCourse::GolfCourse()
        : _pCatalog{ nullptr }
        , _pHole{ nullptr }
        , _pBaseGround{ nullptr }
        , _listZoneGround{}
        , _wind{}
        , _pin{}
    {
    }

    void GolfCourse::initialize( const GolfCatalog& catalog, const GolfHoleDef& hole, const float3& wind )
    {
        _pCatalog    = &catalog;
        _pHole       = &hole;
        _pBaseGround = catalog.getGrounds().find( hole._ground );
        _wind        = wind;
        _listZoneGround.clear();
        for ( const GolfZoneDef& zone : hole._listZone )
        {
            _listZoneGround.push_back( catalog.getGrounds().find( zone._ground ) ); // 이름은 카탈로그가 읽을 때 걸렀다
        }
        _pin    = float3::fromHorizontal( hole._pin );
        _pin._y = computeHeight( _pin );
    }

    float32 GolfCourse::computeHeight( const float3& position, float2& outSlope ) const
    {
        // 언덕 하나는 height × (1 - r²)² 다. 가장자리에서 높이와 기울기가 모두 0 이라 이음매가 없다.
        float32 height = 0.0f;
        outSlope       = float2{};
        for ( const GolfHillDef& hill : _pHole->_listHill )
        {
            const float2  offset        = float2{ position._x, position._z } - hill._position;
            const float32 inverseSquare = 1.0f / ( hill._radius * hill._radius );
            const float32 inside        = 1.0f - offset.getLengthSquared() * inverseSquare;
            if ( inside <= 0.0f )
                continue;
            height += hill._height * inside * inside;
            outSlope = outSlope - offset * ( kSlopeFactor * hill._height * inside * inverseSquare );
        }
        return height;
    }

    float32 GolfCourse::computeHeight( const float3& position ) const
    {
        float2 slope;
        return computeHeight( position, slope );
    }

    bool GolfCourse::tryFindContact( const float3& position, float32 radius, BallContact& outContact ) const
    {
        float2        slope;
        const float32 height = computeHeight( position, slope );
        const float3  normal = float3{ -slope._x, 1.0f, -slope._y }.normalizedOr( float3::Up, MathUtil::kEpsilon );
        const float32 depth  = radius - ( position._y - height ) * normal._y;
        if ( depth <= 0.0f )
            return false;
        outContact._normal   = normal;
        outContact._pSurface = &getGround( position )._surface;
        outContact._depth    = depth;
        return true;
    }

    const GolfGroundDef& GolfCourse::getGround( const float3& position ) const
    {
        for ( size_t index = _pHole->_listZone.size(); index > 0; --index )
        {
            const GolfZoneDef& zone    = _pHole->_listZone[index - 1];
            const float32      side    = ( position._x - zone._position._x ) / zone._radius._x;
            const float32      forward = ( position._z - zone._position._y ) / zone._radius._y;
            if ( side * side + forward * forward <= 1.0f )
                return *_listZoneGround[index - 1];
        }
        return *_pBaseGround;
    }

    int32 GolfCourse::computePenalty( const float3& position ) const
    {
        return _pHole->_bounds.contains( position ) ? getGround( position )._penalty : _pCatalog->getRules()._boundsPenalty;
    }

    float3 GolfCourse::computeBallPosition( const float2& spot ) const
    {
        const float3 ground = float3::fromHorizontal( spot );
        return ground + float3::Up * ( computeHeight( ground ) + _pCatalog->getBall()._radius );
    }

    GolfBallResult GolfCourse::advanceBall( BallState& inoutBall, StepSeconds stepTime ) const
    {
        const float3 previous  = inoutBall._position;
        const bool   bTouched  = _pCatalog->getBall().step( inoutBall, *this, stepTime );
        const bool   bOnGround = bTouched || inoutBall._phase != BallPhase::Flight;
        if ( bOnGround == false )
            return GolfBallResult::Moving;
        if ( computePenalty( inoutBall._position ) > 0 )
            return GolfBallResult::Penalty;
        const GolfRules& rules      = _pCatalog->getRules();
        const float3     pin        = _pin.getHorizontal();
        const float32    gapSquared = float3::getDistanceSquaredToSegment( pin, previous.getHorizontal(), inoutBall._position.getHorizontal() );
        const bool       bOverHole  = gapSquared <= rules._holeRadius * rules._holeRadius;
        if ( bOverHole && inoutBall._velocity.getLength() <= rules._holeSpeed )
            return GolfBallResult::InHole;
        return inoutBall._phase == BallPhase::Rest ? GolfBallResult::Rest : GolfBallResult::Moving;
    }
} // namespace sw
