/**
 * @file OpenGLRHIDevice.h
 * @brief OpenGL 4.6 코어 프로파일 RHI 백엔드 디바이스를 정의합니다.
 * @note glad(GL 심볼)는 이 헤더가 아니라 GL 의 .cpp 들이 직접 include 합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/SlotHandleTable.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIBindlessState.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIPipelineCacheFile.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHISwapChainManager.h"
#include "Engine/Rendering/Graphics/RHI/Command/RHIRecordingBindings.h"
#include "Engine/Rendering/Graphics/RHI/GL/OpenGLVertexAttribShadow.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IRHISwapChain.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIStagingAllocator.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHIBufferSlice;
    struct RHICompiledShaderStage;
    struct RHIDeviceDesc;
    struct RHIMemoryBudget;
    struct RHIReleasedResource;
    struct RHISwapChainDesc;
    struct RHITextureDesc;

    class IOpenGLPlatformContext;
    class OpenGLRHICommandContext;

    /**
     * @struct OpenGLRecordingState
     * @brief "지금 GL 컨텍스트에 무엇이 바인딩되어 있나" 를 담는 바인딩 캐시입니다.
     * @details 다른 백엔드와 달리 이것은 디바이스가 소유한다. 그게 맞다. DX12, Vulkan, DX11 은
     *          리스트마다 독립된 기록 스트림(커맨드 리스트 / Deferred Context)을 가지고 기록을 나중에
     *          재생하므로 캐시도 리스트마다 있어야 한다. 전역이면 서로의 캐시를 덮어쓴다.
     *          OpenGL 은 커맨드 버퍼가 없는 스레드 종속 상태 머신이고
     *          리스트(`OpenGLRHICommandContext`)는 호출을 즉시 GL API 로 흘려보낸다. 실제 상태가 하나뿐이므로
     *          그것을 비추는 캐시도 하나여야 한다. 리스트마다 두면 캐시가 진짜 GL 상태와 어긋난다.
     *          그래서 GL 은 `_bParallelCommandRecording = 0` 이다.
     */
    struct OpenGLRecordingState
    {
        const RHIShaderSlots*  _pLastFlushedSlots{ nullptr };                   ///< 슬롯을 마지막으로 낸 표(스트림 · 바인드 포인트). 비교만 하고 읽지 않는다 — 다르면 이쪽 것을 모두 다시 건다
        RHIShaderSlots::Mask   _arrBoundSlotMask[RHIShaderSlots::kTypeCount]{}; ///< GL 에 지금 걸린 슬롯 비트(종류마다)
        RHIPipelineStateHandle _boundNativeGraphicsPSO{ 0 };                    ///< 렌더 상태를 건 그래픽스 PSO(0 이면 모름)
        uint32                 _currentVertexArray{ 0 };                        ///< `glBindVertexArray` 로 마지막에 건 VAO(0 이면 없음). 드로우 뒤에 떼지 않는다 — 다음 드로우가 늘 제 VAO 를 건다
        uint32                 _currentProgram{ 0 };                            ///< `glUseProgram` 으로 마지막에 건 프로그램(0 이면 모름). 컨텍스트 하나에 프로그램 하나라 그래픽스 · 컴퓨트가 함께 쓴다
        /// @brief 지금 렌더 패스 타깃의 높이(px)입니다. 기본 프레임버퍼에서는 뷰포트의 y 를 아래 원점으로 뒤집는 데 씁니다(`setViewportNative`).
        uint32 _renderTargetHeight{ 0 };
        /// @brief 지금 렌더 패스가 연 컬러 첨부 수입니다. PSO 의 렌더 상태는 이 수만큼의 쓰기 마스크 · 블렌드만 겁니다(패스가 열릴 때마다 렌더 상태를 다시 걸므로 남는 칸이 새지 않는다).
        uint32 _boundColorCount{ 0 };
        /// @brief 지금 렌더 패스가 기본 프레임버퍼(창의 백버퍼, GL_LOWER_LEFT)에 그리는지 나타냅니다.
        uint8 _bDefaultFramebuffer{ SW_FALSE };
        /// @brief GL_SCISSOR_TEST 를 켜 두었는지 나타냅니다. 렌더 패스 안에서만 켜지고, blitTexture 는 그동안만 끕니다.
        uint8 _bScissorEnabled{ SW_FALSE };
    };

    /**
     * @class OpenGLProgramCache
     * @brief 링크한 프로그램을 바이너리로 디스크에 남기고 다음 실행이 다시 쓰는 캐시입니다. 컨텍스트를 쥔 스레드에서만 부릅니다(저장 워커의 `serialize` 는 GL 을 부르지 않는다).
     * @details 드라이버가 내는 바이너리 형식이 없으면(`GL_NUM_PROGRAM_BINARY_FORMATS` 0) 늘 빈 캐시로 돈다.
     */
    class OpenGLProgramCache
    {
    public:
        OpenGLProgramCache();
        OpenGLProgramCache( const OpenGLProgramCache& )            = delete;
        OpenGLProgramCache& operator=( const OpenGLProgramCache& ) = delete;

        /** @brief 드라이버가 받는 형식을 묻고 이 드라이버의 캐시 파일을 엽니다. 장치 초기화 끝에 부릅니다. */
        void initialize( Duration saveInterval );
        /** @brief 파일을 마지막으로 쓰고 닫은 뒤, 캐시로 만든 수 · 새로 만든 수와 시간을 로그로 남기고 셈을 되돌립니다. */
        void shutdown();
        /** @brief 저장 주기가 지났고 캐시가 자랐으면 저장을 맡깁니다(`RHIPipelineCacheFile::saveIfDue`). */
        void saveIfDue() { _file.saveIfDue( _binaries.getByteCount() ); }
        /** @brief 주기와 상관없이 지금 씁니다(`RHIPipelineCacheFile::saveNow`). */
        void saveNow() { _file.saveNow(); }

        /** @brief 이 드라이버에서 @p listStage 로 만든 프로그램의 키입니다(`RHIProgramBinaryTable::computeProgramKey`). */
        [[nodiscard]] uint64 computeKey( std::initializer_list<const RHICompiledShaderStage*> listStage ) const { return RHIProgramBinaryTable::computeProgramKey( _driverHash, listStage ); }
        /** @brief @p key 의 바이너리로 만든 프로그램입니다. 없거나 드라이버가 거절하면 0 이고, 거절한 항목은 지웁니다(부르는 쪽이 SPIR-V 에서 다시 만든다). */
        [[nodiscard]] uint32 createProgram( uint64 key );
        /** @brief @p buildStart 부터 SPIR-V 로 만든 프로그램 @p program 의 바이너리를 @p key 로 담고 만든 수 · 시간을 셉니다. */
        void store( uint64 key, uint32 program, MonotonicNanoseconds buildStart );

    private:
        /** @brief 캐시 표를 바이트로 냅니다(`RHIPipelineCacheFile`). GL 을 부르지 않아 워커가 부를 수 있다. */
        [[nodiscard]] bool serialize( vector<uint8>& outBytes );
        /** @brief 링크한 프로그램 @p program 의 바이너리를 @p key 로 담습니다. */
        void storeBinary( uint64 key, uint32 program );

    private:
        RHIProgramBinaryTable _binaries;
        RHIPipelineCacheFile  _file;
        vector<uint32>        _listBinaryFormat; ///< 드라이버가 받는 바이너리 형식. 비면 캐시를 쓰지 않는다
        uint64                _driverHash;       ///< `RHIProgramBinaryTable::computeDriverHash`
        Duration              _buildTime;        ///< SPIR-V 에서 만든(특수화 · 링크) 시간의 합(종료 로그)
        Duration              _cachedTime;       ///< 바이너리로 만든 시간의 합(종료 로그 — 드라이버가 바이너리를 다시 컴파일하면 여기서 커진다)
        uint32                _cachedCount;      ///< 바이너리로 만든 프로그램 수
        uint32                _builtCount;       ///< SPIR-V 에서 만든 프로그램 수
    };

    /**
     * @class OpenGLRHIDevice
     * @brief OpenGL 4.6 그래픽스와 컴퓨트 디바이스 구현입니다(SSBO, UBO 바인딩).
     */
    class OpenGLRHIDevice : public IRHIDevice
    {
        static constexpr int32 kVsyncNotApplied = -1; ///< 아직 스왑 간격을 적용한 적이 없다

        friend class OpenGLRHICommandContext;

    public:
        /**
         * @class SwapChain
         * @brief 창 하나의 GL 그리기 표면과 크기입니다. GL 은 스왑체인 객체가 없고 창(드로어블)마다 기본 프레임버퍼가 있습니다.
         *        표면은 플랫폼 컨텍스트가 만든 불투명 값이고(WGL 창 DC · GLX 창), 메인 창은 nullptr 입니다.
         * @details 컨텍스트는 하나이고 그리기 전에 그 창의 표면에 건다(`IOpenGLPlatformContext::makeCurrentOnWindowSurface`) — 언리얼 `FOpenGLViewport` 가
         *          같은 문맥을 창마다의 DC 에 거는 자리다. 문맥이 하나라 텍스처 · 버퍼 · FBO 를 창끼리 나눠 쓴다.
         */
        class SwapChain final : public IRHISwapChain
        {
        public:
            SwapChain( void* pSurface, RHILogicalExtent extent )
                : _pSurface{ pSurface }
            {
                _rotation = RHISurfaceRotation{ RHISurfaceTransform::Identity, extent };
            }

            /** @brief 창 크기와 회전을 적습니다. GL 의 기본 프레임버퍼는 창을 따라가므로 다시 만들 것이 없습니다. */
            void setRotation( const RHISurfaceRotation& rotation ) { _rotation = rotation; }
            /** @brief 플랫폼 표면입니다. 메인 창은 nullptr 입니다. */
            void* getSurface() const { return _pSurface; }

        private:
            void* _pSurface;
        };

        // 모바일 압축 형식의 GL 번호입니다(`GL_KHR_texture_compression_astc_ldr` · GL 4.3 코어). glad 생성 범위에 없을 수 있어 번호로 둡니다.
        static constexpr uint32 kCompressedRGBAASTC4x4        = 0x93B0;
        static constexpr uint32 kCompressedRGBA8ETC2EAC       = 0x9278;
        static constexpr uint32 kCompressedR11EAC             = 0x9270;
        static constexpr uint32 kCompressedRG11EAC            = 0x9272;
        static constexpr uint32 kCompressedSRGB8Alpha8ASTC4x4 = 0x93D0; ///< `GL_COMPRESSED_SRGB8_ALPHA8_ASTC_4x4_KHR`(KHR_texture_compression_astc_ldr)
        static constexpr uint32 kCompressedSRGB8Alpha8ETC2EAC = 0x9279; ///< `GL_COMPRESSED_SRGB8_ALPHA8_ETC2_EAC`(GL 4.3 · ES 3.0 코어)
        // ASTC 6x6 — https://registry.khronos.org/OpenGL/extensions/KHR/KHR_texture_compression_astc_hdr.txt
        static constexpr uint32 kCompressedRGBAASTC6x6        = 0x93B4;
        static constexpr uint32 kCompressedSRGB8Alpha8ASTC6x6 = 0x93D4;

        /**
         * @brief 컨텍스트를 기다리다 포기하는 시간입니다. 교착(놓지 않는 스레드)을 알아보는 시한이지 프레임 예산이 아니다.
         * @details 예전 250 ms 는 "렌더 워커가 프레임 끝마다 놓으니 한 프레임이면 된다" 였는데, Debug 의 무거운 프레임(셰이더 컴파일 · 단계 재설정)은 262 ms 를 쥐었고
         *          그 사이 게임 스레드의 자원 생성(머티리얼 상수 버퍼)이 버려져 기본 머티리얼이 없는 씬이 됐다. 포기는 GL 호출을 잃는 일이라 교착 규모(5 초)로 둔다.
         *          언리얼 GL RHI 는 모든 GL 호출을 한 스레드로 넘겨 이 경합이 없다. 버퍼 생성은 그렇게 넘긴다(`createGlBuffer`). 텍스처 · PSO 생성과 갱신은 아직 이 대기로 컨텍스트를 빌린다.
         */
        static constexpr Duration kContextAcquireTimeout = Duration::fromSeconds( 5 );

        /** @brief GL 버퍼 하나의 생성 서술입니다(`createGlBuffer`). 대상은 받지 않는다. 버퍼 객체는 어느 대상에나 걸 수 있어 늘 `GL_COPY_WRITE_BUFFER` 로 만든다. */
        struct OpenGLBufferCreateDesc
        {
            uint32      _sizeBytes{ 0 };   ///< `glBufferData` 에 줄 할당 크기
            uint32      _usage{ 0 };       ///< `glBufferData` 용도 힌트(GL_STATIC_DRAW …)
            const void* _pData{ nullptr }; ///< 첫 내용. 없으면 nullptr
            uint32      _dataBytes{ 0 };   ///< 첫 내용 바이트(`_sizeBytes` 이하)
        };
        /** @brief 빈 OpenGL 디바이스를 만듭니다. @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다). */
        explicit OpenGLRHIDevice( uint32 deviceGeneration );
        /** @brief 컨텍스트와 GL 객체를 정리합니다. */
        ~OpenGLRHIDevice() override;

        /** @brief 플랫폼 GL 컨텍스트(WGL, GLX)를 만들고 glad 로 GL 함수를 불러옵니다. */
        [[nodiscard]] bool initializeInternal( const RHIDeviceDesc& deviceDesc ) override;
        void               savePipelineCacheInternal() override { _programCache.saveNow(); }

        /** @brief GL 객체와 컨텍스트를 해제합니다. */
        void shutdownInternal() override;

        /** @brief 종료 3단계입니다. 프레임 스트림 컨텍스트를 해제하고 살아 있는 커맨드 리스트를 분리합니다. */
        void detachCommandRecordingInternal() override;

        /** @brief 크기를 기록하고 glViewport 를 맞춥니다. 개발 강제 회전이면 돌린 크기의 백버퍼 FBO 를 다시 만듭니다(`rebuildRotatedBackBuffer`). */
        [[nodiscard]] bool resizeInternal( RHILogicalExtent extent ) override;
        /**
         * @brief 기본 프레임버퍼는 창 크기에 묶여 돌린 크기로 만들 수 없다. 그래서 돌린 크기의 FBO 를 주 창의 백버퍼로 두고 표시 앞에 창으로 늘려 옮긴다(`presentRotatedBackBuffer`).
         * @details DXGI_SCALING_STRETCH 로 돌린 이미지를 창에 늘려 보이는 DX 와 같은 보임이다. 배포 Android 는 GL 회전을 합성기가 하므로 이 길은 데스크톱 시험 전용이다.
         */
        [[nodiscard]] bool supportsForcedSurfaceTransform() const override { return true; }
        /** @brief 주 창의 백버퍼로 그릴 FBO 입니다. 강제 회전 중인 주 창만 0 이 아니고(`_rotatedBackBufferFbo`), 그 밖에는 창의 기본 프레임버퍼(0)입니다. */
        uint32 getBackBufferFramebuffer( const SwapChain& swapChain ) const { return &swapChain == &_swapChain ? _rotatedBackBufferFbo : 0u; }
        /** @brief 걸린 버퍼(PBO · 간접 인자 · 정점 · 인덱스) 안의 바이트 오프셋을 GL 이 포인터 자리에 받는 인자로 바꿉니다. */
        [[nodiscard]] static void*              toGlBufferOffset( uint64 offsetBytes ) { return reinterpret_cast<void*>( static_cast<uintptr_t>( offsetBytes ) ); }
        [[nodiscard]] unique_ptr<IRHISwapChain> buildSwapChainInternal( const RHISwapChainDesc& desc ) override;
        [[nodiscard]] IRHISwapChain*            attachSwapChainInternal( unique_ptr<IRHISwapChain> pSwapChain ) override;
        void                                    resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) override;
        void                                    destroySwapChainInternal( IRHISwapChain& swapChain ) override;
        [[nodiscard]] bool                      prepareSwapChainImageInternal( IRHISwapChain& swapChain ) override { return useSwapChain( &swapChain ) != nullptr; }
        /**
         * @brief 렌더 패스가 고른 창(`RHIRenderPassInfo::_pSwapChain`)에 컨텍스트를 겁니다. nullptr 은 메인 창입니다. 걸지 못하면 nullptr 입니다.
         * @details 다른 창은 `endFrame` 의 표시 목록에 오른다. 프레임 끝에는 메인 창으로 돌아간다(다음 프레임 · 다른 스레드의 바인딩이 메인 창을 본다).
         */
        SwapChain* useSwapChain( IRHISwapChain* pSwapChain );

        /** @brief 프레임을 엽니다(컨텍스트 되찾기, 뷰포트, 타임스탬프 수거). 백버퍼 클리어는 beginRenderPass(`kRHIBackBufferTexture`)가 합니다. */
        void beginFrameInternal() override;
        void collectBindlessOccupancy( RHIBindlessSpaceOccupancy& outValue ) const override;

        /** @brief 프레임을 닫고, bPresent 면 플랫폼 컨텍스트로 백버퍼를 내보냅니다(SwapBuffers 등). */
        void endFrameInternal( bool bVsync, bool bPresent ) override;

        uint32             getTimestampSlotCount() const override;
        [[nodiscard]] bool readGPUClockNanos( int64& outGPUNanos ) override;
        bool               isGPUClockReadCheap() const override { return true; }
        /**
         * @brief 커맨드 리스트가 부르는 기록 지점입니다. GL 은 커맨드 버퍼가 없어 그 자리에서 발행합니다.
         * @details 그래서 락이 없다. GL 호출은 컨텍스트를 가진 한 스레드에서만 나간다.
         */
        void writeTimestampSlot( uint32 slotIndex );

        /** @brief 프레임 스트림 컨텍스트입니다. 백버퍼 패스와 Present 가 여기에 기록합니다. */
        IRHICommandContext* getFrameStreamContext() override;

        /** @brief GPU 가 끝날 때까지 기다리고(펜스 하나를 `waitForSync` 로) 지연 해제 큐를 비웁니다. */
        bool waitIdleInternal() override;

        /**
         * @brief 벤더 확장이 있을 때만 드라이버 값을 채웁니다. `GL_NVX_gpu_memory_info` 는 총량과 남은 양(디바이스 전체이며 다른 프로세스 몫을 포함)을 주고,
         *        `GL_ATI_meminfo` 는 남은 양만 줍니다. 둘 다 없으면 false 입니다(드라이버 값은 "모름").
         */
        [[nodiscard]] bool queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget ) override;

        /** @brief 장치 손실 흉내입니다. GL 은 문맥을 일부러 잃을 API 가 없어 DX11 처럼 첫 손실을 본 뒤의 상태(전송 거절 · 대기 멈춤)만 만든다 — GPU 는 살아 있다. */
        bool debugRemoveDevice() override { return simulateDeviceLost( _bInitialized != SW_FALSE ); }

        /** @brief 백엔드 타입(OpenGL)을 반환합니다. */
        RHIBackend getBackendType() const override { return RHIBackend::OpenGL; }

        /** @brief 정적 능력 테이블에 블릿의 채널 순서 바꾸기와, 컨텍스트가 준 개수 버퍼 그리기 함수의 유무를 더합니다. */
        RHICapabilities getCapabilities() const override;

        /** @brief 초기화가 물어 둔 값으로 답합니다(ASTC · ETC2 — `GL_INTERNALFORMAT_SUPPORTED`). 다른 형식은 GL 4.6 의 정적 형식 표에 있으면 참입니다. */
        bool supportsTextureFormat( RHIFormat format ) const override;

        /**
         * @brief 텍스처 · 버퍼 등록 표의 그 자리에 핸들이 있으면 true 입니다(GL 은 인덱스를 텍스처 유닛 · 버퍼 바인딩으로 흉내 낸다).
         * @note 개발 진단(`isBindlessIndexLive`)은 GL 컨텍스트 없이 어느 스레드에서나 묻는다 — 생존 깃발만 잠금 없이 읽는다(`RHIBindlessState::isLive`).
         */
        bool isBindlessIndexLive( RHIViewableType space, RHIDescriptorIndex index ) const override;

        /** @brief 백엔드 이름 문자열을 반환합니다. */
        const utf8* getBackendName() const override { return "OpenGL (glad 4.6 Core)"; }

        /**
         * @brief 컨텍스트를 이 스레드로 가져옵니다. 다른 스레드가 가지고 있으면 놓을 때까지 기다립니다.
         * @details GL 컨텍스트는 한 스레드만 current 로 가질 수 있다. 렌더 워커는 프레임이 끝나면
         *          놓으므로(`RenderThread::executePacket`) 기다리면 한 프레임 안에 차례가 온다.
         *          그래서 한 번 시도하고 포기하는 대신 조용히 다시 잡는다. 잡지 못하면 가진 스레드와 가진 시간을 로그에 남긴다.
         * @param timeout 포기하기까지 기다리는 시간입니다.
         * @return 가져왔으면 true 입니다. 제한 시간을 넘기면 false 이며 그때만 로그를 남깁니다.
         */
        bool bindGraphicsContextBlocking( Duration timeout = kContextAcquireTimeout );
        /**
         * @brief 컨텍스트를 이 스레드에 바인딩합니다. 다른 스레드가 가지고 있으면 `kContextAcquireTimeout` 까지 기다립니다.
         * @details 렌더 워커와 자원 생성 가드(ScopedContext)가 같은 규칙을 쓴다. 한 번만 시도하면 자원 생성 가드가 잡은 짧은 순간에 렌더 스레드가
         *          `[Error]` 를 남기고 그 프레임의 GL 호출을 모두 잃는다.
         */
        [[nodiscard]] bool bindGraphicsContext() override;
        /** @brief 이 스레드에 이미 우리 컨텍스트가 current 인지 묻습니다. ScopedContext 가 남의 바인딩을 해제하지 않게 하는 근거입니다. */
        bool isGraphicsContextCurrent() const;
        /** @brief 그래픽스 컨텍스트 바인딩을 해제합니다. */
        void unbindGraphicsContext() override;
        /** @brief GL 컨텍스트는 MakeCurrent 한 스레드 하나에서만 씁니다. */
        bool needsExclusiveContextThread() const override { return true; }

        /** @brief 커맨드 리스트를 만듭니다. */
        unique_ptr<IRHICommandList> createCommandList() override;

        /** @brief 커맨드 리스트를 제출합니다. GL 은 기록이 곧 실행이라 즉시 모드에서만 glFlush 합니다. */
        void executeCommandListInternal( IRHICommandList* pCmdList ) override;

    private:
        struct ScopedContext;

        /// @brief 업로드 · 되읽기 링 구간 시작의 정렬입니다. PBO 오프셋은 픽셀 성분(최대 float 4 바이트)과 BC 블록(16 바이트)의 배수면 되지만, CPU 복사가 캐시 줄 경계에서 시작하도록 넉넉히 둔다.
        static constexpr uint64 kTransferRingAlignmentBytes = 256;

        /// @brief 링보다 큰 전송 한 장(단독 구간, `RHIStagingSpan::isDedicated`)이 쓰는 일회성 영속 매핑 버퍼입니다. 링마다 하나다 — 할당기가 단독 구간을 한 번에 하나만 내준다.
        struct OpenGLDedicatedTransferBuffer
        {
            uint8* _pMapped{ nullptr }; ///< 영속 매핑 주소. 버퍼가 없으면 nullptr
            uint32 _buffer{ 0 };        ///< GL 버퍼 이름. 0 이면 없다
        };
        /**
         * @brief 영속 매핑한 전송 링 하나(업로드 또는 되읽기)와 그 단독 버퍼입니다. 두 방향이 같은 몸통을 쓴다(DX12 · Vulkan 의 `createStagingRing` 자리).
         * @details 업로드 구간은 전송 시리얼이 워터마크를 지나면, 되읽기 구간은 `takeTextureReadback`(`free`) · `discardTextureReadback`(`markSubmitted`)으로 돌아온다.
         *          구간 할당 · 결과 옮기기는 `RHIStagingAllocator::allocateAndComplete` 한 곳을 DX12 · Vulkan 의 `RHIStagingRing` 과 같이 쓴다. `RHIStagingRing` 을 쓰지 않는 까닭은 단독 버퍼의 잠금뿐이다:
         *          그쪽은 단독 버퍼를 `_dedicatedMutex` 로 지키는데 GL 은 만들 때 컨텍스트를 빌리고 회수는 컨텍스트를 쥔 채 지우므로, 같은 잠금 순서로 묶으면 서로 기다린다.
         *          GL 은 컨텍스트가 그 잠금을 대신한다(`deleteIdleDedicatedBuffer` · `attachDedicatedBuffer` 는 컨텍스트를 쥔 스레드만 부른다). 그래서 컨텍스트를 못 빌리면 `Busy`(링은 단독 버퍼를 못 만들면 `Rejected`)다.
         */
        struct OpenGLTransferRing
        {
            RHIStagingAllocator           _allocator;
            OpenGLDedicatedTransferBuffer _dedicated;          ///< 링보다 큰 한 장의 일회성 버퍼. 컨텍스트를 쥔 스레드만 만들고 지운다
            uint8*                        _pMapped{ nullptr }; ///< 링의 영속 매핑 주소(COHERENT). 링이 없으면 nullptr
            uint32                        _buffer{ 0 };        ///< 링 PBO 이름. 0 이면 링이 없다(GL 4.4 미만) — 전송은 Rejected 다
            uint32                        _mapFlags{ 0 };      ///< 링 · 단독 버퍼의 저장소 · 매핑 플래그

            /** @brief 구간 @p span 의 바이트 주소입니다(단독 구간이면 단독 버퍼의 시작). */
            [[nodiscard]] uint8* getBytes( const RHIStagingSpan& span ) const { return span.isDedicated() ? _dedicated._pMapped : _pMapped + span.getOffsetBytes(); }
            /** @brief 구간 @p span 을 담은 GL 버퍼 이름입니다(`GL_PIXEL_UNPACK_BUFFER` · `GL_PIXEL_PACK_BUFFER` 로 건다). */
            [[nodiscard]] uint32 getBuffer( const RHIStagingSpan& span ) const { return span.isDedicated() ? _dedicated._buffer : _buffer; }
        };

        /// @brief GLuint 텍스처와 타깃, 포맷입니다.
        struct OpenGLTextureRecord
        {
            uint32                 _texture{ 0 };
            uint32                 _fbo{ 0 }; ///< 복사 · 블릿용 FBO(컬러 렌더 타깃의 0 번 면). 렌더 패스는 합성 FBO 를 쓴다.
            uint32                 _width{ 0 };
            uint32                 _height{ 0 };
            uint32                 _mipLevels{ 1 };
            RHIFormat              _format = RHIFormat::R8G8B8A8_UNORM;
            uint32                 _internalFormat{ 0 }; ///< GL 내부 포맷. glBindImageTexture 가 쓴다.
            uint32                 _target{ 0x0DE1 };    ///< GL_TEXTURE_2D, GL_TEXTURE_2D_MULTISAMPLE, GL_TEXTURE_2D_ARRAY, GL_TEXTURE_CUBE_MAP 중 하나
            uint32                 _arraySize{ 1 };      ///< 면 수(배열 원소, 큐브 면)
            RHITextureDimension    _dimension{ RHITextureDimension::Texture2D };
            uint8                  _bDepthStencil : 1;
            [[maybe_unused]] uint8 _reserved      : 7;
            RHITextureInfo         _info{}; ///< 만들 때의 서술(`RHITextureInfo::fromDesc`). `describeTextureNative` 가 그대로 돌려준다
            /// 이 텍스처에 마지막으로 제출한 쓰기 전송(업로드)의 시리얼입니다. 0 이면 전송한 적이 없습니다. bindless 등록이 이 전송이 끝났는지 확인합니다(`RHITransferSerials::isFirstUploadComplete`).
            RHITextureTransferSerials _transferSerials;

            OpenGLTextureRecord()
                : _bDepthStencil{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        /// @brief MRT FBO 캐시 키입니다.
        struct CompositeFboKey
        {
            RHITextureHandle _arrColor[kMaxColorAttachments]{};
            RHITextureHandle _depth{ 0 };
            uint32           _colorCount{ 0 };
            uint16           _arrColorSlice[kMaxColorAttachments]{}; ///< 첨부마다 붙인 면
            uint16           _depthSlice{ 0 };
            uint8            _arrColorMip[kMaxColorAttachments]{}; ///< 첨부마다 붙인 밉
            uint8            _depthMip{ 0 };
            /** @brief 키가 같으면 true 를 반환합니다. */
            bool operator==( const CompositeFboKey& other ) const
            {
                const bool bFboKeyMismatch = _colorCount != other._colorCount || _depth != other._depth || _depthSlice != other._depthSlice || _depthMip != other._depthMip;
                if ( bFboKeyMismatch )
                    return false;
                for ( uint32 colorIndex = 0; colorIndex < _colorCount; ++colorIndex )
                {
                    const bool bColorMismatch = _arrColor[colorIndex] != other._arrColor[colorIndex] || _arrColorSlice[colorIndex] != other._arrColorSlice[colorIndex] ||
                                                _arrColorMip[colorIndex] != other._arrColorMip[colorIndex];
                    if ( bColorMismatch )
                        return false;
                }
                return true;
            }
            /** @brief 키의 해시를 반환합니다(`DefaultHash` 가 부른다). */
            size_t computeHash() const
            {
                uint64 hash = Hash::compute<HashAlgorithm::Local>( _depth.getPacked(), _colorCount, _depthSlice, _depthMip );
                for ( uint32 colorIndex = 0; colorIndex < _colorCount; ++colorIndex )
                {
                    hash = Hash::compute<HashAlgorithm::Local>( hash, _arrColor[colorIndex].getPacked(), _arrColorSlice[colorIndex], _arrColorMip[colorIndex] );
                }
                return static_cast<size_t>( hash );
            }
        };

        /// @brief 프로그램과 래스터, 블렌드, 깊이 상태입니다.
        struct OpenGLPipelineStateRecord
        {
            uint32               _program{ 0 };
            RHIPrimitiveTopology _topology = RHIPrimitiveTopology::TriangleList;
            RenderState          _renderState;  ///< 블렌드 · 깊이 · 래스터 · 스텐실(`setPipelineState` 가 GL 상태로 건다)
            RHIVertexLayout      _vertexLayout; ///< 셰이더가 읽는 정점 버퍼 슬롯과 입력을 지은 메시 정점 형식(드로우가 `RHIGeometryBindings::bindVertexBuffersForDraw` 에 넘긴다)

            /** @brief 드로우 · 디스패치의 `requirePipeline` 이 함께 쓰는 판정입니다(그래픽스 · 컴퓨트가 같은 칸에 프로그램을 든다). */
            static bool hasProgram( const OpenGLPipelineStateRecord& record ) { return record._program != 0; }
        };

    protected:
        // 네이티브 핸들 getter 는 기반처럼 보호 구역이다 — 바깥은 종류 확인이 든 `IRHIDevice::queryNativeHandles` · `tryGetNativeTexturePointer` 로만 읽는다.
        /** @brief 네이티브 GL 텍스처 이름을 포인터 폭으로 넓혀 반환합니다. 없으면 nullptr(이름 0)입니다. */
        void* getNativeTexturePointer( RHITextureHandle texture ) const override { return reinterpret_cast<void*>( static_cast<uintptr_t>( getGlTextureName( texture ) ) ); }

        /** @brief 플랫폼 디바이스 컨텍스트(HDC · Display*)를 반환합니다. */
        void* getNativeDevice() const override { return _pHDC; }

        /** @brief 플랫폼 렌더 컨텍스트(HGLRC · GLXContext)를 반환합니다. */
        void* getNativeContext() const override { return _pHRC; }

        /** @brief OpenGL 에는 커맨드 큐가 없어 nullptr 를 반환합니다. */
        void* getNativeCommandQueue() const override { return nullptr; }

    private:
        /** @brief `tryMakeCurrentAndRecordOwner` 의 결과입니다. 기다리는 쪽이 무엇을 기다릴지 가른다. */
        ENUM()
        enum class ContextAcquireResult : uint8
        {
            Acquired,        ///< 이 스레드에 걸었다
            HeldElsewhere,   ///< 다른 스레드가 쥐고 있다 — 그 스레드가 놓으면 `_contextReleased` 가 깨운다
            PlatformRefused, ///< 주인 칸은 비었는데 플랫폼 makeCurrent 가 거절했다 — 풀림을 알리는 사건이 없어 잠깐 물러났다 다시 건다
        };
        /** @brief 주인 칸을 잡고 makeCurrent 를 한 번 시도합니다. 다른 스레드가 쥐고 있으면 네이티브를 부르지 않습니다. */
        [[nodiscard]] ContextAcquireResult tryMakeCurrentAndRecordOwner();
        /** @brief 계측이 켜졌고 쿼리 묶음이 다 만들어졌으면 true 입니다(어느 스레드에서나 읽는다). */
        [[nodiscard]] bool isTimestampActive() const { return _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _bTimestampReady.load( std::memory_order_acquire ) != SW_FALSE; }
        /** @brief 타임스탬프 쿼리 객체를 한 번만 만듭니다. */
        void ensureTimestampQueries();
        /** @brief 다시 쓰기 직전의 묶음에서 결과를 마이크로초로 변환합니다(기다리지 않습니다). */
        void collectTimestampsForSlot();
        /**
         * @brief 방금 끝낸 프레임에 펜스(`glFenceSync`)를 내고, GPU 가 지난 프레임까지의 `enqueueGPURelease` 콜백을 부릅니다(`endFrame` 이 부릅니다).
         * @details 링이 가득 차면(프레임 `kMaxFrameCountInFlight` 개가 GPU 에 남음) 가장 오래된 프레임이 끝날 때까지 기다린다 — DX12 · Vulkan 의 링 슬롯 대기와 같다.
         */
        void retireFrameOnGPU();
        /**
         * @brief 펜스 @p pSync(GLsync)가 신호할 때까지 공통 GPU 대기(`IRHIDevice::waitForGPU`)로 기다립니다. GL 백엔드의 차단 대기는 이 한 곳이다. 컨텍스트를 쥔 스레드에서 부른다.
         * @return 시한을 넘기거나 GL_WAIT_FAILED 면 장치 소실로 보고하고 false 다.
         */
        [[nodiscard]] bool waitForSync( void* pSync, const utf8* pWhat );
        /**
         * @brief 방금 낸 전송 뒤에 펜스를 달고(`glFenceSync` + `glFlush`) 시리얼을 발급합니다. GL 컨텍스트를 가진 스레드에서, 전송 명령을 낸 직후에 부릅니다.
         * @details `glFlush` 가 있어야 프레임을 돌리지 않아도 펜스가 신호한다(계약 7). 시리얼은 컨텍스트를 쥔 채 큐에 낸 순서대로 매긴다.
         *          모든 전송(업로드 · 되읽기)은 GPU 에서 끝나므로 펜스 없는 제출은 없다. `glFenceSync` 가 펜스를 주지 않으면 오류를 남기고 장치 손실로 둔다.
         */
        uint64 endTransfer();
        /** @brief 앞에서부터 끝난 전송의 펜스를 놓고 워터마크를 올립니다. 기다리지 않습니다. GL 컨텍스트를 가진 스레드에서만 부릅니다. */
        void retireFinishedTransfers();
        /**
         * @brief 컨텍스트를 기다리지 않고 끝난 전송을 모읍니다. 이 스레드가 이미 쥐었으면 그대로, 비어 있으면 한 번 집어 모으고 놓습니다.
         * @return 모았으면 true, 다른 스레드가 컨텍스트를 쥐고 있어 못 모았으면 false 입니다(그 스레드의 `endFrame` · 제출이 모은다).
         * @details `pollTransfer` 와 링이 찼을 때의 할당이 부른다. 쥔 쪽에만 맡기면 RT 가 프레임을 돌리지 않는 동안(동기 로드) 기다리는 쪽이 시간 초과까지 멈춘다.
         */
        [[nodiscard]] bool tryRetireFinishedTransfers();
        /**
         * @brief 4.6 핵심 함수를 문맥이 확장으로 내주면 glad 의 같은 칸에 넣습니다.
         * @details glad 는 문맥 판이 4.6 일 때만 4.6 함수를 채운다. Mesa llvmpipe 처럼 4.5 문맥에 같은 기능을
         *          확장으로 내주는 드라이버에서는 칸이 비어 기능이 없는 것으로 보인다. 확장 목록을 훑는 김에 GL_KHR_shader_subgroup 의 웨이브 능력도 묻는다.
         */
        void loadCore46Extensions();

        /**
         * @brief 전송 링 @p ring(저장소 · 매핑 플래그 @p mapFlags 의 영속 매핑 PBO)을 만듭니다. 초기화 끝에 컨텍스트를 쥔 채 부릅니다.
         * @param dedicatedMaxBytes 링보다 큰 한 장을 일회성 버퍼로 받는 상한입니다(`RHIStagingAllocator::initialize`).
         * @param pSettingName 용량 설정 칸 이름(로그용)
         * @return `GL_ARB_buffer_storage`(GL 4.4)가 없어 링을 만들지 않았어도 true 입니다(그때 그 방향 전송은 모두 `Rejected`). 용량 설정이 0 이거나 GL 이 버퍼를 만들지 못하면 false 입니다.
         */
        [[nodiscard]] bool initializeTransferRing( OpenGLTransferRing& ring, uint64 capacityBytes, uint64 dedicatedMaxBytes, uint32 mapFlags, const utf8* pSettingName );
        /** @brief 링의 매핑을 풀고 버퍼를 지웁니다. 컨텍스트를 쥔 채, 전송이 모두 끝난 뒤(`waitIdle` 다음) 부릅니다. */
        void shutdownTransferRing( OpenGLTransferRing& ring );
        /**
         * @brief 바이트 @p sizeBytes 를 담을 링 구간을 잡습니다. 컨텍스트가 없어도 부를 수 있습니다(복사는 컨텍스트 밖에서 한다).
         * @details 링이 차 있으면 끝난 펜스를 한 번 모아(컨텍스트를 잠깐 빌린다) 다시 시도한다 — 프레임을 돌리지 않는 동기 대기(`submitWhileBusy`)도 링을 비우게 한다(계약 7).
         *          되읽기 구간은 GPU 완료가 아니라 CPU 가 다 읽었을 때 돌아오고, 버린 읽기의 구간만 펜스가 지나면 돌아온다.
         *          링보다 큰 한 장은 할당기가 단독 구간을 내주면 그 크기의 일회성 영속 매핑 버퍼를 만든다(`attachDedicatedBuffer`, 컨텍스트를 잠깐 빌린다).
         * @return 잡았으면 `Accepted`, 지금 차 있으면 `Busy`, 링이 없거나 링과 단독 상한을 모두 넘거나 장치를 잃었으면 이유를 로그로 남기고 `Rejected` 입니다
         *         (옮기고 놓고 남기는 일은 `RHIStagingAllocator::completeAllocation` 한 곳).
         */
        [[nodiscard]] RHISubmitResult allocateStagingSpan( OpenGLTransferRing& ring, uint64 sizeBytes, const utf8* pCaller, RHIStagingSpan& outSpan );
        /**
         * @brief 영속 매핑 링 버퍼 하나를 만들고 매핑합니다(`glBufferStorage` + `glMapBufferRange`, 저장소 플래그 = @p mapFlags).
         * @return 매핑 주소입니다. 만들거나 매핑하지 못하면 버퍼를 지우고 nullptr 이며 @p outBuffer 는 0 입니다.
         */
        [[nodiscard]] uint8* createPersistentRingBuffer( uint64 capacityBytes, uint32 mapFlags, uint32& outBuffer );
        /**
         * @brief 할당기가 내준 단독 구간 @p span 에 그 크기의 영속 매핑 버퍼를 만들어 붙입니다. 컨텍스트를 빌린다(이미 쥐었으면 그대로).
         * @details 앞선 단독 구간의 버퍼가 아직 남아 있으면(할당기는 이미 돌려받았다) 먼저 지운다. 만든 버퍼는 메모리 추적기의 Staging 에 올린다.
         * @return 붙였으면 `Accepted`. 컨텍스트를 얻지 못하면 `Busy`, 버퍼를 만들지 못하면 `Rejected` 이고 두 경우 모두 구간을 할당기에 돌려준다.
         */
        [[nodiscard]] RHISubmitResult attachDedicatedBuffer( OpenGLTransferRing& ring, RHIStagingSpan& span, const utf8* pCaller );
        /** @brief 단독 버퍼를 지우고 메모리 추적기에서 내립니다. 컨텍스트를 쥔 채 부릅니다. 버퍼가 없으면 아무것도 하지 않습니다. */
        void deleteDedicatedBuffer( OpenGLDedicatedTransferBuffer& rDedicated );
        /** @brief 할당기가 단독 구간을 돌려받았으면 그 버퍼를 지웁니다. 컨텍스트를 쥔 채 `retireFinishedTransfers` 가 부릅니다. */
        void deleteIdleDedicatedBuffer( OpenGLTransferRing& ring, uint64 completedSerial );

        /** @brief 컴퓨트 루트 상수 UBO 를 확보합니다. */
        [[nodiscard]] bool ensureRootConstantUbo( RHIBindPoint point );
        /** @brief MRT 합성 FBO 를 확보합니다. */
        uint32 ensureCompositeFboMrt( const RHITextureHandle* pColor, const uint16* pColorSlice, const uint8* pColorMip, uint32 colorCount, RHITextureHandle depth, uint32 depthSlice,
                                      uint32 depthMip );
        /**
         * @brief 불투명 핸들로 GLuint 이름을 찾습니다. 컨텍스트를 쥔 스레드에서만 부른다.
         * @details 미룬 생성(`createGlBuffer`)이 남아 있으면 먼저 모두 만든다. 이름을 푸는 곳이 이것 하나라 생성 전 핸들의 쓰임이 생성보다 앞서 나갈 길이 없다.
         */
        uint32 resolveGlBuffer( RHIBufferHandle handle );
        /** @brief 불투명 핸들로 버퍼 크기(`glBufferData` 에 준 크기)를 찾습니다. 없으면 0 입니다. 아직 만들지 않은 버퍼도 답한다(어느 스레드에서든). */
        uint32 resolveGlBufferSize( RHIBufferHandle handle ) const;
        /** @brief 생성 대기열의 버퍼를 넣은 차례대로 만듭니다. 컨텍스트를 쥔 스레드에서 `resolveGlBuffer` 가 부른다. 만들기 전에 놓은 핸들은 건너뛴다. */
        void createPendingBuffers();
        /** @brief 컨텍스트를 쥔 채 GL 버퍼 이름 하나를 만들고 첫 내용을 올립니다. 못 만들면 0 입니다. */
        static uint32 createGlBufferName( uint32 sizeBytes, uint32 usage, const void* pData, uint32 dataBytes );
        /**
         * @brief GL 버퍼 이름을 테이블에 넣고 핸들을 반환합니다. GPU 메모리 추적기의 Buffer 항목에 `sizeBytes` 를 올리는 유일한 지점입니다.
         * @param sizeBytes `glBufferData` 에 준 크기입니다(논리 크기이며, GL 에는 할당 크기를 물을 API 가 없습니다).
         */
        RHIBufferHandle storeGlBuffer( uint32 glName, uint32 sizeBytes );
        /** @brief 회전 @p rotation 에 맞춰 `_rotatedBackBufferFbo` 를 놓고 다시 만듭니다. Identity 이거나 크기 0(최소화)이면 놓기만 합니다. 못 만들면 멈춥니다. */
        void rebuildRotatedBackBuffer( const RHISurfaceRotation& rotation );
        /** @brief 돌린 백버퍼 FBO 를 창의 기본 프레임버퍼로 늘려 옮깁니다(표시 앞). FBO 가 없으면 할 일이 없습니다. */
        void presentRotatedBackBuffer();
        /** @brief 텍스처(의 면 `slice`)를 지금 바인딩된 FBO 의 `attachment` 에 붙입니다. 면이 여럿인 텍스처는 층(layer)으로 붙입니다. */
        static void attachTextureToFramebuffer( uint32 attachment, const OpenGLTextureRecord& record, uint32 slice, uint32 mip );
        /** @brief 불투명 텍스처 핸들로 OpenGLTextureRecord 를 찾습니다. */
        OpenGLTextureRecord*       resolveTexture( RHITextureHandle handle );
        const OpenGLTextureRecord* resolveTexture( RHITextureHandle handle ) const;
        /**
         * @brief GL 버퍼를 만들고 핸들을 돌려줍니다. 어느 스레드에서든 부른다.
         * @details 컨텍스트를 쥔 스레드는 그 자리에서 만든다. 쥐지 않은 스레드(업로드 워커 · 게임 스레드)는 핸들과 크기만 표에 넣고, 첫 내용을 복사해 생성 대기열에 둔다.
         *          실제 생성은 컨텍스트를 쥔 스레드가 그 핸들의 이름을 처음 풀 때(`resolveGlBuffer`) 한다. 그래서 그 핸들의 갱신 · 바인딩 · 해제는 모두 생성 뒤에 나간다.
         *          GL 호출은 컨텍스트가 걸린 스레드에서만 뜻이 있다(https://learn.microsoft.com/en-us/windows/win32/api/wingdi/nf-wingdi-wglmakecurrent "A thread must set a current
         *          rendering context before calling any OpenGL functions. Otherwise, all OpenGL calls are ignored."). 언리얼 OpenGLDrv 가 핸들을 먼저 내주고 생성을 RHI 스레드로 미루는 자리다.
         * @return 만들 수 없으면(초기화 전 · 크기 0) 0 입니다.
         */
        RHIBufferHandle createGlBuffer( const OpenGLBufferCreateDesc& desc );
        /**
         * @brief @p swapChain 창에 컨텍스트를 걸고 그 창을 걸린 창으로 적습니다(표시 목록에는 올리지 않는다). 이미 걸려 있으면 할 일이 없습니다. 실패하면 false 이고 적지 않습니다.
         * @details 창을 바꾸는 길은 이것 하나다 — 플랫폼 문맥을 바로 부르면 걸린 창의 기록(`_pCurrentSwapChain`)과 어긋나 다음 프레임의 백버퍼가 다른 창에 그려진다(GLX 는 프레임 시작에 다시 걸지 않는다).
         */
        [[nodiscard]] bool bindSwapChain( SwapChain& swapChain );
        /** @brief RHI 텍스처 핸들에 대응하는 GL 텍스처 이름을 반환합니다. 없으면 0 입니다. */
        uint32 getGlTextureName( RHITextureHandle texture ) const;

    private:
    public:
        RHIPipelineStateHandle          createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) override;
        RHIPipelineStateHandle          createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) override;
        [[nodiscard]] bool              destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) override;
        RHIBufferHandle                 createBufferNative( const RHIBufferDesc& desc ) override;
        [[nodiscard]] uint64            findBufferAccessBytesNative( RHIBufferHandle buffer ) const override;
        void                            writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) override;
        [[nodiscard]] RHISubmitResult   updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) override;
        [[nodiscard]] bool              destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] bool              readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) override;
        RHITextureHandle                createTextureNative( const RHITextureDesc& desc ) override;
        void                            setTextureDebugNameNative( RHITextureHandle texture, const utf8* pName ) override;
        [[nodiscard]] bool              destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) override;
        [[nodiscard]] bool              pollTextureTransferReadyNative() override;
        [[nodiscard]] RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) override;
        [[nodiscard]] RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& checked ) override;
        [[nodiscard]] AsyncLoadState    pollTransfer( RHITransferTicket ticket ) override;
        [[nodiscard]] bool              takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) override;
        void                            discardTextureReadback( RHITransferTicket ticket ) override;
        RHITextureSRVIndex              registerBindlessTextureNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        RHITextureSRVIndex              reserveBindlessTextureIndexNative() override;
        [[nodiscard]] bool              activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) override;
        [[nodiscard]] bool              describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const override;
        [[nodiscard]] bool              unregisterBindlessTextureNative( RHITextureSRVIndex index ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( RHIBufferHandle buffer ) override;
        RHIBufferSRVIndex               registerBindlessBufferSRVNative( const RHIBufferSlice& slice ) override;
        [[nodiscard]] bool              unregisterBindlessResourceNative( RHIBufferSRVIndex index ) override;
        RHIUnorderedAccessIndex         registerBindlessBufferUAVNative( RHIBufferHandle buffer ) override;
        RHIUnorderedAccessIndex         registerBindlessTextureUAVNative( RHITextureHandle texture ) override;
        [[nodiscard]] bool              unregisterBindlessUAVNative( RHIUnorderedAccessIndex index ) override;

    private:
        /** @brief 프로그램을 링크하고, 실패하면 로그와 함께 지웁니다. 그래픽스와 컴퓨트가 같은 경로를 씁니다. */
        static bool linkProgram( uint32 program, const utf8* pLabel );

    private:
        /** @brief 플랫폼 GL 컨텍스트(WGL, GLX)입니다. 생성, 바인딩, 프레젠트, VSync 를 모두 여기가 압니다. */
        unique_ptr<IOpenGLPlatformContext> _platformContext;
        /** @brief 메인 창입니다(표면 nullptr — 컨텍스트를 만든 창). */
        SwapChain _swapChain{ nullptr, RHILogicalExtent{} };
        /** @brief 다른 창(`createSwapChain`)과 이 프레임에 그린 창입니다(`endFrame` 이 표시한 뒤 비운다). */
        RHISwapChainManager<SwapChain> _windowSwapChains;
        /** @brief 지금 컨텍스트가 걸린 창입니다(렌더 스레드). 프레임 시작 · 끝에 메인 창이다. */
        SwapChain* _pCurrentSwapChain{ &_swapChain };
        uint32     _rotatedBackBufferFbo{ 0 };   ///< 강제 회전 중 주 창의 백버퍼(돌린 크기). 돌리지 않으면 0 이고 기본 프레임버퍼에 그린다
        uint32     _rotatedBackBufferColor{ 0 }; ///< `_rotatedBackBufferFbo` 의 컬러 렌더버퍼(백버퍼 형식 RGBA8)

        /** @brief `queryNativeHandles` 의 디바이스 칸에 싣는 복사본입니다. 실제 소유는 _platformContext 가 합니다. */
        void*                    _pHDC;
        void*                    _pHRC;
        uint32                   _vao;                 ///< 속성이 없는 빈 VAO — 정점 입력이 없는 셰이더의 드로우가 건다(코어 프로파일은 VAO 없이 그리지 못한다)
        uint32                   _meshVao;             ///< 씬 메시 드로우용 VAO
        OpenGLVertexAttribShadow _meshVaoAttribShadow; ///< `_meshVao` 에 마지막으로 건 속성 사본(바뀐 속성만 다시 건다 — GL 버퍼를 지울 때 `invalidateBuffer`)
        uint32                   _defaultSampler;      ///< 엔진과 머티리얼 유닛 밖의 모든 텍스처 유닛(최근접, 클램프)
        uint32                   _materialSampler;     ///< 머티리얼 텍스처 유닛 t16..t31 (선형, 랩, shaderslot::kMaterialTextureSampler)
        uint32                   _engineSampler;       ///< 엔진 텍스처 유닛(레지스터 번호 그대로 t32..) (선형, 클램프, shaderslot::kEngineTextureSampler)
        /// @brief 지금 컨텍스트를 가진 스레드(없으면 기본값)와 가진 시각입니다. 주인 칸을 비교 교환으로 잡은 스레드만 컨텍스트를 건다(`tryMakeCurrentAndRecordOwner`). 잡기에 실패한 로그가 주인 · 시각을 적는다.
        atomic<thread::id> _contextOwnerThread;
        atomic<uint64>     _contextOwnedStartNanos;
        EventCount         _contextReleased; ///< 주인 칸이 비면 깨운다 — `bindGraphicsContextBlocking` 이 잠드는 곳

        /// @brief GL 버퍼 하나입니다 — 이름과 `glBufferData` 에 준 크기(구간 등록이 버퍼 밖 구간을 거절하는 데 쓴다).
        struct OpenGLBufferRecord
        {
            uint32 _glName{ 0 };
            uint32 _sizeBytes{ 0 };
        };
        SlotHandleTable<OpenGLBufferRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIBufferHandle> _gpuBuffers;
        /// @brief 컨텍스트가 없는 스레드가 핸들만 받아 간 버퍼 하나입니다. 표의 레코드는 이름 0 으로 먼저 들어가 있다.
        struct OpenGLPendingBufferCreate
        {
            RHIBufferHandle _buffer{ 0 };
            uint32          _sizeBytes{ 0 };
            uint32          _usage{ 0 };
            vector<uint8>   _listInitialByte; ///< 첫 내용의 사본(부른 쪽 버퍼는 돌아간 뒤 사라진다)
        };
        mutex                                                      _pendingBufferMutex;
        vector<OpenGLPendingBufferCreate> _listPendingBufferCreate SW_GUARDED_BY( _pendingBufferMutex ); ///< 넣은 차례
        uint32                                                     _defaultTexture;
        atomic<uint32>                                             _pendingBufferCount; ///< `_listPendingBufferCreate` 의 수. 이름을 풀 때마다 잠그지 않으려고 따로 든다
        /// @brief 기록 상태입니다. GL 은 실제 상태가 하나라 리스트도 이것을 함께 씁니다(OpenGLRecordingState 참고).
        OpenGLRecordingState _recordingState;

        /// @brief 세 번호 공간과 그 잠금입니다. GL 은 번호를 기록 때 이름으로 풀므로 비운 번호는 바로 다시 쓴다(`RHIBindlessReuse::Immediately`).
        ///        UAV 칸의 `_texture` 는 RW 텍스처(이미지 유닛)이고, 버퍼 칸의 구간은 `glBindBufferRange` 로 건다(크기 0 이면 `glBindBufferBase`).
        RHIBindlessState<RHITextureHandle, RHIBindlessResourceEntry, RHIBindlessResourceEntry, RHIBindlessTextureOwnerOf> _bindless;

        SlotHandleTable<OpenGLTextureRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHITextureHandle> _gpuTextures;
        unordered_map<CompositeFboKey, uint32>                                                             _mapCompositeFbo;

        /**
         * @brief GPU 타임스탬프입니다. 프레임 링만큼 쿼리 묶음을 돌려 씁니다.
         * @details 읽기는 그 묶음을 다시 쓰기 직전(링 한 바퀴 뒤)에 GL_QUERY_RESULT_AVAILABLE
         *          로 먼저 물어보고 준비된 슬롯만 읽는다. 준비되지 않은 슬롯을 바로 읽으면 GL 이 거기서 막힌다.
         */
        uint32 _arrTimestampQuery[constant::render::kMaxGPUTimestampSlot * constant::render::kMaxFrameCountInFlight];

        SlotHandleTable<OpenGLPipelineStateRecord, SlotTableSync::Internal, RHIFrameFenceRing, RHIPipelineStateHandle> _pipelineStates;

        /// @brief 프레임마다 끝에 내는 펜스 링입니다(`retireFrameOnGPU`). `GLsync` 는 불투명 포인터라 `void*` 로 둔다. 칸은 `RHIFrameFenceRing::getSlot` 이고, 비면 nullptr 입니다.
        void* _arrFrameDoneSync[RHIFrameFenceRing::kSlotCount];

        /// @brief 제출한 전송마다 펜스(`GLsync`, `void*`)를 제출 순서대로 쌓습니다(`endTransfer` 만 넣는다). 앞에서부터 끝난 것만 워터마크를 올립니다.
        RHITransferFenceQueue<void*> _transferQueue;
        /// @brief 아직 가져가지 않은 텍스처 읽기가 결과를 받는 되읽기 링 구간입니다. 바이트는 펜스가 지난 뒤 `takeTextureReadback` 이 컨텍스트 밖에서 복사한다.
        RHIPendingReadbackTable<RHIStagingSpan> _readbackTable;
        OpenGLTransferRing                      _stagingRing;  ///< 업로드 링(`GL_MAP_WRITE_BIT`). 어느 스레드에서나 할당기가 내준 구간에만 쓴다
        OpenGLTransferRing                      _readbackRing; ///< 텍스처 되읽기 링(`GL_MAP_READ_BIT`). 펜스가 지난 구간만 읽는다

        sw::unique_ptr<OpenGLRHICommandContext> _frameStreamContext;

        OpenGLProgramCache _programCache; ///< 링크한 프로그램의 디스크 캐시

        // 8바이트보다 작은 필드는 끝에 모은다. 큰 필드 사이에 끼면 필드마다 패딩이 생긴다.
        uint32 _arrRootConstantUbo[RHIRecordingBindings::kBindPointCount];
        /// @brief 기동이 glGet 으로 물은 한도(`RHICapabilities::_limits`)입니다. 기동 전에는 하한이다.
        RHIDeviceLimits _deviceLimits{};
        int8            _lastVsync; ///< -1이면 아직 정하지 않았고, 0/1은 마지막으로 적용한 값이다.
        /// @brief 쿼리 묶음을 다 만들었다. 컨텍스트를 쥔 스레드가 만들고(release) 다른 스레드의 `getTimestampSlotCount` 가 읽는다(acquire).
        atomic<uint8>          _bTimestampReady;
        uint8                  _bInitialized                : 1;
        uint8                  _bNvxMemoryInfo              : 1; ///< GL_NVX_gpu_memory_info 가 있다(총량과 남은 양).
        uint8                  _bAtiMemoryInfo              : 1; ///< GL_ATI_meminfo 가 있다(남은 양).
        uint8                  _bTextureASTC                : 1; ///< 드라이버가 ASTC LDR 을 받는다(4x4 로 묻지만 확장은 블록 크기를 가리지 않는다, `supportsTextureFormat`).
        uint8                  _bTextureETC2                : 1; ///< 드라이버가 ETC2 · EAC 를 받는다(GL 4.3 코어지만 소프트웨어 디코드뿐인 드라이버도 있어 묻는다).
        uint8                  _bWaveOperations             : 1; ///< GL_KHR_shader_subgroup 이 컴퓨트 단계에 BASIC + BALLOT 을 준다(`RHICapabilities::_bWaveOperations`).
        uint8                  _bVertexPipelineShaderWrites : 1; ///< 정점 · 헐 · 도메인 · 지오메트리 단계의 SSBO 한도가 모두 넉넉하다(`RHICapabilities::_bVertexPipelineShaderWrites`).
        [[maybe_unused]] uint8 _reservedFlags               : 1;
    };

    /**
     * @struct ScopedContext
     * @brief 배타적 GL 컨텍스트 바인딩이 필요한 작업 동안 컨텍스트를 가져오고 놓는 RAII 가드입니다.
     * @details 컨텍스트가 이미 이 스레드에 current 면 아무것도 하지 않는다. 주의: 무조건 바인딩하고 무조건
     *          해제하면 렌더 스레드(또는 디바이스를 초기화한 스레드)가 잡아 둔 바인딩을 가드 하나가 지워, 뒤이은 가드 없는
     *          glGen* 이 0 을 받는다. 앱에서는 beginFrame 이 매 프레임 다시 바인딩해 가려지고 RHITest 에서만 드러난다.
     *          시한 안에 못 잡으면 본문의 GL 호출은 모두 무시된다(wglMakeCurrent 없이 부른 GL 호출). 그래서 가드를 만든 쪽은 GL 을 부르기 전에 `isHeld` 를 보고
     *          false 면 실패로 돌린다(언리얼 OpenGLDrv 는 모든 GL 호출을 한 스레드로 넘겨 이 경우가 없다).
     */
    struct OpenGLRHIDevice::ScopedContext
    {
        OpenGLRHIDevice* const _pDevice; ///< 생성자에서 받는다
        uint8                  _bNeedsUnbind : 1;
        uint8                  _bHeld        : 1;

        explicit ScopedContext( OpenGLRHIDevice* pDevice )
            : _pDevice{ pDevice }
            , _bNeedsUnbind{ SW_FALSE }
            , _bHeld{ SW_FALSE }
        {
            if ( _pDevice == nullptr )
                return;
            if ( _pDevice->isGraphicsContextCurrent() ) // GL 은 늘 배타 컨텍스트 스레드다
            {
                _bHeld = SW_TRUE;
                return;
            }
            // 렌더 워커가 프레임 끝마다 놓으므로 한 번 시도하고 포기하지 않고 차례를 기다린다. 시한을 넘기면 장치가 오류를 남긴다.
            _bNeedsUnbind = _pDevice->bindGraphicsContextBlocking();
            _bHeld        = _bNeedsUnbind;
        }

        /** @brief 이 가드가 사는 동안 컨텍스트가 이 스레드에 걸려 있으면 true 입니다. false 면 GL 을 부르지 않고 실패로 돌린다. */
        [[nodiscard]] bool isHeld() const { return _bHeld != SW_FALSE; }

        ~ScopedContext()
        {
            if ( _bNeedsUnbind && _pDevice != nullptr )
                _pDevice->unbindGraphicsContext();
        }

        // 복사본이 소멸하며 바인딩을 두 번 놓는다(아직 쓰는 쪽의 컨텍스트가 풀린다) — 가드는 복사하지 않는다.
        ScopedContext( const ScopedContext& )            = delete;
        ScopedContext& operator=( const ScopedContext& ) = delete;
    };
} // namespace sw
