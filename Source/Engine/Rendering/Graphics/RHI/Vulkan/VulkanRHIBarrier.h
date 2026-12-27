/**
 * @file VulkanRHIBarrier.h
 * @brief Vulkan 1.2 `vkCmdPipelineBarrier` 의 쓰임 표(버퍼 상태 · 이미지 쓰임 → 단계 · 접근 · 레이아웃)와, 앞 · 뒤 단계 쌍이 같은 배리어를 한 호출로 묶는 묶음입니다.
 * @details 전이 하나는 앞 쓰임의 단계와 쓰기 접근, 뒤 쓰임의 단계와 접근을 표에서 읽는다. 앞 쪽에 읽기 접근을 넣지 않는 것은 읽기 뒤 쓰기(WAR)가 실행 의존만으로 족해서다
 *          (Khronos Synchronization Examples, https://github.com/KhronosGroup/Vulkan-Docs/wiki/Synchronization-Examples).
 *          호출 하나의 단계 마스크는 그 안 모든 배리어의 범위다(https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdPipelineBarrier.html). 단계가 다른 전이를 한 호출에 합치면
 *          모두가 합집합만큼 기다리므로 단계 쌍마다 한 호출로 낸다. 1.3 의 `vkCmdPipelineBarrier2`(synchronization2)는 배리어마다 단계를 적어 한 호출로 끝나지만 하한이 1.2 라
 *          이 길이 정본이다. 호출 수(`RT.Barrier.vkCalls`)가 측정으로 병목이 되면 기기에 있을 때만 쓰는 덧붙임으로 더한다.
 *          비동기 컴퓨트 큐는 그래픽스와 같은 패밀리의 두 번째 큐라(`VulkanRHIDevice::createAsyncComputeCommandList`) 패밀리 번호는 IGNORED 다. 큐 패밀리 소유권 이전은
 *          전송 전용 패밀리의 복사 큐 업로드 하나뿐이다(`makeImageRelease` · `makeImageAcquire` · `QueueAcquireSubmit`).
 *          백엔드 헤더(`VulkanRHIDevice.h`)는 이 헤더를 포함하지 않는다(Vulkan 헤더가 Engine 번역 단위로 새지 않게 — `VulkanRHIHandle.h`). .cpp 와 테스트만 포함한다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"

#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITrackedState.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

#include <utility>
#include <vulkan/vulkan.h>

namespace sw
{
    /** @brief Vulkan 배리어의 단계 · 접근 표와 단계 쌍 묶음입니다. */
    struct VulkanRHIBarrier
    {
        /** @brief 한 쓰임이 자원을 만지는 단계와 접근입니다. 뒤 쪽(dst)은 둘 다, 앞 쪽(src)은 단계와 그중 쓰기 접근만 쓴다. */
        struct Use
        {
            VkPipelineStageFlags _stages;
            VkAccessFlags        _access;
        };

        /** @brief 앞 쪽이 넘기는 쓰기 접근입니다. 그 밖의 비트는 가용성(availability)과 무관하다. */
        static constexpr VkAccessFlags kWriteAccess = VK_ACCESS_SHADER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                                                      VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_HOST_WRITE_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
        /// @brief 셰이더 읽기는 모든 셰이더 단계다(R-9 — 픽셀 단계만 덮으면 컴퓨트 · 정점 셰이더가 쓰기 끝을 기다리지 않는다). 언리얼 `SRVMask`(SRVGraphics | SRVCompute) 와 같다.
        static constexpr VkPipelineStageFlags kShaderReadStages = VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        /// @brief RW 자원(UAV)은 컴퓨트와 픽셀 셰이더가 읽고 쓴다.
        static constexpr VkPipelineStageFlags kUnorderedAccessStages = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT;
        /// @brief RW 자원의 쓰임입니다. UAV 상태 줄과 UAV 장벽(상태가 그대로인 쓰기 → 쓰기 · 읽기)이 함께 쓴다.
        ///        장벽에도 픽셀 단계를 넣는다. 픽셀 셰이더의 UAV 쓰기 뒤에 낸 장벽이 그 쓰기를 기다려야 하고, DX12 UAV 장벽도 단계를 가리지 않는다.
        static constexpr Use kUnorderedAccess{ kUnorderedAccessStages, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT };
        /// @brief 컬러 첨부를 만지는 단계와 접근입니다. 쓰기뿐 아니라 읽기(LOAD · 블렌드)도 첨부 접근이다. 렌더 패스 의존성과 레이아웃 배리어가 같은 값을 쓴다.
        static constexpr Use kColorAttachment{ VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT };
        /// @brief 깊이 첨부를 만지는 단계와 접근입니다. 깊이 테스트 · 쓰기는 이른 · 늦은 프래그먼트 테스트 어느 쪽에서나 일어나고, 저장(storeOp)은 늦은 쪽이다.
        static constexpr Use kDepthAttachment{ VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
                                               VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT };

        /// @brief 버퍼 상태마다의 쓰임입니다. `Common` 은 처음 상태다(앞 쓰임이 없어 TOP_OF_PIPE 는 첫 범위가 비고, 뒤에 오면 접근 없는 실행 의존이다).
        static constexpr auto kArrBufferUse = EnumArray<RHIBufferState, Use>::makeKeyed( {
            {          RHIBufferState::Common,                                                                                                                 { VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0 }},
            {  RHIBufferState::ShaderResource,                                                                                                         { kShaderReadStages, VK_ACCESS_SHADER_READ_BIT }},
            { RHIBufferState::UnorderedAccess,                                                                                                                                         kUnorderedAccess},
            {RHIBufferState::IndirectArgument,                                                                             { VK_PIPELINE_STAGE_DRAW_INDIRECT_BIT, VK_ACCESS_INDIRECT_COMMAND_READ_BIT }},
            { RHIBufferState::CopyDestination,                                                                                         { VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT }},
            // 컴퓨트가 읽는 상수 버퍼(`bindComputeConstantBuffer`)와 모프 · 스킨 컴퓨트가 저장 버퍼로 읽는 정점 풀도 이 상태다(DX12 의 VERTEX_AND_CONSTANT_BUFFER | SRV 와 같다).
            {RHIBufferState::VertexOrConstant, { VK_PIPELINE_STAGE_VERTEX_INPUT_BIT | kShaderReadStages, VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT | VK_ACCESS_UNIFORM_READ_BIT | VK_ACCESS_SHADER_READ_BIT }},
            {           RHIBufferState::Index,                                                                                         { VK_PIPELINE_STAGE_VERTEX_INPUT_BIT, VK_ACCESS_INDEX_READ_BIT }},
            {      RHIBufferState::CopySource,                                                                                          { VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT }},
        } );

        /** @enum ImageUse @brief 추적 레이아웃 하나가 뜻하는 이미지 쓰임입니다. 레이아웃 하나에 쓰임 하나다. */
        ENUM()
        enum class ImageUse : uint8
        {
            Undefined,       ///< 처음 · 내용을 버린 상태(뒤 쪽으로는 올 수 없다 — newLayout 은 UNDEFINED 가 될 수 없다)
            UnorderedAccess, ///< RW 텍스처(스토리지 이미지 디스크립터가 GENERAL 을 적는다)
            ColorAttachment,
            DepthAttachment,
            DepthRead, ///< 깊이 샘플링(그림자 맵)
            ShaderRead,
            CopySource,      ///< 블릿 원본
            CopyDestination, ///< 블릿 도착
            Present,         ///< 스왑체인 이미지. 렌더 패스가 컬러 첨부로 써서 이 레이아웃으로 끝낸다
            Count,
        };
        /** @brief 이미지 쓰임 하나의 레이아웃 · 단계 · 접근입니다. */
        struct ImageUseRow
        {
            VkImageLayout _layout;
            Use           _use;
        };
        // 스왑체인 렌더 패스는 같은 단계에서 이어 그리므로(`VulkanRHIRenderPassCache` 의존성) Present 는 컬러 첨부와 같은 쓰임이다.
        static constexpr auto kArrImageUse = EnumArray<ImageUse, ImageUseRow>::makeKeyed( {
            {      ImageUse::Undefined,                                    { VK_IMAGE_LAYOUT_UNDEFINED, { VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0 } }},
            {ImageUse::UnorderedAccess,                                                              { VK_IMAGE_LAYOUT_GENERAL, kUnorderedAccess }},
            {ImageUse::ColorAttachment,                                             { VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, kColorAttachment }},
            {ImageUse::DepthAttachment,                                     { VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, kDepthAttachment }},
            {      ImageUse::DepthRead,      { VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL, { kShaderReadStages, VK_ACCESS_SHADER_READ_BIT } }},
            {     ImageUse::ShaderRead,             { VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, { kShaderReadStages, VK_ACCESS_SHADER_READ_BIT } }},
            {     ImageUse::CopySource,  { VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, { VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_READ_BIT } }},
            {ImageUse::CopyDestination, { VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, { VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT } }},
            {        ImageUse::Present,                                                      { VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, kColorAttachment }},
        } );

        /** @brief 텍스처 상태 하나가 컬러 · 깊이 텍스처에서 뜻하는 쓰임입니다. */
        struct TextureStateUse
        {
            ImageUse _color;
            ImageUse _depth; ///< 깊이는 RW 텍스처가 될 수 없다 — UnorderedAccess 칸은 Undefined 이고 부르는 쪽이 건너뛴다
        };
        static constexpr auto kArrTextureStateUse = EnumArray<RHITextureState, TextureStateUse>::makeKeyed( {
            { RHITextureState::ShaderResource,            { ImageUse::ShaderRead, ImageUse::DepthRead }},
            {   RHITextureState::RenderTarget, { ImageUse::ColorAttachment, ImageUse::DepthAttachment }},
            {RHITextureState::UnorderedAccess,       { ImageUse::UnorderedAccess, ImageUse::Undefined }},
        } );

        /** @brief 레이아웃 @p layout (VkImageLayout) 의 쓰임입니다. 표에 없으면 비어 있다(부르는 쪽이 멈춘다). */
        [[nodiscard]] static optional<ImageUse> findImageUse( uint32 layout )
        {
            for ( const ImageUse use : EnumRange<ImageUse>{} )
            {
                if ( static_cast<uint32>( kArrImageUse[use]._layout ) == layout )
                    return use;
            }
            return nullopt;
        }

        /** @brief 레이아웃 @p layout 의 쓰임입니다. 표에 없으면 누가 어느 단계에서 만졌는지 모르므로 멈춘다(모든 단계로 덮으면 결함이 숨고 GPU 가 서서 기다린다). */
        static const Use& requireImageUse( uint32 layout )
        {
            const optional<ImageUse> use = findImageUse( layout );
            if ( use.has_value() == false )
                reportFatalError( "Vulkan image layout %# has no row in VulkanRHIBarrier::kArrImageUse", layout );
            return kArrImageUse[*use]._use;
        }

        /// @brief 앞 쓰임을 알 수 없는 자리의 쓰임입니다. 같은 메모리를 쓴 다른 앨리어스(`beginImageAlias`)와 큐 사이 세마포어 대기(비동기 컴퓨트 포크 · 조인)가 쓴다.
        ///        추적 상태가 그 자원의 앞 일을 말하지 못하므로 모든 단계의 쓰기를 기다리고 모든 접근에 보인다.
        static constexpr Use kUnknownUse{ VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT };

        /// @brief 호스트가 매핑으로 읽는 쓰임입니다(읽기 되돌림). 펜스 신호만으로는 호스트 읽기가 두 번째 범위에 들지 않는다.
        static constexpr Use kHostRead{ VK_PIPELINE_STAGE_HOST_BIT, VK_ACCESS_HOST_READ_BIT };

        /** @brief 상태를 추적하지 않는 버퍼 복사(업로드)의 앞 · 뒤 쓰임입니다. 처음 상태(Common) 밖 모든 상태의 합이라 버퍼가 어느 상태로 읽히고 쓰였어도 덮는다. */
        static constexpr Use makeAnyBufferUse()
        {
            Use any{ 0, 0 };
            for ( const RHIBufferState state : EnumRange<RHIBufferState>{} )
            {
                if ( state == RHIBufferState::Common )
                    continue; // TOP_OF_PIPE 가 뒤 쪽에 들면 모든 단계를 세운다
                any._stages |= kArrBufferUse[state]._stages;
                any._access |= kArrBufferUse[state]._access;
            }
            return any;
        }

        /** @brief 전이 하나의 앞 · 뒤 단계와 접근입니다. */
        struct Transition
        {
            VkPipelineStageFlags _sourceStages;
            VkPipelineStageFlags _destinationStages;
            VkAccessFlags        _sourceAccess;
            VkAccessFlags        _destinationAccess;

            /** @brief 쓰임 @p before 에서 @p after 로 가는 전이입니다. 앞 쪽은 쓰기 접근만 넘긴다. */
            static constexpr Transition make( const Use& before, const Use& after ) { return Transition{ before._stages, after._stages, before._access & kWriteAccess, after._access }; }
        };

        /// @brief RW 자원의 상태가 그대로인 쓰기 → 읽기 · 쓰기 가시성 전이입니다(UAV 장벽 — 버퍼 · 텍스처가 함께 쓴다). `make` 와 같은 값을 집합 초기화로 적는다(클래스 안에서는 `make` 몸을 아직 부를 수 없다).
        static constexpr Transition kUnorderedAccessBarrier{ kUnorderedAccess._stages, kUnorderedAccess._stages, kUnorderedAccess._access & kWriteAccess, kUnorderedAccess._access };

        /** @brief 묶음의 서브리소스 자리에 오면 자원 전체다(추적 상태의 같은 값 — 버퍼는 늘 이것이다). */
        static constexpr uint32 kWholeResource = RHITrackedSubresourceState<uint32>::kWholeResource;

        /** @brief 이미지 @p image 전체(모든 밉 · 면)를 @p oldLayout 에서 @p newLayout 으로 옮기는 배리어입니다. 접근은 @p transition 의 것이다(단계는 부르는 쪽이 호출에 넘긴다). */
        static VkImageMemoryBarrier makeImageBarrier( VkImage image, uint32 oldLayout, uint32 newLayout, uint32 aspect, const Transition& transition )
        {
            VkImageMemoryBarrier barrier{};
            barrier.sType                       = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
            barrier.srcAccessMask               = transition._sourceAccess;
            barrier.dstAccessMask               = transition._destinationAccess;
            barrier.oldLayout                   = static_cast<VkImageLayout>( oldLayout );
            barrier.newLayout                   = static_cast<VkImageLayout>( newLayout );
            barrier.srcQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex         = VK_QUEUE_FAMILY_IGNORED;
            barrier.image                       = image;
            barrier.subresourceRange.aspectMask = aspect;
            barrier.subresourceRange.levelCount = VK_REMAINING_MIP_LEVELS;
            barrier.subresourceRange.layerCount = VK_REMAINING_ARRAY_LAYERS;
            return barrier;
        }

        /** @brief 버퍼 @p buffer 전체의 배리어입니다. 접근은 @p transition 의 것이다(단계는 부르는 쪽이 호출에 넘긴다). */
        static VkBufferMemoryBarrier makeBufferBarrier( VkBuffer buffer, const Transition& transition )
        {
            VkBufferMemoryBarrier barrier{};
            barrier.sType               = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
            barrier.srcAccessMask       = transition._sourceAccess;
            barrier.dstAccessMask       = transition._destinationAccess;
            barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.buffer              = buffer;
            barrier.offset              = 0;
            barrier.size                = VK_WHOLE_SIZE;
            return barrier;
        }

        /// @name 큐 패밀리 소유권 이전(복사 큐 업로드 → 그래픽스 큐)
        /// 명세 "Queue Family Ownership Transfer": https://docs.vulkan.org/spec/latest/chapters/synchronization.html#synchronization-queue-transfers
        /// @{
        /** @brief 소유권 이전 한쪽(release 또는 acquire)의 이미지 배리어와 그 `vkCmdPipelineBarrier` 단계입니다. 1.2 의 레거시 배리어가 정본이다(파일 머리말). */
        struct QueueTransferBarrier
        {
            VkPipelineStageFlags _sourceStages;
            VkPipelineStageFlags _destinationStages;
            VkImageMemoryBarrier _barrier;
        };

        /** @brief release · acquire 가 함께 쓰는 꼴입니다. 둘이 같은 레이아웃 · 패밀리 · 범위(이미지 전체)를 적게 한 곳에서 짓는다. */
        static QueueTransferBarrier makeQueueTransferBarrier( VkImage image, uint32 oldLayout, uint32 newLayout, uint32 aspect, uint32 sourceFamily, uint32 destinationFamily, const Transition& transition )
        {
            QueueTransferBarrier queueTransfer{ transition._sourceStages, transition._destinationStages, makeImageBarrier( image, oldLayout, newLayout, aspect, transition ) };
            queueTransfer._barrier.srcQueueFamilyIndex = sourceFamily;
            queueTransfer._barrier.dstQueueFamilyIndex = destinationFamily;
            return queueTransfer;
        }

        /**
         * @brief 넘기는 패밀리(@p sourceFamily)의 큐에서 낼 release 배리어입니다(이미지 전체). 앞 쓰임(@p oldLayout)의 쓰기를 넘기고 뒤 접근은 0 이다.
         * @details 명세상 release 의 dst 접근 · 단계는 무시된다. 그래도 1.2 의 `vkCmdPipelineBarrier` 는 dst 단계 0 을 받지 않고 그 큐가 지원하는 단계만 받으므로
         *          BOTTOM_OF_PIPE 를 적는다(전송 전용 큐에는 셰이더 단계가 없다).
         */
        static QueueTransferBarrier makeImageRelease( VkImage image, uint32 oldLayout, uint32 newLayout, uint32 aspect, uint32 sourceFamily, uint32 destinationFamily )
        {
            const Use&       before = requireImageUse( oldLayout );
            const Transition transition{ before._stages, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, before._access & kWriteAccess, 0 };
            return makeQueueTransferBarrier( image, oldLayout, newLayout, aspect, sourceFamily, destinationFamily, transition );
        }

        /**
         * @brief 받는 패밀리(@p destinationFamily)의 큐에서 낼 acquire 배리어입니다. 레이아웃 · 패밀리 · 범위는 release 와 같아야 한다(명세: 전이는 두 번 적어도 한 번 일어난다).
         * @details 명세상 acquire 의 src 접근 · 단계는 무시되므로 0 · TOP_OF_PIPE 다. 뒤는 새 레이아웃의 쓰임이라 한 큐 업로드가 복사 뒤에 내던 전이와 같은 범위를 막는다.
         */
        static QueueTransferBarrier makeImageAcquire( VkImage image, uint32 oldLayout, uint32 newLayout, uint32 aspect, uint32 sourceFamily, uint32 destinationFamily )
        {
            const Use&       after = requireImageUse( newLayout );
            const Transition transition{ VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, after._stages, 0, after._access };
            return makeQueueTransferBarrier( image, oldLayout, newLayout, aspect, sourceFamily, destinationFamily, transition );
        }

        /// @brief acquire 를 담은 배치가 복사 큐 신호를 기다리는 단계입니다. release · acquire 는 정해진 단계에서 일어나지 않아 ALL_COMMANDS 만 맞다(명세 같은 절의 NOTE).
        static constexpr VkPipelineStageFlags kQueueTransferWaitStage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;

        /**
         * @brief 그래픽스 큐 제출의 앞 배치로 끼우는 acquire 배치입니다(`VulkanRHIDevice::submitToGraphicsQueue`). 지역 변수로만 쓴다.
         * @details 복사 타임라인이 @p value 에 이를 때까지 기다리고, 쌓인 acquire 버퍼(@p listAcquire, 복사 제출 차례)를 낸 뒤 acquire 타임라인에 같은 값을 신호한다.
         *          두 세마포어가 모두 타임라인이라 값 수는 세마포어 수와 같다(VUID-VkSubmitInfo-pNext-03240 · 03241). `_submit` 은 이 객체의 멤버와 @p listAcquire 를 가리키므로
         *          복사 · 이동을 막는다. @p listAcquire 는 제출이 끝날 때까지 그대로 둬야 한다.
         */
        struct QueueAcquireSubmit
        {
            VkSemaphore                   _waitSemaphore;
            VkSemaphore                   _signalSemaphore;
            uint64                        _value;
            VkTimelineSemaphoreSubmitInfo _timeline{};
            VkSubmitInfo                  _submit{};

            QueueAcquireSubmit( const vector<VkCommandBuffer>& listAcquire, VkSemaphore copyTimeline, VkSemaphore acquireTimeline, uint64 value )
                : _waitSemaphore{ copyTimeline }
                , _signalSemaphore{ acquireTimeline }
                , _value{ value }
            {
                _timeline.sType                     = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
                _timeline.waitSemaphoreValueCount   = 1;
                _timeline.pWaitSemaphoreValues      = &_value;
                _timeline.signalSemaphoreValueCount = 1;
                _timeline.pSignalSemaphoreValues    = &_value;
                _submit.sType                       = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                _submit.pNext                       = &_timeline;
                _submit.waitSemaphoreCount          = 1;
                _submit.pWaitSemaphores             = &_waitSemaphore;
                _submit.pWaitDstStageMask           = &kQueueTransferWaitStage;
                _submit.commandBufferCount          = static_cast<uint32>( listAcquire.size() );
                _submit.pCommandBuffers             = listAcquire.data();
                _submit.signalSemaphoreCount        = 1;
                _submit.pSignalSemaphores           = &_signalSemaphore;
            }
            QueueAcquireSubmit( const QueueAcquireSubmit& )            = delete;
            QueueAcquireSubmit& operator=( const QueueAcquireSubmit& ) = delete;
        };
        /// @}

        /** @brief 이미지 배리어 @p barrier 를 추적 서브리소스 @p subresource (밉 + 면 x 밉 수 @p mipLevels) 하나로 좁힙니다. `kWholeResource` 면 그대로 둔다. */
        static void narrowToSubresource( VkImageMemoryBarrier& barrier, uint32 subresource, uint32 mipLevels )
        {
            if ( subresource == kWholeResource )
                return;
            barrier.subresourceRange.baseMipLevel   = subresource % mipLevels;
            barrier.subresourceRange.levelCount     = 1;
            barrier.subresourceRange.baseArrayLayer = subresource / mipLevels;
            barrier.subresourceRange.layerCount     = 1;
        }

        /** @brief 묶음 하나가 모으는 배리어 수입니다. 차면 낸다. */
        static constexpr uint32 kBatchCapacity = 32;

        /**
         * @class StagePairBatch
         * @brief 배리어를 모아 앞 · 뒤 단계 쌍이 같은 것끼리 한 번에 내는 묶음입니다. 내는 일은 `Emit( sourceStages, destinationStages, const TBarrier*, count )` 가 한다.
         * @details 쌍은 처음 나온 차례로 낸다. 같은 자원(같은 서브리소스 또는 자원 전체)이 다시 오면 먼저 모은 것을 낸다. 쌍별로 나눠 내면 그 자원의 앞 전이가 다른 쌍 뒤로
         *          밀릴 수 있어서다(A→B 가 B→C 보다 늦게 나가면 추적 레이아웃과 실제가 어긋난다). 소멸할 때 남은 것을 낸다.
         */
        template <typename TBarrier, typename Emit>
        class StagePairBatch
        {
        public:
            explicit StagePairBatch( Emit emit )
                : _emit{ std::move( emit ) }
            {
            }
            StagePairBatch( const StagePairBatch& )            = delete;
            StagePairBatch& operator=( const StagePairBatch& ) = delete;
            ~StagePairBatch() { flush(); }

            /** @brief 자원 @p pResource 의 서브리소스 @p subresource (`kWholeResource` 면 전체) 에 대한 배리어를 모읍니다. */
            void add( const void* pResource, uint32 subresource, const Transition& transition, const TBarrier& barrier )
            {
                if ( _count == kBatchCapacity || overlapsPending( pResource, subresource ) )
                    flush();
                _arrEntry[_count]   = Entry{ pResource, subresource, transition._sourceStages, transition._destinationStages };
                _arrBarrier[_count] = barrier;
                ++_count;
            }

            /** @brief 모은 배리어를 단계 쌍마다 한 번씩 냅니다. */
            void flush()
            {
                bool arrSent[kBatchCapacity]{};
                for ( uint32 first = 0; first < _count; ++first )
                {
                    if ( arrSent[first] )
                        continue;
                    uint32 groupCount = 0;
                    for ( uint32 index = first; index < _count; ++index )
                    {
                        const bool bSamePair = _arrEntry[index]._sourceStages == _arrEntry[first]._sourceStages && _arrEntry[index]._destinationStages == _arrEntry[first]._destinationStages;
                        if ( arrSent[index] || bSamePair == false )
                            continue;
                        _arrGroup[groupCount++] = _arrBarrier[index];
                        arrSent[index]          = true;
                    }
                    _emit( _arrEntry[first]._sourceStages, _arrEntry[first]._destinationStages, _arrGroup, groupCount );
                }
                _count = 0;
            }

        private:
            struct Entry
            {
                const void*          _pResource;
                uint32               _subresource;
                VkPipelineStageFlags _sourceStages;
                VkPipelineStageFlags _destinationStages;
            };

            [[nodiscard]] bool overlapsPending( const void* pResource, uint32 subresource ) const
            {
                for ( uint32 index = 0; index < _count; ++index )
                {
                    const Entry& entry                = _arrEntry[index];
                    const bool   bSubresourceOverlaps = entry._subresource == subresource || entry._subresource == kWholeResource || subresource == kWholeResource;
                    if ( entry._pResource == pResource && bSubresourceOverlaps )
                        return true;
                }
                return false;
            }

        private:
            Emit     _emit;
            Entry    _arrEntry[kBatchCapacity]{};
            TBarrier _arrBarrier[kBatchCapacity]{};
            TBarrier _arrGroup[kBatchCapacity]{}; ///< `flush` 가 한 쌍을 이어 붙이는 자리(호출에 넘길 연속 배열)
            uint32   _count{ 0 };
        };

        /** @brief 배리어 형식 @p TBarrier 의 묶음을 만듭니다(`auto batch = VulkanRHIBarrier::makeBatch<VkImageMemoryBarrier>( emit );`). */
        template <typename TBarrier, typename Emit>
        static StagePairBatch<TBarrier, Emit> makeBatch( Emit emit )
        {
            return StagePairBatch<TBarrier, Emit>{ std::move( emit ) };
        }
    };
} // namespace sw
