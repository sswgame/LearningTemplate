#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Base/EnginePlatformHeaders.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/DX/DX11/D3D11RHIDevice.h"

#if defined( SW_PLATFORM_WINDOWS )
namespace sw
{
    struct RHIBufferTransition;
    struct RHITextureTransition;

    class D3D11RHIDevice;

    /**
     * @class D3D11RHICommandContext
     * @brief 실제 D3D11 API 호출을 내는 구현체입니다. 디바이스의 즉시 컨텍스트에 기록하는 프레임 스트림과, 자기 Deferred Context 를 가진 커맨드 리스트가 같은 형식입니다.
     * @details 리스트(`createCommandList`)는 자기 Deferred Context · 기록 상태를 가지고 `FinishCommandList` 로 닫은 것을 디바이스가 즉시 컨텍스트의 `ExecuteCommandList` 로 낸다.
     *          D3D11 런타임은 드라이버가 커맨드 리스트를 네이티브로 지원하지 않아도 소프트웨어로 흉내 내므로 `CreateDeferredContext` · `FinishCommandList` 는 언제나 동작한다.
     *          DX11 은 한 스레드에서 낸 즉시 컨텍스트 호출 순서가 곧 실행 순서라 프레임 스트림의 스왑체인 호출과 섞여도 순서가 지켜진다.
     *          언리얼 `IRHICommandContext` 처럼 백엔드 기록 형식은 하나다(감싸는 리스트 형식은 넘기기만 했다).
     * @note 즉시 컨텍스트로 만든 것(프레임 스트림)은 렌더 스레드만 씁니다. 다른 스레드의 즉시 컨텍스트 사용은 `D3D11ImmediateContext::lock()` 으로 직렬화됩니다.
     */
    class D3D11RHICommandContext : public IRHICommandContext
    {
    public:
        /** @brief 디바이스의 기록 상태를 쓰는 즉시 컨텍스트(프레임 스트림)로 만듭니다. */
        D3D11RHICommandContext( D3D11RHIDevice* pDevice, ID3D11DeviceContext* pContext );
        /** @brief 자기 Deferred Context 와 기록 상태를 가진 커맨드 리스트를 만들고 디바이스에 등록합니다. 병렬로 기록해도 서로 간섭하지 않습니다. 만들지 못했으면 `isValid` 가 거짓입니다. */
        explicit D3D11RHICommandContext( D3D11RHIDevice* pDevice );
        /** @brief 리스트면 디바이스 등록을 풉니다. */
        ~D3D11RHICommandContext() override;
        D3D11RHICommandContext( const D3D11RHICommandContext& )            = delete;
        D3D11RHICommandContext& operator=( const D3D11RHICommandContext& ) = delete;

        // ------------------------------------------------------------------------------
        // 커맨드 리스트(자기 Deferred Context 를 가진 것)만 뜻이 있는 것. 프레임 스트림에서는 아무것도 하지 않는다
        // ------------------------------------------------------------------------------
        /** @brief 리스트의 Deferred Context 를 만들었으면 true 입니다. */
        bool isValid() const { return _deferredContext != nullptr; }
        /** @brief `IRHIDevice::executeCommandList` 가 실제 제출에 쓰는 네이티브 커맨드 리스트입니다(`endCommandList` 가 닫은 것). */
        ID3D11CommandList* getNativeCommandList() const { return _finishedList.Get(); }
        void               beginCommandList() override;
        void               endCommandListNative() override;
        /** @brief 리스트의 Deferred Context 에 타임스탬프를 적습니다. 슬롯 번호는 패스 번호로 고정이라 쿼리 하나를 두 컨텍스트가 건드리지 않는다(D3D11 이 금지하는 경우). */
        void writeTimestamp( uint32 slotIndex ) override;
        /**
         * @brief 기록해 둔 커맨드 리스트를 버리고 Deferred Context 바인딩을 비웁니다.
         * @details `ID3D11CommandList` 는 자기가 바인딩한 리소스의 참조를 붙든다. 백버퍼 RTV 도 마찬가지라 지난 프레임의 리스트가 살아 있으면
         *          `ResizeBuffers` 가 DXGI_ERROR_INVALID_CALL 로 거부되고 창 크기 변경이 조용히 실패한다.
         */
        void releaseRecordedState();
        /**
         * @brief 디바이스가 먼저 종료될 때 디바이스를 다시 건드리지 않도록 연결을 끊습니다(`RHILiveCommandListTracker::detachAll`).
         * @details 리스트가 디바이스보다 오래 살 수 있다. 그때 소멸자가 파괴된 디바이스의 등록 목록을 건드리면 죽은 뮤텍스를 잠근다. 끊긴 리스트는 놓아 주는 것만 안전하다.
         */
        void detachFromDevice();

        void blitTextureNative( const RHICheckedTextureBlit& blit ) override;
        /**
         * @brief D3D11 에 상태 전이는 없어 원소마다 바인딩 해저드만 풉니다. 읽기는 `unbindForShaderRead`, 렌더 타깃은 `unbindForRenderTarget` 이다.
         * @details UAV 는 런타임이 해저드를 풀어 일부러 아무것도 하지 않습니다.
         */
        void transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override;
        void drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) override;
        /** @brief 이 컨텍스트에 `Map(WRITE_DISCARD)` 합니다. Deferred Context 면 런타임이 리스트 단위로 버저닝하고, 즉시 컨텍스트(프레임 스트림)면 다른 스레드의 팩토리 갱신과 같은 버퍼를 다툴 수 있어 `D3D11ImmediateContext::lock()` 으로 묶습니다. */
        void updateConstantBufferNative( const RHICheckedBufferWrite& write ) override;
        void dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) override;
        void setViewportNative( const RHIViewport& viewport ) override;
        void setScissorRectNative( const RHIScissorRect& rect ) override;

        /** @brief 새 기록 스트림입니다(리스트 시작 · 프레임 스트림의 프레임 시작). 공용 바인딩과 네이티브 컨텍스트를 함께 기본 상태로 되돌립니다. */
        void beginRecording();
        /** @brief 네이티브 컨텍스트를 기본 상태로 되돌리고(`ClearState`) 그림자를 비웁니다. 걸린 것은 다음 드로우 · 디스패치가 다시 겁니다. */
        void clearNativeState();
        /** @brief 닫은 커맨드 리스트를 이 컨텍스트(프레임 스트림)의 지금 위치에서 실행하고, 실행이 지운 상태만큼 그림자를 비웁니다. */
        void                     executeNativeCommandList( ID3D11CommandList& list );
        void                     drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed ) override;
        void                     drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) override;
        void                     dispatchIndirectNative( const RHICheckedIndirectArgs& args ) override;
        void                     beginEventMarker( const utf8* pName ) override;
        void                     writeBreadcrumb( uint32 markerID ) override;
        void                     endEventMarker() override;
        IRHIDevice&              getContextDevice() const override;
        bool                     hasNativeStream() const override;
        RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent ) override;
        void                     endRenderPassNative() override;
        /** @brief 전이 · 배리어 · 복사 · 블릿은 걸어 둔 렌더 타깃을 건드리지 않아 true 입니다. 디스패치는 컴퓨트 UAV 를 걸며 렌더 타깃을 떼므로(`flushShaderSlots`) false 다. */
        bool canRecordInsideSuspendedRenderPass( RHIOutOfPassCommand command ) const override;
        /** @brief 배리어는 없어 원소마다 `unbindForBufferState` 만 합니다. */
        void   transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) override;
        uint64 findBufferBytes( RHIBufferHandle buffer ) const override;
        void   copyBufferRegionNative( const RHICheckedBufferCopy& copy ) override;
        void   uavBarrierNative( const RHICheckedUAVBarrier& barrier ) override;
        void   uavBarrierTextureNative( RHITextureHandle texture ) override;
        void   fullBarrierNative() override;

    private:
        /**
         * @brief 드로우 본문의 한 길입니다. 그래픽스 파이프라인(@p bIndexed 면 인덱스 버퍼도)을 걸고, 걸었을 때만 @p issue( ID3D11DeviceContext& ) 로 드로우를 냅니다.
         * @details `setPipelineState` 는 핸들만 기록하고(공용 기반), 셰이더 · 렌더 상태 · 슬롯 · 정점 버퍼는 드로우 시점에 바뀐 것만 바인딩합니다.
         *          예전에는 드로우 진입점마다 바인딩을 손으로 불렀고, 한 곳이라도 빠뜨리면 그 경로의 드로우가 셰이더도 정점 버퍼도 없이 나가
         *          클리어 색만 남았다. 이제 바인딩 함수는 이 템플릿만 부르고 진입점은 본문만 넘깁니다(언리얼 D3D11 RHI 의 `CommitGraphicsResourceTables` 단일 경로).
         *          템플릿 · 인라인이라 드로우마다 간접 호출 · 할당이 늘지 않습니다.
         */
        template <bool bIndexed, typename TIssue>
        void drawWith( TIssue&& issue );
        /** @brief 드로우 직전에 그래픽스 파이프라인을 실제로 바인딩합니다. 바인딩할 수 없으면 false 입니다(드로우하지 말 것). `drawWith` 만 부릅니다. */
        [[nodiscard]] bool bindGraphicsPipelineForDraw();
        /** @brief 건 인덱스 버퍼를 겁니다. 걸지 않았거나 부서졌으면 알리고 false 이며 드로우를 버립니다(다섯 백엔드가 같다 — `RHIBufferBinding::bindForDraw`). `drawWith` 만 부릅니다. */
        [[nodiscard]] bool bindIndexBufferForDraw();
        /** @brief beginEventMarker 와 endEventMarker 용 어노테이션 인터페이스를 처음 한 번만 QueryInterface 해 캐시합니다. */
        ID3DUserDefinedAnnotation* getAnnotation();
        /** @brief bindless 인덱스가 가리키는 구조 버퍼의 SRV 를 반환합니다. 범위 밖이거나 미등록이면 nullptr 입니다. 그래픽스와 컴퓨트 바인딩이 같은 조회를 씁니다. */
        ID3D11ShaderResourceView* findBindlessBufferSRV( RHIBufferSRVIndex index ) const;
        /**
         * @brief 루트 상수를 흉내 냅니다. 바뀌었으면 계약 슬롯의 작은 상수 버퍼(바인드 포인트마다 하나)를 다시 채워 바인딩합니다.
         * @details DX11 에는 루트 상수가 없습니다. 그래픽스와 컴퓨트가 이것을 함께 쓰고, 다른 점은 어느 스테이지에 바인딩하는가뿐입니다(VS+PS+HS+DS / CS).
         */
        void flushRootConstants( RHIBindPoint point );
        /** @brief 바뀐 셰이더 슬롯을 겁니다(뗀 칸은 뗀다). 등록되지 않은 번호는 알리고 칸을 비운다. */
        void flushShaderSlots( RHIBindPoint point );
        /**
         * @brief t 슬롯 하나를 @p point 의 스테이지에 걸고(nullptr 이면 뗀다) 그림자에 적습니다. 네이티브 SRV 칸과 그림자를 함께 바꾸는 유일한 자리입니다.
         * @details 컴퓨트는 CS 하나, 그래픽스의 버퍼 칸은 VS · PS · HS · DS, 텍스처 칸은 PS 와 정점 쪽이 읽는 칸만 VS · HS · DS 다. @p texture 는 그 SRV 의 텍스처(버퍼면 0)다.
         */
        void setShaderResource( RHIBindPoint point, uint32 slot, ID3D11ShaderResourceView* pSRV, RHITextureHandle texture );
        /**
         * @brief u 슬롯 하나를 그래픽스 단계(OM)에 겁니다(nullptr 이면 뗀다). @p buffer 는 그 UAV 의 버퍼(텍스처 UAV 면 0)이고, CS 칸에 남아 있으면 먼저 뗀다.
         * @details 메시지 링은 기능 수준 11_1 이상이면 렌더 타깃 칸 뒤의 레지스터에 건다(`shaderslot::kGPUMessageUAVBehindTargets`).
         */
        void setGraphicsUnorderedAccess( uint32 slot, ID3D11UnorderedAccessView* pUAV, RHIBufferHandle buffer );
        /** @brief @p buffer 가 걸린 CS UAV 칸을 모두 뗍니다. 걸린 채로 적힌 칸은 다음 디스패치가 다시 건다. */
        void releaseComputeUAV( RHIBufferHandle buffer );
        /**
         * @brief u 슬롯 하나를 컴퓨트 단계에 겁니다(nullptr 이면 뗀다). @p source 는 그 UAV 의 버퍼나 텍스처입니다.
         * @details 같은 버퍼가 다른 CS 칸에 남아 있으면 먼저 떼고 그림자를 맞춘다. @p pendingMask(이번 flush 가 낼 칸)에 든 칸이면 한 디스패치가 한 버퍼를 두 칸에 건 것이라 오류로 알린다.
         */
        void setComputeUnorderedAccess( uint32 slot, ID3D11UnorderedAccessView* pUAV, const RHIBindlessResourceEntry& source, const RHIShaderSlots::Mask& pendingMask );
        /** @brief 디스패치 직전에 컴퓨트 PSO · 슬롯 · 루트 상수를 겁니다. 등록된 컴퓨트 PSO 가 없으면 오류로 멈춥니다(드로우의 그래픽스 PSO 와 같은 계약 — 다섯 백엔드가 같습니다). */
        void bindComputePipelineForDispatch();
        /** @brief 즉시 컨텍스트를 바깥 코드가 만졌으면 SRV · UAV 칸을 모두 떼고 그림자를 비웁니다(`D3D11RHIDevice::_nativeContextSerial`). 렌더 패스 · 드로우 · 디스패치가 먼저 부릅니다. */
        void syncNativeState();
        /**
         * @brief 그림자만 비웁니다. 네이티브 칸을 실제로 비운 `clearNativeState` · `executeNativeCommandList` · `syncNativeState` 만 부릅니다.
         * @details 네이티브에 SRV 가 남은 채 그림자를 비우면 `unbindForRenderTarget` 이 그 칸을 찾지 못해 `OMSetRenderTargets` 가 해저드를 낸다. 그래서 바깥에 열지 않는다.
         */
        void invalidateNativeShadow();
        /** @brief 텍스처를 읽기로 넘기기 전에 픽셀 단계 SRV 와 컴퓨트 텍스처 UAV 슬롯을 비웁니다. 걸린 채인 칸은 다음 드로우 · 디스패치가 다시 겁니다. */
        void unbindForShaderRead();
        /**
         * @brief 이 텍스처가 바인딩된 그래픽스 · 컴퓨트 SRV 슬롯과 컴퓨트 UAV 슬롯을 해제합니다.
         * @details 그대로 두면 뒤따르는 `OMSetRenderTargets` 가 그 칸을 NULL 로 강제하고 디버그 레이어가 해저드를 냅니다
         *          ("still bound on input"). 그래프가 첨부로 쓰기 전에 이것을 부르므로(레벨 프롤로그, 직렬 패스 앞) 패스의 바인딩을 지우지 않습니다.
         */
        void unbindForRenderTarget( RHITextureHandle texture );
        /** @brief 버퍼를 UAV 밖 상태로 돌리면 그 버퍼가 걸린 CS UAV 슬롯을 뗍니다. */
        void unbindForBufferState( RHIBufferHandle buffer, RHIBufferState newState );
        /**
         * @brief 번호 @p index 의 상수 버퍼를 @p slot 에 겁니다(그래픽스면 VS · PS · HS · DS, 컴퓨트면 CS). 무효 번호면 뗍니다. 페이지 구간이면 `*SetConstantBuffers1` 오프셋으로 겁니다(감사 R-4).
         */
        void bindConstantBufferAt( RHIDescriptorIndex index, uint32 slot, RHIBindPoint point );
        /**
         * @brief 스테이지 @p stage(`D3D11RHIDevice::RecordingState::ConstantBufferBindings` 순서)의 @p slot 에 상수 버퍼를 겁니다. @p firstConstant 가 `kWholeBuffer` 면 버퍼 전체, 아니면 구간입니다.
         * @details 그림자와 같으면 건너뛴다. 같은 버퍼를 오프셋만 바꿔 걸 때, 드라이버가 커맨드 리스트를 지원하지 않는 지연 컨텍스트에서만 빈 칸을 먼저 건다
         *          (`VSSetConstantBuffers1` 비고 — 런타임 에뮬레이션이 같은 버퍼 호출을 중복으로 버린다).
         */
        void setConstantBuffer( uint32 stage, uint32 slot, ID3D11Buffer* pCb, UINT firstConstant, UINT constantCount );
        /** @brief D3D11.1 컨텍스트를 받고, 빈 칸을 먼저 걸어야 하는 지연 컨텍스트인지 정합니다(생성자 둘이 함께 쓴다). */
        void initializeConstantBufferBinding();
        /** @brief 리스트의 Deferred Context 를 디바이스에 만들어 달라고 합니다. 실패하면 오류를 남기고 nullptr 입니다. */
        static Microsoft::WRL::ComPtr<ID3D11DeviceContext> createDeferredContext( D3D11RHIDevice* pDevice );

        /// @brief `D3D11RHIDevice::RecordingState::ConstantBufferBindings` 의 스테이지 칸 순서입니다.
        static constexpr uint32 kVSStage = 0;
        static constexpr uint32 kPSStage = 1;
        static constexpr uint32 kCSStage = 2;
        static constexpr uint32 kHSStage = 3;
        static constexpr uint32 kDSStage = 4;
        static_assert( kDSStage + 1 == D3D11RHIDevice::RecordingState::ConstantBufferBindings::kStageCount, "스테이지 칸 수가 그림자 표와 맞아야 한다" );
        /// @brief 그래픽스 드로우가 상수를 읽는 스테이지입니다(변위 머티리얼의 헐 · 도메인도 엔진 상수와 루트 상수를 읽는다). 컴퓨트는 `kCSStage` 하나다.
        static constexpr uint32 kArrGraphicsStage[] = { kVSStage, kPSStage, kHSStage, kDSStage };

    private:
        D3D11RHIDevice*      _pDevice;
        ID3D11DeviceContext* _pContext;
        /// @brief 이 컨텍스트가 갱신할 기록 상태입니다.
        D3D11RHIDevice::RecordingState* _pState;
        /** @brief _pContext 가 사는 동안 바뀌지 않아 첫 QueryInterface 결과를 다시 씁니다(마커마다 QI 하지 않습니다). */
        Microsoft::WRL::ComPtr<ID3DUserDefinedAnnotation> _annotation;
        uint8                                             _bAnnotationQueried      : 1;
        uint8                                             _bNullBeforeOffsetRebind : 1; ///< 커맨드 리스트를 런타임이 흉내 내는 지연 컨텍스트다(같은 버퍼 · 다른 오프셋이면 빈 칸을 먼저 건다)
        /** @brief 상수 버퍼 구간 바인딩용 D3D11.1 컨텍스트입니다. 장치가 D3D11.1 구간 능력을 요구하므로 만들 때 한 번 받는다. */
        Microsoft::WRL::ComPtr<ID3D11DeviceContext1> _context1;
        /** @brief 리스트가 가진 Deferred Context 입니다(`_pContext` 가 가리킨다). 프레임 스트림은 nullptr 이다. */
        Microsoft::WRL::ComPtr<ID3D11DeviceContext> _deferredContext;
        /** @brief 리스트가 `endCommandList` 로 닫은 네이티브 리스트입니다. */
        Microsoft::WRL::ComPtr<ID3D11CommandList> _finishedList;
        /**
         * @brief 리스트만의 기록 상태입니다(`_pState` 가 가리킨다). 프레임 스트림은 디바이스의 것을 쓰고 이것은 비어 있다.
         * @details 리스트들이 디바이스의 `_recordingState` 하나를 나눠 쓰면 레벨을 병렬로 기록할 때 한 패스의 드로우가 다른 패스의 PSO · 정점 버퍼로 나간다
         *          (Shadow 와 GBuffer 가 같은 레벨일 때 드러난다. 잡던 GPU 테스트 옛 `RenderPassGPUTest.AmbientOcclusionReachesBloom` 은 3f70e665f3 에서 지워져 지금은 없다).
         */
        D3D11RHIDevice::RecordingState _ownState;
    };
} // namespace sw
#endif
