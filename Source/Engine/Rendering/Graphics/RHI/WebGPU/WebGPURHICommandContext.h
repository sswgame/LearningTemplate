/**
 * @file WebGPURHICommandContext.h
 * @brief WebGPU 기록 컨텍스트입니다(프레임 스트림 · 패스별 커맨드 리스트가 같은 형식). 슬롯은 DX11 처럼 기록 상태에 적었다가 그리기 · 디스패치 직전에 바인드 그룹 0 으로 짓습니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"
#include "Engine/Rendering/Graphics/RHI/WebGPU/WebGPURHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/WebGPU/WebGPURHIUtil.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class WebGPURHICommandContext
     * @brief WebGPU 명령을 내는 구현체입니다. 프레임 스트림은 디바이스의 프레임 인코더에, 리스트는 자기 인코더에 기록합니다(`_bOwnEncoder`).
     * @details 리스트도 이 형식 그대로다(`createCommandList`). 리스트는 만들 때 디바이스의 살아 있는 목록에 들고(`RHILiveCommandListTracker`), 디바이스의 `executeCommandList` 가
     *          닫은 커맨드 버퍼를 프레임 스트림 순서에 끼워 제출한다. 언리얼 `IRHICommandContext` 처럼 백엔드 기록 형식은 하나다(감싸는 리스트가 넘기기만 했다).
     */
    class WebGPURHICommandContext : public IRHICommandContext
    {
    public:
        /** @brief @p bOwnEncoder 가 거짓이면 디바이스의 프레임 인코더에 기록하는 프레임 스트림입니다. 참이면 리스트다 — 디바이스에 등록하고 `beginCommandList` 가 자기 인코더를 연다. */
        WebGPURHICommandContext( WebGPURHIDevice* pDevice, bool bOwnEncoder );
        ~WebGPURHICommandContext() override;
        WebGPURHICommandContext( const WebGPURHICommandContext& )            = delete;
        WebGPURHICommandContext& operator=( const WebGPURHICommandContext& ) = delete;

        void beginCommandList() override;
        /** @brief `endCommandList` 가 닫은 커맨드 버퍼를 넘깁니다(소유가 옮겨 간다). 없으면 nullptr 입니다. */
        [[nodiscard]] WebGPUOwned<WGPUCommandBuffer> takeFinishedCommandBuffer();
        /** @brief 디바이스가 먼저 내려갔다 — 들고 있는 WebGPU 객체를 놓고 디바이스를 잊습니다(`RHILiveCommandListTracker::detachAll`). */
        void detachFromDevice();
        /** @brief 프레임 스트림이 새 프레임을 기록하기 시작합니다 — 걸린 것이 없다(다른 백엔드의 새 커맨드 버퍼와 같다). */
        void beginRecording() { resetBindings(); }
        /** @brief 열린 계산 패스를 닫습니다(렌더 패스 · 복사 앞, 리스트 끝). */
        void endComputePass();
        /**
         * @brief 이 지점의 GPU 시각을 @p slotIndex 에 적습니다(빈 계산 패스의 시작 시각). 렌더 패스 안이면 적지 않고 오류로 남긴다. 엔진은 패스 사이에서만 적는다.
         * @details 이어 그리려고 열어 둔 패스(`suspendRenderPass`) 사이의 시각은 그 네이티브 패스를 닫을 때 미뤄 적는다. 그래서 묶음의 시간은 첫 패스에 붙는다.
         */
        void writeTimestamp( uint32 slotIndex ) override;

        /**
         * @brief 디버그 그룹을 엽니다. 열린 렌더 패스면 패스 인코더에, 패스 밖이면 명령 인코더에 건다.
         * @details 열어 둔 패스 사이(다음 패스의 구간)는 패스 인코더의 점 표지(insertDebugMarker)로 남긴다. 그룹으로 열면 패스 인코더를 닫기 전에 짝을 맞춰야 해서 이어 그리기가 끊긴다.
         */
        void beginEventMarker( const utf8* pName ) override;
        /** @brief 연 곳의 그룹을 닫습니다. 명령 인코더의 그룹을 네이티브 패스가 열린 동안 닫으면 그 패스를 닫은 뒤로 미룬다. */
        void endEventMarker() override;
        /** @brief WebGPU 에는 GPU 브레드크럼이 없다(`_bGPUBreadcrumbs` 거짓) — 디버그 표지만 남긴다. */
        void writeBreadcrumb( uint32 markerID ) override;

    protected:
        void                     endCommandListNative() override;
        void                     updateConstantBufferNative( const RHICheckedBufferWrite& write ) override;
        IRHIDevice&              getContextDevice() const override;
        bool                     hasNativeStream() const override;
        RHIRenderPassBeginResult beginRenderPassNative( const RHIRenderPassInfo& beginInfo, RHIPhysicalExtent& outTargetExtent ) override;
        void                     setViewportNative( const RHIViewport& viewport ) override;
        void                     setScissorRectNative( const RHIScissorRect& rect ) override;
        void                     endRenderPassNative() override;
        void                     drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) override;
        void                     drawIndexedInstancedNative( uint32 indexCount, uint32 instanceCount, uint32 startIndex, int32 baseVertex, uint32 startInstance ) override;
        void                     drawIndirectNative( const RHICheckedIndirectArgs& args, bool bIndexed ) override;
        void                     dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) override;
        void                     dispatchIndirectNative( const RHICheckedIndirectArgs& args ) override;
        /**
         * @brief WebGPU 는 자원 상태를 구현이 따라간다 — 전이가 없다(언리얼 · 유니티의 WebGPU 백엔드도 같다, 기억). 읽기로 넘기는 깊이 텍스처만 여기서 R32 실수 사본을 채운다.
         * @details 깊이를 읽는 셰이더는 사본을 읽는다(`WebGPURHIDevice::createDepthSampleCopy`). 다른 백엔드도 깊이를 읽기 전에 읽기 전이를 내는 계약이라(Vulkan 레이아웃 전이) 자리가 같다.
         */
        void   transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override;
        void   blitTextureNative( const RHICheckedTextureBlit& blit ) override;
        void   transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) override;
        void   copyBufferToReadbackNative( const RHICheckedBufferReadback& copy ) override;
        uint64 findBufferBytes( RHIBufferHandle buffer ) const override;
        void   copyBufferRegionNative( const RHICheckedBufferCopy& copy ) override;
        /** @brief 같은 패스 안의 디스패치 사이는 구현이 순서를 지킨다 — 배리어가 없다. */
        void uavBarrierNative( const RHICheckedUAVBarrier& /*barrier*/ ) override {}
        void uavBarrierTextureNative( RHITextureHandle /*texture*/ ) override {} ///< 패스 경계가 저장 텍스처 쓰기를 동기화한다(버퍼 판과 같다)
        void fullBarrierNative() override {}                                     ///< 장벽 API 가 없다. 구현이 패스 경계마다 사용 범위를 동기화해 패스가 이미 직렬이다

    private:
        /** @brief 그리기 · 디스패치 하나가 거는 그룹 0 과 그 동적 오프셋(바인딩 번호 차례 — 명세가 그 차례로 받는다)입니다. */
        struct BoundGroup
        {
            WGPUBindGroup _group{ nullptr };
            uint32        _dynamicOffsetCount{ 0 };
            uint32        _arrDynamicOffset[WebGPUPipelineRecord::kMaxDynamicUniformBuffers]{};

            /** @brief 같은 그룹을 같은 동적 오프셋으로 거는지입니다(열린 패스에 이미 건 것을 다시 걸지 않으려고 본다). */
            [[nodiscard]] bool isSame( const BoundGroup& other ) const
            {
                if ( _group != other._group || _dynamicOffsetCount != other._dynamicOffsetCount )
                    return false;
                for ( uint32 index = 0; index < _dynamicOffsetCount; ++index )
                {
                    if ( _arrDynamicOffset[index] != other._arrDynamicOffset[index] )
                        return false;
                }
                return true;
            }
        };

        /** @brief 기록 하나의 상태입니다(프레임 스트림 · 리스트마다 하나). */
        struct RecordingState
        {
            /** @brief 바인드 포인트 하나의 루트 상수 칸입니다 — 지금 루트 상수를 담은 상수 링 칸(같은 값이면 그리기마다 새 칸을 받지 않는다: 바인드 그룹 캐시가 맞으려면 칸이 같아야 한다). */
            struct RootSlice
            {
                WGPUBuffer _buffer{ nullptr };
                uint64     _offset{ 0 };
                uint64     _serial{ 0 }; ///< 그 칸을 받은 프레임 시리얼(다른 프레임이면 링이 다시 쓰였다)
            };

            /**
             * @brief 바인드 포인트 하나에 마지막으로 받은 그룹과 그 항목입니다. 다음 그리기의 항목이 같으면 캐시의 해시 · 맵 검색 없이 같은 그룹을 다시 건다.
             * @details 캐시 세대(`WebGPURHIDevice::BindGroupCache::getGeneration`)가 같을 때만 쓴다. 세대가 바뀌면 캐시가 그 그룹을 놓았을 수 있다.
             *          동적 오프셋 칸의 항목은 오프셋 0 으로 적는다 — 루트 상수 · 이름 바꾼 상수 버퍼의 링 칸이 바뀌어도 항목이 같아 그룹을 다시 짓지 않는다.
             */
            struct BindGroupMemo
            {
                WGPUBindGroupLayout        _layout{ nullptr };
                vector<WGPUBindGroupEntry> _listEntry{};
                WGPUBindGroup              _group{ nullptr };
                uint32                     _generation{ 0 };
                uint64                     _bindlessSerial{ 0 }; ///< 항목을 풀 때의 `WebGPURHIDevice::findBindlessChangeSerial`
            };

            RootSlice                  _arrRootSlice[RHIRecordingBindings::kBindPointCount]{};
            BindGroupMemo              _arrGroupMemo[RHIRecordingBindings::kBindPointCount]{};
            vector<WGPUBindGroupEntry> _listScratchEntry{};   ///< `getOrCreateBindGroup` 이 항목을 모으는 임시 목록(그리기마다 새로 잡지 않는다). 메모와 맞바꿔 용량이 돌아다닌다
            RHIPipelineStateHandle     _boundRenderPSO{ 0 };  ///< 열린 패스에 실제로 건 파이프라인(바뀔 때만 다시 건다)
            RHIPipelineStateHandle     _boundComputePSO{ 0 }; ///< 열린 계산 패스에 실제로 건 파이프라인(렌더와 같다)
            /// 열린 패스에 실제로 건 그룹 0 과 동적 오프셋입니다(바인드 포인트마다). 같은 그룹 · 오프셋이면 다시 걸지 않는다 — 브라우저에서 호출 하나는 JS 호출 하나다. 패스가 열리고 닫힐 때 지운다.
            BoundGroup                          _arrSetGroup[RHIRecordingBindings::kBindPointCount]{};
            WebGPUOwned<WGPURenderPassEncoder>  _renderPass{}; ///< 놓으면 닫힌다(`WebGPUHandleRelease`)
            WebGPUOwned<WGPUComputePassEncoder> _computePass{};
        };

        /** @brief 지금 기록할 인코더입니다(프레임 스트림은 디바이스 것, 리스트는 자기 것). */
        WGPUCommandEncoder getEncoder() const;
        /** @brief 계산 패스를 엽니다(없으면). 렌더 패스가 열려 있으면 기반이 이미 닫았다. */
        WGPUComputePassEncoder ensureComputePass();
        /**
         * @brief 파이프라인의 그룹 0 과 동적 오프셋을 @p point 의 지금 슬롯으로 찾거나 짓습니다(장치의 프레임 캐시 — 그룹은 캐시가 가진다). 셰이더가 자원을 쓰지 않으면 그룹이 nullptr 입니다(걸지 않는다).
         * @details 앞 그리기 뒤로 슬롯 비트 · 번호 표가 그대로면 텍스처 · 버퍼 · 샘플러 항목은 메모의 것을 쓰고 상수 버퍼 항목만 다시 푼다.
         *          루트 상수 칸은 값이 바뀔 때만 새로 받는다(`RHIRecordingBindings::RootConstants::isDirty`). 상수 버퍼 칸의 링 오프셋은 동적 오프셋이라 그룹 항목에 들지 않는다.
         */
        [[nodiscard]] BoundGroup getOrCreateBindGroup( const WebGPUPipelineRecord& pipeline, RHIBindPoint point );
        /** @brief 텍스처 칸 @p slot 에 걸 뷰입니다. 걸지 않은 칸은 기본 텍스처다. 깊이 텍스처는 이 프레임에 채운 R32 사본이어야 한다 — 아니면 오류로 남긴다(`transitionTextureToShaderRead` 누락). */
        [[nodiscard]] WGPUTextureView resolveSampledView( uint32 slot, RHIDescriptorIndex index ) const;
        /** @brief 그리기 직전에 파이프라인 · 그룹 · 정점 버퍼를 겁니다. 걸 수 없으면 false 이고 그리기를 버린다. */
        [[nodiscard]] bool prepareDraw();
        /** @brief 인덱스 버퍼를 겁니다(인덱스 그리기). 걸지 않았거나 부서졌으면 false 입니다. */
        [[nodiscard]] bool prepareIndexBuffer();
        /** @brief 디스패치 직전에 계산 파이프라인과 그룹을 겁니다. 등록된 계산 PSO 가 없으면 오류로 멈춘다(네 백엔드와 같은 계약). */
        [[nodiscard]] WGPUComputePassEncoder prepareDispatch();
        /** @brief 논리 패스는 닫혔고 네이티브 패스 인코더는 열려 있으면(`suspendRenderPass`) true 입니다. 명령 인코더는 패스 인코더를 닫을 때까지 쓸 수 없다. */
        [[nodiscard]] bool isRenderPassSuspended() const { return _state._renderPass != nullptr && isRenderPassOpen() == false; }

        /** @brief 연 디버그 그룹이 걸린 곳입니다. 닫을 때 같은 곳에서 닫는다(빈 스택의 pop 은 인코더를 무효로 만든다). */
        ENUM()
        enum class DebugGroupTarget : uint8
        {
            CommandEncoder,
            RenderPass,
            PointMarker, ///< 열어 둔 패스 사이라 점 표지만 남겼다 — 닫을 것이 없다
        };

    private:
        WebGPURHIDevice*                _pDevice;
        WebGPUOwned<WGPUCommandEncoder> _ownEncoder;
        WebGPUOwned<WGPUCommandBuffer>  _finishedCommandBuffer;
        RecordingState                  _state;
        vector<DebugGroupTarget>        _listDebugGroupTarget;       ///< 연 디버그 그룹의 스택(`beginEventMarker` 가 쌓는다)
        vector<uint32>                  _listDeferredTimestampSlot;  ///< 열어 둔 패스 사이에 온 타임스탬프 칸 — 네이티브 패스를 닫은 뒤 적는다
        uint32                          _deferredDebugGroupPopCount; ///< 네이티브 패스가 열린 동안 온 명령 인코더 그룹의 닫기 — 패스를 닫은 뒤 닫는다
        uint8                           _bOwnEncoder : 1;
        [[maybe_unused]] uint8          _reserved    : 7;
    };

} // namespace sw
