#include "pch.h"

#include "Engine/Rendering/Visual/2D/SpriteInstanceBatch.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"
#include "Engine/Rendering/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Rendering/Visual/2D/SpriteRenderUtil.h"
#include "Engine/Rendering/Visual/MeshInstanceBatch.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"

namespace sw
{
    SpriteInstanceBatch::SpriteInstanceBatch()
        : _materialHandle{}
        , _batch{}
        , _pOwnerComponent{ nullptr }
        , _renderFlags{}
        , _sortKey{ 0 }
    {
    }

    SpriteInstanceBatch::~SpriteInstanceBatch()
    {
        shutdown();
    }

    bool SpriteInstanceBatch::initialize( GameObjectManager& manager, string_view texturePath, uint32 count, string_view materialPath,
                                          string_view normalMapPath )
    {
        shutdown();
        if ( count == 0 )
            return false;
        if ( materialPath.empty() )
        {
            SW_LOG_ERROR_ID( "SpriteInstanceBatch.MaterialEmpty", "Sprite instance batch has no material - the caller names it (sprites have no default material)" );
            return false;
        }

        // 빌린 값이 그 캐시에 반납하므로 씬의 에셋 매니저에서 빌린다.
        AssetManager* const pAssetManager = manager.getSceneEngineSubsystems()._pAssetManager;
        if ( pAssetManager != nullptr )
            _materialHandle = pAssetManager->getAssetCache<MaterialCache>().acquireForDraw( materialPath );
        Material* const pMaterial = _materialHandle.get();

        shared_ptr<MaterialInstance> instance;
        if ( pMaterial != nullptr && texturePath.empty() == false )
        {
            instance = SpriteRenderUtil::getOrCreateTextureInstance( pMaterial, hashed_string( texturePath ),
                                                                     normalMapPath.empty() ? hashed_string{} : hashed_string( normalMapPath ) );
        }

        // 스프라이트 사각형은 공유 프리미티브다 — 같은 메시라야 스프라이트 컴포넌트와 한 배치로 묶인다.
        _batch = sw::make_unique<MeshInstanceBatch>( PrimitiveMeshBuilder::getOrCreatePrimitive( MeshAssetFormat::kBuiltinSprite ), pMaterial, std::move( instance ), count, ProcessorType::CPU );
        for ( uint32 index = 0; index < count; ++index )
        {
            _batch->setLocalBoundsRadius( index, MathUtil::kInvSqrt2 );
            _batch->setEntryVisible( index, false );
        }
        _batch->setSortKey( _sortKey );
        _batch->setOwnerComponent( _pOwnerComponent, _renderFlags );
        manager.getPrimitiveRegistry().addInstanceBatch( _batch.get() );
        return true;
    }

    void SpriteInstanceBatch::setSorting( const hashed_string& layerName, int32 orderInLayer )
    {
        _sortKey = SpriteRenderUtil::resolveSortKey( layerName, orderInLayer, "SpriteInstanceBatch" );
        if ( _batch != nullptr )
            _batch->setSortKey( _sortKey );
    }

    void SpriteInstanceBatch::shutdownAll( GameObjectManager& manager, vector<unique_ptr<SpriteInstanceBatch>>& listBatch )
    {
        vector<PrimitiveBatch*> listPrimitive;
        listPrimitive.reserve( listBatch.size() );
        for ( const unique_ptr<SpriteInstanceBatch>& pBatch : listBatch )
        {
            if ( pBatch != nullptr && pBatch->_batch != nullptr )
                listPrimitive.push_back( pBatch->_batch.get() );
        }
        manager.getPrimitiveRegistry().removeInstanceBatches( vector_reference<PrimitiveBatch* const>( listPrimitive.data(), listPrimitive.size() ) );
        for ( const unique_ptr<SpriteInstanceBatch>& pBatch : listBatch )
        {
            if ( pBatch != nullptr )
                pBatch->shutdown(); // 이미 빠진 배치의 소멸자는 레지스트리를 건드리지 않는다
        }
    }

    void SpriteInstanceBatch::shutdown()
    {
        // 배치의 소멸자가 레지스트리에서 뺀다. 머티리얼은 배치가 놓인 뒤에 놓는다 — 놓는 순간 캐시가 지울 수 있다.
        _batch.reset();
        _materialHandle.reset();
    }

    uint32 SpriteInstanceBatch::getCount() const
    {
        return ( _batch != nullptr ) ? _batch->getCount() : 0u;
    }

    void SpriteInstanceBatch::setEntry( uint32 index, const float4x4& world, const float4& uvRect, const float4& tint )
    {
        if ( _batch == nullptr || index >= _batch->getCount() )
            return;
        // 그대로인 자리는 더티로 찍지 않는다 — 서 있는 캐릭터의 HP 바가 프레임마다 다시 모이지 않게(행렬은 비트로 비교한다).
        if ( Memory::compare( &_batch->getEntry( index )._world, &world, sizeof( world ) ) != 0 )
            _batch->setWorld( index, world );
        _batch->setSprite( index, InstanceSpriteFrame{ uvRect, Color::decodeSRGB( tint ) } ); // 적은 sRGB 틴트를 인스턴스 색(선형)으로
        _batch->setEntryVisible( index, true );
    }

    void SpriteInstanceBatch::setEntryVisible( uint32 index, bool bVisible )
    {
        if ( _batch != nullptr )
            _batch->setEntryVisible( index, bVisible );
    }

    bool SpriteInstanceBatch::isEntryVisible( uint32 index ) const
    {
        return _batch != nullptr && _batch->isEntryVisible( index );
    }

    void SpriteInstanceBatch::setVisible( bool bVisible )
    {
        if ( _batch != nullptr )
            _batch->setVisible( bVisible );
    }

    void SpriteInstanceBatch::setOwnerComponent( const Component* pOwnerComponent, const PrimitiveRenderFlags& renderFlags )
    {
        _pOwnerComponent = pOwnerComponent;
        _renderFlags     = renderFlags;
        if ( _batch != nullptr )
            _batch->setOwnerComponent( pOwnerComponent, renderFlags );
    }

    void SpriteInstanceBatch::markAllEntriesDirty()
    {
        if ( _batch != nullptr )
            _batch->markAllEntriesDirty();
    }

    float4x4 SpriteInstanceBatch::makeQuadWorld( const float3& center, float32 width, float32 height )
    {
        return float4x4::makeScale( width, height, 1.0f ) * float4x4::makeTranslation( center );
    }
} // namespace sw
