#include "pch.h"

#include "Engine/World/Destruction/FractureLeafShapeCacheSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/Frame/FrameTimeBudget.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"
#include "Engine/World/Physics/Collision/MeshCollisionAsset.h"
#include "Engine/World/Physics/Collision/PhysicsShapeDesc3D.h"
#include "Engine/World/Physics/IPhysicsScene.h"

namespace sw
{
    namespace
    {
        /** @brief 점들의 XY 볼록 껍질(반시계, 모노톤 체인)을 만들고, 점이 많으면 넓이를 가장 적게 잃는 점부터 빼서 @p maxPoint 개로 줄입니다. */
        void makeConvexPolygon( const vector<float3>& listPoint, uint32 maxPoint, vector<float2>& outListPolygon )
        {
            vector<float2> listSorted;
            for ( const float3& point : listPoint )
            {
                listSorted.push_back( float2{ point._x, point._y } );
            }
            VectorUtil::sort( listSorted, []( const float2& lhs, const float2& rhs )
            { return lhs._x < rhs._x || ( lhs._x == rhs._x && lhs._y < rhs._y ); } );
            outListPolygon.clear();
            for ( const float2& point : listSorted )
            {
                while ( outListPolygon.size() >= 2 && MathUtil::computeOrientation2D( outListPolygon[outListPolygon.size() - 2], outListPolygon.back(), point ) <= 0.0f )
                {
                    outListPolygon.pop_back();
                }
                outListPolygon.push_back( point );
            }
            const size_t lowerCount = outListPolygon.size();
            for ( size_t index = listSorted.size(); index > 0; --index )
            {
                const float2& point = listSorted[index - 1];
                while ( outListPolygon.size() > lowerCount && MathUtil::computeOrientation2D( outListPolygon[outListPolygon.size() - 2], outListPolygon.back(), point ) <= 0.0f )
                {
                    outListPolygon.pop_back();
                }
                outListPolygon.push_back( point );
            }
            if ( outListPolygon.size() > 1 )
                outListPolygon.pop_back();
            while ( outListPolygon.size() > maxPoint )
            {
                size_t  weakest  = 0;
                float32 smallest = MathUtil::kMaxFloat;
                for ( size_t index = 0; index < outListPolygon.size(); ++index )
                {
                    const size_t  count = outListPolygon.size();
                    const float32 area  = MathUtil::abs( MathUtil::computeOrientation2D( outListPolygon[( index + count - 1 ) % count], outListPolygon[index], outListPolygon[( index + 1 ) % count] ) );
                    if ( area < smallest )
                    {
                        smallest = area;
                        weakest  = index;
                    }
                }
                VectorUtil::removeAt( outListPolygon, weakest );
            }
        }
    } // namespace

    /**
     * @struct FractureLeafShapeCacheSubsystem::Manager::HullJob
     * @brief 에셋 하나의 잎 껍질을 워커가 모두 굽습니다(`MeshCollisionAsset::makeConvexHull`). 물리 씬은 만지지 않습니다.
     */
    struct FractureLeafShapeCacheSubsystem::Manager::HullJob
    {
        struct Input
        {
            shared_ptr<const FractureAsset> _asset{};
            float32                         _scale{ 1.0f };
            float32                         _shrink{ 0.0f };
        };
        struct Output
        {
            vector<shared_ptr<const MeshCollisionAsset>> _listHull{}; ///< 잎마다 하나다
        };

        static void bake( const Input& input, Output& outHulls )
        {
            const ScopedMemoryTag memoryScope{ kSubsystemMemoryTag };
            const uint32          leafCount = input._asset->getPieceCount();
            outHulls._listHull.reserve( leafCount );
            for ( uint32 leaf = 0; leaf < leafCount; ++leaf )
            {
                vector<float3> listPoint;
                Manager::makeLeafHull( *input._asset, leaf, input._scale, input._shrink, listPoint );
                outHulls._listHull.push_back( sw::make_shared<MeshCollisionAsset>( MeshCollisionAsset::makeConvexHull( std::move( listPoint ) ) ) );
            }
        }

        SnapshotFrameJob<Input, Output> _job{ "FractureLeafHull", &HullJob::bake };
        Output                          _baked{}; ///< 거둔 결과다. 올린 잎의 칸은 비운다
    };

    void FractureLeafShapeCacheSubsystem::Manager::makeLeafHull( const FractureAsset& asset, uint32 leaf, float32 scale, float32 shrink, vector<float3>& outListPoint )
    {
        outListPoint.clear();
        const float3& centroid = asset._graph._listNode[leaf]._centroid;
        for ( const float3& offset : asset.getPieceHull( leaf ) )
        {
            const float32 length = offset.getLength();
            const float32 keep   = length > 0.0f ? MathUtil::max( 0.0f, 1.0f - shrink / ( length * scale ) ) : 0.0f;
            outListPoint.push_back( ( centroid + offset * keep ) * scale );
        }
    }

    PhysicsShapeDesc2D FractureLeafShapeCacheSubsystem::Manager::makeLeafPolygon( const FractureAsset& asset, uint32 leaf, float32 scale, float32 shrink )
    {
        vector<float3> listPoint;
        makeLeafHull( asset, leaf, scale, shrink, listPoint );
        PhysicsShapeDesc2D shape;
        shape._type = PhysicsShapeType2D::Polygon;
        makeConvexPolygon( listPoint, PhysicsShapeDesc2D::kMaxPolygonPointCount, shape._listPoint );
        return shape;
    }

    FractureLeafShapeCacheSubsystem::Manager::Manager( IPhysicsScene3D* pScene3D, IPhysicsScene2D* pScene2D, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink,
                                                       const hashed_string& material )
        : _pScene3D{ pScene3D }
        , _pScene2D{ pScene2D }
        , _asset{ std::move( asset ) }
        , _hullJob{}
        , _listShape{}
        , _material{ material }
        , _scale{ scale }
        , _shrink{ shrink }
        , _pendingCount{ _asset->getPieceCount() }
        , _nextWarmLeaf{ 0 }
    {
        _listShape.assign( _pendingCount, PhysicsShapeHandle{} );
    }

    FractureLeafShapeCacheSubsystem::Manager::Manager( IPhysicsScene3D& scene, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material )
        : Manager( &scene, nullptr, std::move( asset ), scale, shrink, material )
    {
    }

    FractureLeafShapeCacheSubsystem::Manager::Manager( IPhysicsScene2D& scene, shared_ptr<const FractureAsset> asset, float32 scale, float32 shrink, const hashed_string& material )
        : Manager( nullptr, &scene, std::move( asset ), scale, shrink, material )
    {
    }

    FractureLeafShapeCacheSubsystem::Manager::~Manager()
    {
        for ( const PhysicsShapeHandle& shape : _listShape )
        {
            if ( shape.isValid() == false )
                continue;
            if ( _pScene3D != nullptr )
                _pScene3D->destroyShape( shape );
            else
                _pScene2D->destroyShape( shape );
        }
    }

    PhysicsShapeHandle FractureLeafShapeCacheSubsystem::Manager::getOrCreateShape( uint32 leaf )
    {
        PhysicsShapeHandle& slot = _listShape[leaf];
        if ( slot.isValid() )
            return slot;
        if ( _pScene3D != nullptr )
        {
            PhysicsShapeDesc3D shape;
            shape._type = PhysicsShapeType3D::ConvexHull;
            if ( _hullJob != nullptr && leaf < _hullJob->_baked._listHull.size() )
                shape._pBuiltMesh = std::move( _hullJob->_baked._listHull[leaf] );
            // 아직 굽지 않았거나 굽지 못한 잎은 여기서 짓는다(못 짓는 껍질이면 물리가 까닭을 남긴다).
            const bool bBaked = shape._pBuiltMesh != nullptr && shape._pBuiltMesh->_cookedHull.empty() == false;
            if ( bBaked == false )
            {
                shape._pBuiltMesh = nullptr;
                Manager::makeLeafHull( *_asset, leaf, _scale, _shrink, shape._listPoint );
            }
            slot = _pScene3D->createShape( vector_reference<const PhysicsShapeDesc3D>{ &shape, 1 }, _material );
        }
        else
        {
            const PhysicsShapeDesc2D shape = makeLeafPolygon( *_asset, leaf, _scale, _shrink );
            slot                           = _pScene2D->createShape( vector_reference<const PhysicsShapeDesc2D>{ &shape, 1 }, _material );
        }
        if ( slot.isValid() )
            --_pendingCount;
        return slot;
    }

    uint32 FractureLeafShapeCacheSubsystem::Manager::warm( const FrameTimeBudget& budget )
    {
        // 2D 셰이프는 서술만 담아 싸므로 바로 만든다. 무제한이면 이 자리에서 끝내야 해 새로 넘기지 않고, 앞서 넘긴 것만 기다려 쓴다.
        const bool bOnWorker = _pScene3D != nullptr && budget.isUnlimited() == false && FrameJob::isBackgroundAvailable();
        if ( bOnWorker && _hullJob == nullptr )
        {
            _hullJob = make_unique<HullJob>();
            _hullJob->_job.launchBackground( [this]( HullJob::Input& outInput, HullJob::Output& )
            {
                outInput = HullJob::Input{ _asset, _scale, _shrink };
                return true;
            } );
        }
        if ( bOnWorker && _hullJob->_job.isDone() == false )
            return 0;
        if ( _hullJob != nullptr )
            (void)_hullJob->_job.tryTake( _hullJob->_baked ); // 이미 거뒀으면 그대로다

        const uint32 pendingBefore = _pendingCount;
        const uint32 leafCount     = static_cast<uint32>( _listShape.size() );
        while ( _pendingCount > 0 && _nextWarmLeaf < leafCount )
        {
            const uint32 leaf = _nextWarmLeaf++;
            if ( _listShape[leaf].isValid() )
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
