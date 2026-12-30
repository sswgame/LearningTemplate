/**
 * @file FrameViewTransparentOrder.cpp
 * @brief 뷰의 투명 차례를 비우고 놓습니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/View/FrameViewTransparentOrder.h"

namespace sw
{
    void FrameViewTransparentOrder::clear()
    {
        _listBatchOrder.clear();
        _listParticleSlot.clear();
        _bHasParticleOrder       = SW_FALSE;
        _bHasRank                = SW_FALSE;
        _bUsesInstanceSlotStream = SW_FALSE;
    }

    void FrameViewTransparentOrder::release( IRHIDevice* pDevice )
    {
        _rank.release( pDevice );
        _instanceSlotStream.release( pDevice );
        _listInstanceSlot.clear();
        clear();
    }
} // namespace sw
