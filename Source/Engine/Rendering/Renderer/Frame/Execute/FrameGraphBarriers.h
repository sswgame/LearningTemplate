/**
 * @file FrameGraphBarriers.h
 * @brief 렌더 그래프가 레벨마다 고른 전이를 RHI 배리어로 내고, 이번 프레임에 낸 수를 셉니다. 프레임 그래프와 뷰 그래프의 레벨 콜백이 함께 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"

namespace sw
{
    class LinearAllocator;
    class RenderGraphImportedResourceTable;
    struct RenderGraphLevelContext;
    class TransientAttachmentPool;

    /**
     * @class FrameGraphBarriers
     * @brief 레벨의 전이를 모아 버퍼 한 묶음 · 텍스처 한 묶음으로 냅니다. 레벨 콜백은 한 스레드에서만 돈다.
     */
    class FrameGraphBarriers
    {
    public:
        /** @brief 이번 프레임에 낸 수를 0 으로 되돌립니다. */
        void beginFrame() { _transitionCount = 0; }
        /**
         * @brief 레벨의 전이를 그 레벨 첫 패스의 리스트에 냅니다 — 등록 자원은 @p table 에서, 나머지 텍스처(첨부)는 지금 뷰의 풀 @p pool 에서 이름으로 찾는다.
         * @param frameArena 텍스처 전이 목록을 잡는 프레임 아레나입니다.
         */
        void issue( const RenderGraphLevelContext& levelContext, const RenderGraphImportedResourceTable& table, const TransientAttachmentPool& pool, LinearAllocator& frameArena );
        /** @brief 이번 프레임에 낸 전이 · UAV 배리어 수입니다(지표 `RT.Graph.transitions` — 그래프로 옮긴 단계가 이 수를 늘리지 않아야 한다). */
        uint32 getTransitionCount() const { return _transitionCount; }

    private:
        RHIBufferTransitionBatch _bufferTransitions{}; ///< 레벨의 버퍼 전이(`transitionBuffers` 한 번). 용량을 프레임 사이에 다시 쓴다
        uint32                   _transitionCount{ 0 };
    };
} // namespace sw
