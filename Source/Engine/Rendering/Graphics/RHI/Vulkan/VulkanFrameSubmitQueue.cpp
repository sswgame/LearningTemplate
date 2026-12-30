#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanFrameSubmitQueue.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIBarrier.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIUtil.h"

#include <vulkan/vulkan.h>

namespace sw
{
    VulkanFrameSubmitQueue::VulkanFrameSubmitQueue()
        : _listBuffer{}
        , _arrSegment{}
        , _listAcquireWait{}
        , _listComputeWait{}
        , _listWait{}
        , _listWaitStage{}
        , _listSignal{}
        , _listAsyncSignal{}
        , _listAsyncSignalWaited{}
        , _arrSemaphorePool{}
        , _semaphoreCursor{ 0 }
        , _segmentCursor{ 0 }
    {
    }

    void VulkanFrameSubmitQueue::beginFrame()
    {
        clearSubmitted();
        // 이 슬롯의 지난 프레임이 끝났다 — 그 프레임이 빌린 비동기 컴퓨트 세마포어는 모두 신호되고 기다려졌다(`waitForRemainingAsync`).
        _semaphoreCursor = 0;
        _listAsyncSignal.clear();
        _listAsyncSignalWaited.clear();
        _segmentCursor = 0;
    }

    void VulkanFrameSubmitQueue::fillSubmitInfo( VkSubmitInfo& outInfo )
    {
        // acquire 대기는 색 출력 단계에서(스왑체인 이미지의 첫 쓰임), 비동기 컴퓨트 대기는 모르는 쓰임의 단계에서 기다린다(컴퓨트 결과를 어느 단계가 먼저 읽을지 이 자리는 모른다).
        _listWait.assign( _listAcquireWait.begin(), _listAcquireWait.end() );
        _listWaitStage.assign( _listAcquireWait.size(), VulkanRHIBarrier::kColorAttachment._stages );
        _listWait.insert( _listWait.end(), _listComputeWait.begin(), _listComputeWait.end() );
        _listWaitStage.insert( _listWaitStage.end(), _listComputeWait.size(), VulkanRHIBarrier::kUnknownUse._stages );
        outInfo                      = VkSubmitInfo{};
        outInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        outInfo.waitSemaphoreCount   = static_cast<uint32>( _listWait.size() );
        outInfo.pWaitSemaphores      = _listWait.data();
        outInfo.pWaitDstStageMask    = _listWaitStage.data();
        outInfo.commandBufferCount   = static_cast<uint32>( _listBuffer.size() );
        outInfo.pCommandBuffers      = _listBuffer.data();
        outInfo.signalSemaphoreCount = static_cast<uint32>( _listSignal.size() );
        outInfo.pSignalSemaphores    = _listSignal.data();
    }

    void VulkanFrameSubmitQueue::clearSubmitted()
    {
        _listBuffer.clear();
        _listAcquireWait.clear();
        _listComputeWait.clear();
        _listSignal.clear();
    }

    VkSemaphore VulkanFrameSubmitQueue::allocateAsyncSemaphore( VkDevice device, uint32 frameSlot )
    {
        vector<VulkanOwned<VkSemaphore>>& listPool = _arrSemaphorePool[frameSlot];
        if ( _semaphoreCursor < listPool.size() )
            return listPool[_semaphoreCursor++].get();
        VkSemaphoreCreateInfo createInfo{};
        createInfo.sType      = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore semaphore = VK_NULL_HANDLE;
        VulkanRHIUtil::requireVk( vkCreateSemaphore( device, &createInfo, nullptr, &semaphore ), "vkCreateSemaphore (async compute)" );
        listPool.emplace_back().attach( device, semaphore );
        ++_semaphoreCursor;
        return semaphore;
    }

    uint64 VulkanFrameSubmitQueue::addAsyncSignal( VkSemaphore semaphore )
    {
        _listAsyncSignal.push_back( semaphore );
        _listAsyncSignalWaited.push_back( SW_FALSE );
        return static_cast<uint64>( _listAsyncSignal.size() );
    }

    VkSemaphore VulkanFrameSubmitQueue::takeAsyncSignal( uint64 point )
    {
        const bool bKnown = point != 0 && point <= _listAsyncSignal.size();
        if ( bKnown == false )
            return VK_NULL_HANDLE;
        const size_t signalIndex = static_cast<size_t>( point - 1 );
        if ( _listAsyncSignalWaited[signalIndex] != SW_FALSE )
            return VK_NULL_HANDLE;
        _listAsyncSignalWaited[signalIndex] = SW_TRUE;
        return _listAsyncSignal[signalIndex];
    }

    void VulkanFrameSubmitQueue::waitForRemainingAsync()
    {
        for ( uint64 point = 1; point <= _listAsyncSignal.size(); ++point )
        {
            const VkSemaphore semaphore = takeAsyncSignal( point );
            if ( semaphore != VK_NULL_HANDLE )
                addComputeWait( semaphore );
        }
    }

    VkCommandBuffer VulkanFrameSubmitQueue::beginNextSegment( VkDevice device, VkCommandPool pool, uint32 frameSlot )
    {
        vector<VkCommandBuffer>& listSegment = _arrSegment[frameSlot];
        if ( _segmentCursor >= listSegment.size() )
        {
            const VkCommandBufferAllocateInfo allocInfo = VulkanRHIUtil::makePrimaryCommandBufferAllocateInfo( pool );
            VkCommandBuffer                   created{ VK_NULL_HANDLE };
            // 프레임 도중이라 버릴 수 없다(`IRHIDevice::requireFrameSegment`) — 슬롯 디스크립터 풀과 같이 멈춘다.
            VulkanRHIUtil::requireVk( vkAllocateCommandBuffers( device, &allocInfo, &created ), "frame segment: vkAllocateCommandBuffers" );
            listSegment.push_back( created );
        }

        VkCommandBuffer segment = listSegment[_segmentCursor];
        ++_segmentCursor;

        // 이 프레임 슬롯의 펜스를 beginFrame 에서 이미 기다렸으므로 곧바로 Reset 해도 안전하다.
        VulkanRHIUtil::requireVk( vkResetCommandBuffer( segment, 0 ), "frame segment: vkResetCommandBuffer" );
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        VulkanRHIUtil::requireVk( vkBeginCommandBuffer( segment, &beginInfo ), "frame segment: vkBeginCommandBuffer" );
        return segment;
    }
} // namespace sw
