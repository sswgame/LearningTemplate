#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/CullSlots.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Renderer/Frame/FrameRendererUtil.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"

namespace sw
{
    void CullSlots::beginFrame()
    {
        _listVisibility.clear();
        _cascades         = Range{};
        _localShadows     = Range{};
        _bSharedLocalTile = SW_FALSE;
    }

    uint32 CullSlots::add( const GPUCullSlotVisibility& visibility )
    {
        _listVisibility.push_back( visibility );
        return static_cast<uint32>( _listVisibility.size() ) - 1u;
    }

    void CullSlots::addCascades( IRHIDevice& device, const ViewShadowData& shadow )
    {
        for ( uint32 cascadeIndex = 0; cascadeIndex < shadow._cascadeCount; ++cascadeIndex )
        {
            RenderView& input = _arrCascadeInput[cascadeIndex];
            if ( input._cullCb.isValid() == false && input._cullCb.create( &device, sizeof( GPUCullParams ) ) == false )
            {
                SW_LOG_ERROR_ID( "FrameRenderer.FailedCreateCullConstant", "Failed to create the cull constant buffer of shadow cascade %# - the combined shadow cull slot is used this frame", cascadeIndex );
                return;
            }
            input.setViewProjection( shadow._arrCascadeTile[cascadeIndex]._viewProj );
        }
        _cascades = Range{ static_cast<uint32>( _listVisibility.size() ), shadow._cascadeCount };
        for ( uint32 cascadeIndex = 0; cascadeIndex < shadow._cascadeCount; ++cascadeIndex )
        {
            add( GPUCullSlotVisibility::makeShadow( shadow._arrCascadeTile[cascadeIndex]._lightingChannels ) );
        }
    }

    void CullSlots::addLocalShadows( IRHIDevice& device, const vector<ShadowTileDraw>& listTile, uint32 slotLimit )
    {
        // 상한이 줄었으면(설정을 다시 읽었다) 넘는 칸을 놓는다.
        while ( _listLocalShadowInput.size() > slotLimit )
        {
            _listLocalShadowInput.back()._cullCb.release( &device );
            _listLocalShadowInput.pop_back();
        }
        uint32 tileCount = MathUtil::min( static_cast<uint32>( listTile.size() ), slotLimit );
        if ( _listLocalShadowInput.size() < tileCount )
            _listLocalShadowInput.resize( tileCount );
        // 타일(점광은 면)마다 그 타일의 뷰-투영으로 거른다. 점광 면 여섯이 빛 전체 목록을 나눠 쓰면 정점 일이 여섯 배다(언리얼 VSM 도 큐브 면마다 뷰로 거른다).
        for ( uint32 tileIndex = 0; tileIndex < tileCount; ++tileIndex )
        {
            RenderView& input = _listLocalShadowInput[tileIndex];
            if ( input._cullCb.isValid() == false && input._cullCb.create( &device, sizeof( GPUCullParams ) ) == false )
            {
                SW_LOG_ERROR_ID( "FrameRenderer.FailedCreateLocalShadowCullConstant", "Failed to create the cull constant buffer of point/spot shadow tile %# - the combined shadow cull slot is used this frame", tileIndex );
                tileCount = 0;
                break;
            }
            input.setViewProjection( listTile[tileIndex]._viewProj );
        }
        _localShadows     = Range{ static_cast<uint32>( _listVisibility.size() ), tileCount };
        _bSharedLocalTile = tileCount < static_cast<uint32>( listTile.size() ) ? SW_TRUE : SW_FALSE;
        for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( _listLocalShadowInput.size() ); ++slotIndex )
        {
            add( slotIndex < tileCount ? GPUCullSlotVisibility::makeShadow( listTile[slotIndex]._lightingChannels ) : GPUCullSlotVisibility{} );
        }
    }

    void CullSlots::release( IRHIDevice* pDevice )
    {
        for ( RenderView& input : _arrCascadeInput )
        {
            input._cullCb.release( pDevice );
        }
        for ( RenderView& input : _listLocalShadowInput )
        {
            input._cullCb.release( pDevice );
        }
        beginFrame();
    }
} // namespace sw
