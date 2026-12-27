#include "pch.h"

#include "Engine/World/Physics/IPhysicsDebugRenderer.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/RigidTransform.h"

#include "Engine/World/Physics/Collision/PhysicsMeshShapeCache.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsScene.h"
#include "Engine/World/Physics/PhysicsBodyType.h"

namespace sw
{
    namespace
    {
        struct IPhysicsDebugRendererInternal
        {
            static constexpr float4 kDynamicBodyColor   = float4{ 0.2f, 0.9f, 0.3f, 1.0f };
            static constexpr float4 kTriggerColor       = float4{ 1.0f, 0.85f, 0.1f, 1.0f };
            static constexpr float4 kStaticBodyColor    = float4{ 0.6f, 0.6f, 0.6f, 1.0f };
            static constexpr float4 kKinematicBodyColor = float4{ 0.3f, 0.5f, 1.0f, 1.0f };

            static constexpr uint32 kCircleSegmentCount = 16;

            static RigidTransform makeShapeFrame( const PhysicsShapeDesc3D& shape, const float3& bodyPosition, const quaternion& bodyRotation )
            {
                RigidTransform frame;
                frame._rotation = bodyRotation * quaternion::makeFromYawPitchRoll( shape._localRotation );
                frame._position = bodyPosition + float3::transform( shape._localPosition, bodyRotation );
                return frame;
            }

            /** @brief @p axisA 와 @p axisB 가 펼치는 평면의 원(중심 @p center)을 그립니다. */
            static void drawCircle( IPhysicsDebugRenderer& renderer, const RigidTransform& frame, const float3& center, const float3& axisA, const float3& axisB,
                                    float32 radius, const float4& color )
            {
                float3 previous = frame.transformPosition( center + axisA * radius );
                for ( uint32 segment = 1; segment <= kCircleSegmentCount; ++segment )
                {
                    const float32 angle   = 2.0f * MathUtil::kPi * static_cast<float32>( segment ) / static_cast<float32>( kCircleSegmentCount );
                    const float3  current = frame.transformPosition( center + axisA * ( MathUtil::cos( angle ) * radius ) + axisB * ( MathUtil::sin( angle ) * radius ) );
                    renderer.drawLine( previous, current, color );
                    previous = current;
                }
            }

            static void drawBox( IPhysicsDebugRenderer& renderer, const RigidTransform& frame, const float3& half, const float4& color )
            {
                float3 arrCorner[8];
                for ( uint32 cornerIndex = 0; cornerIndex < 8; ++cornerIndex )
                {
                    const float3 local{ ( cornerIndex & 1u ) != 0 ? half._x : -half._x, ( cornerIndex & 2u ) != 0 ? half._y : -half._y,
                                        ( cornerIndex & 4u ) != 0 ? half._z : -half._z };
                    arrCorner[cornerIndex] = frame.transformPosition( local );
                }
                for ( uint32 cornerIndex = 0; cornerIndex < 8; ++cornerIndex )
                {
                    for ( uint32 bit = 1; bit < 8; bit <<= 1 )
                    {
                        if ( ( cornerIndex & bit ) == 0 )
                            renderer.drawLine( arrCorner[cornerIndex], arrCorner[cornerIndex | bit], color );
                    }
                }
            }

            template <typename TDimension>
            static void drawSceneBody( IPhysicsDebugRenderer& renderer, const IPhysicsScene<TDimension>& scene, PhysicsBodyHandle body )
            {
                const PhysicsBodyRecord<TDimension>* const pRecord        = scene.findBody( body );
                const bool                                 bNothingToDraw = pRecord == nullptr || pRecord->_bEnabled == false;
                if ( bNothingToDraw || pRecord->_pListShape == nullptr )
                    return;
                typename TDimension::Vector   position{};
                typename TDimension::Rotation rotation{};
                if ( scene.getBodyTransform( body, position, rotation ) == false )
                    return;
                const float4 color = IPhysicsDebugRenderer::getBodyColor( static_cast<uint8>( pRecord->_type ), scene.isBodySleeping( body ), pRecord->_bTrigger );
                for ( const typename TDimension::ShapeDesc& shape : *pRecord->_pListShape )
                {
                    if constexpr ( std::is_same_v<TDimension, PhysicsDimension3D> )
                        IPhysicsDebugRenderer::drawShape3D( renderer, shape, position, rotation, color );
                    else
                        IPhysicsDebugRenderer::drawShape2D( renderer, shape, position, rotation, color );
                }
            }
        };
    } // namespace

    void IPhysicsDebugRenderer::drawBody( IPhysicsDebugRenderer& renderer, const IPhysicsScene3D& scene, PhysicsBodyHandle body )
    {
        IPhysicsDebugRendererInternal::drawSceneBody<PhysicsDimension3D>( renderer, scene, body );
    }

    void IPhysicsDebugRenderer::drawBody( IPhysicsDebugRenderer& renderer, const IPhysicsScene2D& scene, PhysicsBodyHandle body )
    {
        IPhysicsDebugRendererInternal::drawSceneBody<PhysicsDimension2D>( renderer, scene, body );
    }

    float4 IPhysicsDebugRenderer::getBodyColor( uint8 bodyType, bool bSleeping, bool bTrigger )
    {
        float4 color = IPhysicsDebugRendererInternal::kDynamicBodyColor;
        if ( bTrigger )
            color = IPhysicsDebugRendererInternal::kTriggerColor;
        else if ( bodyType == static_cast<uint8>( PhysicsBodyType::Static ) )
            color = IPhysicsDebugRendererInternal::kStaticBodyColor;
        else if ( bodyType == static_cast<uint8>( PhysicsBodyType::Kinematic ) )
            color = IPhysicsDebugRendererInternal::kKinematicBodyColor;
        if ( bSleeping )
            color = float4{ color._x * 0.5f, color._y * 0.5f, color._z * 0.5f, color._w };
        return color;
    }

    void IPhysicsDebugRenderer::drawShape3D( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const float3& bodyPosition,
                                             const quaternion& bodyRotation, const float4& color )
    {
        const RigidTransform frame = IPhysicsDebugRendererInternal::makeShapeFrame( shape, bodyPosition, bodyRotation );
        const float3         axisX{ 1.0f, 0.0f, 0.0f };
        const float3         axisY{ 0.0f, 1.0f, 0.0f };
        const float3         axisZ{ 0.0f, 0.0f, 1.0f };
        switch ( shape._type )
        {
            case PhysicsShapeType3D::Box:
            {
                IPhysicsDebugRendererInternal::drawBox( renderer, frame, shape._halfExtents, color );
                break;
            }
            case PhysicsShapeType3D::Sphere:
            {
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, float3{}, axisX, axisY, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, float3{}, axisY, axisZ, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, float3{}, axisX, axisZ, shape._radius, color );
                break;
            }
            case PhysicsShapeType3D::Capsule:
            {
                const float3 top{ 0.0f, shape._halfHeight, 0.0f };
                const float3 bottom{ 0.0f, -shape._halfHeight, 0.0f };
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, top, axisX, axisZ, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, bottom, axisX, axisZ, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, top, axisX, axisY, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, bottom, axisX, axisY, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, top, axisZ, axisY, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, bottom, axisZ, axisY, shape._radius, color );
                const float3 arrSide[4] = { axisX, -axisX, axisZ, -axisZ };
                for ( const float3& side : arrSide )
                {
                    renderer.drawLine( frame.transformPosition( top + side * shape._radius ), frame.transformPosition( bottom + side * shape._radius ), color );
                }
                break;
            }
            case PhysicsShapeType3D::ConvexHull:
            {
                // 껍질의 면은 백엔드가 만든다. 점 사이의 별 모양(중심에서 각 점)으로 부피만 보이게 한다.
                const PhysicsShapeGeometry geometry = PhysicsMeshShapeCache::acquireGeometry( shape );
                float3                     center{};
                for ( const float3& point : geometry._listPoint )
                {
                    center += point;
                }
                if ( geometry._listPoint.empty() == false )
                    center = center * ( 1.0f / static_cast<float32>( geometry._listPoint.size() ) );
                for ( const float3& point : geometry._listPoint )
                {
                    renderer.drawLine( frame.transformPosition( center ), frame.transformPosition( point ), color );
                }
                break;
            }
            case PhysicsShapeType3D::TriangleMesh:
            {
                const PhysicsShapeGeometry geometry   = PhysicsMeshShapeCache::acquireGeometry( shape );
                const size_t               pointCount = geometry._listPoint.size();
                for ( size_t index = 0; index + 2 < geometry._listIndex.size(); index += 3 )
                {
                    const uint32 indexA           = geometry._listIndex[index];
                    const uint32 indexB           = geometry._listIndex[index + 1];
                    const uint32 indexC           = geometry._listIndex[index + 2];
                    const bool   bIndexOutOfRange = indexA >= pointCount || indexB >= pointCount || indexC >= pointCount;
                    if ( bIndexOutOfRange )
                        continue;
                    const float3 pointA = frame.transformPosition( geometry._listPoint[indexA] );
                    const float3 pointB = frame.transformPosition( geometry._listPoint[indexB] );
                    const float3 pointC = frame.transformPosition( geometry._listPoint[indexC] );
                    renderer.drawLine( pointA, pointB, color );
                    renderer.drawLine( pointB, pointC, color );
                    renderer.drawLine( pointC, pointA, color );
                }
                break;
            }
        }
    }

    void IPhysicsDebugRenderer::drawShape2D( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc2D& shape, const float2& bodyPosition, float32 bodyAngle,
                                             const float4& color )
    {
        // 2D 는 Z 축 둘레 회전 하나라 3D 자세로 바꿔 같은 도우미를 쓴다.
        RigidTransform   frame;
        const quaternion bodyRotation = quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, bodyAngle );
        frame._rotation               = bodyRotation * quaternion::makeFromAxisAngle( float3{ 0.0f, 0.0f, 1.0f }, shape._localAngle.radians() );
        frame._position               = float3::fromPlanar( bodyPosition ) + float3::transform( float3::fromPlanar( shape._localPosition ), bodyRotation );
        const float3 axisX{ 1.0f, 0.0f, 0.0f };
        const float3 axisY{ 0.0f, 1.0f, 0.0f };
        switch ( shape._type )
        {
            case PhysicsShapeType2D::Box:
            {
                IPhysicsDebugRendererInternal::drawBox( renderer, frame, float3::fromPlanar( shape._halfExtents ), color );
                break;
            }
            case PhysicsShapeType2D::Circle:
            {
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, float3{}, axisX, axisY, shape._radius, color );
                break;
            }
            case PhysicsShapeType2D::Capsule:
            {
                const float3 top{ 0.0f, shape._halfHeight, 0.0f };
                const float3 bottom{ 0.0f, -shape._halfHeight, 0.0f };
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, top, axisX, axisY, shape._radius, color );
                IPhysicsDebugRendererInternal::drawCircle( renderer, frame, bottom, axisX, axisY, shape._radius, color );
                renderer.drawLine( frame.transformPosition( top + axisX * shape._radius ), frame.transformPosition( bottom + axisX * shape._radius ), color );
                renderer.drawLine( frame.transformPosition( top - axisX * shape._radius ), frame.transformPosition( bottom - axisX * shape._radius ), color );
                break;
            }
            case PhysicsShapeType2D::Polygon:
            case PhysicsShapeType2D::Chain:
            {
                const size_t pointCount = shape._listPoint.size();
                const bool   bClosed    = shape._type == PhysicsShapeType2D::Polygon || shape._bLoop;
                for ( size_t index = 0; index + 1 < pointCount + ( bClosed ? 1 : 0 ); ++index )
                {
                    const float2& pointA = shape._listPoint[index];
                    const float2& pointB = shape._listPoint[( index + 1 ) % pointCount];
                    renderer.drawLine( frame.transformPosition( float3::fromPlanar( pointA ) ), frame.transformPosition( float3::fromPlanar( pointB ) ), color );
                }
                break;
            }
        }
    }
} // namespace sw
