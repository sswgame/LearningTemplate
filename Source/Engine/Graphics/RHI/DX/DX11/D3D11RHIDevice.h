/**
 * @file D3D11RHIDevice.h
 * @brief Direct3D 11 RHI 백엔드 디바이스입니다.
 */
#pragma once
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Config/RHIBackend.h"
#include "Engine/Foundation/EnginePlatformHeaders.h"
#include "Engine/Graphics/RHI/Backend/RHIBindlessRegistry.h"
#include "Engine/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Graphics/RHI/Backend/RHILiveCommandListSet.h"
#include "Engine/Graphics/RHI/Backend/RHIReleaseQueue.h"
#include "Engine/Graphics/RHI/Backend/RHISwapChainSet.h"
#include "Engine/Graphics/RHI/Backend/RHITimestampRing.h"
#include "Engine/Graphics/RHI/DX/DX11/D3D11ImmediateContext.h"
#include "Engine/Graphics/RHI/DX/DX11/D3D11RHISwapChain.h"
#include "Engine/Graphics/RHI/DX/DXGIFormatRow.h"
#include "Engine/Graphics/RHI/DX/RHIDxResultCheck.h"
#include "Engine/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIBackendInfo.h"
#include "Engine/Graphics/RHI/RHIBufferSlice.h"
#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Graphics/RHI/RHIRecordingBindings.h"
#include "Engine/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Graphics/RHI/RHITransferTicket.h"
#include "Engine/Graphics/RHI/RHIViewport.h"
#include "Engine/Graphics/RHI/Transfer/RHIStagingBudget.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include <shared_mutex>

#if defined( SW_PLATFORM_WINDOWS )

namespace sw
{
    struct RHIMemoryBudget;

    class D3D11RHICommandContext;

    /**
     * @struct D3D11RecordingState
     * @brief "지금 이 Deferred Context 에 무엇이 바인딩되어 있나" 를 나타냅니다. 기록 스트림마다 있어야 하는 상태입니다.
     * @details D3D12 의 `D3D12RecordingState` 와 같은 역할이다. 리스트마다 자기 Deferred Context 를
     *          소유하는데 이 캐시가 디바이스 전역이면 서로의 바인딩 캐시를 덮어써서, 병렬 기록에서 한 패스의
     *          드로우가 다른 패스의 PSO 와 정점 버퍼로 나간다. 주의: 인자 둘짜리 컨텍스트 생성자는 디바이스의
     *          것을 가리키므로 즉시 컨텍스트 전용이다. 리스트 생성자는 자기 상태(`D3D11RHICommandContext::_ownState`)를 쓴다.
     * @note `OpenGLRecordingState` 는 반대로 디바이스가 소유하는 것이 맞다. GL 은 커맨드 버퍼가
     *       없는 상태 머신이라 실제 상태가 하나뿐이다. 기준은 "리스트마다 하나" 가 아니라
     *       "기록 스트림마다 하나" 다.
     */
    /**
     * @struct D3D11ConstantBufferBindings
     * @brief 스테이지 · 슬롯마다 지금 건 상수 버퍼와 첫 상수입니다(감사 R-4 — 페이지 구간 바인딩의 그림자).
     * @details 같은 (버퍼, 첫 상수)면 다시 걸지 않고, 같은 버퍼를 오프셋만 바꿔 걸 때만 빈 칸을 먼저 건다(`D3D11RHICommandContext::setConstantBuffer`).
     *          버퍼가 건 동안은 컨텍스트가 참조를 쥐어 주소가 다른 버퍼에 다시 쓰이지 않으므로 주소 비교로 충분하다.
     *          컨텍스트 상태가 지워지는 자리(`ClearState` · `ExecuteCommandList( FALSE )` · `FinishCommandList( FALSE )`)에서 `invalidate` 한다 — 빈 칸(nullptr)은 "모름" 이라 늘 건다.
     */
    struct D3D11ConstantBufferBindings
    {
        static constexpr uint32 kStageCount  = 5;   ///< VS · PS · CS · HS · DS
        static constexpr UINT   kWholeBuffer = ~0u; ///< 첫 상수 칸의 "버퍼 전체(`*SetConstantBuffers`)" 값

        ID3D11Buffer* _arrBuffer[kStageCount][D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};
        UINT          _arrFirstConstant[kStageCount][D3D11_COMMONSHADER_CONSTANT_BUFFER_API_SLOT_COUNT]{};

        /** @brief 모든 칸을 "모름" 으로 둡니다. */
        void invalidate() { *this = D3D11ConstantBufferBindings{}; }
    };

    struct D3D11RecordingState
    {
        /**
         * @brief 루트 상수 에뮬레이션(계약 슬롯 b2)의 버퍼입니다(바인드 포인트마다). 기록 스트림마다 따로 있습니다.
         * @details D3D11 에는 루트 상수가 없어 작은 상수 버퍼로 흉내 낸다. 이것이 디바이스 전역이면
         *          병렬로 기록하는 두 패스가 같은 버퍼를 번갈아 덮어써서, 한쪽 패스의 드로우가 다른 패스의 월드 행렬로 그려진다.
         */
        Microsoft::WRL::ComPtr<ID3D11Buffer> _arrRootConstantCb[RHIRecordingBindings::kBindPointCount];

        RHIPipelineStateHandle _boundNativeGraphicsPSO{ 0 };  ///< 네이티브에 셰이더 · 렌더 상태를 건 그래픽스 PSO(0 이면 모름)
        RHIPipelineStateHandle _boundNativeComputePSO{ 0 };   ///< 네이티브에 셰이더를 건 컴퓨트 PSO(0 이면 모름)
        uint64                 _pixelSRVMask{ 0 };            ///< PS 에 무언가 걸린 t 슬롯 비트
        uint32                 _nativeContextSerialSeen{ 0 }; ///< 즉시 컨텍스트 상태가 마지막으로 본 `D3D11RHIDevice::_nativeContextSerial`(바깥 코드가 컨텍스트를 만지면 다시 건다)
        /**
         * @brief CS UAV 슬롯마다 지금 바인딩되어 있는 버퍼입니다(0이면 없음).
         * @details D3D11 은 같은 리소스를 출력(UAV)과 입력(SRV)에 동시에 바인딩할 수 없다. UAV 를 해제하지 않으면
         *          런타임이 SRV 쪽을 조용히 NULL 로 강제한다(경고만 나온다). 그래서 어느 슬롯에
         *          어떤 버퍼가 바인딩되어 있는지 기록해 두고, transitionBuffer 가 읽기 상태로 돌릴 때 해제한다.
         */
        RHIBufferHandle _arrComputeUAVBuffer[D3D11_PS_CS_UAV_REGISTER_COUNT]{};
        /// @brief 지금 건 렌더 타깃 수입니다(`beginRenderPass`). 픽셀 셰이더 UAV 는 렌더 타깃 칸 뒤에만 걸린다(`bindGraphicsUAV` — UAVStartSlot >= 렌더 타깃 수).
        uint32 _boundRenderTargetCount{ 0 };
        /**
         * @brief PS SRV 슬롯마다 지금 바인딩되어 있는 텍스처입니다(0이면 없음이거나 버퍼).
         * @details 같은 리소스를 입력(SRV)과 출력(RTV, DSV)에 동시에 바인딩하면 `OMSetRenderTargets` 가 SRV 를 NULL 로 강제하고 경고만 낸다.
         *          `prepareTextureForRenderTarget` 가 이 테이블을 보고 그 텍스처가 바인딩된 슬롯만 해제한다(언리얼 D3D11 RHI 의
         *          `ConditionalClearShaderResource` 에 해당한다).
         */
        RHITextureHandle _arrPixelSRVTexture[RHIShaderSlots::kShaderResourceCount]{};
        /// @brief 스테이지 · 슬롯마다 건 상수 버퍼의 그림자입니다(`D3D11ConstantBufferBindings`).
        D3D11ConstantBufferBindings _constantBuffers;
    };
} // namespace sw

namespace sw
{
    /**
     * @class D3D11RHIDevice
     * @brief Direct3D 11 그래픽스 디바이스 구현입니다.
     */
    class D3D11RHIDevice : public IRHIDevice
    {
        friend class D3D11RHICommandContext;

    public:
        // ------------------------------------------------------------------------------
        // 1) 수명: 디바이스, 스왑체인, 프레임
        // ------------------------------------------------------------------------------
        /** @brief 빈 D3D11 디바이스를 만듭니다. */
        /** @brief @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다). */
        explicit D3D11RHIDevice( uint32 deviceGeneration );
        /** @brief D3D11 자원을 해제합니다. */
        ~D3D11RHIDevice() override;

        /** @brief Direct3D 11 디바이스와 스왑체인(백버퍼 RTV 포함)을 만듭니다. */
        [[nodiscard]] bool initializeInternal( const RHIDeviceDesc& deviceDesc ) override;

        /** @brief D3D11 자원을 해제합니다. */
        void shutdownInternal() override;

        /** @brief 종료 3단계입니다. 프레임 스트림 컨텍스트를 해제하고 살아 있는 커맨드 리스트를 분리합니다. */
        void detachCommandRecordingInternal() override;

        /** @brief 스왑체인 백버퍼를 새 크기로 다시 만듭니다. */
        void resizeInternal( RHILogicalExtent extent ) override;
        /** @brief 이미지를 실제 크기로 만들고 DXGI 가 창에 맞춰 늘려 보인다 — 개발 강제 회전을 받는다. */
        [[nodiscard]] bool supportsForcedSurfaceTransform() const override { return true; }
        /** @brief DXGI 는 스왑체인 포맷 · 색 공간을 모니터 능력과 따로 정한다. 그래서 개발 강제 HDR 출력을 받는다. */
        [[nodiscard]] bool supportsForcedHDROutput() const override { return true; }
    #if !defined( SW_SHIPPING )
        void setForcedHDROutputInternal( bool bForced ) override { _swapChain.setForcedHDROutput( bForced ); }
    #endif
        [[nodiscard]] bool setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata ) override;
        [[nodiscard]] bool setDisplayMetadataInternal( const RHIDisplayMetadata& metadata ) override { return _swapChain.setDisplayMetadata( metadata ); }

        [[nodiscard]] IRHISwapChain* createSwapChainInternal( const RHISwapChainDesc& desc ) override;
        void                         resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) override;
        void                         destroySwapChainInternal( IRHISwapChain& swapChain ) override;
        [[nodiscard]] bool           acquireSwapChainImageInternal( IRHISwapChain& swapChain ) override { return useSwapChain( &swapChain ).getBackBufferRTV() != nullptr; }

        /** @brief 프레임을 엽니다(타임스탬프, 백버퍼 RTV 재취득, 정적 샘플러). 백버퍼 클리어는 beginRenderPass(`kRHIBackBufferTexture`)가 합니다. */
        void beginFrameInternal() override;
    #if !defined( SW_SHIPPING )
        void collectBindlessOccupancy( RHIBindlessSpaceOccupancy& out ) const override;
    #endif

        /** @brief 프레임을 닫고 Present 합니다(bPresent=false 면 Present 를 생략합니다). */
        void endFrameInternal( bool vsync, bool bPresent ) override;

        void               setTimestampEnabled( bool bEnabled ) override { _bTimestampEnabled.store( bEnabled ? SW_TRUE : SW_FALSE, std::memory_order_relaxed ); }
        uint32             getTimestampSlotCount() const override;
        [[nodiscard]] bool readTimestamps( RHITimestampFrame& outFrame ) override;
        [[nodiscard]] bool readGPUClockNanos( int64& outGPUNanos ) override;
        bool               isGPUClockReadCheap() const override { return false; }
        /**
         * @brief 커맨드 리스트가 자기 Deferred Context 에 타임스탬프를 기록합니다.
         * @details 슬롯 번호는 패스 인덱스로 고정이라 쿼리 객체 하나를 두 컨텍스트가 건드릴 일이 없다.
         *          D3D11 이 금지하는 것이 바로 그 경우다.
         */
        void writeTimestampSlot( ID3D11DeviceContext* pContext, uint32 slotIndex );
        /** @brief D3D11 디버그 레이어의 CORRUPTION/ERROR 메시지를 로그로 비웁니다(배포가 아닌 구성에서 레이어를 켠 실행, 프레임 끝). */
        void flushDebugMessages( const utf8* pStage );

        /** @brief 프레임 스트림 컨텍스트(즉시 컨텍스트)입니다. 백버퍼 패스와 Present 가 여기에 기록합니다. */
        IRHICommandContext* getFrameStreamContext() override;

        /** @brief GPU 가 유휴 상태가 될 때까지 기다린 뒤 해제 큐를 비웁니다. */
        bool waitIdleInternal() override;

        /**
         * @brief 장치 제거를 흉내 냅니다(개발 명령 `rhi.removeDevice`). D3D11 에는 `RemoveDevice` 가 없어 첫 `DXGI_ERROR_DEVICE_REMOVED` 를 본 뒤의 상태(전송 손실 표시)만 만듭니다.
         * @details 그 뒤의 전송 제출은 진입에서 `Rejected` 이다. GPU 는 실제로 살아 있어 프레임 · 대기는 계속 돈다(Vulkan 과 같은 한계).
         */
        bool debugRemoveDevice() override;
        /** @brief 장치 손실 표시를 든 전송 시리얼입니다(`IRHIDevice::isDeviceLost` 가 읽는다). */
        /**
         * @brief 런타임에 장치 제거 이유(`GetDeviceRemovedReason`)를 묻고, 제거됐으면 전송 손실로 표시합니다(`RHITransferSerials::markLost`). 어느 스레드에서나 부릅니다.
         * @details DXGI_ERROR_DEVICE_REMOVED · DEVICE_RESET · DEVICE_HUNG 등 제거 이유가 실패인 모든 경우가 이 한 곳으로 표시된다 — 호출 결과를 보는 자리마다 따로 표시하면 빠뜨린 자리의 티켓이
         *          손실 뒤에도 `Pending` 으로 남는다. 장치가 없으면 false 입니다.
         */
        bool isDeviceRemoved();
        /**
         * @brief 장치를 잃었으면 true 입니다(이미 표시했거나 `isDeviceRemoved` — 드라이버에 묻는다). 전송 제출 함수가 진입에서 보고 `Rejected` 를 돌려줍니다(계약 2).
         * @details 표시만 읽는 공용 질의는 `IRHIDevice::isDeviceLost` 다. 이름을 가른 까닭은 이쪽이 `GetDeviceRemovedReason` 을 부르고 처음 보면 손실을 표시하기 때문이다.
         */
        bool pollDeviceLost();

        /** @brief DXGI `QueryVideoMemoryInfo` 로 이 프로세스의 사용량(로컬과 비로컬)과 로컬 예산을 채웁니다. 어댑터를 찾지 못하면 false 입니다. */
        [[nodiscard]] bool queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget ) override;

        /** @brief 백엔드 종류(DirectX11)를 반환합니다. */
        RHIBackend getBackendType() const override { return RHIBackend::DirectX11; }
        /**
         * @brief 정적 샘플러 세트를 컨텍스트의 VS · PS 슬롯 s9..s15 에 바인딩합니다.
         * @details 즉시 컨텍스트는 초기화, 리사이즈(ClearState 뒤), beginFrame 에서, 지연 컨텍스트는 beginCommandList 마다 부른다.
         *          FinishCommandList 와 ClearState 가 컨텍스트 상태를 비우기 때문이다. 엔진 슬롯 결합 샘플러(s0..s3)는 bindTextureParameter 가 바인딩한다. 정점 · 픽셀 셰이더 둘 다에 건다.
         */
        void bindStaticSamplers( ID3D11DeviceContext* pContext ) const;
        /** @brief 스왑체인이 만든 백버퍼 포맷입니다. 백버퍼 PSO 의 렌더 타깃 포맷이 여기서 나옵니다. */
        RHIFormat     getBackBufferFormat() const override { return _swapChain.isValid() ? _swapChain.getFormat() : _backBufferFormat; }
        RHIColorSpace getBackBufferColorSpace() const override { return _swapChain.getColorSpace(); }
        void          refreshDisplayOutputSupport() override { _swapChain.refreshDisplayOutputSupport(); }

        /** @brief VS 가 GPUScene 인스턴스 버퍼를 구조 버퍼 SRV(g_SwInstances, t4)로 읽을 수 있어 true 입니다. */
        bool supportsInstancedSceneDraw() const override { return true; }

        /** @brief 텍스처 · 버퍼 등록 표의 그 자리에 핸들이 있으면 true 입니다(DX11 은 인덱스를 슬롯 바인딩으로 흉내 낸다). */
        bool isBindlessIndexLive( RHIBindlessIndexSpace space, RHIDescriptorIndex index ) const override;

        /**
         * @brief 병렬 커맨드 기록 지원 여부를 런타임에 반영해 반환합니다.
         * @details 리스트마다 자기 Deferred Context 를 소유하므로 구조적으로는 병렬 기록이 가능하다.
         *          하지만 드라이버가 커맨드 리스트를 네이티브로 지원하지 않으면 D3D11 런타임이 소프트웨어로
         *          에뮬레이션해서 병렬화 이득보다 오버헤드가 커진다. 그래서 정적 테이블을 그대로 쓰지 않고
         *          `D3D11_FEATURE_THREADING` 조회 결과로 이 항목만 덮어쓴다.
         */
        RHICapabilities getCapabilities() const override
        {
            RHICapabilities caps            = RHIAvailability::query( RHIBackend::DirectX11 );
            caps._bParallelCommandRecording = _bDriverCommandLists != SW_FALSE ? 1u : 0u;
            caps._displayOutputSupport      = _swapChain.getDisplayOutputSupport()._mask;
            caps._displayMaxLuminanceNits   = _swapChain.getDisplayOutputSupport()._maxLuminanceNits;
            return caps;
        }

        /** @brief DXGI 에 대응이 있는 형식은 FL11 이 샘플링을 보장합니다(ASTC · ETC2 는 대응이 없다). */
        bool supportsTextureFormat( RHIFormat format ) const override { return DXGIFormatRow::toNative( format ) != DXGI_FORMAT_UNKNOWN; }

        /** @brief 백엔드 이름을 반환합니다. */
        const utf8* getBackendName() const override { return "Direct3D 11"; }

        /** @brief 즉시 컨텍스트가 있는지 답합니다. MakeCurrent 가 없어 바인딩할 것은 없습니다. 다른 스레드와의 직렬화는 `D3D11ImmediateContext` 가 맡습니다. */
        [[nodiscard]] bool bindGraphicsContext() override;
        /** @brief MakeCurrent 가 없어 놓을 것이 없습니다. 소유 스레드를 바꾸는 것은 부르는 쪽(RenderThread)의 순서가 정합니다. */
        void unbindGraphicsContext() override {}
        /** @brief 즉시 컨텍스트는 소유 스레드 하나에서만 씁니다. */
        bool requiresExclusiveContextThread() const override { return true; }
        /** @brief 커맨드 리스트를 만듭니다. 리스트마다 자기 Deferred Context 를 가집니다. */
        unique_ptr<IRHICommandList> createCommandList() override;

        /** @brief 커맨드 리스트를 즉시 컨텍스트의 현재 위치에서 실행합니다(ExecuteCommandList). */
        void executeCommandListInternal( IRHICommandList* pCmdList ) override;

        /** @brief 살아 있는 커맨드 리스트를 등록합니다(소유하지 않는 참조). */
        void registerCommandList( D3D11RHICommandContext* pCmdList );
        /** @brief 등록을 해제합니다. */
        void unregisterCommandList( D3D11RHICommandContext* pCmdList );

    private:
        /**
         * @class UploadStaging
         * @brief 큰 업로드 하나가 쓰는 스테이징 텍스처와, 그것이 업로드 스테이징 예산(`_uploadStagingBudget`)에서 잡은 바이트입니다. 옮길 수만 있습니다.
         * @details 전송 큐 항목(`TransferFence`)이 GPU 가 복사를 끝낼 때까지 쥐고, 소멸자가 예산과 GPU 메모리 추적기(Staging)를 돌려준다. 제출 도중의 이른 반환도
         *          같은 소멸자로 돌려주므로 예산이 새는 길이 없다.
         */
        class UploadStaging
        {
        public:
            /** @brief 아무것도 잡지 않은 값입니다(`isReserved() == false`). */
            UploadStaging();
            /** @brief @p device 의 예산에서 이미 잡은 @p bytes 를 맡습니다. `allocateUploadStaging` 만 부릅니다. */
            UploadStaging( D3D11RHIDevice& device, uint64 bytes );
            ~UploadStaging();
            UploadStaging( UploadStaging&& other ) noexcept;
            UploadStaging& operator=( UploadStaging&& other ) noexcept;
            UploadStaging( const UploadStaging& )            = delete;
            UploadStaging& operator=( const UploadStaging& ) = delete;

            /** @brief 예산을 잡았으면 true 입니다. */
            bool isReserved() const { return _pDevice != nullptr; }
            /**
             * @brief 만든 스테이징 텍스처를 맡기고 GPU 메모리 추적기의 Staging 에 @p sourceBytes 로 올립니다. `isReserved()` 일 때 한 번만 부릅니다.
             * @details 예산에서 잡은 바이트와 다를 수 있다 — 예산보다 큰 업로드는 예산 전부를 잡고 추적기에는 제 크기로 오른다.
             */
            void             attachTexture( Microsoft::WRL::ComPtr<ID3D11Texture2D> texture, uint64 sourceBytes );
            ID3D11Texture2D* getTexture() const { return _texture.Get(); }

        private:
            /** @brief 텍스처를 추적기에서 내리고 놓은 뒤 예산을 돌려줍니다. 비어 있으면 아무것도 하지 않습니다. */
            void release();

        private:
            Microsoft::WRL::ComPtr<ID3D11Texture2D> _texture;
            D3D11RHIDevice*                         _pDevice;
            uint64                                  _bytes;
        };

        /// @brief 전송 큐 항목 하나입니다. 완료를 알리는 이벤트 쿼리와, 스테이징으로 올린 업로드면 그 스테이징(전송이 끝나 큐에서 빠질 때 놓인다)입니다.
        struct TransferFence
        {
            Microsoft::WRL::ComPtr<ID3D11Query> _query;
            UploadStaging                       _staging;
        };

        /// @brief 버퍼와 그 SRV 입니다. SRV 는 셰이더가 버퍼로 읽는 것(구조 버퍼와 인다이렉트 인자 버퍼)에만 있습니다.
        struct BufferRecord
        {
            Microsoft::WRL::ComPtr<ID3D11Buffer>             _buffer;
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> _srv;
        };

        /// @brief 텍스처와 그 뷰(SRV, RTV, UAV)입니다.
        struct TextureRecord
        {
            Microsoft::WRL::ComPtr<ID3D11Texture2D>          _texture;
            Microsoft::WRL::ComPtr<ID3D11RenderTargetView>   _rtv;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilView>   _dsv;
            Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> _srv;
            /// @brief (밉, 면) 마다의 RTV 와 DSV 입니다(칸 `mip * _arraySize + slice` — 다운샘플 체인이 밉 하나에 그린다, R-10). 하나뿐이면 비어 있고 `_rtv` 와 `_dsv` 를 씁니다(둘은 항상 (0, 0) 입니다).
            vector<Microsoft::WRL::ComPtr<ID3D11RenderTargetView>> _listSliceRTV;
            vector<Microsoft::WRL::ComPtr<ID3D11DepthStencilView>> _listSliceDSV;
            uint32                                                 _width;
            uint32                                                 _height;
            uint32                                                 _arraySize; ///< 면 수
            uint32                                                 _mipLevels; ///< 밉 수
            RHITextureDimension                                    _dimension;
            /// @brief 이 텍스처에 마지막으로 제출한 쓰기 전송(업로드)의 시리얼입니다. 0 이면 전송한 적이 없습니다. bindless 등록이 이 전송이 끝났는지 확인합니다(`RHITransferSerials::isFirstUploadComplete`).
            RHITextureTransferSerials _transferSerials;
            uint8                     _bDepth   : 1;
            [[maybe_unused]] uint8    _reserved : 7;
            /** @brief 빈 텍스처 레코드로 만듭니다. */
            TextureRecord()
                : _listSliceRTV{}
                , _listSliceDSV{}
                , _width{ 0 }
                , _height{ 0 }
                , _arraySize{ 1 }
                , _mipLevels{ 1 }
                , _dimension{ RHITextureDimension::Texture2D }
                , _bDepth{ SW_FALSE }
                , _reserved{ 0 } {}

            /** @brief 밉 하나의 크기입니다. */
            RHIPhysicalExtent getMipExtent( uint32 mip ) const { return RHIPhysicalExtent{ MathUtil::max( _width >> mip, 1u ), MathUtil::max( _height >> mip, 1u ) }; }
            /** @brief (밉 `mip`, 면 `slice`) 의 RTV 입니다. 없으면 nullptr 입니다. */
            ID3D11RenderTargetView* findSliceRTV( uint32 slice, uint32 mip ) const
            {
                if ( _listSliceRTV.empty() )
                    return ( slice == 0 && mip == 0 ) ? _rtv.Get() : nullptr;
                const size_t viewIndex = static_cast<size_t>( mip ) * _arraySize + slice;
                return ( slice < _arraySize && viewIndex < _listSliceRTV.size() ) ? _listSliceRTV[viewIndex].Get() : nullptr;
            }
            /** @brief (밉 `mip`, 면 `slice`) 의 DSV 입니다. 없으면 nullptr 입니다. */
            ID3D11DepthStencilView* findSliceDSV( uint32 slice, uint32 mip ) const
            {
                if ( _listSliceDSV.empty() )
                    return ( slice == 0 && mip == 0 ) ? _dsv.Get() : nullptr;
                const size_t viewIndex = static_cast<size_t>( mip ) * _arraySize + slice;
                return ( slice < _arraySize && viewIndex < _listSliceDSV.size() ) ? _listSliceDSV[viewIndex].Get() : nullptr;
            }
        };

        /** @brief setComputeRootConstants 의 실제 용량(dword)입니다. 네 백엔드 공통 안전값은
         *         shaderslot::kRootConstantDwords(DX12 와 Vulkan 의 루트 상수, 푸시 상수 크기)입니다. */

        /// @brief VS/PS 와 래스터, 블렌드, 깊이 상태 묶음입니다.
        struct D3D11PipelineStateRecord
        {
            Microsoft::WRL::ComPtr<ID3D11VertexShader>      _vs;
            Microsoft::WRL::ComPtr<ID3D11PixelShader>       _ps;
            Microsoft::WRL::ComPtr<ID3D11ComputeShader>     _cs;
            Microsoft::WRL::ComPtr<ID3D11GeometryShader>    _gs;
            Microsoft::WRL::ComPtr<ID3D11HullShader>        _hs;
            Microsoft::WRL::ComPtr<ID3D11DomainShader>      _ds;
            D3D11_PRIMITIVE_TOPOLOGY                        _topology{ D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST };
            Microsoft::WRL::ComPtr<ID3D11InputLayout>       _inputLayout;  ///< 셰이더가 읽는 속성만 담는다. 정점 입력이 없는 셰이더는 비어 있다(nullptr)
            RHIVertexLayout                                 _vertexLayout; ///< 셰이더가 읽는 정점 버퍼 슬롯과 입력을 지은 메시 정점 형식(드로우가 `RHIGeometryBindings::bindVertexBuffersForDraw` 에 넘긴다)
            Microsoft::WRL::ComPtr<ID3D11RasterizerState>   _rasterizerState;
            Microsoft::WRL::ComPtr<ID3D11BlendState>        _blendState;
            Microsoft::WRL::ComPtr<ID3D11DepthStencilState> _depthStencilState;
            uint8                                           _stencilRef{ 0 }; ///< 깊이 · 스텐실 상태를 걸 때 함께 넘긴다
        };

        /**
         * @struct D3D11TimestampFrame
         * @brief 프레임 하나분의 타임스탬프 쿼리 묶음입니다.
         * @details D3D11 은 틱을 초로 바꿀 주파수를 disjoint 쿼리로만 준다. 그 구간 안에서 GPU
         *          클럭이 바뀌었으면 `Disjoint` 가 서고, 그 프레임 값은 통째로 버려야 한다.
         */
        struct D3D11TimestampFrame
        {
            Microsoft::WRL::ComPtr<ID3D11Query> _disjoint;
            Microsoft::WRL::ComPtr<ID3D11Query> _arrQuery[constant::render::kMaxGPUTimestampSlot];
        };

        /// @brief 읽기 하나가 들고 있는 것입니다. 복사한 스테이징 텍스처와, 결과 바이트를 꺼낼 때 필요한 배치입니다(`takeTextureReadback` 이 쿼리가 지난 뒤 기다리는 `Map` 으로 읽습니다).
        struct TextureReadbackRecord
        {
            Microsoft::WRL::ComPtr<ID3D11Texture2D> _staging;
            uint32                                  _width{ 0 };
            uint32                                  _height{ 0 };
            uint32                                  _rowBytes{ 0 };
            uint32                                  _sizeBytes{ 0 };
            uint8                                   _bDepth{ SW_FALSE };
        };

    protected:
        // 네이티브 핸들 getter 는 기반처럼 보호 구역이다 — 바깥은 종류 확인이 든 `IRHIDevice::queryNativeHandles` · `tryGetNativeTexturePointer` 로만 읽는다.
        /** @brief ID3D11Device 포인터를 반환합니다. */
        void* getNativeDevice() const override { return _device.Get(); }

        /** @brief D3D11 은 커맨드 큐 객체가 없어 nullptr 을 반환합니다. */
        void* getNativeCommandQueue() const override { return nullptr; }

        /** @brief 네이티브 텍스처 포인터(ID3D11Texture2D*)를 반환합니다. */
        void* getNativeTexturePointer( RHITextureHandle texture ) const override;
        /** @brief 즉시 컨텍스트의 임계 구역을 쥔 채 @p visitor 를 부릅니다. 그 안의 여러 호출은 다른 스레드의 전송 · 폴링 묶음과 섞이지 않습니다. */
        void withNativeContextInternal( const RHINativeContextVisitor& visitor ) const override;
        /** @brief 프레임 스트림과 같은 포인터(호출마다 런타임 보호)입니다. `withNativeContextInternal` 을 재정의하므로 밖으로 나가지 않습니다. */
        void* getNativeContext() const override { return _immediateContext.getPerCallProtected(); }

    private:
        /** @brief 쿼리 묶음을 한 번만 만듭니다. 만들지 못하면 이 백엔드는 타임스탬프를 보고하지 않습니다. */
        void ensureTimestampResources();
        /** @brief 다시 쓰기 직전의 묶음에서 결과를 마이크로초로 변환합니다(기다리지 않습니다). */
        void collectTimestampsForSlot();
        /**
         * @brief 방금 끝낸 프레임에 완료 쿼리를 내고, GPU 가 지난 프레임까지의 `enqueueGPURelease` 콜백을 부릅니다(`endFrame` 이 부릅니다).
         * @details 링이 가득 차면(프레임 `kMaxFrameCountInFlight` 개가 GPU 에 남음) 가장 오래된 프레임이 끝날 때까지 기다린다 — DX12 · Vulkan 의 링 슬롯 대기와 같다.
         *          기다리지 않으면 Present 를 하지 않는 반복(오프스크린)에서 GPU 가 얼마든지 뒤처져 "GPU 가 끝난 뒤" 라는 콜백의 약속이 깨진다.
         */
        void retireFrameOnGPU();

        /**
         * @brief 장치 손실을 전송 시리얼에 표시합니다(`RHITransferSerials::markLost`). 처음 표시한 호출만 원인을 로그로 남긴다 — 손실 뒤의 모든 호출이 같은 줄을 되풀이하지 않게 한다.
         * @details 실제 손실을 표시하는 자리는 이 함수 하나다(`isDeviceRemoved` · `reportQueryFailure` · Present 실패가 부른다). `debugRemoveDevice` 만 시험용이라 로그를 경고로 남기려 직접 표시한다.
         */
        void markDeviceLost( const utf8* pCause, HRESULT hr );
        /**
         * @brief `GetData` 가 실패했을 때 부릅니다. 쿼리를 읽지 못하면 GPU 가 어디까지 왔는지 볼 수 없으므로, 제거 이유를 묻고(`isDeviceRemoved`) 제거가 아니어도 손실로 표시합니다.
         * @details 호출 쪽은 이 쿼리를 "끝남" 으로 취급해 대기 루프를 끝낸다(손실 뒤의 대기는 GPU 를 기다리지 않는다). 표시가 없으면 폴링 쪽 티켓이 `Pending` 으로 남는다.
         */
        void reportQueryFailure( HRESULT hr, const utf8* pStage );
        /** @brief 이벤트 쿼리를 한 번 묻습니다. 아직이면 false, 끝났거나 읽지 못하면(장치 제거 · 손실 표시) true 입니다. */
        bool isEventQueryDone( const D3D11ImmediateContext::ScopedLock& context, ID3D11Query* pQuery, UINT getDataFlags );
        /** @brief GPU 가 이벤트 쿼리를 지날 때까지 묻습니다. 시한 안에 지났거나 읽지 못했으면 true, 시한을 넘기면 false 입니다. */
        bool waitForEventQuery( const D3D11ImmediateContext::ScopedLock& context, ID3D11Query* pQuery, uint32 timeoutMilliseconds );

        /**
         * @brief 업로드 스테이징 예산에서 @p bytes 를 잡습니다. 모자라면 끝난 전송을 한 번 모은 뒤(즉시 컨텍스트 잠금을 잠깐 잡는다) 다시 잡습니다.
         * @details 예산보다 큰 @p bytes 는 예산 전부를 잡는다 — 복사 중인 다른 업로드가 하나도 없을 때만 들어가고, 들어간 동안 다른 업로드는 `Busy` 다.
         *          그런 한 장의 상한은 링을 쓰는 백엔드와 같은 `_stagingSoloMaxBytes` 이고 부르는 쪽(`submitStagedUpload`)이 넘는 것을 `Rejected` 로 거른다. 메모리 최고점은 max(예산, 가장 큰 업로드 하나)다.
         *          못 받은 그런 업로드는 예약을 남겨 작은 업로드가 잠깐 `Busy` 가 되어 굶지 않는다(`RHIStagingBudget::tryReserve`, GL · Vulkan 의 단독 구간과 같은 규칙).
         * @return 그래도 모자라면 빈 값입니다 — 앞선 업로드를 GPU 가 끝내면 생기므로 부르는 쪽은 `Busy` 를 돌려준다.
         */
        [[nodiscard]] UploadStaging allocateUploadStaging( uint64 bytes );

        /** @brief 전송 하나의 완료를 알릴 이벤트 쿼리를 풀에서 꺼내거나 만듭니다. 풀은 즉시 컨텍스트 잠금이 지키므로 가드를 받습니다. 못 만들면 nullptr 입니다(이유는 로그). */
        Microsoft::WRL::ComPtr<ID3D11Query> acquireTransferQuery( const D3D11ImmediateContext::ScopedLock& context );
        /**
         * @brief 방금 낸 전송 뒤에 이벤트 쿼리를 끝으로 달고 시리얼을 발급합니다. 전송 명령을 낸 그 가드로, 명령 직후에 부릅니다(시리얼은 제출 순서대로 같은 락 안에서 매긴다).
         * @param staging 스테이징으로 올린 업로드면 그 스테이징입니다. 전송이 끝날 때까지 큐 항목이 쥡니다.
         * @return 발급한 시리얼입니다.
         */
        uint64 endTransfer( const D3D11ImmediateContext::ScopedLock& context, Microsoft::WRL::ComPtr<ID3D11Query> query, UploadStaging staging = UploadStaging{} );
        /** @brief 앞에서부터 끝난 전송을 풀로 돌려주고 워터마크를 올립니다. `GetData`(플래그 0)가 GPU 에 내보내되 기다리지 않습니다. */
        void retireFinishedTransfers( const D3D11ImmediateContext::ScopedLock& context );

        // ------------------------------------------------------------------------------
        // bindless 레지스트리 접근자. 락을 여기 한 곳에 모아 둔다.
        // 커맨드 기록(병렬 가능)이 인덱스로 읽고, register/unregister 가 push_back 으로 재할당하므로
        // 원시 vector 를 직접 인덱싱하면 기록 스레드가 쓰레기를 읽는다. 읽기는 공유 락이라 병렬
        // 기록끼리는 서로를 막지 않는다.
        // ------------------------------------------------------------------------------
        /** @brief 인덱스의 버퍼 핸들입니다. 범위 밖이면 0 입니다. */
        RHIBufferHandle bindlessBufferAt( RHIBufferSRVIndex index ) const;
        /** @brief 인덱스의 버퍼와 구간입니다(구간 등록이 아니면 오프셋 · 크기 0 — 버퍼 전체). 범위 밖이면 빈 구간입니다. */
        RHIBufferSlice bindlessBufferSliceAt( RHIBufferSRVIndex index ) const;
        /** @brief 인덱스의 텍스처 핸들입니다. 범위 밖이면 0 입니다. */
        RHITextureHandle bindlessTextureAt( RHITextureSRVIndex index ) const;
        /** @brief 인덱스의 UAV 입니다(참조를 하나 올려 반환합니다). 범위 밖이면 nullptr 입니다. */
        Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> bindlessUAVAt( RHIUnorderedAccessIndex index ) const;
        /** @brief UAV 인덱스가 가리키는 원본 버퍼 핸들입니다(없으면 0). SRV/UAV 해저드를 해소할 때 씁니다. */
        RHIBufferHandle uavSourceBufferAt( RHIUnorderedAccessIndex index ) const;

        /** @brief 즉시 컨텍스트의 네이티브 상태가 지워졌습니다 — 프레임 스트림이 건 것을 다시 걸게 합니다. */
        void invalidateFrameStreamState();
        /** @brief 이 기록 스트림 · 바인드 포인트의 루트 상수 CB 를 확보합니다(없으면 만듭니다). */
        [[nodiscard]] bool ensureRootConstantCb( D3D11RecordingState& state, RHIBindPoint point );
        /** @brief 불투명 버퍼 핸들로 ID3D11Buffer 를 찾습니다. */
        ID3D11Buffer* resolveBuffer( RHIBufferHandle handle ) const;
        /**
         * @brief 불투명 버퍼 핸들의 SRV 입니다(없으면 nullptr). 락 없이 읽습니다. 레코드는 핸들 테이블의 슬롯에 있어 위치가 바뀌지 않습니다.
         * @note 버퍼를 지우는 일(`destroyBuffer`)이 기록과 겹치면 안 됩니다. 다른 스레드는 `IRHIDevice::releaseHandle` 로 해제합니다.
         */
        ID3D11ShaderResourceView* resolveBufferSRV( RHIBufferHandle handle ) const;
        /**
         * @brief 버퍼(와 있으면 SRV)를 핸들 테이블에 넣고 핸들을 반환합니다. GPU 메모리 추적기의 Buffer 항목에 크기(`ByteWidth`)를 올리는 유일한 지점입니다.
         * @details SRV 는 넣기 전에 레코드에 싣는다. 넣은 뒤에 붙이면 다른 스레드가 SRV 없는 레코드를 볼 수 있다.
         */
        RHIBufferHandle storeBuffer( Microsoft::WRL::ComPtr<ID3D11Buffer> buffer, Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv = nullptr );
        /**
         * @brief 버퍼에 `srvDesc` 로 SRV 를 만들어 버퍼와 함께 핸들 테이블에 넣습니다. SRV 를 만들지 못하면 버퍼만 넣습니다.
         * @details 구조 버퍼와 인다이렉트 인자 버퍼 생성이 함께 쓴다(뷰 설명만 다르다).
         */
        RHIBufferHandle storeBufferWithSRV( Microsoft::WRL::ComPtr<ID3D11Buffer> buffer, const D3D11_SHADER_RESOURCE_VIEW_DESC& srvDesc );
        /** @brief 불투명 텍스처 핸들로 TextureRecord 를 찾습니다. */
        TextureRecord*       resolveTexture( RHITextureHandle handle );
        const TextureRecord* resolveTexture( RHITextureHandle handle ) const;
        /**
         * @brief TextureRecord 를 핸들 테이블에 넣고 핸들을 반환합니다. GPU 메모리 추적기에 `desc` 의 항목과 논리 크기를 올리는 유일한 지점입니다.
         * @details D3D11 에는 할당 크기를 물을 API 가 없어 서술로 계산한 논리 크기를 기록한다(추적기 기준은 Logical).
         */
        RHITextureHandle storeTexture( TextureRecord record );
        /**
         * @brief 큰 업로드 하나를 스테이징 텍스처로 올립니다. 소스 복사는 즉시 컨텍스트 잠금 밖에서, 잠금 안에서는 복사 명령과 끝을 알리는 쿼리만 냅니다.
         * @details 스테이징(대상과 같은 포맷, @p width × @p height, 밉 @p mipCount 개)은 장치(`ID3D11Device`, 스레드 안전)가 초기 데이터로 만든다 — 그 생성이 소스를
         *          복사한다(계약 1). 그 뒤 잠금 하나 안에서 스테이징의 밉 i 를 대상의 서브리소스 `firstDestinationSubresource + i` 의 (`destinationX`, `destinationY`) 로
         *          `CopySubresourceRegion` 하고 이벤트 쿼리를 단다. 즉시 컨텍스트 큐에 순서대로 들어가므로 `UpdateSubresource` 와 같은 순서 계약(계약 3)을 지킨다.
         * @param pCaller 로그에 남길 제출 함수 이름입니다.
         * @param pArrInitialData 스테이징 밉마다 하나(@p mipCount 개)입니다. `SysMemSlicePitch` 의 합이 예산에서 잡는 바이트입니다(예산보다 크면 예산 전부, `allocateUploadStaging`).
         * @return 생성 실패는 `Rejected`(이유는 로그), 예산이 지금 차 있으면 `Busy`, 받으면 `Accepted` 이고 @p record 의 마지막 전송 시리얼을 올립니다.
         */
        [[nodiscard]] RHITransferSubmit submitStagedUpload( const utf8* pCaller, TextureRecord& record, UINT width, UINT height, UINT mipCount,
                                                            const D3D11_SUBRESOURCE_DATA* pArrInitialData, UINT firstDestinationSubresource, UINT destinationX,
                                                            UINT destinationY );

        /**
         * @brief 렌더 패스가 고른 스왑체인(`RHIRenderPassInfo::_pSwapChain`)을 이 백엔드의 것으로 풉니다. nullptr 은 메인 창입니다.
         * @details 다른 창은 이 프레임에 처음 쓰일 때 백버퍼를 잡고(FLIP_DISCARD 라 매 프레임 다시 잡는다) `endFrame` 의 표시 목록에 오른다.
         */
        D3D11RHISwapChain& useSwapChain( IRHISwapChain* pSwapChain );
        /** @brief 백버퍼를 가리키는 참조(RTV · 컨텍스트 바인딩 · 기록이 끝난 커맨드 리스트)를 모두 놓고 크기를 바꿉니다. */
        void resizeSwapChainBuffers( D3D11RHISwapChain& swapChain, const RHISurfaceRotation& rotation );
        /** @brief 백버퍼를 가리키는 참조(RTV · 컨텍스트 바인딩 · 기록이 끝난 커맨드 리스트)를 모두 놓습니다 — `ResizeBuffers` 앞(크기 · 색 공간 바꿈 공통). */
        void releaseSwapChainReferences( D3D11RHISwapChain& swapChain );

    private:
        // ------------------------------------------------------------------------------
        // 자원: 생성 · 전송 · bindless(공통 입구는 `IRHIDevice`, 여기는 백엔드 몸)
        // ------------------------------------------------------------------------------
    public:
        RHIPipelineStateHandle          createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) override;
        RHIPipelineStateHandle          createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) override;
        [[nodiscard]] bool              destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) override;
        RHIBufferHandle                 createConstantBufferNative( uint32 size ) override;
        RHIBufferHandle                 createConstantBufferPageNative( uint32 size ) override;
        [[nodiscard]] uint64            findBufferAccessBytesNative( RHIBufferHandle buffer ) const override;
        void                            writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override;
        RHIBufferHandle                 createStructuredBufferNative( uint32 elementSize, uint32 elementCount ) override;
        RHIBufferHandle                 createBufferNative( const RHIBufferDesc& desc ) override;
        [[nodiscard]] RHISubmitResult   updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override;
        RHIBufferHandle                 createVertexBufferNative( const void* pData, uint32 sizeBytes ) override;
        RHIBufferHandle                 createGPUVertexBufferNative( uint32 sizeBytes ) override;
        RHIBufferHandle                 createIndexBufferNative( const void* pData, uint32 sizeBytes ) override;
        [[nodiscard]] bool              destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) override;
        RHIBufferHandle                 createReadbackBufferNative( uint32 elementSize, uint32 elementCount ) override;
        [[nodiscard]] bool              readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) override;
        RHITextureHandle                createTexture2DNative( const RHITextureDesc& desc ) override;
        void                            setTextureDebugNameNative( RHITextureHandle texture, const utf8* pName ) override;
        [[nodiscard]] bool              destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& readback ) override;
        [[nodiscard]] AsyncLoadState    pollTransfer( RHITransferTicket ticket ) override;
        [[nodiscard]] bool              takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) override;
        void                            discardTextureReadback( RHITransferTicket ticket ) override;
        RHITextureSRVIndex              registerBindlessTextureNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        RHITextureSRVIndex              reserveBindlessTextureIndexNative() override;
        [[nodiscard]] bool              activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        [[nodiscard]] uint64            findAllocationBytesNative( RHIBufferHandle buffer ) const override;
        [[nodiscard]] uint64            findAllocationBytesNative( RHITextureHandle texture, const RHITextureDesc& desc ) const override;
        [[nodiscard]] bool              describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override;
        [[nodiscard]] bool              unregisterBindlessTextureNative( RHITextureSRVIndex index ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( RHIBufferHandle buffer ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( const RHIBufferSlice& slice ) override;
        [[nodiscard]] bool              unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override;
        RHIUnorderedAccessIndex         registerBindlessBufferUAVNative( RHIBufferHandle buffer ) override;
        RHIUnorderedAccessIndex         registerBindlessTextureUAVNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              unregisterBindlessUAVNative( RHIUnorderedAccessIndex index ) override;

    private:
        /** @brief 내용을 채워 바인드 용도 하나(정점 또는 인덱스)의 기본 버퍼를 만듭니다. 정점 버퍼와 인덱스 버퍼가 같은 경로를 씁니다. */
        RHIBufferHandle createFilledBuffer( const void* pData, uint32 sizeBytes, uint32 bindFlags );
        /** @brief UAV 를 레지스트리에 넣고 인덱스를 반환합니다. 반납된 슬롯을 먼저 씁니다. 버퍼 UAV 와 텍스처 UAV 가 같은 경로를 씁니다. @p owner 는 원본 자원입니다(부술 때 이 번호를 놓는다). */
        RHIUnorderedAccessIndex registerUAVView( ID3D11UnorderedAccessView* pUAV, const RHIBindlessOwner& owner );

    private:
    private:
        Microsoft::WRL::ComPtr<ID3D11Device>  _device;
        Microsoft::WRL::ComPtr<IDXGIAdapter3> _memoryAdapter; ///< 디바이스가 쓰는 어댑터. GPU 메모리 사용량과 예산을 질의하는 데 쓴다.
        /// @brief 즉시 컨텍스트입니다. 여러 호출과 그것에 딸린 상태(전송 큐 · 쿼리 풀 · 프레임 링 · 타임스탬프)는 `lock()` 가드 안에서만 다룹니다.
        /// @details 기록 중의 상수 버퍼 갱신은 `IRHICommandList::updateConstantBuffer` 로 리스트의 Deferred Context 에 간다. 드로우마다 불리는 그 경로가
        ///          즉시 컨텍스트로 오면 병렬 기록의 워커들이 한 버퍼를 덮어써서 패스 CB 가 옆 패스 값으로 바뀐다.
        D3D11ImmediateContext _immediateContext;
        RHIFormat             _backBufferFormat; ///< 요청한 SDR 백버퍼 포맷(DXGI 는 요청값 그대로) — 스왑체인이 없는 실행이 보고한다. 있으면 스왑체인의 색 공간이 정한다
        /// @brief 메인 창의 백버퍼입니다. 백버퍼 RTV, 크기, Present 가 모두 여기 모여 있습니다.
        D3D11RHISwapChain _swapChain;
        /// @brief 다른 창(`createSwapChain`)과 이 프레임에 그린 창입니다(`endFrame` 이 표시한 뒤 비운다).
        RHISwapChainSet<D3D11RHISwapChain> _windowSwapChains;

        /// @brief 버퍼 핸들에서 버퍼와 SRV 를 찾는 테이블입니다(텍스처 `_gpuTextures` 와 같은 구조). 기록 스레드가 SRV 를 락 없이 읽습니다(`resolveBufferSRV`).
        SlotHandleTable<BufferRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle>   _gpuBuffers;
        SlotHandleTable<TextureRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHITextureHandle> _gpuTextures;

        /// @brief 즉시 컨텍스트가 쓰는 기록 상태입니다. 리스트는 각자 자기 것을 가집니다.
        D3D11RecordingState _recordingState;

        /// @brief 디스크립터 레지스트리를 보호합니다. 커맨드 기록(D3D11RHICommandContext 의 바인드 경로)이
        /// 인덱스로 이 목록들을 읽는 동안 register/unregister 가 push_back 으로 재할당을 일으키면
        /// 기록 스레드가 쓰레기를 읽습니다. 읽기는 공유 락이라 병렬 기록을 직렬화하지 않습니다.
        mutable RHIBindlessMutex _bindlessMutex;

        /**
         * @brief GPU 타임스탬프입니다. 프레임 링만큼 묶음을 돌려 씁니다.
         * @details 읽기는 그 묶음을 다시 쓰기 직전(링 한 바퀴 뒤)에 DONOTFLUSH 로 한 번만 묻는다.
         *          아직 결과가 없으면 이번 바퀴는 건너뛴다. 기다리면 측정하려던 파이프라인을 멈춰 세운다.
         */
        D3D11TimestampFrame _arrTimestampFrame[constant::render::kMaxFrameCountInFlight];
        /// @brief 이번 프레임 · 묶음마다 기록된 슬롯 비트입니다(패스가 병렬로 기록한다). 묶음 칸은 프레임 펜스 링의 기록 칸이다.
        RHITimestampRing _timestampRing;
        /// @brief 엔진이 켜기 전에는 쿼리도 만들지 않는다. `setTimestampEnabled` 는 어느 스레드에서나 부를 수 있고 기록 워커가 읽으므로 atomic 이다.
        atomic<uint8> _bTimestampEnabled;
        /// @brief 쿼리 묶음을 다 만들었다. 렌더 스레드가 만들고(release) 기록 워커의 `writeTimestampSlot` 이 읽는다(acquire).
        atomic<uint8> _bTimestampReady;
        uint8         _bTimestampFrameOpen;
        /// @brief 드라이버가 커맨드 리스트를 네이티브로 지원하면 SW_TRUE 입니다. 병렬 기록 능력을 판단하는 근거입니다.
        uint8 _bDriverCommandLists;
        /// @brief 바깥 코드(`withNativeContext` — 에디터 등)가 즉시 컨텍스트를 받은 횟수입니다. 즉시 컨텍스트의 상수 버퍼 그림자가 이 값이 바뀌면 버린다(어느 스레드든 부른다).
        mutable atomic<uint32> _nativeContextSerial{ 0 };
        /// @brief 즉시 컨텍스트의 D3D11.1 인터페이스입니다(구간 부분 갱신 `UpdateSubresource1`). 초기화가 한 번 받고, 쓰는 쪽은 `_immediateContext.lock()` 을 쥔다.
        Microsoft::WRL::ComPtr<ID3D11DeviceContext1> _immediateContext1;
        /// @brief 셰이더 상수 하나(float4)의 바이트입니다. `*SetConstantBuffers1` 의 첫 상수 · 상수 수와 부분 갱신 상자의 단위다.
        static constexpr uint32 kShaderConstantBytes = 4u * sizeof( float );
        /// @brief D3D11.1 상수 버퍼 구간(`*SetConstantBuffers1` 오프셋 · `UpdateSubresource1` 부분 갱신)을 드라이버가 받으면 SW_TRUE 입니다. 아니면 페이지를 만들지 않는다(감사 R-4).
        uint8             _bConstantBufferSlices;
        RHITimestampFrame _timestampFrame; ///< 마지막으로 읽은 프레임(`readTimestamps`)
        /**
         * @brief GPU 시계 읽기(`readGPUClockNanos`)용 타임스탬프 쿼리입니다. 처음 읽을 때 만듭니다.
         * @details disjoint 로 감싸지 않는다. 프레임의 disjoint 가 열려 있는 동안 불리고, 주파수는 마지막 프레임의 disjoint 값을 쓴다.
         */
        Microsoft::WRL::ComPtr<ID3D11Query> _clockQuery;
        /// @brief `waitIdleInternal` 이 GPU 가 앞선 일을 모두 끝냈는지 묻는 이벤트 쿼리입니다. 디바이스를 세울 때 만들고, 못 만들면 초기화가 실패합니다.
        Microsoft::WRL::ComPtr<ID3D11Query> _idleQuery;
        /// @brief 프레임마다 끝에 내는 이벤트 쿼리 링입니다(`retireFrameOnGPU`). 칸은 `RHIFrameFenceRing::getSlot` 입니다. 디바이스를 세울 때 만듭니다.
        Microsoft::WRL::ComPtr<ID3D11Query> _arrFrameDoneQuery[RHIFrameFenceRing::kSlotCount];
        uint64                              _lastTimestampFrequency; ///< 마지막으로 읽은 disjoint 의 주파수(틱/초)

        /// @brief UAV 번호 하나입니다. 뷰와 그 원본(버퍼 UAV 면 버퍼로 SRV/UAV 해저드를 풀 때 본다, 텍스처 UAV 면 텍스처로 텍스처를 부술 때 번호를 놓는다).
        struct UAVEntry
        {
            Microsoft::WRL::ComPtr<ID3D11UnorderedAccessView> _uav{};
            RHIBufferHandle                                   _sourceBuffer{ 0 };
            RHITextureHandle                                  _sourceTexture{ 0 };

            bool             operator==( const UAVEntry& other ) const { return _uav.Get() == other._uav.Get() && _sourceBuffer == other._sourceBuffer && _sourceTexture == other._sourceTexture; }
            RHIBindlessOwner getBindlessOwner() const { return RHIBindlessOwner{ _sourceBuffer, _sourceTexture }; }
        };
        /// @brief 세 번호 공간(`RHIBindlessRegistry`, `_bindlessMutex` 아래). DX11 은 번호를 기록 때 뷰로 풀므로 비운 번호는 바로 다시 쓴다(`RHIBindlessReuse::Immediately`).
        /// @brief 버퍼 번호 하나입니다 — 버퍼와, 상수 버퍼 페이지 구간이면 그 오프셋 · 크기(크기 0 이면 버퍼 전체).
        struct BufferEntry
        {
            RHIBufferHandle _buffer{ 0 };
            uint32          _sliceOffset{ 0 };
            uint32          _sliceSize{ 0 };

            bool             operator==( const BufferEntry& other ) const { return _buffer == other._buffer && _sliceOffset == other._sliceOffset && _sliceSize == other._sliceSize; }
            RHIBindlessOwner getBindlessOwner() const { return RHIBindlessOwner{ _buffer, 0 }; }
        };
        RHIBindlessRegistry<BufferEntry>                                 _bufferRegistry;
        RHIBindlessRegistry<RHITextureHandle, RHIBindlessTextureOwnerOf> _textureRegistry;
        RHIBindlessRegistry<UAVEntry>                                    _uavRegistry;

        SlotHandleTable<D3D11PipelineStateRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIPipelineStateHandle> _pipelineStates;

        /// @brief 정적 샘플러 세트입니다(binding_slots.hlsli 4, DX12 와 같은 테이블). s9..s15 에 바인딩합니다. 셰이더가 Bindless::sampleIndexWith 의 samplerID 로 고릅니다.
        Microsoft::WRL::ComPtr<ID3D11SamplerState> _arrStaticSampler[shaderslot::kStaticSamplerArrayCount];
        HWND                                       _pHWnd;

        /// @brief 살아 있는 커맨드 리스트(자기 Deferred Context 를 가진 `D3D11RHICommandContext`)들입니다. 소유하지 않습니다. 리사이즈 직전에
        ///        기록물을 버리게 하려고 가지고 있습니다(백버퍼 참조를 붙들고 있기 때문입니다).
        RHILiveCommandListSet<D3D11RHICommandContext> _liveCommandLists;

        /// @brief 제출한 전송마다 이벤트 쿼리 하나(와 있으면 업로드 스테이징)를 제출 순서대로 쌓습니다. 앞에서부터 끝난 것만 워터마크를 올리고 스테이징을 놓습니다.
        ///        쿼리는 `_immediateContext.lock()` 가드 안에서만 만지고 풀(`_listFreeTransferQuery`)로 돌려 씁니다.
        RHITransferFenceQueue<TransferFence> _transferQueue;
        /// @brief 끝난 이벤트 쿼리 풀입니다. `_immediateContext.lock()` 가드로 보호합니다.
        vector<Microsoft::WRL::ComPtr<ID3D11Query>> _listFreeTransferQuery;
        /// @brief 아직 가져가지 않은 텍스처 읽기입니다(시리얼로 찾습니다).
        RHIPendingReadbackTable<TextureReadbackRecord> _readbackTable;
        /// @brief GPU 가 아직 복사 중인 업로드 스테이징의 바이트 합과 그 예산(`RHIDeviceDesc::_stagingRingBytes`)입니다. `UploadStaging` 이 잡고 놓습니다.
        ///        이보다 큰 업로드 하나는 예산 전부를 잡고 혼자 들어갑니다(`allocateUploadStaging`).
        RHIStagingBudget _uploadStagingBudget;
        /// @brief 예산보다 큰 업로드 한 장의 상한(바이트, `RHIDeviceDesc::_stagingSoloMaxBytes`)입니다. 넘으면 `Rejected` 다(링 백엔드의 `TooLarge` 와 같다).
        uint64 _stagingSoloMaxBytes{ 0 };
        /// @brief 이 크기(바이트, `RHIDeviceDesc::_directUploadMaxBytes`) 이하의 업로드는 스테이징 없이 즉시 컨텍스트의 `UpdateSubresource` 로 올립니다.
        uint64 _directUploadMaxBytes;

        sw::unique_ptr<D3D11RHICommandContext> _frameStreamContext;
    };
} // namespace sw

#endif
