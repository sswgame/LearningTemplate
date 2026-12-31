/**
 * @file FrameViewDepthHistory.cpp
 * @brief 뷰의 깊이 사본 · HZB · 가림 타일의 표시와 해제를 구현합니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/FrameViewDepthHistory.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Renderer/Frame/View/RenderView.h"

namespace sw
{
    void FrameViewDepthHistory::clearHZBState()
    {
        _bOcclusionTilesThisFrame = SW_FALSE;
        _framePyramid             = HZBPyramid{};
    }

    void FrameViewDepthHistory::rememberSceneDepth( const RenderView& renderView )
    {
        if ( _copy.isValid() == false )
            return;
        _viewProj             = renderView._viewProj;
        _eye                  = renderView._position;
        _bLastFrameDepthValid = SW_TRUE;
    }

    void FrameViewDepthHistory::releaseHZB( IRHIDevice* pDevice )
    {
        _hzb.release( pDevice );
        _occlusionTiles.release( pDevice );
    }

    void FrameViewDepthHistory::release( IRHIDevice* pDevice )
    {
        clearHZBState();
        // 장치가 사라졌으면 HZB 를 만들던 재시도 기록도 버린다.
        if ( pDevice == nullptr )
            _hzbCreate.reset();
        releaseHZB( pDevice );
        _copy.release( pDevice );
        _bLastFrameDepthValid = SW_FALSE;
    }
} // namespace sw
