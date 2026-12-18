#include "pch.h"

#include "Engine/Visual/2D/SpriteInstanceBatch.h"

#include "Core/Math/Color.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/AssetManager.h"
#include "Engine/Graphics/Material/Material.h"
#include "Engine/Graphics/Material/MaterialCache.h"
#include "Engine/Graphics/Material/MaterialInstance.h"
#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/PrimitiveMeshBuilder.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/Visual/2D/SpriteRenderUtil.h"
#include "Engine/Visual/MeshInstanceBatch.h"

namespace sw
{
    SpriteInstanceBatch::SpriteInstanceBatch()
        : _batch{}
        , _pOwnerComponent{ nullptr }
        , _renderFlags{}
        , _pAssetManager{ nullptr }
        , _acquiredMaterialPath{}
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

        // 머티리얼을 놓을 때(`shutdown`)도 잡은 매니저에 돌려준다 — 매니저의 에셋 매니저를 여기서 한 번 든다.
        _pAssetManager      = manager.getSceneEngineSubsystems()._pAssetManager;
        Material* pMaterial = nullptr;
        if ( _pAssetManager != nullptr )
        {
            const hashed_string resolvedPath( materialPath );
            MaterialCache&      cache = _pAssetManager->getAssetCache<MaterialCache>();
            pMaterial                 = cache.acquire( resolvedPath.view() );
            if ( pMaterial != nullptr )
            {
                cache.requestInitialize( resolvedPath.view() );
                _acquiredMaterialPath = resolvedPath;
            }
            else
            {
                SW_LOG_WARNING_ID( "SpriteInstanceBatch.SpriteMaterialCouldNot", "Sprite material '%#' could not be acquired - the sprites use the scene default material", resolvedPath.c_str() );
            }
        }

        shared_ptr<MaterialInstance> instance;
        if ( pMaterial != nullptr && texturePath.empty() == false )
        {
            instance = SpriteRenderUtil::acquireTextureInstance( pMaterial, hashed_string( string{ texturePath }.c_str() ),
                                                                 normalMapPath.empty() ? hashed_string{} : hashed_string( normalMapPath ) );
        }

        // 스프라이트 사각형은 공유 프리미티브다 — 같은 메시라야 스프라이트 컴포넌트와 한 배치로 묶인다.
        _batch = sw::make_unique<MeshInstanceBatch>( PrimitiveMeshBuilder::acquirePrimitive( "Sprite" ), pMaterial, std::move( instance ), count, ProcessorKind::CPU );
        for ( uint32 index = 0; index < count; ++index )
        {
            _batch->setBoundsRadius( index, MathUtil::kInvSqrt2 );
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
        if ( _acquiredMaterialPath.empty() )
            return;
        // 경로가 있으면 `initialize` 가 이 에셋 매니저로 잡은 것이다.
        if ( _pAssetManager != nullptr )
            _pAssetManager->getAssetCache<MaterialCache>().release( _acquiredMaterialPath.view() );
        _acquiredMaterialPath = hashed_string{};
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
