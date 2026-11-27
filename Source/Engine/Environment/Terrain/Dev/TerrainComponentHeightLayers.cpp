/**
 * @file TerrainComponentHeightLayers.cpp
 * @brief `TerrainComponent` 의 비파괴 높이 레이어 스택(넣기 · 빼기 · 합치기)과 원본 높이 저장(에디터)입니다. 레이어를 내는 쪽이 개발 전용(길 미리보기)이라 `Dev/` 에 두고 배포 구성은 짓지 않는다.
 * @details 런타임은 합치기를 `SW_DEV_ONLY_FUNCTION` 으로 한 곳(`TerrainComponent::applyHeightLayers`)에서만 부른다. 배포 지형에는 레이어가 없어 원본이 곧 그려진 높이다.
 *          배포에서 이 함수들을 부르는 코드는 링크되지 않는다(정의가 없다) — 레이어를 넣는 런타임 길이 생기지 않게 형식으로 막는 자리다.
 */
#include "pch.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Environment/Terrain/TerrainComponent.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"

namespace sw
{
    void TerrainHeightLayer::applyTo( vector<float32>& inoutListHeight, uint32 resolution, const TerrainSampleRect& rect ) const
    {
        const size_t sampleCount = static_cast<size_t>( resolution ) * resolution;
        if ( inoutListHeight.size() != sampleCount || _listHeight.size() != sampleCount || _listWeight.size() != sampleCount || _rect.isEmpty() || rect.isEmpty() )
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

    const vector<float32>& TerrainComponent::composeHeights( const vector<float32>& listBase, const TerrainSampleRect& rect )
    {
        _listComposedHeight = listBase;
        for ( const TerrainHeightLayer& layer : _listHeightLayer )
        {
            layer.applyTo( _listComposedHeight, _heightfield.getResolution(), rect );
        }
        return _listComposedHeight;
    }

    bool TerrainComponent::setHeightLayer( TerrainHeightLayer layer )
    {
        const size_t sampleCount = static_cast<size_t>( _heightfield.getResolution() ) * _heightfield.getResolution();
        const uint32 resolution  = _heightfield.getResolution();
        const bool   bRectFits   = layer._rect.isEmpty() || ( layer._rect._maxX < resolution && layer._rect._maxZ < resolution );
        const bool   bFits       = _listChunk.empty() == false && layer._pSource != nullptr && layer._listHeight.size() == sampleCount && layer._listWeight.size() == sampleCount && bRectFits;
        if ( bFits == false )
        {
            SW_LOG_ERROR_ID( "TerrainComponent.HeightLayerDoesNotFit", "Terrain '%#': a height layer needs a loaded terrain, a source and %# heights and weights", _heightfieldPath.c_str(),
                             static_cast<uint32>( sampleCount ) );
            return false;
        }
        // 첫 레이어가 들어올 때 원본 사본을 둔다. 레이어가 없는 동안은 높이장이 곧 원본이다(`getBaseHeights`).
        if ( _listHeightLayer.empty() )
            _listBaseHeight = _heightfield.getHeightSamples();
        TerrainSampleRect dirty    = layer._rect;
        bool              bSwapped = false;
        for ( TerrainHeightLayer& existing : _listHeightLayer )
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
            _listHeightLayer.push_back( std::move( layer ) );
        std::stable_sort( _listHeightLayer.begin(), _listHeightLayer.end(), []( const TerrainHeightLayer& lhs, const TerrainHeightLayer& rhs )
        { return lhs._order < rhs._order; } );
        return dirty.isEmpty() || writeComposedHeights( composeHeights( _listBaseHeight, dirty ), dirty );
    }

    bool TerrainComponent::removeHeightLayer( const void* pSource )
    {
        for ( size_t index = 0; index < _listHeightLayer.size(); ++index )
        {
            if ( _listHeightLayer[index]._pSource != pSource )
                continue;
            const TerrainSampleRect dirty = _listHeightLayer[index]._rect;
            _listHeightLayer.erase( _listHeightLayer.begin() + static_cast<ptrdiff_t>( index ) );
            if ( dirty.isEmpty() == false && _listChunk.empty() == false )
                (void)writeComposedHeights( composeHeights( _listBaseHeight, dirty ), dirty ); // 범위는 레이어를 넣을 때 맞췄다
            else if ( dirty.isEmpty() == false && _heightfield.isValid() )
                (void)_heightfield.writeHeightSamples( composeHeights( _listBaseHeight, dirty ), dirty ); // 청크가 없어도 높이장은 원본으로 돌린다
            if ( _listHeightLayer.empty() )
                _listBaseHeight.clear(); // 이제 높이장이 곧 원본이다
            return true;
        }
        return false;
    }

    void TerrainComponent::makeBaseHeightfieldAsset( HeightfieldAsset& outData ) const
    {
        _heightfield.makeHeightfieldAsset( getBaseHeights(), _heightMin, _heightMax, outData );
    }

    uint32 TerrainComponent::removeHeightLayerExcept( const GameObjectManager& manager, const void* pSource, const TerrainComponent* pKeep )
    {
        uint32 removedCount = 0;
        for ( TerrainComponent* pTerrain : manager.getComponentRegistry().getAll<TerrainComponent>() )
        {
            if ( pTerrain != pKeep && pTerrain->isPendingDestroy() == false && pTerrain->removeHeightLayer( pSource ) )
                ++removedCount;
        }
        return removedCount;
    }
} // namespace sw
