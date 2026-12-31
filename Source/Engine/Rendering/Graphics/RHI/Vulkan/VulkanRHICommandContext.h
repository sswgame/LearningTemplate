#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/fixed_string.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

namespace sw
{
    /**
     * @class VulkanRHICommandContext
     * @brief Vulkan 명령을 내는 구현체입니다. 디바이스의 프레임 세그먼트에 기록하는 프레임 스트림과, 자기 커맨드 풀 · 버퍼를 가진 커맨드 리스트가 같은 형식입니다.
     * @details 리스트(`createCommandList`)는 자기 커맨드 풀 · 커맨드 버퍼 · 기록 상태를 가진다. `VkCommandPool` 은 외부 동기화 대상이라 여러 리스트가 서로 다른 스레드에서
     *          동시에 기록하려면 풀이 리스트마다 따로여야 한다(DX12 의 얼로케이터와 같은 제약). 쌍은 디바이스 풀에서 빌리고 다 쓰면 GPU 펜스 통과 후 돌려준다.
     *          `endCommandList` 로 버퍼를 닫고 `IRHIDevice::executeCommandList` 로 넘기면 디바이스가 프레임 스트림을 그 지점에서 잘라
     *          [지금까지의 세그먼트][이 리스트][새 세그먼트] 순서로 잇고 `endFrame` 에서 한 번에 제출한다. 같은 큐의 제출 순서가 곧 실행 순서다.
     *          언리얼 `FVulkanCommandListContext` 처럼 백엔드 기록 형식은 하나다(감싸는 리스트 형식은 넘기기만 했다).
     */
    class VulkanRHICommandContext : public IRHICommandContext
    {
    public:
        /**
         * @brief @p bCommandList 가 거짓이면 디바이스의 기록 상태와 버퍼(프레임 세그먼트)를 쓰는 프레임 스트림입니다. 참이면 디바이스 풀에서 커맨드 풀 · 버퍼 쌍을 빌린 리스트입니다.
         * @details 리스트는 자기 버퍼와 상태를 가져 여러 리스트가 동시에 기록해도 서로의 바인딩 캐시를 건드리지 않는다.
         */
        VulkanRHICommandContext( VulkanRHIDevice* pDevice, bool bCommandList );
        /** @brief 리스트면 빌린 쌍을 GPU 펜스 통과 후 풀로 돌려보냅니다. */
        ~VulkanRHICommandContext() override;
        VulkanRHICommandContext( const VulkanRHICommandContext& )            = delete;
        VulkanRHICommandContext& operator=( const VulkanRHICommandContext& ) = delete;

        // ------------------------------------------------------------------------------
        // 커맨드 리스트만 뜻이 있는 것. 프레임 스트림에서는 아무것도 하지 않는다(프레임 스트림의 열고 닫기는 디바이스의 beginFrame · endFrame 이 한다)
        // ------------------------------------------------------------------------------
        /** @brief 비동기 컴퓨트 큐에 내는 리스트로 정합니다(`VulkanRHIDevice::createAsyncComputeCommandList`). 브레드크럼 칸과 타임스탬프 슬롯의 큐 표시가 따라온다. */
        void setComputeQueueList( uint32 breadcrumbSlotBase )
        {
            _bComputeQueueList  = SW_TRUE;
            _breadcrumbSlotBase = breadcrumbSlotBase;
        }
        /** @brief `IRHIDevice::executeCommandList` 가 프레임 스트림에 끼워 넣는 리스트의 네이티브 버퍼입니다. */
        VkCommandBuffer getNativeCommandBuffer() const { return _entry._buffer; }
        void            beginCommandList() override;
        void            writeTimestamp( uint32 slotIndex ) override;
        void            beginEventMarker( const utf8* pName ) override;
        void            writeBreadcrumb( uint32 markerID ) override;
        void            endEventMarker() override;
        /** @brief 디바이스가 종료될 때 쌍을 지금 파괴하고 연결을 끊습니다(`RHILiveCommandListTracker::detachAll`). */
        void detachFromDevice();
        /** @brief 마지막으로 연 이벤트 마커입니다(없으면 빈 문자열). 기록이 끝난 뒤 제출하는 스레드가 읽습니다. */
        const utf8* getLastEventMarker() const { return _lastEventMarker.c_str(); }

        /** @brief 새 커맨드 버퍼에 기록을 시작합니다 — 걸린 것이 없다(`VulkanRHIDevice::RecordingState` 를 되돌리는 자리와 짝이다). */
        void beginRecording() { resetBindings(); }
        /**
         * @brief 병렬로 기록한 이 리스트를 제출 순서에 넣기 직전에 부릅니다. 자원의 실제 상태가 이 리스트가 받는다고 적은 상태와 다르면 앞 세그먼트 @p frameStream 끝에 맞추는 배리어를
         *        내고, 레코드의 상태를 이 리스트의 끝 상태로 바꿉니다. 병렬로 기록하지 않은 리스트는 레코드를 이미 바꿨으므로 할 일이 없습니다.
         */
        void publishListStates( VkCommandBuffer frameStream );

        // 아래는 기반(`IRHICommandContext`)이 protected 로 둔 백엔드 훅이다 — 기반과 같은 가시성이다. 부르는 쪽은 공통 입구(`drawInstanced` 등)다.
    protected:
        void endCommandListNative() override;
        void blitTextureNative( const RHICheckedTextureBlit& blit ) override;
        /** @brief 텍스처 전이를 `vkCmdPipelineBarrier` 한 번으로 냅니다(`transitionTextureLayouts`). */
        void                     transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override;
        void                     drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) override;
        void                     dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) override;
        void                     setViewportNative( const RHIViewport& viewport ) override;
        void                     setScissorRectNative( const RHIScissorRect& rect ) override;
        void                     drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed ) override;
        void                     drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) override;
        void                     dispatchIndirectNative( const RHICheckedIndirectArgs& args ) override;
        IRHIDevice&              getContextDevice() const override;
        bool                     hasNativeStream() const override;
        RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent ) override;
        void                     endRenderPassNative() override;
        void                     transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) override;
        void                     copyBufferToReadbackNative( const RHICheckedBufferReadback& copy ) override;
        uint64                   findBufferBytes( RHIBufferHandle buffer ) const override;
        void                     copyBufferRegionNative( const RHICheckedBufferCopy& copy ) override;
        void                     uavBarrierNative( const RHICheckedUAVBarrier& checked ) override;
        void                     uavBarrierTextureNative( RHITextureHandle texture ) override;
        void                     fullBarrierNative() override;
        void                     beginTextureAliasNative( RHITextureHandle texture ) override;

    private:
        /**
         * @brief 바뀐 셰이더 슬롯을 슬롯 세트(set 0)로 확정해 그 바인드 포인트에 바인딩하고 바뀐 루트 상수를 푸시합니다. 텍스처 세트(set 1)는 커맨드 버퍼마다 한 번 두 바인드 포인트에 바인딩합니다.
         * @details 언리얼 Vulkan RHI 처럼 드로우와 디스패치 직전에 부릅니다. 상태가 그대로면 아무것도 하지 않습니다.
         *          상수 칸(b)은 동적 UBO 라, 오프셋만 바뀐 드로우는 세트를 새로 받지 않고 같은 세트를 새 동적 오프셋으로 다시 겁니다.
         * @return 바뀐 슬롯을 세트로 걸지 못했으면(커맨드 버퍼 · 파이프라인 레이아웃 · 세트 없음) false 입니다. 부르는 쪽은 그 드로우 · 디스패치를 버린다(세트 없이 또는 앞 세트로 내지 않는다).
         */
        [[nodiscard]] bool flushBindings( RHIBindPoint point );
        /** @brief 세트를 하나 받아 @p state 의 디스크립터를 쓰고 `VulkanRHIDevice::SlotState::_set` 에 둡니다. 세트를 받지 못하면 false 입니다. */
        [[nodiscard]] bool writeSlotSet( VulkanRHIDevice::SlotState& state, bool bCompute );
        /** @brief 공용 표의 슬롯 하나를 버퍼 구간으로 풀어 세트 원소(@p bindingIndex = 종류별 시프트 + 레지스터)에 적습니다. 뗀 칸 · 등록되지 않은 번호는 비운다(뒤는 알린다). */
        void resolveSlot( VulkanRHIDevice::SlotState& state, RHIShaderSlotType type, uint32 slot, RHIDescriptorIndex index ) const;
        /**
         * @brief 드로우 하나의 준비입니다 — 파이프라인 · 슬롯 세트 · 루트 상수 · 정점(@p bIndexed 면 인덱스도). 모든 드로우 진입점이 부릅니다.
         * @return 걸 수 없으면(커맨드 버퍼 없음 · 빈 정점 슬롯 · 부서진 버퍼) false 이고 드로우를 내지 않습니다. 등록된 PSO 가 없으면 오류로 멈춥니다.
         */
        [[nodiscard]] bool prepareDraw( bool bIndexed );
        /**
         * @brief 디스패치 하나의 준비입니다: 컴퓨트 파이프라인 · 슬롯 세트 · 루트 상수. 등록된 컴퓨트 PSO 가 없으면 오류로 멈춥니다(드로우의 그래픽스 PSO 와 같은 계약이고 다섯 백엔드가 같습니다).
         * @return 슬롯 세트를 걸지 못했으면 false 이고 디스패치를 내지 않습니다.
         */
        [[nodiscard]] bool prepareDispatch();

        /** @brief 파이프라인이 선언한 바인딩(@p layout — 셰이더가 읽는 슬롯)에만 정점 버퍼를 겁니다. 읽는 슬롯이 비었거나 건 버퍼가 부서졌으면 알리고 false 이며 드로우를 버립니다. */
        [[nodiscard]] bool bindMeshVertexBufferForDraw( const RHIVertexLayout& layout );

        /** @brief 실제로 기록할 커맨드 버퍼입니다(지정된 것이 있으면 그것, 없으면 디바이스의 현재 버퍼). */
        VkCommandBuffer commandBuffer() const;

        /// @brief 텍스처 하나를 옮길 레이아웃 요청입니다(`transitionTextureLayouts` 의 한 원소).
        struct LayoutRequest
        {
            RHITextureHandle                      _texture{ nullptr };
            VulkanRHIDevice::VulkanTextureRecord* _pRecord{ nullptr };
            uint32                                _targetLayout{ 0 }; ///< VkImageLayout
            uint32                                _aspect{ 0 };       ///< VkImageAspectFlags
            RHISubresourceRange                   _range{};           ///< 옮길 밉 · 면(기본 전체)
        };
        /** @brief 텍스처 하나를 @p targetLayout 으로 옮깁니다. 이미 그 레이아웃이면 아무것도 하지 않습니다. */
        void transitionTextureLayout( RHITextureHandle texture, VulkanRHIDevice::VulkanTextureRecord& record, uint32 targetLayout, uint32 aspect, const RHISubresourceRange& range = RHISubresourceRange{} );
        /**
         * @brief 여러 텍스처를 옮깁니다(`transitionTextureLayout` 의 묶음 — 단일도 이 길이다). 앞 · 뒤 단계 쌍마다 `vkCmdPipelineBarrier` 한 번이다.
         * @details 원소마다 추적 레이아웃을 옮기고 옮긴 것의 이미지 배리어만 모은다. 단계 마스크는 호출 하나의 모든 배리어에 걸리므로(명세 vkCmdPipelineBarrier)
         *          단계가 다른 전이는 따로 낸다(`VulkanRHIBarrier::StagePairBatch`). 이미 그 레이아웃이면 건너뛴다.
         */
        void transitionTextureLayouts( const LayoutRequest* pRequest, uint32 count );
        /**
         * @brief 힙에 겹쳐 놓은 @p record 를 이제부터 쓴다고 기록합니다(`IRHICommandList::beginTextureAlias`). 같은 바이트를 쓴 앞 이미지의 일이 끝난 뒤에 이 이미지를 쓰고, 내용은 버린다.
         * @details 앨리어스 사이의 쓰기는 메모리 의존으로 갈라야 하고, 다른 앨리어스가 쓴 이미지는 UNDEFINED 에서 옮겨야 한다(Vulkan 명세 Memory Aliasing —
         *          https://raw.githubusercontent.com/KhronosGroup/Vulkan-Docs/main/chapters/resources.adoc). 추적 레이아웃은 그대로 두고 UNDEFINED → 추적 레이아웃 전이로 내용을 버린다
         *          (추적이 UNDEFINED 면 다음 전이가 이미 UNDEFINED 에서 출발한다). DX12 는 앞 리소스를 특정하지 않는 앨리어싱 배리어다.
         */
        void beginImageAlias( RHITextureHandle texture, VulkanRHIDevice::VulkanTextureRecord& record, uint32 aspect );
        /**
         * @brief @p targetLayout 으로 가는 전이가 움직일 레이아웃입니다. 병렬로 기록하는 리스트면 제 사본(`RHIListTrackedState::_exit`), 아니면 레코드의 레이아웃이다.
         * @details 병렬 리스트는 기록 순서와 제출 순서가 다르다. 레코드를 기록할 때 바꾸면 뒤에 제출될 리스트가 먼저 기록하며 전이를 가져가 앞 리스트가 틀린 레이아웃으로 실행된다.
         *          리스트가 처음 만지는 자원이면 @p targetLayout 으로 받는다고 적어 두므로(`RHIListTrackedState::require`) 이어지는 `transitionTo` 는 배리어를 내지 않는다.
         */
        RHITrackedSubresourceState<uint32>& selectTextureLayout( RHITextureHandle texture, VulkanRHIDevice::VulkanTextureRecord& record, const RHISubresourceRange& range, uint32 targetLayout );
        RHITrackedState<RHIBufferState>&    selectBufferState( RHIBufferHandle buffer, VulkanRHIDevice::VulkanBufferRecord& record, RHIBufferState desired );

    private:
        VulkanRHIDevice* _pDevice;
        /// @brief 이 컨텍스트가 기록할 버퍼입니다. nullptr 이면 디바이스가 지금 연 버퍼를 따라갑니다.
        VkCommandBuffer _targetBuffer;
        /// @brief 이 컨텍스트가 갱신하는 기록 상태입니다. 리스트가 자기 것을 넘기면 서로 간섭하지 않습니다.
        VulkanRHIDevice::RecordingState* _pState;
        /// @brief 슬롯 세트를 할당받는 풀 그룹입니다. nullptr 이면 디바이스 프레임 스트림의 이번 링 슬롯 그룹을 씁니다.
        VulkanRHIDevice::DescriptorPoolSet* _pDescriptorPoolSet;
        /// @brief 마지막으로 연 이벤트 마커(패스 이름)입니다. 디바이스를 잃었을 때 "마지막으로 제출한 패스" 를 로그에 적는 데 씁니다.
        fixed_string<constant::buffer::kMax64> _lastEventMarker;
        uint8                                  _bCommandList      : 1; ///< `createCommandList` 가 만든 리스트다(거짓이면 프레임 스트림)
        uint8                                  _bEntryDirty       : 1; ///< 지금 쌍에 이미 기록했다(다음 begin 때 바꾼다)
        uint8                                  _bComputeQueueList : 1; ///< 비동기 컴퓨트 큐에 내는 리스트다(setComputeQueueList)
        uint8                                  _bListStates       : 1; ///< 병렬 기록 구간에서 시작한 리스트다 — 레이아웃 · 버퍼 상태를 제 사본에서 움직인다
        /// @brief AMD 표지 버퍼에서 이 컨텍스트의 칸 시작입니다 — 그래픽스 0, 비동기 컴퓨트 2(큐마다 제 칸이라 두 큐의 쓰기가 겹치지 않는다).
        uint32 _breadcrumbSlotBase;
        /// @brief 리스트 전용 커맨드 풀과 커맨드 버퍼입니다(프레임 스트림은 비어 있다).
        VulkanRHIDevice::CommandListEntry _entry;
        /// @brief 리스트의 기록 상태입니다(`_pState` 가 가리킨다. 프레임 스트림은 디바이스의 것을 쓴다).
        VulkanRHIDevice::RecordingState _ownState;
        /// @brief 병렬로 기록하는 리스트가 만진 자원의 상태 사본입니다(`_bListStates` 일 때만 쓴다. 비운 뒤에도 용량은 남는다).
        unordered_map<RHITextureHandle, RHIListTrackedState<RHITrackedSubresourceState<uint32>>> _mapTextureLayout;
        unordered_map<RHIBufferHandle, RHIListTrackedState<RHITrackedState<RHIBufferState>>>     _mapBufferState;
    };
} // namespace sw
