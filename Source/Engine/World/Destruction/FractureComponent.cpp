#include "pch.h"

#include "Engine/World/Destruction/FractureComponent.h"

#include "Core/Base/Macros.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Asset/Cache/SharedAssetCacheSubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Destruction/FractureAsset.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Foundation/Reflection/HasStaticType.h"

namespace sw
{
    /** 쪼갠 조각의 바디와 렌더링이 이전 형상을 가리킨 채 내용만 바뀌면 안 되므로 제자리로 바꾸지 않고 떼어 낸다. */
    SW_SHARED_ASSET_CACHE( FractureAsset, FractureAsset, FractureAsset::kAssetType.withLoader( AssetTypeLoader::of<FractureAsset>( MemoryTag::Physics ) ) );

    FractureComponent::FractureComponent( GameObject& owner )
        : FractureBaseComponent( owner )
        , _pSceneNavigation{ nullptr }
        , _fractureReload{}
    {
    }

    void FractureComponent::onRegister( GameObjectManager& manager )
    {
        FractureBaseComponent::onRegister( manager );
        _pSceneNavigation = &manager.getSubsystem<SceneNavigationSubsystem>();
    }

    void FractureComponent::onUnregister( GameObjectManager& manager )
    {
        _pSceneNavigation = nullptr;
        FractureBaseComponent::onUnregister( manager );
    }

    void FractureComponent::onAnchoredShapeChanged()
    {
        const FractureAsset* pAsset = findAsset();
        if ( _pSceneNavigation == nullptr || pAsset == nullptr )
            return;
        const AABB meshBounds{ pAsset->_boundsMin, pAsset->_boundsMax };
        _pSceneNavigation->invalidateArea( meshBounds.transformedBy( makeFracturedObjectMatrix() ), true );
    }

    string FractureComponent::resolveFracturePath() const
    {
        if ( _fracturePath.empty() == false )
            return _fracturePath.path();
        const GameObject& owner = getOwner();
        for ( Component* pComp : owner.getComponents() )
        {
            const MeshComponent* pMesh = pComp != nullptr ? TypeCastUtil::castTo<MeshComponent>( pComp ) : nullptr;
            if ( pMesh != nullptr && pMesh->getMeshID().empty() == false )
                return FractureAsset::makePathForMesh( pMesh->getMeshID() );
        }
        return {};
    }

    shared_ptr<const FractureAsset> FractureComponent::loadFracture()
    {
        const string path = resolveFracturePath();
        if ( path.empty() )
            return nullptr;
        _fractureReload.markSeen();
        shared_ptr<const FractureAsset> asset = SharedAssetCache<FractureAsset>::load( path ).snapshot();
        if ( asset == nullptr )
            SW_LOG_ERROR_ID( "FractureComponent.FractureAssetCouldNot", "'%#': fracture asset '%#' could not be read - the object stays intact", getOwnerName().c_str(), path.c_str() );
        return asset;
    }

    void FractureComponent::requestFracture( AssetReadySet& inoutLoads ) const
    {
        const string path = resolveFracturePath();
        if ( path.empty() == false )
            inoutLoads.add( SharedAssetCache<FractureAsset>::request( path ) );
    }

    bool FractureComponent::isFractureStale() const
    {
        return _fractureReload.isStale();
    }

    void FractureComponent::collectNavGeometry( NavMeshGeometry& outGeometry, uint8 area ) const
    {
        /** @brief 붙어 있는 조각의 번호와 바뀌지 않는 파쇄 에셋입니다. */
        struct PieceInput final : NavGeometryInput
        {
            shared_ptr<const FractureAsset> _asset;
            vector<uint32>                  _listLeaf;
            hashed_string                   _ownerName;
            float4x4                        _world;
            uint8                           _area{ 0 };

            void addTo( NavMeshGeometry& inoutGeometry ) const override
            {
                for ( const uint32 leaf : _listLeaf )
                {
                    const vector_reference<const MeshVertex> listVertex = _asset->getPieceVertices( leaf );
                    if ( listVertex.size() < 3 )
                        continue;
                    if ( inoutGeometry.addTriangleList( listVertex, _world, _area ) == false )
                        NavMeshGeometry::reportLeftOut( _ownerName.view(), "fracture piece" );
                }
            }
        };
        const shared_ptr<PieceInput> input = make_shared<PieceInput>();
        input->_asset                      = shareAsset();
        if ( input->_asset == nullptr || isFractured() == false )
            return;
        for ( uint32 leaf = 0; leaf < input->_asset->getPieceCount(); ++leaf )
        {
            if ( isLeafInAnchoredGroup( leaf ) )
                input->_listLeaf.push_back( leaf );
        }
        input->_ownerName = getOwnerName();
        input->_world     = makeFracturedObjectMatrix(); // 붙어 있는 조각은 쪼갤 때의 오브젝트 자세에 정적 바디로 서 있다. 그 자세로 조각 삼각형(메시 공간)을 옮긴다
        input->_area      = area;
        outGeometry.queueInput( input );
    }
} // namespace sw
