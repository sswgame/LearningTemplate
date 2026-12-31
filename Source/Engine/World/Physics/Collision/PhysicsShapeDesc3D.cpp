#include "pch.h"

#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"

#include "Core/Container/EnumArray.h"

#include "Engine/Data/Asset/Cache/SharedAssetRef.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 셰이프 종류 하나의 성질 · 형상 함수입니다. 함수가 nullptr 이면 그 모양에는 없는 것입니다.
         * @details 종류를 더하면 아래 표에 한 줄과 그 줄의 함수만 더합니다(Jolt 셰이프 대응만 백엔드에 따로 있다 — 언리얼 `FKShapeElem` 처럼 모양의 지식은 모양이 든다).
         */
        struct PhysicsShapeTypeRow3D
        {
            optional<float3> ( *_pFindPrimitiveHalfExtents )( const PhysicsShapeDesc3D& shape );
            optional<float32> ( *_pFindCoreHalfLength )( const PhysicsShapeDesc3D& shape );
            PhysicsShapeDesc3D::VolumeSamples ( *_pMakeVolumeSamples )( const PhysicsShapeDesc3D& shape );
            void ( *_pDrawWireframe )( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const RigidTransform& frame, const float4& color );
            bool _bTriangleSurface;
            bool _bUniformRadius;
        };

        struct PhysicsShapeDesc3DInternal
        {
            static constexpr float32 kHalf = 0.5f; ///< 점 상자의 반 크기, 등분한 칸의 중심(반 크기의 절반)

            static optional<float3> findBoxHalfExtents( const PhysicsShapeDesc3D& shape ) { return shape._halfExtents; }

            static optional<float3> findSphereHalfExtents( const PhysicsShapeDesc3D& shape ) { return float3{ shape._radius, shape._radius, shape._radius }; }

            static optional<float3> findCapsuleHalfExtents( const PhysicsShapeDesc3D& shape )
            {
                return float3{ shape._radius, shape._halfHeight + shape._radius, shape._radius };
            }

            static optional<float32> findSphereCoreHalfLength( const PhysicsShapeDesc3D& ) { return 0.0f; }

            static optional<float32> findCapsuleCoreHalfLength( const PhysicsShapeDesc3D& shape ) { return shape._halfHeight; }

            /** @brief 가장 짧은 축을 뺀 두 축의 1/2 자리 넷 — 눕거나 기운 판자가 바로 서는 회전이 생긴다. */
            static PhysicsShapeDesc3D::VolumeSamples makeBroadFaceSamples( const float3& halfExtents, float32 volume )
            {
                PhysicsShapeDesc3D::VolumeSamples samples;
                samples._volume    = volume;
                samples._count     = PhysicsShapeDesc3D::VolumeSamples::kMaxCount;
                const bool bShortX = halfExtents._x < halfExtents._y && halfExtents._x < halfExtents._z;
                const bool bShortZ = bShortX == false && halfExtents._z < halfExtents._y;
                for ( uint32 index = 0; index < PhysicsShapeDesc3D::VolumeSamples::kMaxCount; ++index )
                {
                    const float32 signA = ( index & 1u ) != 0 ? kHalf : -kHalf;
                    const float32 signB = ( index & 2u ) != 0 ? kHalf : -kHalf;
                    if ( bShortX )
                        samples._arrOffset[index] = float3{ 0.0f, signA * halfExtents._y, signB * halfExtents._z };
                    else if ( bShortZ )
                        samples._arrOffset[index] = float3{ signA * halfExtents._x, signB * halfExtents._y, 0.0f };
                    else
                        samples._arrOffset[index] = float3{ signA * halfExtents._x, 0.0f, signB * halfExtents._z };
                }
                return samples;
            }

            static PhysicsShapeDesc3D::VolumeSamples makeBoxSamples( const PhysicsShapeDesc3D& shape )
            {
                const float3& half = shape._halfExtents;
                return makeBroadFaceSamples( half, 2 * half._x * ( 2 * half._y ) * ( 2 * half._z ) );
            }

            static PhysicsShapeDesc3D::VolumeSamples makeHullSamples( const PhysicsShapeDesc3D& shape )
            {
                // shortcut: 껍질 부피 대신 점 상자의 절반으로 본다. 껍질 뜨기가 어긋나면 백엔드의 질량 속성(부피)을 읽는다.
                float3 low{};
                float3 high{};
                for ( size_t index = 0; index < shape._listPoint.size(); ++index )
                {
                    const float3& point = shape._listPoint[index];
                    low                 = index == 0 ? point : float3{ MathUtil::min( low._x, point._x ), MathUtil::min( low._y, point._y ), MathUtil::min( low._z, point._z ) };
                    high                = index == 0 ? point : float3{ MathUtil::max( high._x, point._x ), MathUtil::max( high._y, point._y ), MathUtil::max( high._z, point._z ) };
                }
                const float3 size = high - low;
                return makeBroadFaceSamples( size * kHalf, size._x * size._y * size._z / 2 );
            }

            static PhysicsShapeDesc3D::VolumeSamples makeSphereSamples( const PhysicsShapeDesc3D& shape )
            {
                PhysicsShapeDesc3D::VolumeSamples samples;
                samples._volume = PhysicsShapeDesc3D::VolumeSamples::kSphereVolumeFactor * shape._radius * shape._radius * shape._radius;
                samples._count  = 1;
                return samples;
            }

            static PhysicsShapeDesc3D::VolumeSamples makeCapsuleSamples( const PhysicsShapeDesc3D& shape )
            {
                const float32                     radius = shape._radius;
                PhysicsShapeDesc3D::VolumeSamples samples;
                samples._volume       = radius * radius * ( MathUtil::kPi * 2 * shape._halfHeight + PhysicsShapeDesc3D::VolumeSamples::kSphereVolumeFactor * radius );
                samples._count        = 2;
                samples._arrOffset[0] = float3{ 0.0f, kHalf * shape._halfHeight, 0.0f };
                samples._arrOffset[1] = -samples._arrOffset[0];
                return samples;
            }

            static void drawBoxWireframe( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const RigidTransform& frame, const float4& color )
            {
                IPhysicsDebugRenderer::drawBox( renderer, frame, shape._halfExtents, color );
            }

            static void drawSphereWireframe( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const RigidTransform& frame, const float4& color )
            {
                const float3 axisX{ 1.0f, 0.0f, 0.0f };
                const float3 axisY{ 0.0f, 1.0f, 0.0f };
                const float3 axisZ{ 0.0f, 0.0f, 1.0f };
                IPhysicsDebugRenderer::drawCircle( renderer, frame, float3{}, axisX, axisY, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, float3{}, axisY, axisZ, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, float3{}, axisX, axisZ, shape._radius, color );
            }

            static void drawCapsuleWireframe( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const RigidTransform& frame, const float4& color )
            {
                const float3 axisX{ 1.0f, 0.0f, 0.0f };
                const float3 axisY{ 0.0f, 1.0f, 0.0f };
                const float3 axisZ{ 0.0f, 0.0f, 1.0f };
                const float3 top{ 0.0f, shape._halfHeight, 0.0f };
                const float3 bottom{ 0.0f, -shape._halfHeight, 0.0f };
                IPhysicsDebugRenderer::drawCircle( renderer, frame, top, axisX, axisZ, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, bottom, axisX, axisZ, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, top, axisX, axisY, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, bottom, axisX, axisY, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, top, axisZ, axisY, shape._radius, color );
                IPhysicsDebugRenderer::drawCircle( renderer, frame, bottom, axisZ, axisY, shape._radius, color );
                const float3 arrSide[4] = { axisX, -axisX, axisZ, -axisZ };
                for ( const float3& side : arrSide )
                {
                    renderer.drawLine( frame.transformPosition( top + side * shape._radius ), frame.transformPosition( bottom + side * shape._radius ), color );
                }
            }

            /** @brief 그릴 점과 삼각형입니다. 아직 읽지 않은 충돌 에셋은 빈 창이다 — 디버그 그리기가 프레임마다 파일을 읽지 않는다(그릴 바디가 있으면 바디가 에셋을 쥐고 있다). */
            static PhysicsShapeDesc3D::Geometry findLoadedGeometry( const PhysicsShapeDesc3D& shape )
            {
                if ( shape._listPoint.empty() && shape._meshCollision.empty() == false )
                {
                    const AssetCacheBase* const pCache = SharedAssetCacheLookup::findCache( SharedAssetCache<MeshCollisionAsset>::kAssetTypeName );
                    if ( pCache == nullptr || pCache->isCached( shape._meshCollision.path() ) == false )
                        return {};
                }
                return shape.loadGeometry();
            }

            static void drawHullWireframe( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const RigidTransform& frame, const float4& color )
            {
                // 껍질의 면은 백엔드가 만든다. 점 사이의 별 모양(중심에서 각 점)으로 부피만 보이게 한다.
                const PhysicsShapeDesc3D::Geometry geometry = findLoadedGeometry( shape );
                float3                             center{};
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
            }

            static void drawMeshWireframe( IPhysicsDebugRenderer& renderer, const PhysicsShapeDesc3D& shape, const RigidTransform& frame, const float4& color )
            {
                const PhysicsShapeDesc3D::Geometry geometry   = findLoadedGeometry( shape );
                const size_t                       pointCount = geometry._listPoint.size();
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
            }

            static const PhysicsShapeTypeRow3D& getRow( PhysicsShapeType3D type )
            {
                static constexpr auto kArrRow = EnumArray<PhysicsShapeType3D, PhysicsShapeTypeRow3D>::makeKeyed( {
                    {         PhysicsShapeType3D::Box,                                { &findBoxHalfExtents, nullptr, &makeBoxSamples, &drawBoxWireframe, false, false }},
                    {      PhysicsShapeType3D::Sphere,      { &findSphereHalfExtents, &findSphereCoreHalfLength, &makeSphereSamples, &drawSphereWireframe, false, true }},
                    {     PhysicsShapeType3D::Capsule, { &findCapsuleHalfExtents, &findCapsuleCoreHalfLength, &makeCapsuleSamples, &drawCapsuleWireframe, false, false }},
                    {  PhysicsShapeType3D::ConvexHull,                                          { nullptr, nullptr, &makeHullSamples, &drawHullWireframe, false, false }},
                    {PhysicsShapeType3D::TriangleMesh,                                                    { nullptr, nullptr, nullptr, &drawMeshWireframe, true, false }},
                } );
                return kArrRow[type];
            }
        };
    } // namespace

    PhysicsShapeDesc3D::PhysicsShapeDesc3D() = default;

    optional<float3> PhysicsShapeDesc3D::findPrimitiveHalfExtents() const
    {
        const PhysicsShapeTypeRow3D& row = PhysicsShapeDesc3DInternal::getRow( _type );
        if ( row._pFindPrimitiveHalfExtents == nullptr )
            return nullopt;
        return row._pFindPrimitiveHalfExtents( *this );
    }

    optional<float32> PhysicsShapeDesc3D::findCoreHalfLength() const
    {
        const PhysicsShapeTypeRow3D& row = PhysicsShapeDesc3DInternal::getRow( _type );
        if ( row._pFindCoreHalfLength == nullptr )
            return nullopt;
        return row._pFindCoreHalfLength( *this );
    }

    PhysicsShapeDesc3D::VolumeSamples PhysicsShapeDesc3D::makeVolumeSamples() const
    {
        const PhysicsShapeTypeRow3D& row = PhysicsShapeDesc3DInternal::getRow( _type );
        if ( row._pMakeVolumeSamples == nullptr )
            return {};
        return row._pMakeVolumeSamples( *this );
    }

    PhysicsShapeDesc3D::Geometry PhysicsShapeDesc3D::loadGeometry() const
    {
        Geometry   geometry;
        const bool bOwnPoints = _pBuiltMesh == nullptr && ( _listPoint.empty() == false || _meshCollision.empty() );
        if ( bOwnPoints )
        {
            geometry._listPoint = span<const float3>{ _listPoint.data(), _listPoint.size() };
            geometry._listIndex = span<const uint32>{ _listIndex.data(), _listIndex.size() };
            return geometry;
        }
        shared_ptr<const MeshCollisionAsset> asset     = _pBuiltMesh != nullptr ? _pBuiltMesh : _meshCollision.load().snapshot();
        const span<const uint32>             listIndex = asset != nullptr ? asset->findIndices( _meshSection ) : span<const uint32>{};
        // 실행 중에 구운 껍질(`makeConvexHull`)은 삼각형이 없다. 삼각형이 있어야 하는 것은 면 셰이프와 구간을 고른 셰이프다.
        const bool bNeedsTriangles   = isTriangleSurface() || _meshSection.empty() == false;
        const bool bMissingTriangles = bNeedsTriangles && listIndex.empty();
        if ( asset == nullptr || bMissingTriangles )
        {
            SW_LOG_ERROR_ID( "PhysicsShapeDesc3D.MeshCollisionUnusable", "충돌 에셋 '%#'(구간 '%#')을 읽지 못했거나 삼각형이 없다 - 셰이프를 만들지 않는다", _meshCollision.c_str(), _meshSection.c_str() );
            return geometry;
        }
        geometry._listPoint = span<const float3>{ asset->_listPoint.data(), asset->_listPoint.size() };
        geometry._listIndex = listIndex;
        geometry._cooked    = isTriangleSurface() ? asset->findCookedMesh( _meshSection ) : span<const uint8>{ asset->_cookedHull.data(), asset->_cookedHull.size() };
        geometry._pAsset    = std::move( asset );
        return geometry;
    }

    void PhysicsShapeDesc3D::drawWireframe( IPhysicsDebugRenderer& renderer, const RigidTransform& frame, const float4& color ) const
    {
        PhysicsShapeDesc3DInternal::getRow( _type )._pDrawWireframe( renderer, *this, frame, color );
    }

    bool PhysicsShapeDesc3D::isTriangleSurface() const
    {
        return PhysicsShapeDesc3DInternal::getRow( _type )._bTriangleSurface;
    }

    bool PhysicsShapeDesc3D::hasUniformRadius() const
    {
        return PhysicsShapeDesc3DInternal::getRow( _type )._bUniformRadius;
    }

    bool PhysicsShapeDesc3D::isBitwiseEqual( const PhysicsShapeDesc3D& other ) const
    {
        // 칸을 더하면 이 구조 분해가 컴파일에서 멈춘다 — 비교에서 빠진 칸이 있으면 다른 바디가 남의 셰이프를 쓴다.
        const auto& [type, halfExtents, radius, halfHeight, localPosition, localRotation, listPoint, listIndex, meshCollision, meshSection, material, pBuiltMesh] = other;
        const bool bSameValues                                                                                                                                    = _type == type && Memory::compare( &_radius, &radius, sizeof( radius ) ) == 0 && Memory::compare( &_halfHeight, &halfHeight, sizeof( halfHeight ) ) == 0 &&
                                                                                                                                                                    Memory::compare( &_halfExtents, &halfExtents, sizeof( halfExtents ) ) == 0;
        const bool bSamePlace                                                                                                                                     = Memory::compare( &_localPosition, &localPosition, sizeof( localPosition ) ) == 0 && Memory::compare( &_localRotation, &localRotation, sizeof( localRotation ) ) == 0;
        const bool bSameSize                                                                                                                                      = _listPoint.size() == listPoint.size() && _listIndex.size() == listIndex.size();
        const bool bSameLayout                                                                                                                                    = bSamePlace && bSameSize;
        if ( bSameValues == false || bSameLayout == false )
            return false;
        const bool bSameNames = _meshCollision == meshCollision && _meshSection == meshSection && _material == material && _pBuiltMesh == pBuiltMesh;
        return bSameNames && Memory::compare( _listPoint.data(), listPoint.data(), listPoint.size() * sizeof( float3 ) ) == 0 &&
               Memory::compare( _listIndex.data(), listIndex.data(), listIndex.size() * sizeof( uint32 ) ) == 0;
    }
} // namespace sw
