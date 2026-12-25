#include "pch.h"

#include "Dev/Engine/World/Environment/Terrain/TerrainHeightLayerStack.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/World/Environment/Terrain/HeightfieldAsset.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    namespace
    {
        struct TerrainHeightLayerStackInternal
        {
            /** @brief 덮개 형식 표지(`TerrainHeightOverlay::getKind`)입니다. 주소만 쓴다. */
            static constexpr uint8 kKind = 0;
        };
    } // namespace

    void TerrainHeightLayer::applyTo( vector<float32>& inoutListHeight, uint32 resolution, const TerrainSampleRect& rect ) const
    {
        const size_t sampleCount = static_cast<size_t>( resolution ) * resolution;
        const bool   bSizesMatch = inoutListHeight.size() == sampleCount && _listHeight.size() == sampleCount && _listWeight.size() == sampleCount;
        const bool   bEmptyRect  = _rect.isEmpty() || rect.isEmpty();
        if ( bSizesMatch == false || bEmptyRect )
            return;
        const uint32 minX = MathUtil::max( rect._minX, _rect._minX );
        const uint32 maxX = MathUtil::min( MathUtil::min( rect._maxX, _rect._maxX ), resolution - 1 );
        const uint32 minZ = MathUtil::max( rect._minZ, _rect._minZ );
        const uint32 maxZ = MathUtil::min( MathUtil::min( rect._maxZ, _rect._maxZ ), resolution - 1 );
        for ( uint32 sampleZ = minZ; sampleZ <= maxZ && minX <= maxX; ++sampleZ )
        {
            for ( uint32 sampleX = minX; sampleX <= maxX; ++sampleX )
            {
                const size_t  index  = static_cast<size_t>( sampleZ ) * resolution + sampleX;
                const float32 weight = _listWeight[index];
                float32&      height = inoutListHeight[index];
                height               = _blend == TerrainHeightBlend::Replace ? MathUtil::lerp( height, _listHeight[index], weight ) : height + _listHeight[index] * weight;
            }
        }
    }

    TerrainHeightLayerStack::TerrainHeightLayerStack()
        : TerrainHeightOverlay{ &TerrainHeightLayerStackInternal::kKind }
        , _listLayer{}
        , _listComposedHeight{}
    {
    }

    const vector<float32>& TerrainHeightLayerStack::compose( const vector<float32>& listBase, uint32 resolution, const TerrainSampleRect& rect )
    {
        _listComposedHeight = listBase;
        for ( const TerrainHeightLayer& layer : _listLayer )
        {
            layer.applyTo( _listComposedHeight, resolution, rect );
        }
        return _listComposedHeight;
    }

    TerrainHeightLayerStack* TerrainHeightLayerStack::findMutable( const TerrainComponent& terrain )
    {
        TerrainHeightOverlay* const pOverlay = terrain.findHeightOverlay();
        if ( pOverlay == nullptr || pOverlay->getKind() != &TerrainHeightLayerStackInternal::kKind )
            return nullptr;
        return static_cast<TerrainHeightLayerStack*>( pOverlay );
    }

    const TerrainHeightLayerStack* TerrainHeightLayerStack::find( const TerrainComponent& terrain )
    {
        return findMutable( terrain );
    }

    bool TerrainHeightLayerStack::setLayer( TerrainComponent& terrain, TerrainHeightLayer layer )
    {
        const TerrainHeightfield& heightfield = terrain.getHeightfield();
        const uint32              resolution  = heightfield.getResolution();
        const size_t              sampleCount = static_cast<size_t>( resolution ) * resolution;
        const bool                bRectFits   = layer._rect.isEmpty() || ( layer._rect._maxX < resolution && layer._rect._maxZ < resolution );
        const bool                bFits       = heightfield.isValid() && layer._pSource != nullptr && layer._listHeight.size() == sampleCount && layer._listWeight.size() == sampleCount && bRectFits;
        if ( bFits == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.HeightLayerDoesNotFit", "Terrain '%#': a height layer needs a loaded terrain, a source and %# heights and weights", terrain.getHeightfieldPath().c_str(),
                             static_cast<uint32>( sampleCount ) );
            return false;
        }
        TerrainHeightLayerStack* pStack = findMutable( terrain );
        if ( pStack == nullptr )
        {
            unique_ptr<TerrainHeightLayerStack> stack = make_unique<TerrainHeightLayerStack>();
            pStack                                    = stack.get();
            terrain.setHeightOverlay( std::move( stack ) ); // 첫 레이어다. 지형이 지금 높이장을 원본 사본으로 둔다
        }
        TerrainSampleRect dirty    = layer._rect;
        bool              bSwapped = false;
        for ( TerrainHeightLayer& existing : pStack->_listLayer )
        {
            if ( existing._pSource != layer._pSource )
                continue;
            if ( existing._rect.isEmpty() == false )
            {
                dirty.include( existing._rect._minX, existing._rect._minZ );
                dirty.include( existing._rect._maxX, existing._rect._maxZ );
            }
            existing = std::move( layer );
            bSwapped = true;
            break;
        }
        if ( bSwapped == false )
            pStack->_listLayer.push_back( std::move( layer ) );
        std::stable_sort( pStack->_listLayer.begin(), pStack->_listLayer.end(), []( const TerrainHeightLayer& lhs, const TerrainHeightLayer& rhs )
        { return lhs._order < rhs._order; } );
        return dirty.isEmpty() || terrain.composeHeights( dirty );
    }

    bool TerrainHeightLayerStack::removeLayer( TerrainComponent& terrain, const void* pSource )
    {
        TerrainHeightLayerStack* const pStack = findMutable( terrain );
        if ( pStack == nullptr )
            return false;
        vector<TerrainHeightLayer>& listLayer = pStack->_listLayer;
        for ( size_t index = 0; index < listLayer.size(); ++index )
        {
            if ( listLayer[index]._pSource != pSource )
                continue;
            const TerrainSampleRect dirty = listLayer[index]._rect;
            VectorUtil::removeAt( listLayer, static_cast<size_t>( index ) );
            if ( dirty.isEmpty() == false )
                (void)terrain.composeHeights( dirty ); // 범위는 레이어를 넣을 때 맞췄다. 높이장이 없으면 고칠 것이 없다
            if ( listLayer.empty() )
                terrain.setHeightOverlay( nullptr ); // 이제 높이장이 곧 원본이다. 이 스택은 여기서 사라진다
            return true;
        }
        return false;
    }

    uint32 TerrainHeightLayerStack::removeLayerExcept( const GameObjectManager& manager, const void* pSource, const TerrainComponent* pKeep )
    {
        uint32 removedCount = 0;
        for ( TerrainComponent* pTerrain : manager.getComponentRegistry().getAll<TerrainComponent>() )
        {
            const bool bOtherLiveTerrain = pTerrain != pKeep && pTerrain->isPendingDestroy() == false;
            if ( bOtherLiveTerrain && removeLayer( *pTerrain, pSource ) )
                ++removedCount;
        }
        return removedCount;
    }

    void TerrainHeightLayerStack::makeBaseHeightfieldAsset( const TerrainComponent& terrain, HeightfieldAsset& outData )
    {
        terrain.getHeightfield().makeHeightfieldAsset( terrain.getBaseHeights(), terrain.getHeightMin(), terrain.getHeightMax(), outData );
    }
} // namespace sw
