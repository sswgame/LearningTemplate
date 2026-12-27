#include "pch.h"

#include "Engine/World/Destruction/Fracture/FractureRenderUnits.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Animation/Skeletal/Pose.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Destruction/Fracture/FractureAsset.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

namespace sw
{
    FractureRenderUnits::FractureRenderUnits()
        : _skinnedMeshes{}
        , _skinnedUnits{}
        , _bakedUnits{}
        , _bBaked{ SW_FALSE }
    {
    }

    template <typename T>
    T* FractureRenderUnits::findOwnedComponent( const GameObject& owner, TComponentHandle<T> handle )
    {
        GameObjectManager* pManager = owner.getMutableManager();
        return ( pManager != nullptr && handle.isValid() ) ? pManager->resolveComponent( handle ) : nullptr;
    }

    void FractureRenderUnits::create( GameObject& owner, const FractureAsset& asset, const MeshComponent* pIntact, const hashed_string& interiorMaterialPath )
    {
        shared_ptr<const Skeleton> skeleton = FractureRenderUnits::createPieceSkeleton( asset );
        const FractureSurfaceSlot  slots[2] = { FractureSurfaceSlot::Outer, FractureSurfaceSlot::Interior };
        for ( uint32 slot = 0; slot < 2; ++slot )
        {
            _skinnedMeshes[slot] = FractureRenderUnits::createSkinnedMesh( asset, slots[slot] );
            if ( _skinnedMeshes[slot] == nullptr )
                continue;
            SkeletalMeshComponent* pUnit = owner.addComponent<SkeletalMeshComponent>();
            if ( pUnit == nullptr )
                continue;
            pUnit->setTransient( true ); // 부서진 상태에서 다시 세우는 파생 — 저장 · 상태 해시에 넣지 않는다(그 메시는 파일이 아니라 실을 수도 없다)
            pUnit->setSkeleton( skeleton );
            pUnit->setMesh( _skinnedMeshes[slot] );
            pUnit->setVisibilityBasedTickOption( VisibilityBasedAnimationTickOption::AlwaysTickPoseAndRefreshBones );
            const bool bInterior = slot == 1 && interiorMaterialPath.empty() == false;
            if ( bInterior )
                pUnit->setMaterialPath( interiorMaterialPath.view() );
            else if ( pIntact != nullptr && pIntact->getMaterialPath().empty() == false )
                pUnit->setMaterialPath( pIntact->getMaterialPath().view() );
            else if ( pIntact != nullptr )
                pUnit->setMaterial( pIntact->getMaterial() );
            _skinnedUnits[slot] = TComponentHandle<SkeletalMeshComponent>{ pUnit };
        }
    }

    void FractureRenderUnits::writePoses( const GameObject& owner, const FractureAsset& asset, const vector<BoneTransform>& piecePoses, float32 maxOffset )
    {
        const float32 assetRadius = MathUtil::max( asset._boundsMax.getLength(), asset._boundsMin.getLength() );
        for ( const TComponentHandle<SkeletalMeshComponent>& handle : _skinnedUnits )
        {
            SkeletalMeshComponent* pUnit = findOwnedComponent( owner, handle );
            if ( pUnit == nullptr )
                continue;
            Pose& pose = pUnit->getLocalPose();
            if ( pose.getBoneCount() != piecePoses.size() )
                continue;
            for ( uint32 leaf = 0; leaf < static_cast<uint32>( piecePoses.size() ); ++leaf )
            {
                pose.setBoneTransform( leaf, piecePoses[leaf] );
            }
            pUnit->applyExternalPose();
            pUnit->setBoundsRadius( assetRadius + maxOffset );
            pUnit->markRenderStateDirty();
        }
    }

    void FractureRenderUnits::setBaked( GameObject& owner, const FractureAsset& asset, const vector<BoneTransform>& piecePoses, bool bBaked )
    {
        const FractureSurfaceSlot slots[2] = { FractureSurfaceSlot::Outer, FractureSurfaceSlot::Interior };
        for ( uint32 slot = 0; slot < 2; ++slot )
        {
            SkeletalMeshComponent* pSkinned = findOwnedComponent( owner, _skinnedUnits[slot] );
            if ( pSkinned == nullptr )
                continue;
            MeshComponent* pBaked = findOwnedComponent( owner, _bakedUnits[slot] );
            if ( bBaked && pBaked == nullptr )
            {
                pBaked = owner.addComponent<MeshComponent>();
                if ( pBaked == nullptr )
                    continue;
                pBaked->setTransient( true );
                if ( pSkinned->getMaterialPath().empty() == false )
                    pBaked->setMaterialPath( pSkinned->getMaterialPath().view() );
                else
                    pBaked->setMaterial( pSkinned->getMaterial() );
                _bakedUnits[slot] = TComponentHandle<MeshComponent>{ pBaked };
            }
            if ( bBaked )
            {
                shared_ptr<Mesh> baked = FractureRenderUnits::createBakedMesh( asset, slots[slot], piecePoses );
                pBaked->setVisible( baked != nullptr );
                if ( baked != nullptr )
                    pBaked->setMesh( std::move( baked ) );
                pSkinned->setVisible( false );
            }
            else
            {
                if ( pBaked != nullptr )
                    pBaked->setVisible( false );
                pSkinned->setVisible( true );
            }
        }
        _bBaked = bBaked ? SW_TRUE : SW_FALSE;
    }

    namespace
    {
        struct FractureRenderUnitsInternal
        {
            static constexpr int32 kNoParent = -1; ///< 조각 본은 모두 루트다

            /** @brief 조각 @p piece 의 삼각형 중 표면 슬롯이 @p slot 인 것마다 @p visit( 첫 정점 번호 ) 를 부릅니다. */
            template <typename TVisit>
            static void forEachSlotTriangle( const FractureAsset& asset, uint32 piece, FractureSurfaceSlot slot, TVisit&& visit )
            {
                const FracturePiece& range = asset._pieces[piece];
                for ( uint32 vertex = range._firstVertex; vertex < range._firstVertex + range._vertexCount; vertex += 3 )
                {
                    if ( asset._triangleSlots[vertex / 3] == static_cast<uint8>( slot ) )
                        visit( vertex );
                }
            }
        };
    } // namespace

    shared_ptr<Skeleton> FractureRenderUnits::createPieceSkeleton( const FractureAsset& asset )
    {
        shared_ptr<Skeleton> skeleton = make_shared<Skeleton>();
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            StringBuilder<constant::buffer::kMax32> name;
            name.appendFormat( "piece%#", piece );
            const float3& centroid = asset._graph._nodes[piece]._centroid;
            BoneTransform reference;
            reference._translation = centroid;
            (void)skeleton->addBone( hashed_string( name.c_str() ), FractureRenderUnitsInternal::kNoParent, reference );
        }
        return skeleton;
    }

    shared_ptr<Mesh> FractureRenderUnits::createSkinnedMesh( const FractureAsset& asset, FractureSurfaceSlot slot )
    {
        vector<MeshVertex>     vertices;
        vector<MeshSkinVertex> skins;
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            FractureRenderUnitsInternal::forEachSlotTriangle( asset, piece, slot, [&]( uint32 firstVertex )
            {
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    vertices.push_back( asset._vertexList[firstVertex + corner] );
                    MeshSkinVertex skin;
                    skin._jointArray[0] = static_cast<uint16>( piece );
                    skins.push_back( skin );
                }
            } );
        }
        if ( vertices.empty() )
            return nullptr;
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        mesh->setVertices( std::move( vertices ) );
        // 조각 뼈의 레퍼런스가 조각 중심이므로 역 바인드는 중심을 원점으로 옮긴다.
        MeshSkinBinding skinBinding{};
        skinBinding._inverseBinds.reserve( asset.getPieceCount() );
        for ( uint32 piece = 0; piece < asset.getPieceCount(); ++piece )
        {
            skinBinding._inverseBinds.push_back( float4x4::makeTranslation( -asset._graph._nodes[piece]._centroid ) );
        }
        return mesh->setSkin( std::move( skins ), std::move( skinBinding ) ) ? mesh : nullptr; // 지면 setSkin 이 까닭을 남겼다
    }

    shared_ptr<Mesh> FractureRenderUnits::createBakedMesh( const FractureAsset& asset, FractureSurfaceSlot slot, vector_reference<const BoneTransform> poses )
    {
        vector<MeshVertex> vertices;
        for ( uint32 piece = 0; piece < asset.getPieceCount() && piece < poses.size(); ++piece )
        {
            const BoneTransform& pose = poses[piece];
            if ( pose._scale._x <= 0.0f )
                continue;
            const float3& centroid = asset._graph._nodes[piece]._centroid;
            FractureRenderUnitsInternal::forEachSlotTriangle( asset, piece, slot, [&]( uint32 firstVertex )
            {
                for ( uint32 corner = 0; corner < 3; ++corner )
                {
                    MeshVertex   baked    = asset._vertexList[firstVertex + corner];
                    const float3 local    = baked.getPosition() - centroid;
                    const float3 position = float3::transform( float3::multiply( local, pose._scale ), pose._rotation ) +
                                            pose._translation;
                    const float3 normal   = float3::transform( baked.getNormal(), pose._rotation );
                    baked.setPosition( position );
                    baked.setNormal( normal );
                    vertices.push_back( baked );
                }
            } );
        }
        if ( vertices.empty() )
            return nullptr;
        shared_ptr<Mesh> mesh = Mesh::create( MeshCPUAccess::Keep );
        mesh->setVertices( std::move( vertices ) );
        return mesh;
    }

    BoneTransform FractureRenderUnits::makeBoneTransform( const float3& centroid, const quaternion& rotation, const float3& offset, float32 scale )
    {
        BoneTransform transform;
        transform._rotation    = rotation;
        transform._scale       = float3{ scale, scale, scale };
        transform._translation = float3::transform( centroid, rotation ) + offset;
        return transform;
    }
} // namespace sw
