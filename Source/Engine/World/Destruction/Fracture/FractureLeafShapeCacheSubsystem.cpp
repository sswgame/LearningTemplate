#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureLeafShapeCacheSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsScene.h"

namespace sw
{
    void FractureLeafShapeManager::makeLeafHull( const FractureAsset& asset, uint32 leaf, float32 scale, float32 shrink, vector<float3>& outPoints )
    {
        outPoints.clear();
        const float3& centroid = asset._graph._nodes[leaf]._centroid;
        for ( const float3& offset : asset.getPieceHull( leaf ) )
        {
            const float32 length = offset.getLength();
            const float32 keep   = length > 0.0f ? MathUtil::max( 0.0f, 1.0f - shrink / ( length * scale ) ) : 0.0f;
            outPoints.push_back( ( centroid + offset * keep ) * scale );
        }
    }

    void FractureLeafShapeManager::makeConvexPolygon( const vector<float3>& points, uint32 maxPoint, vector<float2>& outPolygons )
    {
        vector<float2> sortedList;
        for ( const float3& point : points )
        {
            sortedList.push_back( float2{ point._x, point._y } );
        }
        VectorUtil::sort( sortedList, []( const float2& lhs, const float2& rhs )
        { return lhs._x < rhs._x || ( lhs._x == rhs._x && lhs._y < rhs._y ); } );
        outPolygons.clear();
        for ( const float2& point : sortedList )
        {
            while ( outPolygons.size() >= 2 && MathUtil::computeOrientation2D( outPolygons[outPolygons.size() - 2], outPolygons.back(), point ) <= 0.0f )
            {
                outPolygons.pop_back();
            }
            outPolygons.push_back( point );
        }
        const size_t lowerCount = outPolygons.size();
        for ( size_t index = sortedList.size(); index > 0; --index )
        {
            const float2& point = sortedList[index - 1];
            while ( outPolygons.size() > lowerCount && MathUtil::computeOrientation2D( outPolygons[outPolygons.size() - 2], outPolygons.back(), point ) <= 0.0f )
            {
                outPolygons.pop_back();
            }
            outPolygons.push_back( point );
        }
        if ( outPolygons.size() > 1 )
            outPolygons.pop_back();
        while ( outPolygons.size() > maxPoint )
        {
            size_t  weakest  = 0;
            float32 smallest = MathUtil::kMaxFloat;
            for ( size_t index = 0; index < outPolygons.size(); ++index )
            {
                const size_t  count = outPolygons.size();
                const float32 area  = MathUtil::abs( MathUtil::computeOrientation2D( outPolygons[( index + count - 1 ) % count], outPolygons[index], outPolygons[( index + 1 ) % count] ) );
                if ( area < smallest )
                {
                    smallest = area;
                    weakest  = index;
                }
            }
            VectorUtil::removeAt( outPolygons, weakest );
        }
    }

    FractureLeafShapeManager::FractureLeafShapeManager( IPhysicsScene3D* pScene3D, IPhysicsScene2D* pScene2D, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink,
                                                        const hashed_string& material )
        : _pScene3D{ pScene3D }
        , _pScene2D{ pScene2D }
        , _asset{ std::move( asset ) }
        , _shapeList{}
        , _material{ material }
        , _scale{ scale }
        , _shrink{ shrink }
        , _pendingCount{ _asset->getPieceCount() }
        , _nextWarmLeaf{ 0 }
    {
        _shapeList.assign( _pendingCount, PhysicsShapeHandle{} );
    }

    FractureLeafShapeManager::FractureLeafShapeManager( IPhysicsScene3D& scene, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material )
        : FractureLeafShapeManager( &scene, nullptr, std::move( asset ), scale, shrink, material )
    {
    }

    FractureLeafShapeManager::FractureLeafShapeManager( IPhysicsScene2D& scene, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material )
        : FractureLeafShapeManager( nullptr, &scene, std::move( asset ), scale, shrink, material )
    {
    }

    FractureLeafShapeManager::~FractureLeafShapeManager()
    {
        for ( const PhysicsShapeHandle& shape : _shapeList )
        {
            if ( shape.isValid() == false )
                continue;
            if ( _pScene3D != nullptr )
                _pScene3D->destroyShape( shape );
            else
                _pScene2D->destroyShape( shape );
        }
    }

    PhysicsShapeHandle FractureLeafShapeManager::getOrCreateShape( uint32 leaf )
    {
        PhysicsShapeHandle& slot = _shapeList[leaf];
        if ( slot.isValid() )
            return slot;
        vector<float3> points;
        FractureLeafShapeManager::makeLeafHull( *_asset, leaf, _scale, _shrink, points );
        if ( _pScene3D != nullptr )
        {
            PhysicsShapeDesc3D shape;
            shape._type      = PhysicsShapeType3D::ConvexHull;
            shape._pointList = std::move( points );
            slot             = _pScene3D->createShape( vector_reference<const PhysicsShapeDesc3D>{ &shape, 1 }, _material );
        }
        else
        {
            PhysicsShapeDesc2D shape;
            shape._type = PhysicsShapeType2D::Polygon;
            FractureLeafShapeManager::makeConvexPolygon( points, PhysicsShapeDesc2D::kMaxPolygonPointCount, shape._pointList );
            slot = _pScene2D->createShape( vector_reference<const PhysicsShapeDesc2D>{ &shape, 1 }, _material );
        }
        if ( slot.isValid() )
            --_pendingCount;
        return slot;
    }

    uint32 FractureLeafShapeManager::warm( const FrameTimeBudget& budget )
    {
        const uint32 pendingBefore = _pendingCount;
        const uint32 leafCount     = static_cast<uint32>( _shapeList.size() );
        while ( _pendingCount > 0 && _nextWarmLeaf < leafCount )
        {
            const uint32 leaf = _nextWarmLeaf++;
            if ( _shapeList[leaf].isValid() )
                continue;
            (void)getOrCreateShape( leaf ); // 모양을 있게만 한다 — 쓰는 쪽이 다시 찾는다
            if ( budget.isExhausted() )
                break;
        }
        return pendingBefore - _pendingCount;
    }

    SW_SCENE_SUBSYSTEM( FractureLeafShapeCacheSubsystem, FlushEnd, SceneFrameAccess{} )

    FractureLeafShapeCacheSubsystem::FractureLeafShapeCacheSubsystem( [[maybe_unused]] GameObjectManager& manager )
        : _table{ kSubsystemMemoryTag }
    {
    }

    size_t FractureLeafShapeCacheSubsystem::Key::computeHash() const
    {
        // 실수는 값으로 넘긴다 — `==` 가 같다고 보는 -0.0 과 0.0 은 해시도 같아야 해 비트를 섞지 않는다.
        return static_cast<size_t>( Hash::compute<HashAlgorithm::Local>( _pScene, _pAsset, _material, _scale, _shrink ) );
    }
} // namespace sw
