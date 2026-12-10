#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/fixed_string.h"

#include "Engine/Graphics/RHI/IRHICommandContext.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIDevice.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIHandle.h"

namespace sw
{
    struct VulkanDescriptorPoolSet;
    struct VulkanSlotState;

    class VulkanRHIDevice;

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
        VkCommandBuffer nativeCommandBuffer() const { return _entry._buffer; }
        void            beginCommandList() override;
        void            endCommandListNative() override;
        void            writeTimestamp( uint32 slotIndex ) override;
        /** @brief 디바이스가 종료될 때 쌍을 지금 파괴하고 연결을 끊습니다(`RHILiveCommandListTracker::detachAll`). */
        void detachFromDevice();

        void blitTextureNative( const RHICheckedTextureBlit& blit ) override;
        /** @brief 텍스처 전이를 `vkCmdPipelineBarrier` 한 번으로 냅니다(`VulkanRHIDevice::transitionTextureLayouts`). */
        void transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override;
        void drawNative( uint32 vertexCount, uint32 startVertex ) override;
        void drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) override;
        /** @brief 버퍼의 이번 프레임 슬롯에 씁니다. 이 백엔드의 커맨드 스트림은 버퍼 버전을 갖지 않습니다. */
        void                     updateConstantBufferNative( const RHICheckedBufferWrite& write ) override;
        void                     dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) override;
        void                     setViewportNative( const RHIViewport& viewport ) override;
        void                     setScissorRectNative( const RHIScissorRect& rect ) override;
        void                     drawIndirectNative( const RHICheckedIndirectArgs& args ) override;
        void                     drawIndexedIndirectNative( const RHICheckedIndirectArgs& args ) override;
        void                     drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) override;
        void                     dispatchIndirectNative( const RHICheckedIndirectArgs& args ) override;
        void                     beginEventMarker( const utf8* pName ) override;
        void                     writeBreadcrumb( uint32 markerID ) override;
        void                     endEventMarker() override;
        IRHIDevice&              getContextDevice() const override;
        bool                     hasNativeStream() const override;
        RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent ) override;
        void                     endRenderPassNative() override;
        void                     transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) override;
        void                     copyBufferToReadbackNative( const RHICheckedBufferReadback& copy ) override;
        uint64                   findBufferBytes( RHIBufferHandle buffer ) const override;
        void                     copyBufferRegionNative( const RHICheckedBufferCopy& copy ) override;
        void                     uavBarrierNative( const RHICheckedUAVBarrier& barrier ) override;
        void                     uavBarrierTextureNative( RHITextureHandle texture ) override;
#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
        void fullBarrierNative() override;
#endif
        void beginTextureAliasNative( RHITextureHandle texture ) override;
        /** @brief 마지막으로 연 이벤트 마커입니다(없으면 빈 문자열). 기록이 끝난 뒤 제출하는 스레드가 읽습니다. */
        const utf8* getLastEventMarker() const { return _lastEventMarker.c_str(); }

        /** @brief 새 커맨드 버퍼에 기록을 시작합니다 — 걸린 것이 없다(`VulkanRecordingState` 를 되돌리는 자리와 짝이다). */
        void beginRecording() { resetBindings(); }

        /** @enum IndirectDrawPath @brief 간접 드로우 하나를 내는 길입니다(`selectIndirectDrawPath`). */
        enum class IndirectDrawPath : uint8
        {
            CountBuffer, ///< vkCmdDraw*IndirectCount 한 번
            MultiDraw,   ///< vkCmdDraw*Indirect 한 번에 drawCount 개
            EachCommand, ///< 멀티 드로우가 없어 커맨드마다 한 번
            Drop,        ///< 준 개수 버퍼가 부서져 버린다
        };
        /**
         * @brief 간접 드로우의 길을 고릅니다. 개수 버퍼 → 멀티 드로우 → 커맨드마다 차례다.
         * @param bCountBufferGiven     부르는 쪽이 개수 버퍼를 줬는가
         * @param bCountBufferSupported 장치가 개수 버퍼 그리기를 하는가(`_bDrawIndirectCount`)
         * @param bCountBufferResolved  준 개수 버퍼가 산 VkBuffer 로 풀렸는가
         * @details 개수 버퍼를 줬고 장치가 하는데 버퍼가 부서졌으면 버린다. 상한만큼 그리면 GPU 가 적지 않은 뒤쪽 인자까지 그린다.
         *          장치가 못 하면 상한만큼 그리는 것이 `drawIndirect` 계약이다. 부르는 쪽은 `RHICapabilities::_bDrawIndirectCount` 로 압축 여부를 정한다.
         */
        static constexpr IndirectDrawPath selectIndirectDrawPath( bool bCountBufferGiven, bool bCountBufferSupported, bool bCountBufferResolved, uint32 drawCount, bool bMultiDrawIndirect )
        {
            if ( bCountBufferGiven && bCountBufferSupported )
                return bCountBufferResolved ? IndirectDrawPath::CountBuffer : IndirectDrawPath::Drop;
            return ( drawCount == 1 || bMultiDrawIndirect ) ? IndirectDrawPath::MultiDraw : IndirectDrawPath::EachCommand;
        }

    private:
        /**
         * @brief 바뀐 셰이더 슬롯을 슬롯 세트(set 0)로 확정해 그 바인드 포인트에 바인딩하고 바뀐 루트 상수를 푸시합니다. 텍스처 세트(set 1)는 커맨드 버퍼마다 한 번 두 바인드 포인트에 바인딩합니다.
         * @details 언리얼 Vulkan RHI 처럼 드로우와 디스패치 직전에 부릅니다. 상태가 그대로면 아무것도 하지 않습니다.
         *          상수 칸(b)은 동적 UBO 라, 오프셋만 바뀐 드로우는 세트를 새로 받지 않고 같은 세트를 새 동적 오프셋으로 다시 겁니다.
         * @return 바뀐 슬롯을 세트로 걸지 못했으면(커맨드 버퍼 · 파이프라인 레이아웃 · 세트 없음) false 입니다. 부르는 쪽은 그 드로우 · 디스패치를 버린다(세트 없이 또는 앞 세트로 내지 않는다).
         */
        [[nodiscard]] bool flushBindings( RHIBindPoint point );
        /** @brief 세트를 하나 받아 @p state 의 디스크립터를 쓰고 `VulkanSlotState::_set` 에 둡니다. 세트를 받지 못하면 false 입니다. */
        [[nodiscard]] bool writeSlotSet( VulkanSlotState& state, bool bCompute );
        /** @brief 공용 표의 슬롯 하나를 버퍼 구간으로 풀어 세트 원소(@p bindingIndex = 종류별 시프트 + 레지스터)에 적습니다. 뗀 칸 · 등록되지 않은 번호는 비운다(뒤는 알린다). */
        void resolveSlot( VulkanSlotState& state, RHIShaderSlotKind kind, uint32 slot, RHIDescriptorIndex index ) const;
        /**
         * @brief 드로우 하나의 준비입니다 — 파이프라인 · 슬롯 세트 · 루트 상수 · 정점(@p bIndexed 면 인덱스도). 모든 드로우 진입점이 부릅니다.
         * @return 걸 수 없으면(커맨드 버퍼 없음 · 빈 정점 슬롯 · 부서진 버퍼) false 이고 드로우를 내지 않습니다. 등록된 PSO 가 없으면 오류로 멈춥니다.
         */
        [[nodiscard]] bool prepareDraw( bool bIndexed );
        /**
         * @brief 디스패치 하나의 준비입니다: 컴퓨트 파이프라인 · 슬롯 세트 · 루트 상수. 등록된 컴퓨트 PSO 가 없으면 오류로 멈춥니다(드로우의 그래픽스 PSO 와 같은 계약이고 네 백엔드가 같습니다).
         * @return 슬롯 세트를 걸지 못했으면 false 이고 디스패치를 내지 않습니다.
         */
        [[nodiscard]] bool prepareDispatch();
        /** @brief 간접 드로우를 기록합니다(@p bIndexed 면 인덱스 판). 길은 `selectIndirectDrawPath` 가 고릅니다. */
        void recordIndirectDraw( const RHICheckedIndirectArgs& args, bool bIndexed );

        /** @brief 파이프라인이 선언한 바인딩(@p layout — 셰이더가 읽는 슬롯)에만 정점 버퍼를 겁니다. 읽는 슬롯이 비었거나 건 버퍼가 부서졌으면 알리고 false 이며 드로우를 버립니다. */
        [[nodiscard]] bool bindMeshVertexBufferForDraw( const RHIVertexLayout& layout );

        /** @brief 실제로 기록할 커맨드 버퍼입니다(지정된 것이 있으면 그것, 없으면 디바이스의 현재 버퍼). */
        VkCommandBuffer commandBuffer() const;

    private:
        VulkanRHIDevice* _pDevice;
        /// @brief 이 컨텍스트가 기록할 버퍼입니다. nullptr 이면 디바이스가 지금 연 버퍼를 따라갑니다.
        VkCommandBuffer _targetBuffer;
        /// @brief 이 컨텍스트가 갱신하는 기록 상태입니다. 리스트가 자기 것을 넘기면 서로 간섭하지 않습니다.
        VulkanRecordingState* _pState;
        /// @brief 슬롯 세트를 할당받는 풀 그룹입니다. nullptr 이면 디바이스 프레임 스트림의 이번 링 슬롯 그룹을 씁니다.
        VulkanDescriptorPoolSet* _pDescriptorPoolSet;
        /// @brief 마지막으로 연 이벤트 마커(패스 이름)입니다. 디바이스를 잃었을 때 "마지막으로 제출한 패스" 를 로그에 적는 데 씁니다.
        fixed_string<constant::buffer::kMax64> _lastEventMarker;
        /// @brief AMD 표지 버퍼에서 이 컨텍스트의 칸 시작입니다 — 그래픽스 0, 비동기 컴퓨트 2(큐마다 제 칸이라 두 큐의 쓰기가 겹치지 않는다).
        uint32 _breadcrumbSlotBase;
        /// @brief 리스트 전용 커맨드 풀과 커맨드 버퍼입니다(프레임 스트림은 비어 있다).
        VulkanCommandListEntry _entry;
        /// @brief 리스트의 기록 상태입니다(`_pState` 가 가리킨다. 프레임 스트림은 디바이스의 것을 쓴다).
        VulkanRecordingState _ownState;
        uint8                _bCommandList      : 1; ///< `createCommandList` 가 만든 리스트다(거짓이면 프레임 스트림)
        uint8                _bEntryDirty       : 1; ///< 지금 쌍에 이미 기록했다(다음 begin 때 바꾼다)
        uint8                _bComputeQueueList : 1; ///< 비동기 컴퓨트 큐에 내는 리스트다(setComputeQueueList)
    };
} // namespace sw
