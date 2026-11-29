#pragma once
#include "Core/Container/vector.h"
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Foundation/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/DX/DX12/D3D12RHIDevice.h"
#include "Engine/Graphics/RHI/IRHICommandContext.h"

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    class D3D12RHIDevice;

    /**
     * @class D3D12RHICommandContext
     * @brief 실제 D3D12 API 호출을 내는 구현체입니다. 디바이스의 프레임 스트림과 커맨드 리스트(`createCommandList`)가 같은 형식입니다.
     * @details 프레임 스트림은 디바이스의 (리스트, 기록 상태) 쌍에 기록한다. 리스트는 자기 `ID3D12GraphicsCommandList` · 전용 얼로케이터 쌍과 기록 상태를 가진다.
     *          얼로케이터가 리스트마다 전용인 것은 `RenderGraph::executeParallel` 이 패스마다 리스트를 만들어 동시에 기록하기 때문이다. 여러 리스트가 한 얼로케이터를
     *          나누면 D3D12 계약 위반(기록 중 Reset, 동시 기록)이라 커맨드 메모리가 서로 덮어써지고 PageFault/DEVICE_HUNG 으로 이어진다. 그래서 디바이스 풀에서 쌍을 빌리고
     *          다 쓰면 GPU 펜스 통과 후 돌려준다. 리스트가 프레임을 넘어 재사용되면(`FrameRecorder::_frameCmd`) 같은 쌍을 다시 Reset 하지 않고 `beginCommandList` 마다 쌍을 바꾼다.
     *          언리얼 `FD3D12CommandContext` 처럼 백엔드 기록 형식은 하나다(감싸는 리스트 형식은 넘기기만 했다).
     */
    class D3D12RHICommandContext : public IRHICommandContext
    {
    public:
        /** @brief 디바이스의 프레임 스트림 (리스트, 기록 상태) 쌍에 기록하는 컨텍스트입니다. */
        D3D12RHICommandContext( D3D12RHIDevice* pDevice, ID3D12GraphicsCommandList* pCmdList, D3D12RecordingState* pState )
            : _pDevice{ pDevice }
            , _pCmdList{ pCmdList }
            , _pState{ pState }
            , _bComputeQueueList{ SW_FALSE }
            , _listBarrierScratch{}
            , _type{ D3D12_COMMAND_LIST_TYPE_DIRECT }
            , _entry{}
            , _ownState{}
            , _bCommandList{ SW_FALSE }
            , _bEntryDirty{ SW_FALSE }
        {
        }
        /** @brief 디바이스 풀에서 리스트와 전용 얼로케이터 쌍을 빌린 커맨드 리스트입니다(Close 상태). @p type 이 COMPUTE 면 비동기 컴퓨트 큐에 내는 리스트입니다. */
        D3D12RHICommandContext( D3D12RHIDevice* pDevice, D3D12_COMMAND_LIST_TYPE type );
        /** @brief 리스트면 빌린 쌍을 GPU 펜스 통과 후 풀로 돌려보냅니다. */
        ~D3D12RHICommandContext() override;
        D3D12RHICommandContext( const D3D12RHICommandContext& )            = delete;
        D3D12RHICommandContext& operator=( const D3D12RHICommandContext& ) = delete;

        // ------------------------------------------------------------------------------
        // 커맨드 리스트만 뜻이 있는 것. 프레임 스트림에서는 아무것도 하지 않는다(프레임 스트림의 열고 닫기는 디바이스의 beginFrame · endFrame 이 한다)
        // ------------------------------------------------------------------------------
        /** @brief 리스트가 네이티브 커맨드 리스트를 빌렸으면 true 입니다. */
        bool isValid() const { return _entry._list != nullptr; }
        void beginCommandList() override;
        void endCommandListNative() override;
        void writeTimestamp( uint32 slotIndex ) override;
        /**
         * @brief 디바이스와의 연결을 끊습니다. 디바이스가 종료될 때 부릅니다(`RHILiveCommandListSet::detachAll`).
         * @details 리스트는 디바이스보다 오래 살 수 있다. 그러면 소멸자가 파괴된 디바이스에 반납을 시도한다(`releaseOnlineBlocksDeferred`, `recycleCommandListEntryDeferred`).
         *          여기서는 디바이스를 다시 부르지 않고 자기 것만 놓는다.
         */
        void detachFromDevice();

        /** @brief 새 네이티브 리스트에 기록을 시작합니다 — 걸린 것이 없다(`D3D12RecordingState` 를 되돌리는 자리와 짝이다). */
        void beginRecording() { resetBindings(); }
        /** @brief 아직 기록 시작 전이면 얼로케이터와 리스트를 Reset 하고 기록 상태로 표시합니다. */
        void ensureRecording();
        /** @brief 이 컨텍스트가 기록 중인 네이티브 커맨드 리스트를 반환합니다. */
        ID3D12GraphicsCommandList* getNativeCommandList() const { return _pCmdList; }
        /** @brief 프레임 스트림의 기록 대상 네이티브 리스트를 교체합니다(디바이스가 프레임 조각을 자를 때). */
        void rebindCommandList( ID3D12GraphicsCommandList* pCmdList ) { _pCmdList = pCmdList; }
        /**
         * @brief 명령을 기록할 네이티브 리스트를 반환합니다. 부르는 것 자체가 "이 리스트에 뭔가 적었다" 는 표시입니다.
         * @details 모든 기록 호출이 이 함수를 지납니다(`_pCmdList->` 직접 접근은 널 검사와 루트 상태 바인딩뿐입니다). 프레임 스트림
         *          조각이 비어 있는지를 디바이스가 이 표시로 압니다. 빈 조각은 잘라 내보내지 않습니다(D3D12RecordingState).
         */
        ID3D12GraphicsCommandList* commandListForRecord();

        void blitTextureNative( const RHICheckedTextureBlit& blit ) override;
        void prepareTextureForShaderReadNative( RHITextureHandle texture ) override;
        void prepareTextureForRenderTargetNative( RHITextureHandle texture ) override;
        /** @brief 앨리어싱 배리어(앞 리소스를 특정하지 않는다)를 기록합니다 — 힙에 겹쳐 놓은 텍스처의 프레임 첫 쓰기 앞. */
        void beginTextureAliasNative( RHITextureHandle texture ) override;
        void prepareTextureForUnorderedAccessNative( RHITextureHandle texture ) override;
        /** @brief 텍스처 전이를 `ResourceBarrier` 한 번으로 냅니다(배열 크기만큼씩). 단일 `prepareTextureFor*Native` 도 원소 하나로 이 길을 지난다. */
        void transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override;
        void drawNative( uint32 vertexCount, uint32 startVertex = 0 ) override;
        void drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex = 0, uint32 startInstance = 0 ) override;
        /** @brief 버퍼의 이번 프레임 슬롯에 씁니다. 이 백엔드의 커맨드 스트림은 버퍼 버전을 갖지 않습니다. */
        void                     updateConstantBufferNative( const RHICheckedBufferWrite& write ) override;
        void                     dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) override;
        void                     setViewportNative( const RHIViewport& viewport ) override;
        void                     setScissorRectNative( const RHIScissorRect& rect ) override;
        void                     drawIndirectNative( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset = 0, uint32 drawCount = 1,
                                                     RHIBufferHandle countBuffer = nullptr, uint32 countBufferOffset = 0 ) override;
        void                     drawIndexedIndirectNative( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset = 0, uint32 drawCount = 1, RHIBufferHandle countBuffer = nullptr,
                                                            uint32 countBufferOffset = 0 ) override;
        void                     drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex = 0, int32 baseVertex = 0, uint32 startInstance = 0 ) override;
        void                     dispatchIndirectNative( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset = 0 ) override;
        void                     beginEventMarker( const utf8* pName ) override;
        void                     writeBreadcrumb( uint32 markerID ) override;
        void                     endEventMarker() override;
        IRHIDevice&              getContextDevice() const override;
        RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIRenderPassExtent& outTargetExtent ) override;
        void                     endRenderPassNative() override;
        void                     transitionBufferNative( RHIBufferHandle buffer, RHIBufferState newState ) override;
        void                     transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) override;
        void                     copyBufferToReadbackNative( const RHICheckedBufferReadback& copy ) override;
        uint64                   findBufferBytes( RHIBufferHandle buffer ) const override;
        void                     copyBufferRegionNative( RHIBufferHandle destination, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceOffset, uint64 sizeBytes ) override;
        void                     uavBarrierNative( RHIBufferHandle buffer ) override;
        void                     uavBarrierTextureNative( RHITextureHandle texture ) override;
    #if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
        void fullBarrierNative() override;
    #endif

    private:
        /**
         * @brief 등록된 bindless 인덱스의 버퍼 GPU 주소입니다. 루트 CBV 에 그대로 바인딩합니다(t 와 u 는 슬롯 테이블이라 이 경로를 쓰지 않습니다).
         * @details 락 없이 고정 크기 읽기 표를 봅니다(`D3D12RHIDevice::BindlessReadSlot`).
         * @param bUAV true 면 UAV 레지스트리, false 면 SRV/CBV 레지스트리입니다.
         * @param bConstantBuffer true 면 링 상수버퍼의 이번 프레임 슬롯 오프셋을 더합니다.
         * @return 인덱스가 범위 밖이거나 슬롯이 비어 있으면 0 입니다.
         */
        D3D12_GPU_VIRTUAL_ADDRESS resolveBufferAddress( RHIDescriptorIndex index, bool bUAV, bool bConstantBuffer ) const;
        /** @brief 등록된 bindless 인덱스의 오프라인 뷰 핸들입니다(슬롯 테이블 복사 원본). 없으면 ptr 0 입니다. */
        D3D12_CPU_DESCRIPTOR_HANDLE resolveOfflineView( RHIDescriptorIndex index, bool bUAV ) const;
        /**
         * @brief 바뀐 셰이더 슬롯과 루트 상수를 겁니다 — b 는 루트 CBV, t/u 는 바뀐 테이블만 온라인 블록에 확정한 루트 테이블이다. 드로우와 디스패치 직전에 부릅니다(Vulkan 의 flushSlotSet 에 해당합니다).
         * @return 바뀐 것을 모두 걸었으면 true 입니다. 온라인 블록을 빌리지 못해 걸지 못했으면 false 이고, 부르는 쪽은 그 드로우나 디스패치를 건너뜁니다.
         *         주의: 실패를 삼키고 그리면 이전 드로우의 테이블, 이 리스트에서 처음이면 바인딩된 적 없는 테이블을 읽어 장치 제거로 이어집니다.
         */
        [[nodiscard]] bool flushBindings( RHIBindPoint point );
        /** @brief 드로우 하나의 준비입니다 — PSO · 위상 · 슬롯 · 정점(@p bIndexed 면 인덱스도). 걸 수 없으면 false 이고 드로우를 내지 않습니다. 모든 드로우 진입점이 부릅니다. */
        [[nodiscard]] bool prepareDraw( bool bIndexed );
        /** @brief 슬롯 배열을 온라인 블록에 복사하고 테이블 GPU 핸들을 반환합니다. 바인딩되지 않은 슬롯은 nullView 로 채웁니다. */
        [[nodiscard]] bool writeSlotTable( const D3D12_CPU_DESCRIPTOR_HANDLE* pSlots, uint32 count, D3D12_CPU_DESCRIPTOR_HANDLE nullView, D3D12_GPU_DESCRIPTOR_HANDLE& outTable );
        /** @brief 이 리스트의 온라인 블록에서 count 개를 bump 할당합니다. 블록이 차면 디바이스에서 하나 더 빌립니다. */
        bool allocateOnlineDescriptors( uint32 count, uint32& outBase );
        /** @brief PSO 가 읽는(@p layout) 정점 버퍼 슬롯(메시 · 인스턴스 슬롯 스트림)만 바인딩합니다. 읽는 슬롯에 버퍼가 없거나 설정한 버퍼가 파괴됐으면 알리고 false 를 반환하며, 부르는 쪽은 드로우를 버립니다(네 백엔드가 같습니다). */
        [[nodiscard]] bool bindMeshVertexBufferForDraw( const RHIVertexLayout& layout );
        /** @brief 디스패치 하나의 준비입니다: 컴퓨트 PSO · 슬롯 · 루트 상수. 등록된 컴퓨트 PSO 가 없으면 오류로 멈춥니다(드로우의 그래픽스 PSO 와 같은 계약이고 네 백엔드가 같습니다). */
        [[nodiscard]] bool prepareDispatch();
        /** @brief 건 인덱스 버퍼를 겁니다. 걸지 않았거나 부서졌으면 알리고 false 이며 부르는 쪽은 드로우를 버립니다(네 백엔드가 같다 — `RHIBufferBinding::bindForDraw`). */
        [[nodiscard]] bool bindIndexBufferForDraw();
        /** @brief @p texture 의 @p range 를 @p newState 로 옮기는 배리어를 바로 냅니다. */
        void transitionTexture( RHITextureHandle texture, D3D12_RESOURCE_STATES newState, const RHISubresourceRange& range = RHISubresourceRange{} );
        /**
         * @brief @p texture 의 @p range 를 @p requestedState 로 옮길 배리어를 `_listBarrierScratch` 에 더합니다(서브리소스마다일 수 있다 — R-10). 더한 수를 돌려준다.
         * @details 오프스크린 텍스처(RTV · DSV 를 가진)만 상태를 추적한다. 나머지는 COMMON 에서 암묵 승격되므로 0 이다. 같은 상태로 먼저 옮긴 워커가 있으면 그 서브리소스는 더하지 않는다.
         */
        uint32 appendTextureBarriers( RHITextureHandle texture, D3D12_RESOURCE_STATES requestedState, const RHISubresourceRange& range );
        /** @brief 모은 배리어를 한 번에 내고 비웁니다. */
        void flushBarrierScratch();
        /** @brief 묶음 원소 하나가 옮길 D3D12 상태입니다. 그 상태로 옮길 텍스처가 아니면(추적하지 않거나 첨부가 없으면) false 다. */
        [[nodiscard]] bool findTextureTransitionState( const RHITextureTransition& transition, D3D12_RESOURCE_STATES& outState ) const;
        /**
         * @brief 컴퓨트 큐 리스트면 그래픽스 전용 상태(PIXEL_SHADER_RESOURCE)를 빼고 NON_PIXEL 로 둡니다. 그래픽스 리스트면 그대로입니다.
         * @details D3D12 COMPUTE 리스트의 배리어는 픽셀 셰이더 · 렌더 타깃 · 깊이 상태를 쓸 수 없다. 나중에 그래픽스가 픽셀 셰이더로 읽는 버퍼는 큐 경계에서 COMMON 으로 감쇠하고
         *          거기서 암묵 승격된다(버퍼 규칙). 텍스처는 감쇠하지 않으므로 컴퓨트 큐에서 읽을 텍스처는 생산자(그래픽스)가 컴퓨트가 아는 상태(RW · NON_PIXEL)로 넘겨 둔다.
         */
        D3D12_RESOURCE_STATES toQueueState( D3D12_RESOURCE_STATES state ) const;

    private:
        D3D12RHIDevice*                _pDevice;
        ID3D12GraphicsCommandList*     _pCmdList;
        D3D12RecordingState*           _pState;
        uint8                          _bComputeQueueList;  ///< COMPUTE 리스트에 기록하는가. 그 리스트의 배리어는 컴퓨트가 아는 상태만 쓴다(toQueueState)
        vector<D3D12_RESOURCE_BARRIER> _listBarrierScratch; ///< 텍스처 전이 배리어를 모으는 임시 목록(이 리스트의 기록 스레드만 쓴다)
        D3D12_COMMAND_LIST_TYPE        _type;               ///< 리스트가 쌍을 바꿀 때 같은 종류의 풀에서 빌린다
        D3D12CommandListEntry          _entry;              ///< 리스트 전용 커맨드 리스트와 얼로케이터(프레임 스트림은 비어 있다)
        D3D12RecordingState            _ownState;           ///< 리스트의 기록 상태(`_pState` 가 가리킨다. 프레임 스트림은 디바이스의 것을 쓴다)
        uint8                          _bCommandList : 1;   ///< `createCommandList` 가 만든 리스트다(거짓이면 프레임 스트림)
        uint8                          _bEntryDirty  : 1;   ///< 지금 쌍에 이미 기록했다(다음 begin 때 바꾼다)
    };
} // namespace sw
#endif
