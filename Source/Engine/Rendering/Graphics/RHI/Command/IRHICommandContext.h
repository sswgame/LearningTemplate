/**
 * @file IRHICommandContext.h
 * @brief 커맨드 컨텍스트 — 다섯 백엔드가 같은 렌더 패스 규칙으로 기록하는 기반입니다. 백엔드는 네이티브 동작(`...Native`)만 구현합니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRenderPassInfo.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIThreadGroupSize.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class IRHIDevice;
    class RHIBufferTypeSet;
    struct RHIBufferSlice;
    struct RHIBufferTransition;
    class RHICheckedBufferCopy;
    class RHICheckedBufferReadback;
    class RHICheckedBufferWrite;
    class RHICheckedIndirectArgs;
    class RHICheckedTextureBlit;
    class RHICheckedUAVBarrier;
    struct RHITextureTransition;
    enum class RHISurfaceTransform : uint8; // 정의는 RHISurfaceTransform.h(리플렉션 열거라 이 헤더가 끌지 않는다)
    struct RHISurfaceRotation;

    /** @brief 렌더 패스를 시작하려고 한 결과입니다(`IRHICommandContext::beginRenderPassNative`). */
    ENUM()
    enum class RHIRenderPassBeginResult : uint8
    {
        Begun,        ///< 시작했다 — 드로우를 받는다
        NoBackBuffer, ///< 그릴 백버퍼가 없다(최소화 · 스왑체인 재생성 중) — 이 패스의 드로우는 알리지 않고 버린다
        Failed,       ///< 타깃을 걸지 못했다(없는 핸들 · 면 범위 밖) — 이 패스의 드로우는 알리고 버린다
    };

    /** @brief 열린 패스를 먼저 닫는 패스 밖의 일의 종류입니다. 이어 그리려고 열어 둔 네이티브 패스를 끊어야 하는지 백엔드가 이 종류로 답한다(`IRHICommandContext::canRecordInsideSuspendedRenderPass`). */
    ENUM()
    enum class RHIOutOfPassCommand : uint8
    {
        Transition,    ///< 텍스처 · 버퍼 상태 전이, UAV · 전체 배리어, 겹쳐 놓기 시작
        Copy,          ///< 버퍼 구간 복사 · 되읽기 복사
        Blit,          ///< 텍스처 블릿
        Dispatch,      ///< 컴퓨트 PSO · 디스패치
        NewRenderPass, ///< 이을 수 없는 다른 패스. 모든 백엔드가 닫는다
    };

    /**
     * @class IRHICommandContext
     * @brief 곧바로 기록하는 커맨드 컨텍스트입니다. 렌더 패스의 규칙을 다섯 백엔드가 이 한 곳에서 같이 지킵니다.
     * @details 규칙(언리얼 RHI 의 렌더 패스 · Vulkan 과 같은 모양):
     *          - 패스는 겹치지 않는다. `beginRenderPass` 는 열린 패스를 먼저 닫는다.
     *          - 패스 밖의 일(텍스처 · 버퍼 상태 전이, 블릿, 되읽기 복사, UAV 배리어, 컴퓨트 PSO · 디스패치)은 열린 패스를 먼저 닫는다 — Vulkan · D3D12 네이티브
     *            패스는 그 안에 배리어 · 복사 · 디스패치를 기록할 수 없다. 열린 패스를 이렇게 닫으면 그 패스의 남은 드로우가 빠지므로 알린다
     *            (`RHI.RenderPassInterrupted`, 언리얼 RHI 검증과 같다). 부르는 쪽은 `endRenderPass` 를 먼저 부르거나 입력을 패스 전에 건다.
     *          - 드로우는 열린 패스 안에서만 나간다. 패스가 없으면 알리고 버린다(`RHI.DrawSkippedNoRenderPass`). 백버퍼가 없던 패스(`RHIRenderPassBeginResult::NoBackBuffer`)만
     *            조용히 버린다.
     *          - 패스를 열면 그래픽스 파이프라인 · 셰이더 슬롯 · 정점 · 인덱스가 비고 뷰포트 · 가위는 패스 전체다(WebGPU · Metal 의 인코더와 같다). 패스 안의 것은 패스를 연 뒤에 건다.
     *          - `suspendRenderPass` 로 닫은 패스는 네이티브 패스가 열린 채 남는다. 다음 `beginRenderPass` 가 이을 수 있으면(`canResumeRenderPass`) 네이티브 끝 · 시작 없이 잇고,
     *            다른 패스 · `endRenderPass` · 리스트 닫기는 그 앞에서 알리지 않고 닫는다. 패스 밖의 일은 백엔드가 그 일을 네이티브 패스 안에 기록하지 못할 때만 닫는다
     *            (`canRecordInsideSuspendedRenderPass`). 표지 · 타임스탬프 · 브레드크럼은 DX12 · Vulkan 이 패스 안에서도
     *            받으므로 닫지 않는다. WebGPU 는 패스 인코더 경계를 넘지 못해 백엔드가 점 표지로 바꾸거나 패스를 닫은 뒤로 미룬다(`WebGPURHICommandContext::beginEventMarker`).
     *          - 다른 파이프라인을 걸면 그 바인드 포인트의 셰이더 슬롯이 빈다(그래픽스는 정점 슬롯도). 같은 파이프라인을 다시 거는 것은 아무것도 바꾸지 않는다.
     *          바인딩 · 루트 상수 · 뷰포트 규약은 이 기반의 상태(`RHIRecordingBindings`) 하나이고, 백엔드는 드로우 · 디스패치 직전에 바뀐 것만 네이티브로 낸다 — 슬롯을 거는 호출은
     *          가상 호출 하나로 끝난다. 예전에는 다섯 백엔드가 슬롯 표를 따로 들어 PSO 바꿈 · 슬롯 범위 · 루트 상수 넘침 · 뷰포트의 가위가 저마다 달랐다.
     *          예전에는 백엔드마다 따로 지켜, Vulkan 만 패스 안의 업로드가 패스를 닫고 그 뒤 드로우를 조용히 버렸고(에디터 UI 가 화면에서 사라졌다) DX11 · DX12 · GL 은
     *          같은 위반이 그냥 지나가 시나리오가 놓쳤다. 이제 어느 백엔드로 돌려도 같은 위반이 같은 오류다. `beginCommandList` · `endCommandList` 는 리스트 쪽에만 뜻이 있다.
     */
    REFLECT( DevReflect )
    class SW_API IRHICommandContext : public IRHICommandList
    {
    public:
        REFLECT_BODY( DevReflect );
        IRHICommandContext();
        ~IRHICommandContext() override                             = default;
        IRHICommandContext( const IRHICommandContext& )            = delete;
        IRHICommandContext& operator=( const IRHICommandContext& ) = delete;

        void beginCommandList() override {}

        // ------------------------------------------------------------------------------
        // 바인딩 상태 — 여기서 적고, 백엔드는 드로우 · 디스패치 직전에 낸다
        // ------------------------------------------------------------------------------
        void                setViewport( const RHIViewport& viewport ) final;
        void                setScissorRect( const RHIScissorRect& rect ) final;
        void                setPipelineState( RHIPipelineStateHandle pso ) final;
        void                setVertexBuffer( uint32 slot, RHIBufferHandle buffer, uint32 stride, uint32 offset ) final;
        void                setIndexBuffer( RHIBufferHandle buffer, uint32 indexStride, uint32 offset ) final;
        void                setComputeRootConstants( uint32 num32BitValues, const void* pData, uint32 destinationOffsetIn32BitValues ) final;
        void                setGraphicsRootConstants( uint32 num32BitValues, const void* pData, uint32 destinationOffsetIn32BitValues ) final;
        void                bindConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot ) final;
        void                bindStructuredBuffer( RHIBufferSRVIndex index, uint32 slot ) final;
        RHIShaderTextureRef bindTextureParameter( RHITextureParameter parameter, RHITextureSRVIndex srv ) final;
        RHIShaderTextureRef bindComputeTextureParameter( RHITextureParameter parameter, RHITextureSRVIndex srv ) final;
        RHIShaderTextureRef bindComputeRWTexture( ComputeRWTextureSlot rwSlot, RHIUnorderedAccessIndex uav ) final;

        // ------------------------------------------------------------------------------
        // 렌더 패스
        // ------------------------------------------------------------------------------
        void beginRenderPass( const RHIRenderPassBeginInfo& passInfo ) final;
        /** @brief 열린 패스를 닫습니다. 열린 패스가 없어도 앞 패스가 이어 그리려고 열어 둔 네이티브 패스(`suspendRenderPass`)는 닫는다. */
        void endRenderPass() final;
        void suspendRenderPass() final;
        /** @brief 지금 렌더 패스가 열려 있으면 true 입니다(패스 안의 업로드 판정, `IRHIDevice::routeBufferUpload`). 이어 그리려고 열어 둔 패스는 닫힌 것으로 본다. */
        bool isRenderPassOpen() const { return _bRenderPassOpen; }
        /**
         * @brief 열린 패스의 회전과 논리 크기입니다. 첫 컬러 대상이 주 스왑체인 백버퍼면 장치의 서피스 회전, 그 밖(텍스처 · 보조 창 스왑체인)은 Identity 입니다.
         * @details 남이 연 패스에 그리는 쪽(에디터 ImGui — 렌더 스레드가 화면 대상으로 연다)이 대상을 몰라도 같은 판정(`IRHIDevice::getTargetTransform`)으로 돌린다.
         *          논리 크기는 열린 패스의 크기에서 구한다. 그리는 쪽이 따로 들고 있는 크기(UI 스레드가 뜬 화면 크기)는 창 크기가 바뀐 프레임에 대상과 어긋난다.
         *          열린 패스가 없으면 Identity · 크기 0 입니다.
         */
        [[nodiscard]] RHISurfaceRotation getOpenPassSurfaceRotation() const;
        /**
         * @brief 기반을 거치지 않고 이 스트림에 GPU 복사를 기록하기 전에 네이티브 패스를 닫습니다(`endRenderPass` 와 같다). 열어 둔 패스를 끊으면 `RT.RHI.renderPassResumesBrokenByCopy` 로 센다(컨텍스트의 복사와 같은 칸).
         * @details 복사를 프레임 스트림에 넣는 백엔드(DX12 · Vulkan 의 렌더 스레드 갱신, WebGPU 의 큐 쓰기 앞 제출)만 부른다. DX11 · GL 의 즉시 갱신은 네이티브 패스와 상관없어 패스 묶음이 이어진다.
         */
        void endRenderPassForCopy();

        // ------------------------------------------------------------------------------
        // 패스 안의 일 — 열린 패스가 없으면 버린다
        // ------------------------------------------------------------------------------
        void draw( uint32 vertexCount, uint32 startVertex ) final;
        void drawInstanced( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) final;
        void drawIndexedInstanced( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) final;
        void drawIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset ) final;
        void drawIndexedIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer,
                                  uint32 countBufferOffset ) final;

        // ------------------------------------------------------------------------------
        // 패스 밖의 일 — 열린 패스를 먼저 닫는다
        // ------------------------------------------------------------------------------
        void setComputePipelineState( RHIPipelineStateHandle pso ) final;
        void dispatchCompute( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) final;
        void dispatchThreads( uint32 threadCountX, uint32 threadCountY, uint32 threadCountZ ) final;
        void dispatchIndirect( RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset ) final;
        void transitionTextureToShaderRead( RHITextureHandle texture ) final;
        void transitionTextureToRenderTarget( RHITextureHandle texture ) final;
        void transitionTextureToUnorderedAccess( RHITextureHandle texture ) final;
        void transitionTextures( const RHITextureTransition* pTransition, uint32 count ) final;
        void blitTexture( RHITextureHandle sourceTexture, RHITextureHandle destinationTexture ) final;
        void transitionBuffer( RHIBufferHandle buffer, RHIBufferState newState ) final;
        void transitionBuffers( const RHIBufferTransition* pTransition, uint32 count ) final;
        void copyBufferToReadback( RHIBufferHandle source, RHIBufferHandle readback, uint32 sizeBytes ) final;
        void copyBufferRegion( RHIBufferHandle destination, uint64 destinationOffset, RHIBufferHandle source, uint64 sourceOffset, uint64 sizeBytes ) final;
        void uavBarrier( RHIBufferHandle buffer ) final;
        void uavBarrierTexture( RHITextureHandle texture ) final;
#if !defined( SW_SHIPPING ) // 개발 전용(장벽 누락 찾기 -gv_serializePasses) — 배포는 선언도 몸통도 없다
        void fullBarrier() final;
#endif
        void beginTextureAlias( RHITextureHandle texture ) final;

        // ------------------------------------------------------------------------------
        // 기록 경로의 상수 버퍼 쓰기 — 한 프레임에 한 버퍼는 한 번(`RHIContractValidator::recordConstantBufferWrite`)
        // ------------------------------------------------------------------------------
        /** @brief 이번 프레임에 이미 쓴 버퍼를 다시 쓰면 진단 오류를 남깁니다(DX12 · Vulkan · GL 은 앞 드로우도 마지막 값을 읽는다 — R-12). 쓰기는 그대로 낸다. */
        void updateConstantBuffer( RHIBufferHandle buffer, const void* pData, uint32 size ) final;
        /** @brief 구간 쓰기도 같은 진단(구간 오프셋별)을 지나 장치의 구간 쓰기 입구로 간다. */
        void updateConstantBufferSlice( const RHIBufferSlice& slice, const void* pData, uint32 size ) final;

    protected:
        /** @brief 이 문맥을 만든 디바이스입니다. 드로우 진단(`IRHIDevice::getDrawDiagnostics`)을 거기서 받는다 — 진단 횟수는 디바이스 멤버다. 기록 입구는 `isRecordable` 을 지난 뒤에 부른다(떼어 낸 문맥은 디바이스가 없다). */
        virtual IRHIDevice& getContextDevice() const = 0;
        /**
         * @brief 기록을 받을 네이티브 스트림(리스트 · 프레임 조각 · GL 문맥)이 있으면 true 입니다. 빌리지 못한 리스트, 디바이스를 떼어 낸 문맥, 초기화 전 장치는 false 다.
         * @details 장치 손실은 여기서 거르지 않는다. 잃은 장치에도 기록 호출은 합법이고(Vulkan 명세 Lost Device "It is still legal to call any API command on the device and child objects",
         *          https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#devsandqueues-lost-device), 거절은 제출 쪽(`IRHIDevice::isDeviceLost`)이 한다.
         *          언리얼 RHI 도 기록 중에는 손실을 묻지 않고 제출 · 표시 결과로 알아챈다.
         */
        [[nodiscard]] virtual bool hasNativeStream() const = 0;
        /**
         * @brief 네이티브 스트림이 있으면 true 입니다. 없으면 @p pOperation 이름으로 한 번 알리고(`RHI.RecordWithoutNativeStream`) false 이며, 부르는 쪽은 그 기록을 버린다.
         * @details 기록 입구는 모두 이 한 곳을 지난다. 표지 · 브레드크럼처럼 백엔드가 바로 받는 입구도 이것을 부른다. 입구마다 백엔드가 따로 보고 말없이 버리면
         *          빌리지 못한 리스트에 기록한 패스가 통째로 사라져도 흔적이 남지 않는다.
         */
        [[nodiscard]] bool isRecordable( const utf8* pOperation ) const;
        /**
         * @brief 드로우 · 디스패치가 걸 PSO 레코드 @p pRecord 를 그대로 돌려줍니다. 등록된 PSO 가 아니면(레코드가 없거나 @p isBuilt 가 거짓) 오류로 멈춘다.
         * @details 백엔드 계약(백엔드 전부 같음): 앞 PSO · 기본 상태로 대신 그리지 않고 조용히 건너뛰지도 않는다. PSO 가 0 이면 부르는 쪽이 드로우를 건너뛰는 것이
         *          렌더러의 규칙이라, 여기 닿은 것은 부르는 쪽의 결함이다(지운 핸들 · PSO 를 걸지 않은 드로우 · 컴퓨트 PSO 를 그래픽스로 건 것).
         * @param isBuilt 레코드에 @p point 의 네이티브 객체(그래픽스 셰이더 · 컴퓨트 셰이더)가 있는지 봅니다.
         */
        template <typename TRecord, typename TIsBuilt>
        [[nodiscard]] const TRecord* requirePipeline( const TRecord* pRecord, RHIBindPoint point, TIsBuilt&& isBuilt ) const
        {
            if ( pRecord == nullptr || isBuilt( *pRecord ) == false )
                reportMissingPipeline( point );
            return pRecord;
        }
        /** @brief `requirePipeline` 의 오류입니다(백엔드 이름 · 드로우/디스패치 · 핸들). */
        [[noreturn]] void reportMissingPipeline( RHIBindPoint point ) const;
        /**
         * @brief 네이티브 패스를 엽니다. 열린 패스는 기반이 이미 닫았고 뷰포트 · 가위는 기반이 이어서 건다. 상태 전이는 여기서 패스를 열기 전에 끝낸다.
         * @param outTargetExtent 첫 첨부(그 밉)의 크기입니다. 패스 크기는 이것과 @p beginInfo 의 크기 중 작은 쪽이다(`computePassExtent`).
         */
        virtual RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent ) = 0;
        /** @brief 요청한 크기(0 이면 타깃 크기)를 타깃 안으로 자른 패스 크기입니다. 네이티브 패스의 렌더 영역과 기본 뷰포트가 같은 값을 씁니다. */
        static RHIPhysicalExtent computePassExtent( const RHIRenderPassInfo& beginInfo, const RHIPhysicalExtent& targetExtent );
        /** @brief 열린 패스의 뷰포트를 겁니다. 가위는 건드리지 않는다 — 기반이 이어서 건다. */
        virtual void setViewportNative( const RHIViewport& viewport ) = 0;
        /** @brief 열린 패스의 가위를 겁니다. 패스 크기 안으로 이미 잘랐습니다. */
        virtual void setScissorRectNative( const RHIScissorRect& rect ) = 0;
        /** @brief 열린 네이티브 패스를 닫습니다. 기반이 열린 패스가 있을 때만 부른다. 패스는 `isRecordable` 을 지나야 열리므로 스트림이 있다(뷰포트 · 가위도 같다). */
        virtual void endRenderPassNative() = 0;
        /** @brief 드로우의 백엔드 몸통입니다. 개수가 0 인 드로우는 기반이 거르므로 오지 않는다. 인스턴스 없는 `draw` 도 인스턴스 1 개로 여기 온다. */
        virtual void drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance )                        = 0;
        virtual void drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) = 0;
        /**
         * @brief 간접 드로우의 백엔드 몸통입니다(@p bIndexed 면 인덱스 판). 인자 · 개수 버퍼의 범위 · 정렬은 `validateIndirectArgs` 가 보았으니 백엔드는 다시 보지 않는다.
         * @details 두 판은 부르는 API 와 인자 크기만 다르다. 개수 버퍼 · 멀티 드로우가 있는 백엔드는 길을 `RHIIndirectDrawPathInfo::select` 로 고른다.
         */
        virtual void drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed )                               = 0;
        virtual void dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) = 0;
        /** @brief 간접 디스패치의 백엔드 몸통입니다. 커맨드는 하나이고 개수 버퍼는 없다. */
        virtual void dispatchIndirectNative( const RHICheckedIndirectArgs& args ) = 0;
        /**
         * @brief 텍스처 전이의 백엔드 몸통입니다. 단일 전이(`prepareTextureFor*`)도 원소 하나로 여기 온다. 핸들 0 원소는 기반이 뺐다.
         * @details 네이티브 배리어를 묶을 수 있는 백엔드(DX12 · Vulkan)는 한 번에 내고, 나머지는 원소마다 상태별로 처리한다.
         */
        virtual void transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) = 0;
        /** @brief 허용 조합을 지난 블릿입니다(같은 형식 · 같은 크기의 컬러 렌더 타깃 Texture2D 둘, 밉 0 · 면 0). 렌더 패스는 닫혀 있다. 백엔드는 모양을 다시 보지 않는다. */
        virtual void blitTextureNative( const RHICheckedTextureBlit& blit ) = 0;
        /** @brief 버퍼 전이의 백엔드 몸통입니다. 단일 전이(`transitionBuffer`)도 원소 하나로 여기 온다. */
        virtual void transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) = 0;
        /**
         * @brief `copyBufferToReadback` 의 백엔드 몸통입니다(렌더 패스는 닫혀 있고 핸들 · 크기는 검사를 지났다 — `getCopyBytes` 를 그대로 옮긴다).
         * @details 기본은 오프셋 0 의 구간 복사(`copyBufferRegionNative`)다. 되읽기에 따로 할 일이 있는 백엔드(Vulkan 호스트 배리어 · WebGPU 맵 해제)만 재정의한다.
         */
        virtual void copyBufferToReadbackNative( const RHICheckedBufferReadback& copy );
        /** @brief 버퍼의 바이트 크기입니다. 모르는(놓은) 핸들이면 0 입니다. 복사의 범위 검사(`copyBufferRegion` · `copyBufferToReadback`)가 백엔드마다 갈리지 않게 여기서 묻는다. */
        virtual uint64 findBufferBytes( RHIBufferHandle buffer ) const = 0;
        /** @brief `copyBufferRegion` 의 백엔드 몸통입니다(렌더 패스는 닫혀 있다). 범위 · 정렬 · 같은 버퍼는 검사를 지났으니 백엔드는 다시 보지 않는다. */
        virtual void copyBufferRegionNative( const RHICheckedBufferCopy& copy ) = 0;
        /** @brief `uavBarrier` 의 백엔드 몸통입니다(렌더 패스는 닫혀 있고 버퍼는 UAV 를 가진 살아 있는 버퍼다). */
        virtual void uavBarrierNative( const RHICheckedUAVBarrier& barrier ) = 0;
        /** @brief `uavBarrierTexture` 의 백엔드 몸통입니다(핸들 0 은 기반이 걸렀고 렌더 패스는 닫혀 있다). */
        virtual void uavBarrierTextureNative( RHITextureHandle texture ) = 0;
        /** @brief `fullBarrier` 의 백엔드 몸통입니다(렌더 패스는 닫혀 있다). 배포에도 선언되지만 부르는 `fullBarrier` 가 개발 구성에만 있다. */
        virtual void fullBarrierNative() = 0;
        /** @brief `beginTextureAlias` 의 백엔드 몸통입니다(핸들 0 은 기반이 걸렀고 렌더 패스는 닫혀 있다). 겹쳐 놓기가 없는 백엔드는 할 일이 없다. */
        virtual void beginTextureAliasNative( RHITextureHandle /*texture*/ ) {}
        /**
         * @brief 버퍼의 이번 프레임 슬롯(DX11 은 이 리스트의 판)에 씁니다. 두 번째 쓰기 진단과 범위(쓰기 칸 하나) 검사는 기반이 이미 했다.
         * @details 기본은 오프셋 0 의 구간 쓰기(`IRHIDevice::writeConstantBufferSliceNative`)다. 커맨드 스트림이 버퍼 판을 갖는 백엔드(DX11 · WebGPU)만 재정의한다.
         */
        virtual void updateConstantBufferNative( const RHICheckedBufferWrite& write );
        /** @brief 네이티브 기록을 닫습니다. 열어 둔 네이티브 패스는 기반이 이미 닫았다. 리스트가 없는 문맥(프레임 스트림)은 할 일이 없다. */
        virtual void endCommandListNative() {}
        /**
         * @brief 이어 그리려고 열어 둔 네이티브 패스를 닫지 않고 @p command 를 기록할 수 있으면 true 입니다. 기본은 false 다.
         * @details DX12 · Vulkan · WebGPU 는 네이티브 패스 안에 배리어 · 복사 · 디스패치를 기록할 수 없어 기본값을 쓴다. 패스 객체가 없는 DX11 · GL 은 걸어 둔 렌더 타깃을
         *          건드리지 않는 종류만 true 로 답해 패스 묶음을 잇는다(언리얼 RHI 도 패스 경계는 백엔드 몫이다).
         */
        virtual bool canRecordInsideSuspendedRenderPass( RHIOutOfPassCommand /*command*/ ) const { return false; }

        /** @brief 네이티브 기록 스트림을 새로 열었습니다(리스트 시작 · 프레임 스트림의 새 조각) — 걸린 것이 없다. 백엔드가 스트림을 여는 자리에서 부릅니다. */
        void resetBindings();
        /** @brief 네이티브 바인딩을 다른 것이 지웠습니다(DX11 `ClearState`, GL 의 다른 바인드 포인트) — 걸린 것을 다음 드로우 · 디스패치가 다시 냅니다. */
        void markBindingsDirty();

    private:
        // 컴퓨트 레지스터 번호 걸기 — 기반(`IRHIPassCommandList`)에서도 private 이다(`ComputeShaderBindings` 만 부른다)
        void bindComputeConstantBuffer( RHIBufferSRVIndex constantBufferIndex, uint32 slot ) final;
        void bindComputeStructuredBuffer( RHIBufferSRVIndex index, uint32 slot ) final;
        void bindComputeUAV( RHIUnorderedAccessIndex index, uint32 slot ) final;

        /** @brief 종류의 칸([@p firstSlot, @p endSlot) 안)에 겁니다. 칸이 범위 밖이면 @p pOperation 이름으로 알리고 버립니다. */
        void bindSlot( RHIBindPoint point, RHIShaderSlotType type, uint32 firstSlot, uint32 endSlot, RHIDescriptorIndex index, uint32 slot, const utf8* pOperation );
        /** @brief 새 PSO 를 건 @p point 에 셰이더 메시지 링을 겁니다(`IRHIDevice::getGPUMessageUAV`). PSO 가 바뀌면 슬롯이 비므로 그때마다 건다. 링이 없으면 아무것도 하지 않습니다. */
        void bindGPUMessageRing( RHIBindPoint point );
        /** @brief 루트 상수를 씁니다. 블록을 넘으면 @p pOperation 이름으로 알리고 버립니다. */
        void writeRootConstants( RHIBindPoint point, uint32 count, const void* pData, uint32 firstDword, const utf8* pOperation );
        /** @brief (개발 구성) 새로 건 PSO @p pso 의 셰이더가 읽는 루트 상수 칸 수를 @p point 의 대조에 적습니다. */
        void beginRootConstantPipeline( RHIBindPoint point, RHIPipelineStateHandle pso );
        /**
         * @brief (개발 구성) 드로우 · 디스패치 @p pOperation 앞에서 C++ 가 쓴 루트 상수 칸을 PSO 셰이더의 블록과 견주고, 어긋나면 알립니다(`RHI.RootConstantsMismatch`). 드로우는 그대로 낸다.
         * @details 셰이더마다 블록 이름이 같아(`SwRootConstants`) 굽기의 이름 표로는 C++ 형식과 묶을 수 없고, 컴퓨트 · 풀스크린 패스는 블록 내용이 패스 데이터로 정해진다.
         *          그래서 PSO 를 만들 때 리플렉션에서 읽은 크기를 실행 중 쓴 칸과 견준다(언리얼 RHI 검증이 디스패치마다 셰이더 매개변수가 다 걸렸는지 보는 자리).
         */
        void validateRootConstants( RHIBindPoint point, const utf8* pOperation );
        /** @brief 가위를 패스 안으로 잘라 겁니다. */
        void applyScissorRect( const RHIScissorRect& rect );
        /** @brief (개발 구성) 패스가 거는 컬러 · 깊이 타깃을 이번 프레임이 쓴다고 적습니다(`recordTextureUse`). */
        void recordPassTargetUse( const RHIRenderPassInfo& beginInfo );
        /** @brief 뷰포트 · 가위를 패스 전체로 되돌립니다. 새로 연 패스와 이어 그린 패스가 같은 상태로 시작한다. */
        void resetPassViewport();

        /**
         * @brief 패스 밖의 일 @p pOperation 앞에서 열린 패스를 닫습니다. 열려 있었으면 알린다(`RHIDrawDiagnostics::reportRenderPassInterrupted`). 닫기는 그대로 한다.
         * @details 이어 그리려고 열어 둔 패스는 백엔드가 @p command 를 그 안에 기록하지 못할 때만 알리지 않고 닫으며 `RT.RHI.renderPassResumesBrokenBy*` 로 센다.
         */
        void endRenderPassBefore( const utf8* pOperation, RHIOutOfPassCommand command );
        /** @brief `suspendRenderPass` 가 열어 둔 네이티브 패스를 지금 닫습니다. 없으면 아무 일도 하지 않습니다. */
        void closeSuspendedRenderPass();
        /** @brief 열어 둔 패스를 @p command 때문에 닫을 때 그 까닭의 칸에 셉니다(`renderPassesResumed` 의 짝). 닫기는 부르는 쪽이 한다. */
        static void countBrokenResume( RHIOutOfPassCommand command );
        /** @brief 드로우를 내도 되는지 봅니다. 패스가 없으면 false 이고, 백버퍼가 없던 패스면 조용히, 스트림이 없으면 `isRecordable` 이 @p pOperation 으로, 그 밖은 패스 없음으로 알린다. */
        [[nodiscard]] bool isDrawAllowed( const utf8* pOperation ) const;
        /**
         * @brief 드로우가 읽는 기하 버퍼 범위가 버퍼 안인지 봅니다(`findBufferBytes`). 인덱스 드로우는 [시작, 시작 + 개수) 인덱스 전체를, 정점 드로우는 정점 슬롯마다 시작 정점을 본다.
         * @details 인스턴스 슬롯 스트림은 시작 정점과 무관해 보지 않는다. 범위 밖이면 @p pOperation 이름으로 알리고 false 입니다(부르는 쪽은 드로우를 버린다).
         *          버퍼 밖 읽기는 D3D11 은 0, Vulkan 은 robustBufferAccess 없이는 정의되지 않은 동작이라 백엔드마다 그림이 갈린다.
         */
        [[nodiscard]] bool isGeometryRangeInside( uint32 count, uint32 start, bool bIndexed, const utf8* pOperation ) const;
        /** @brief `drawIndirect` · `drawIndexedIndirect` 의 몸통입니다(@p bIndexed 면 인덱스 판 — 인자 크기와 인덱스 버퍼 오프셋 검사만 다르다). */
        void recordIndirectDraw( bool bIndexed, RHIBufferHandle argumentBuffer, uint32 argumentBufferOffset, uint32 drawCount, RHIBufferHandle countBuffer, uint32 countBufferOffset, const utf8* pOperation );
        /** @brief 텍스처 핸들이 0 이 아니면 true 입니다. 0 이면 @p pOperation 이름으로 알리고 false 입니다(백버퍼는 `kRHIBackBufferTexture`). */
        [[nodiscard]] bool isTextureHandleValid( RHITextureHandle texture, const utf8* pOperation ) const;
        /** @brief `prepareTextureFor*` 셋의 몸통입니다. 핸들을 보고 패스를 닫은 뒤 원소 하나짜리 `transitionTexturesNative` 로 낸다. */
        void prepareTexture( RHITextureHandle texture, RHITextureState state, const utf8* pOperation );
        /** @brief 버퍼를 만든 입구의 종류가 @p allowed 안인지 장치의 팩토리에 묻습니다(`IRHIDevice::validateBufferType`, 아니면 알리고 false). */
        [[nodiscard]] bool validateBufferType( RHIBufferHandle buffer, RHIBufferTypeSet allowed, const utf8* pOperation ) const;
        /** @brief 두 버퍼의 바이트 수(`findBufferBytes`)로 간접 인자의 범위 · 정렬을 봅니다(`RHICheckedIndirectArgs::check`). 개수 버퍼가 0 이면 그 칸은 보지 않는다. */
        [[nodiscard]] RHICheckedIndirectArgs validateIndirectArgs( RHIBufferHandle argumentBuffer, uint32 argumentOffset, uint32 commandCount, uint32 commandBytes, RHIBufferHandle countBuffer,
                                                                   uint32 countOffset, const utf8* pOperation ) const;

        /** @brief (개발 구성) 이번 프레임이 @p buffer 의 전이 · 복사를 기록한다고 적습니다 — 다른 스레드의 갱신 판정(`RHIContractValidator::recordBufferUpload`)이 읽는다. */
        void recordBufferUse( RHIBufferHandle buffer );
        /** @brief 간접 그리기 · 디스패치가 읽는 인자 버퍼와 개수 버퍼를 `recordBufferUse` 로 적습니다. */
        void recordIndirectArgsUse( const RHICheckedIndirectArgs& args );
        /** @brief (개발 구성) 이번 프레임이 @p texture 의 전이 · 복사 · 렌더 타깃을 기록한다고 적습니다 — 전송 판정(`IRHIDevice::acceptTextureUpload`)이 읽는다. */
        void recordTextureUse( RHITextureHandle texture );

        /** @brief (개발 구성) 컴퓨트 슬롯에 건 버퍼를 지금 PSO 와 함께 `RHIComputeBindingLog` 에 적습니다(버퍼 보기 — 기록이 켜져 있을 때만). */
        void recordComputeBindings();

        /** @brief 장치가 네이티브 bindless 인지입니다. 스트림마다 처음 한 번만 장치에 묻는다. */
        bool isNativeBindless() const;
        /** @brief `bindTextureParameter` · `bindComputeTextureParameter` 의 몸통입니다(단계 @p point 만 다르다). */
        RHIShaderTextureRef bindTextureAt( RHIBindPoint point, RHITextureParameter parameter, RHITextureSRVIndex srv, const utf8* pOperation );
        /**
         * @brief @p next 가 열린 채 남은 @p open 을 이어 그릴 수 있으면 true 입니다 — 같은 첨부(밉 · 면) · 크기 · 스왑체인이고, 저장 동작이 같거나 @p next 가 버리며(DontCare), @p next 의 로드가 모두 Load · DontCare 다.
         * @details Clear 는 패스를 새로 열어야 한다(패스 안 지우기는 백엔드마다 다르다). 열 때 버리기로 정한 첨부를 뒤 패스가 저장하려 하면 끝 동작이 뒤 패스의 뜻과 어긋난다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool canResumeRenderPass( const RHIRenderPassInfo& open, const RHIRenderPassInfo& next );

    protected:
        /** @brief 이어 그리려고 열어 둔 네이티브 패스를 닫은 뒤 기록을 닫습니다(`endCommandListNative`). 열린 네이티브 패스를 안고 닫힌 리스트는 낼 수 없다. */
        void endCommandList() final;

    protected:
        RHIRecordingBindings _bindings; ///< 이 스트림에 건 것 — 쓰는 쪽은 기반, 백엔드는 낸 것을 표시한다

    private:
        RHIRenderPassInfo  _openPassInfo{};     ///< 네이티브로 연 패스의 값 — 이어 그릴 수 있는지(`canResumeRenderPass`) 본다
        RHIPhysicalExtent  _passExtent{};       ///< 열린 패스의 크기
        RHIThreadGroupSize _computeGroupSize{}; ///< 걸려 있는 컴퓨트 PSO 의 그룹 크기(`setComputePipelineState`)
        uint8              _bRenderPassOpen         : 1;
        uint8              _bRenderPassNoBackBuffer : 1;
        uint8              _bRenderPassSuspended    : 1; ///< 논리 패스는 닫혔고 네이티브 패스는 열려 있다(`suspendRenderPass`)
        // 텍스처를 걸 때마다 장치의 가상 두 번(`getContextDevice` · `supportsNativeBindlessSampling`)을 부르지 않게 스트림마다 처음 한 번만 묻는다(`resetBindings` 가 지운다).
        mutable uint8 _bNativeBindlessKnown : 1;
        mutable uint8 _bNativeBindless      : 1;
    };
} // namespace sw
