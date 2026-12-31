#include "pch.h"

#include "Game/Framework/Kits/Genre/Sports/SportsBase/BallShapeWorld.h"

#include "Core/Math/MathUtil.h"

namespace sw
{
    namespace
    {
        /** @struct BallShapeWorldInternal @brief 도형까지의 거리 조각입니다. */
        struct BallShapeWorldInternal
        {
            /** @brief @p center 의 굵기 @p radius 겉까지의 거리와 법선입니다. 한가운데면 위로 밀어낸다. */
            static float32 computeRoundDistance( const float3& position, const float3& center, float32 radius, float3& outNormal )
            {
                const float3 offset = position - center;
                outNormal           = offset.normalizedOr( float3::Up, MathUtil::kEpsilon );
                return offset.getLength() - radius;
            }

            /** @brief 상자 겉까지의 거리와 법선입니다. 가운데가 안에 들어왔으면 가장 가까운 면으로 밀어낸다. */
            static float32 computeBoxDistance( const float3& position, const float3& minCorner, const float3& maxCorner, float3& outNormal )
            {
                const float3  offset  = position - position.clamped( minCorner, maxCorner );
                const float32 outside = offset.getLength();
                if ( outside > MathUtil::kEpsilon )
                {
                    outNormal = offset * ( 1.0f / outside );
                    return outside;
                }
                const float3  center  = ( minCorner + maxCorner ) * 0.5f;
                const float3  half    = ( maxCorner - minCorner ) * 0.5f;
                const float3  local   = position - center;
                const float32 insideX = half._x - MathUtil::abs( local._x );
                const float32 insideY = half._y - MathUtil::abs( local._y );
                const float32 insideZ = half._z - MathUtil::abs( local._z );
                if ( insideX <= insideY && insideX <= insideZ )
                {
                    outNormal = local._x < 0.0f ? -float3::UnitX : float3::UnitX;
                    return -insideX;
                }
                if ( insideY <= insideZ )
                {
                    outNormal = local._y < 0.0f ? -float3::UnitY : float3::UnitY;
                    return -insideY;
                }
                outNormal = local._z < 0.0f ? -float3::UnitZ : float3::UnitZ;
                return -insideZ;
            }
        };
    } // namespace

    BallShapeWorld::BallShapeWorld()
        : _listShape{}
        , _wind{}
    {
    }

    BallShapeWorld::~BallShapeWorld() = default;

    void BallShapeWorld::addPlane( const float3& point, const float3& normal, const BallSurfaceDef& surface )
    {
        Shape shape;
        shape._from    = point;
        shape._to      = normal;
        shape._surface = surface;
        shape._type    = BallShapeType::Plane;
        _listShape.push_back( shape );
    }

    void BallShapeWorld::addBox( const float3& minCorner, const float3& maxCorner, const BallSurfaceDef& surface )
    {
        Shape shape;
        shape._from    = minCorner;
        shape._to      = maxCorner;
        shape._surface = surface;
        shape._type    = BallShapeType::Box;
        _listShape.push_back( shape );
    }

    void BallShapeWorld::addCapsule( const float3& from, const float3& to, float32 radius, const BallSurfaceDef& surface )
    {
        Shape shape;
        shape._from    = from;
        shape._to      = to;
        shape._surface = surface;
        shape._radius  = radius;
        shape._type    = BallShapeType::Capsule;
        _listShape.push_back( shape );
    }

    void BallShapeWorld::addRing( const float3& center, float32 radius, float32 halfThickness, const BallSurfaceDef& surface )
    {
        Shape shape;
        shape._from          = center;
        shape._surface       = surface;
        shape._radius        = radius;
        shape._halfThickness = halfThickness;
        shape._type          = BallShapeType::Ring;
        _listShape.push_back( shape );
    }

    float32 BallShapeWorld::computeDistance( const Shape& shape, const float3& position, float3& outNormal )
    {
        switch ( shape._type )
        {
            case BallShapeType::Plane:
            {
                outNormal = shape._to;
                return ( position - shape._from ).dot( shape._to );
            }
            case BallShapeType::Box:
            {
                return BallShapeWorldInternal::computeBoxDistance( position, shape._from, shape._to, outNormal );
            }
            case BallShapeType::Capsule:
            {
                return BallShapeWorldInternal::computeRoundDistance( position, float3::getClosestPointOnSegment( position, shape._from, shape._to ), shape._radius, outNormal );
            }
            case BallShapeType::Ring:
            {
                const float3 outward = ( position - shape._from ).getHorizontal().normalizedOr( float3::UnitX, MathUtil::kEpsilon );
                return BallShapeWorldInternal::computeRoundDistance( position, shape._from + outward * shape._radius, shape._halfThickness, outNormal );
            }
            case BallShapeType::Count:
            {
                break;
            }
        }
        return MathUtil::kMaxFloat;
    }

    bool BallShapeWorld::tryFindContact( const float3& position, float32 radius, BallContact& outContact ) const
    {
        float32 nearest = radius;
        bool    bFound  = false;
        for ( const Shape& shape : _listShape )
        {
            float3        normal{};
            const float32 distance = computeDistance( shape, position, normal );
            if ( distance >= nearest )
                continue;
            nearest              = distance;
            bFound               = true;
            outContact._normal   = normal;
            outContact._depth    = radius - distance;
            outContact._pSurface = &shape._surface;
        }
        return bFound;
    }
} // namespace sw
