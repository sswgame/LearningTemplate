/**
 * @file FrameGraphBarriers.cpp
 * @brief 그래프가 고른 레벨의 전이를 RHI 배리어로 냅니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/Execute/FrameGraphBarriers.h"

#include "Core/Container/vector.h"
#include "Core/Memory/LinearAllocator.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferTransition.h"
#include "Engine/Rendering/Renderer/Frame/Resource/TransientAttachmentPool.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraph.h"
#include "Engine/Rendering/Renderer/Graph/RenderGraphImportedResourceTable.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderGraphPassDesc.h"

namespace sw
{
    void FrameGraphBarriers::issue( const RenderGraphLevelContext& levelContext, const RenderGraphImportedResourceTable& table, const TransientAttachmentPool& pool, LinearAllocator& frameArena )
    {
        const bool bHasBarrier = levelContext._pListBarrier != nullptr && levelContext._pListBarrier->empty() == false;
        if ( levelContext._pCommandList == nullptr || bHasBarrier == false )
            return; // 전이가 없는 레벨이 대부분이다 — 아래 목록을 잡지 않는다

        // 그래프가 실제로 바뀌는 전이만 추려서 준다. 여기서는 이름으로 텍스처를 찾아 레벨의 전이를 한 묶음으로 낸다(`IRHICommandList::transitionTextures` —
        // DX12 ResourceBarrier · Vulkan vkCmdPipelineBarrier 한 번, 언리얼 RDG 의 패스 앞 전이 배치와 같은 자리). 같은 자원을 여러 패스가 읽어도, 이미 맞는 상태여도 다시 내지 않는다.
        // 이 뷰에서 빠진 패스는 실행 계획에 없고 꺼진 효과의 출력을 읽는 접근은 계획이 원본 이름으로 바꿨다(`FrameGraphExecutor::selectGraphPlan`) — 이름은 늘 그 이름으로 만든 텍스처다.
        // 등록 자원(`table`)은 이름의 모든 칸을 버퍼는 `transitionBuffers` 한 번으로, UAV → UAV 는 UAV 배리어로 낸다.
        // 큐: 그래프가 그 패스의 리스트를 넘긴다 — 비동기 컴퓨트 패스의 전이는 컴퓨트 리스트에 들어간다(D3D12 는 그 큐가 받는 상태로 접는다).
        IRHICommandList&                                                   cmd = *levelContext._pCommandList;
        vector<RHITextureTransition, FrameAllocator<RHITextureTransition>> listTransition{ FrameAllocator<RHITextureTransition>{ frameArena } };
        listTransition.reserve( levelContext._pListBarrier->size() );
        RHIBufferTransitionBatch bufferTransitions{ frameArena };
        uint32                   uavBarrierCount = 0;
        for ( const RenderGraphBarrier& barrier : *levelContext._pListBarrier )
        {
            bool                  bRegistered = false;
            const vector<uint32>* pListSlot   = table.findSlots( barrier._resource );
            for ( size_t slot = 0; pListSlot != nullptr && slot < pListSlot->size(); ++slot )
            {
                const uint32 entryIndex = ( *pListSlot )[slot];
                if ( entryIndex == constant::InvalidIndex::kUint32 || table.getEntries()[entryIndex]._viewable != barrier._viewable )
                    continue;
                const RenderGraphImportedResourceTable::Entry& entry = table.getEntries()[entryIndex];
                bRegistered                                          = true;
                if ( barrier._viewable == RHIViewableType::Buffer )
                {
                    if ( barrier._bUAVBarrier != 0 )
                    {
                        cmd.uavBarrier( entry.getBuffer() );
                        ++uavBarrierCount;
                    }
                    else if ( const optional<RHIBufferState> state = RenderGraphResourceAccess::findRenderGraphBufferState( barrier._access ) )
                    {
                        // 그래프가 만든 버퍼의 첫 쓰기 — 앞 이름(앞 뷰의 그래프)이 같은 버퍼를 UAV 로 남겼으면 상태 전이가 없다. 그 쓰기를 기다린다.
                        const bool bFirstUAVWrite = barrier._bFirstWrite != 0 && barrier._access == RenderGraphAccess::UnorderedAccess;
                        if ( entry._bGraphOwned && bFirstUAVWrite )
                        {
                            cmd.uavBarrier( entry.getBuffer() );
                            ++uavBarrierCount;
                        }
                        bufferTransitions.add( entry.getBuffer(), *state );
                    }
                }
                else if ( barrier._bUAVBarrier != 0 )
                {
                    cmd.uavBarrierTexture( entry.getTexture() );
                    ++uavBarrierCount;
                }
                else if ( const optional<RHITextureState> state = RenderGraphResourceAccess::findRenderGraphTextureState( barrier._access ) )
                {
                    listTransition.push_back( RHITextureTransition{ entry.getTexture(), *state } );
                }
            }
            // 등록하지 않은 버퍼는 이 프레임 · 뷰에 일하지 않는다(등록 조건이 실행 조건) — 전이를 내지 않는다.
            if ( bRegistered || barrier._viewable != RHIViewableType::Texture )
                continue;
            // 컴퓨트로 쓰고 읽는 첨부(UAV · UAV 읽기) — 앞 레벨의 UAV 쓰기 뒤면(`_bUAVBarrier`) 상태는 그대로이고 텍스처 UAV 배리어로 기다린다.
            if ( barrier._access == RenderGraphAccess::UnorderedAccess || barrier._access == RenderGraphAccess::UnorderedAccessRead )
            {
                const TransientAttachmentPool::Attachment* const pOwn = pool.findOwn( barrier._resource );
                if ( pOwn != nullptr && pOwn->_texture != nullptr )
                {
                    if ( barrier._bUAVBarrier != 0 )
                    {
                        cmd.uavBarrierTexture( pOwn->_texture );
                        ++uavBarrierCount;
                    }
                    else
                    {
                        listTransition.push_back( RHITextureTransition{ pOwn->_texture, RHITextureState::UnorderedAccess } );
                    }
                }
                continue;
            }
            const bool bAttachmentWrite = barrier._access == RenderGraphAccess::RenderTarget || barrier._access == RenderGraphAccess::DepthWrite;
            const bool bShaderRead      = barrier._access == RenderGraphAccess::ShaderRead || barrier._access == RenderGraphAccess::DepthRead;
            if ( bAttachmentWrite )
            {
                // 스왑체인은 전용 핸들(`kRHIBackBufferTexture`)이다. 이름으로는 트랜지언트에서 찾을 수 없다.
                if ( barrier._resource == RenderGraphPassDesc::getSwapchainOutputName() )
                {
                    listTransition.push_back( RHITextureTransition{ kRHIBackBufferTexture, RHITextureState::RenderTarget } );
                    continue;
                }
                const TransientAttachmentPool::Attachment* const pOwn = pool.findOwn( barrier._resource );
                if ( pOwn == nullptr || pOwn->_texture == nullptr )
                    continue;
                // 힙에 겹쳐 놓은 텍스처는 같은 바이트의 앞 텍스처 일이 끝난 뒤에 쓴다(앨리어싱 배리어). 묶음보다 먼저 낸다 — 앨리어싱 시작이 내용을 버린 뒤에 첫 쓰기 전이가 온다.
                // 첫 쓰기 앞에서만 낸다 — Vulkan 의 앨리어싱 시작은 내용을 버리므로 뒤 쓰기 앞에서 다시 내면 앞 패스의 그림이 정해지지 않은 값이 된다.
                if ( pOwn->_bPlaced != 0 && barrier._bFirstWrite != 0 )
                    levelContext._pCommandList->beginTextureAlias( pOwn->_texture );
                listTransition.push_back( RHITextureTransition{ pOwn->_texture, RHITextureState::RenderTarget } );
            }
            else if ( bShaderRead )
            {
                const TransientAttachmentPool::Attachment* const pOwn = pool.findOwn( barrier._resource );
                if ( pOwn != nullptr && pOwn->_texture != nullptr )
                    listTransition.push_back( RHITextureTransition{ pOwn->_texture, RHITextureState::ShaderResource } );
            }
        }
        _transitionCount.fetch_add( static_cast<uint32>( listTransition.size() + bufferTransitions.getPending().size() ) + uavBarrierCount, std::memory_order_relaxed );
        bufferTransitions.flush( cmd );
        if ( listTransition.empty() == false )
            cmd.transitionTextures( listTransition.data(), static_cast<uint32>( listTransition.size() ) );
    }
} // namespace sw
