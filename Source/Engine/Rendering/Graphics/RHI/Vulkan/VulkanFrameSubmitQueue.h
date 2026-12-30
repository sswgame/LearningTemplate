/**
 * @file VulkanFrameSubmitQueue.h
 * @brief 한 프레임이 그래픽스 큐에 낼 버퍼 · 세마포어를 모으는 줄입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanOwned.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

namespace sw
{
    /**
     * @class VulkanFrameSubmitQueue
     * @brief 한 프레임이 그래픽스 큐에 낼 것을 모읍니다 — 낼 버퍼의 차례, 기다리고 신호할 세마포어, 프레임 스트림의 추가 세그먼트, 비동기 컴퓨트 신호.
     * @details 이진 세마포어는 신호 한 번에 대기 한 번이다. 그 규칙(획득한 이미지는 첫 제출이, 컴퓨트 신호는 조인이나 프레임 끝이 한 번 기다린다)을 여기서 지킨다.
     *          큐 제출 · 잠금 · 장치 소실은 모른다. 렌더 스레드만 쓴다.
     */
    class VulkanFrameSubmitQueue
    {
    public:
        VulkanFrameSubmitQueue();

        /** @brief 새 프레임을 시작합니다. 이 프레임 슬롯의 펜스를 기다린 뒤에 부른다 — 슬롯의 세그먼트와 세마포어를 처음부터 다시 쓴다. */
        void beginFrame();
        /** @brief 이번에 낼 버퍼를 더합니다. 더한 차례가 곧 실행 차례입니다. */
        void addBuffer( VkCommandBuffer buffer ) { _listBuffer.push_back( buffer ); }
        /** @brief 이번에 낼 버퍼들의 맨 앞에 둡니다(다른 스레드 업로드). */
        void addFirstBuffer( VkCommandBuffer buffer ) { _listBuffer.insert( _listBuffer.begin(), buffer ); }
        /** @brief 새로 획득한 스왑체인 이미지의 세마포어입니다. 다음 제출이 색 출력 단계에서 기다린다. */
        void addAcquireWait( VkSemaphore semaphore ) { _listAcquireWait.push_back( semaphore ); }
        /** @brief 비동기 컴퓨트가 신호한 세마포어를 다음 제출이 기다리게 합니다. */
        void addComputeWait( VkSemaphore semaphore ) { _listComputeWait.push_back( semaphore ); }
        /** @brief 다음 제출이 신호할 세마포어입니다. */
        void addSignal( VkSemaphore semaphore ) { _listSignal.push_back( semaphore ); }
        /** @brief 지금까지 모은 것으로 @p outInfo 를 채웁니다. 배열은 이 객체의 것이라 `clearSubmitted` 까지 산다. */
        void fillSubmitInfo( VkSubmitInfo& outInfo );
        /** @brief 낸 버퍼와 기다림 · 신호를 비웁니다(제출 뒤). */
        void clearSubmitted();

        /** @brief 이번 프레임 슬롯의 이진 세마포어를 하나 빌립니다(슬롯의 펜스가 지나면 다시 쓴다). 만들지 못하면 멈춘다. */
        VkSemaphore allocateAsyncSemaphore( VkDevice device, uint32 frameSlot );
        /** @brief 비동기 컴퓨트 제출이 @p semaphore 를 신호했다고 적고 그 번호(순번 + 1)를 돌려줍니다. */
        uint64 addAsyncSignal( VkSemaphore semaphore );
        /** @brief 번호 @p point 의 신호를 기다리겠다고 가져갑니다. 모르는 번호이거나 이미 기다렸으면 null 입니다. */
        VkSemaphore takeAsyncSignal( uint64 point );
        /** @brief 아직 아무도 기다리지 않은 컴퓨트 신호를 모두 다음 제출이 기다리게 합니다(프레임 끝 — 프레임 펜스 하나가 두 큐의 끝을 덮는다). */
        void waitForRemainingAsync();

        /** @brief 프레임 스트림의 다음 세그먼트 버퍼를 얻어(모자라면 @p pool 에서 만들어) 기록을 시작합니다. */
        VkCommandBuffer beginNextSegment( VkDevice device, VkCommandPool pool, uint32 frameSlot );

    private:
        vector<VkCommandBuffer>          _listBuffer;                                                 ///< 이번에 낼 버퍼들
        vector<VkCommandBuffer>          _arrSegment[constant::render::kMaxFrameCountInFlight];       ///< 리스트 제출 지점마다 잘라 쓰는 추가 세그먼트(프레임 슬롯마다 다시 쓴다)
        vector<VkSemaphore>              _listAcquireWait;                                            ///< 이미지마다 한 번뿐이다. 이 프레임의 첫 제출(즉시 모드 비우기 · 프레임 끝)이 모두 기다린다
        vector<VkSemaphore>              _listComputeWait;                                            ///< 조인이 남긴 컴퓨트 신호
        vector<VkSemaphore>              _listWait;                                                   ///< `fillSubmitInfo` 가 모으는 대기 — 제출마다 할당하지 않게 다시 쓴다
        vector<VkPipelineStageFlags>     _listWaitStage;                                              ///< `_listWait` 마다의 단계
        vector<VkSemaphore>              _listSignal;                                                 ///< 이번 제출이 신호할 것
        vector<VkSemaphore>              _listAsyncSignal;                                            ///< 이번 프레임에 비동기 컴퓨트 제출이 신호한 세마포어(번호 = 순번 + 1 이 `RHIQueueSyncPoint`)
        vector<uint8>                    _listAsyncSignalWaited;                                      ///< `_listAsyncSignal` 마다 그래픽스가 이미 기다렸는지
        vector<VulkanOwned<VkSemaphore>> _arrSemaphorePool[constant::render::kMaxFrameCountInFlight]; ///< 프레임 슬롯마다의 이진 세마포어. 종료가 논리 장치보다 먼저 놓는다
        uint32                           _semaphoreCursor;                                            ///< `_arrSemaphorePool` 에서 다음에 빌릴 칸
        uint32                           _segmentCursor;                                              ///< `_arrSegment` 에서 다음에 쓸 칸
    };
} // namespace sw
