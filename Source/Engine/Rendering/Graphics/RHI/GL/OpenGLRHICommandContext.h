#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandContext.h"

namespace sw
{
    struct OpenGLRecordingState;
    struct RHIBufferTransition;
    struct RHITextureTransition;

    class OpenGLRHIDevice;

    class OpenGLRHICommandContext : public IRHICommandContext
    {
    public:
        /**
         * @brief 디바이스의 기록 상태를 쓰는 컨텍스트를 만듭니다. @p bCommandList 가 참이면 커맨드 리스트(`createCommandList`), 거짓이면 프레임 스트림입니다.
         * @details GL 은 커맨드 버퍼가 없는 스레드 종속 상태 머신이라 리스트도 매 호출을 곧바로 GL API 로 낸다. 리스트와 프레임 스트림이 다른 것은 기록 범위(`beginCommandList`)와
         *          타임스탬프뿐이라 따로 감싸는 형식을 두지 않는다(언리얼 `FOpenGLDynamicRHI` 도 컨텍스트 하나다).
         */
        OpenGLRHICommandContext( OpenGLRHIDevice* pDevice, bool bCommandList );
        ~OpenGLRHICommandContext() override = default;

        /** @brief 리스트면 기록 시작 시점에 GL 컨텍스트를 이 스레드에 바인딩합니다(RenderThread 가 이미 바인딩했어도 해가 없는 재확인). 프레임 스트림은 할 일이 없습니다. */
        void beginCommandList() override;
        /** @brief 리스트면 이 지점의 GPU 시각을 슬롯에 적습니다(`OpenGLRHIDevice::writeTimestampSlot`). 프레임 스트림은 적지 않습니다. */
        void writeTimestamp( uint32 slotIndex ) override;

        /** @brief 새 기록 스트림입니다(프레임 시작 · 리스트 시작) — 건 것이 없다. GL 상태는 하나라 앞 스트림이 남긴 것은 다음 드로우 · 디스패치가 뗍니다. */
        void beginRecording();

        void blitTextureNative( const RHICheckedTextureBlit& blit ) override;
        /** @brief OpenGL 은 리소스 상태를 추적하지 않아 원소마다 읽기 · UAV 앞의 `glMemoryBarrier` 만 칩니다. 렌더 타깃은 할 일이 없습니다. */
        void                     transitionTexturesNative( const RHITextureTransition* pTransition, uint32 count ) override;
        void                     drawInstancedNative( uint32 vertexCount, uint32 instanceCount, uint32 startVertex, uint32 startInstance ) override;
        void                     dispatchComputeNative( uint32 threadGroupCountX, uint32 threadGroupCountY, uint32 threadGroupCountZ ) override;
        void                     setViewportNative( const RHIViewport& viewport ) override;
        void                     setScissorRectNative( const RHIScissorRect& rect ) override;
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
        /** @brief 전이(glMemoryBarrier) · 버퍼 복사 · 디스패치는 걸어 둔 FBO 를 바꾸지 않아 true 입니다. 블릿은 읽기 · 그리기 FBO 를 바꿔 걸므로 false 다. */
        bool   canRecordInsideSuspendedRenderPass( RHIOutOfPassCommand command ) const override;
        void   transitionBuffersNative( const RHIBufferTransition* pTransition, uint32 count ) override;
        uint64 findBufferBytes( RHIBufferHandle buffer ) const override;
        void   copyBufferRegionNative( const RHICheckedBufferCopy& copy ) override;
        void   uavBarrierNative( const RHICheckedUAVBarrier& barrier ) override;
        void   uavBarrierTextureNative( RHITextureHandle texture ) override;
        void   fullBarrierNative() override;

    private:
        /**
         * @brief 바뀐 셰이더 슬롯 · 루트 상수를 겁니다. 드로우 · 디스패치 직전에 부릅니다.
         * @details GL 의 바인딩 지점은 컨텍스트에 하나이고 바인드 포인트(그래픽스 · 컴퓨트)도 가리지 않는다 — 마지막에 건 쪽이 다른 스트림 · 다른 바인드 포인트면 그쪽이 건 것을 떼고 이쪽 것을 모두 다시 건다.
         */
        void flushBindings( RHIBindPoint point );
        /** @brief b 슬롯에 겁니다(UBO). 페이지 구간이면 `glBindBufferRange`, 아니면 `glBindBufferBase` 입니다(감사 R-4). 무효 번호면 뗍니다. */
        void bindUniformSlot( uint32 slot, RHIDescriptorIndex index );
        /** @brief t 슬롯에 겁니다 — 버퍼 칸은 SSBO(레지스터 번호 그대로), 텍스처 칸은 텍스처 유닛입니다. 무효 번호면 뗍니다. */
        void bindResourceSlot( uint32 slot, RHIDescriptorIndex index );
        /** @brief u 슬롯에 겁니다 — 버퍼는 SSBO `kUAVBinding0 + slot`, RW 텍스처(u4..u6)는 이미지 유닛입니다. 무효 번호면 뗍니다. */
        void bindUnorderedAccessSlot( uint32 slot, RHIDescriptorIndex index );
        /**
         * @brief 건 PSO 가 읽는 정점 슬롯만 VAO 로 겁니다(정점 입력이 없으면 빈 VAO). 읽는 슬롯에 버퍼가 없거나 건 버퍼가 부서졌으면 알리고 false 이며, 드로우를 버립니다(다섯 백엔드가 같다).
         * @details 모든 드로우 진입점이 이것을 씁니다. draw 뒤의 언바인드는 부르는 쪽이 각자 맡습니다.
         */
        [[nodiscard]] bool bindVertexInputsForDraw( const RHIVertexLayout& input );
        /**
         * @brief 건 PSO 의 프로그램 · 렌더 상태 · 셰이더 슬롯을 걸고 토폴로지를 고릅니다. 등록된 PSO 가 없으면 오류로 멈춥니다(기본 프로그램 없음).
         * @details 드로우 진입점이 모두 이것을 씁니다. 따로 고르는 진입점은 PSO 토폴로지를 놓쳐 GL_TRIANGLES 로 굳기 쉽습니다.
         * @return 건 PSO 의 정점 형식입니다. 드로우가 끝날 때까지 유효하고 `bindVertexInputsForDraw` 에 그대로 넘깁니다(PSO 표를 한 번 더 찾지 않는다).
         */
        const RHIVertexLayout& bindDrawPipeline( uint32& outMode );
        /**
         * @brief 디스패치가 쓸 프로그램을 `setComputePipelineState` 로 건 컴퓨트 PSO 에서 고릅니다. 등록된 컴퓨트 PSO 가 없으면 오류로 멈춥니다(드로우의 그래픽스 PSO 와 같은 계약 — 다섯 백엔드가 같습니다).
         */
        [[nodiscard]] uint32 resolveComputeProgram() const;
        /** @brief 현재 프로그램이 @p program 이 아닐 때만 `glUseProgram` 을 부릅니다(언리얼 OpenGLDrv 의 `ContextState.Program` 비교 자리). 프로그램을 거는 곳은 이것뿐이다.
         *        출처: 프로그램의 실행 파일은 다음 `glUseProgram` 까지 현재 상태에 남는다 — https://registry.khronos.org/OpenGL-Refpages/gl4/html/glUseProgram.xhtml */
        void useProgram( uint32 program );
        /**
         * @brief 인덱스 드로우(`drawIndexedInstanced` · `drawIndexedIndirect`)가 함께 쓰는 준비 — 프로그램 · 메시 VAO · 인덱스 버퍼를 건다.
         * @return 메시 정점이나 인덱스 버퍼가 없으면(부서졌으면 진단을 남기고) false 이고 그리지 않는다.
         */
        [[nodiscard]] bool bindIndexedMeshForDraw( uint32& outMode, uint32& outIndexType );
        /**
         * @brief 현재 VAO 가 @p vao 가 아닐 때만 `glBindVertexArray` 를 부릅니다. 드로우 뒤에 VAO · 버퍼를 떼지 않습니다.
         * @details `GL_ARRAY_BUFFER` 는 속성 포인터를 거는 호출 때만 읽혀 그 앞에서 늘 걸고(`bindVertexInputsForDraw`), `GL_ELEMENT_ARRAY_BUFFER` 는 VAO 상태라 인덱스 드로우가 늘 새로 건다.
         *          다른 코드는 두 대상을 걸지 않는다(버퍼 만들기 · 갱신은 `GL_COPY_WRITE_BUFFER`). 예전에는 VAO 를 뗀 뒤 두 대상을 0 으로 걸어 뒤쪽 호출이 아무 상태도 못 바꿨다.
         */
        void bindVertexArray( uint32 vao );

    private:
        OpenGLRHIDevice* const _pDevice; ///< 생성자에서 받는다
        /// @brief 이 컨텍스트가 갱신하는 기록 상태입니다.
        OpenGLRecordingState* _pState;
        uint8                 _bCommandList : 1; ///< `createCommandList` 가 만든 리스트다(거짓이면 프레임 스트림)
    };
} // namespace sw
