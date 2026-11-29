/**
 * @file IRHIDevice.h
 * @brief RHI 디바이스 추상화입니다. 프레임 수명주기, 커맨드 리스트, 능력 조회, 네이티브 핸들을 담당합니다.
 */
#pragma once
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Diagnostics/PhaseTimings.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Memory/Memory.h"

#include "Engine/Config/RHIBackend.h"
#include "Engine/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Graphics/RHI/Backend/RHIReleaseQueue.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Graphics/RHI/IRHICommandList.h"
#include "Engine/Graphics/RHI/RHICapabilities.h"
#include "Engine/Graphics/RHI/RHIConstants.h"
#include "Engine/Graphics/RHI/RHIDeviceDesc.h"
#include "Engine/Graphics/RHI/RHIInitResult.h"
#include "Engine/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Graphics/RHI/RHISwapChainDesc.h"
#include "Engine/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Reflection/ReflectionEnumMacros.h"

namespace sw
{

    struct RHIDeferredHandleQueue;
    struct RHIBindlessReservationQueue;
    struct RHIBindlessSpaceOccupancy;
    struct RHIMemoryBudget;
    struct RHIMemoryHeapStats;

    class DevCounter;
    class IRenderSurface;
    class IRHICommandContext;
    class IRHICommandList;
    class IRHIResourceFactory;
    class IRHISwapChain;
    struct RHITimestampFrame;
    class BindlessIndexReportLog;
    class RHIComputeBindingLog;
    class RHIContractValidator;
    class ConstantBufferPagePool;
    enum class ShaderTargetFormat : uint8;

    enum class RHIHandleKind : uint8; // 미룬 해제 줄의 칸 종류(IRHIDevice.cpp 안 — 부르는 쪽은 핸들 형식으로 오버로드를 고른다)

    /**
     * @struct RHIQueueSyncPoint
     * @brief 비동기 컴퓨트 큐에 낸 일 하나의 완료 지점입니다(`IRHIDevice::submitAsyncCompute` 가 주고 `waitForAsyncCompute` 가 받는다). 0 은 "없음" 이다.
     * @details DX12 는 컴퓨트 펜스 값, Vulkan 은 이번 프레임 신호 세마포어의 번호다. 프레임을 넘겨 쓰지 않는다.
     */
    struct RHIQueueSyncPoint
    {
        uint64 _value{ 0 };

        bool isValid() const { return _value != 0; }
    };

    /** @brief bindless 인덱스가 속한 공간입니다. DX12 는 둘이 힙 하나를 나눠 쓰고, 나머지 백엔드는 공간마다 번호가 따로입니다. */
    ENUM()
    enum class RHIBindlessIndexSpace : uint8
    {
        Texture = 0, ///< `registerBindlessTexture` 가 준 텍스처 SRV 인덱스
        Buffer       ///< `registerBindlessBufferSRV` 가 준 버퍼(구조 버퍼 SRV · 상수 버퍼) 인덱스
    };

    /** @brief `RHINativeHandles` 의 버전 번호입니다. 필드, 순서, 의미가 바뀌면 올립니다. */
    inline constexpr uint32 kRHINativeHandlesVersion = 0;

    /**
     * @struct RHINativeHandles
     * @brief 백엔드 위에서 동작하는 외부 라이브러리(에디터의 ImGui 렌더러 백엔드)에 넘길 네이티브 핸들 묶음입니다.
     * @details 모듈 경계(EditorModule, Engine, RHI_*)를 넘는 것은 이 POD 하나뿐이다. 구체 디바이스 클래스의 레이아웃이나 vtable 은 넘지 않는다.
     *          호출하는 쪽은 자기가 컴파일된 버전 번호(`_version`)와 크기(`_byteSize`)를 기본값 그대로 실어 보낸다.
     *          `IRHIDevice::queryNativeHandles` 는 이 값이 Engine 의 것과 다르면 채우지 않고 거절한다. 모두 `void*` 라 백엔드 헤더가 필요 없다.
     *          그 백엔드에 없는 항목은 nullptr 또는 0 이다. 컨텍스트(즉시 컨텍스트 · 프레임 커맨드 리스트)는 담지 않는다 — 잠금 밖으로 나가면 안 되므로
     *          `IRHIDevice::withNativeContext` 로만 받는다.
     */
    struct RHINativeHandles
    {
        uint32     _version{ kRHINativeHandlesVersion };    ///< 호출하는 쪽이 컴파일된 버전 번호
        uint32     _byteSize{ sizeof( RHINativeHandles ) }; ///< 호출하는 쪽이 아는 구조체 크기
        void*      _pInstance{ nullptr };                   ///< VkInstance(Vulkan)
        void*      _pPhysicalDevice{ nullptr };             ///< VkPhysicalDevice(Vulkan)
        void*      _pDevice{ nullptr };                     ///< `getNativeDevice()` 와 같은 값(VkDevice, ID3D12Device, ID3D11Device, GL 표시 장치)
        void*      _pGraphicsQueue{ nullptr };              ///< `getNativeCommandQueue()` 와 같은 값(VkQueue, ID3D12CommandQueue)
        void*      _pRenderPass{ nullptr };                 ///< 백버퍼 렌더 패스(VkRenderPass, Vulkan)
        void*      _pQueueMutex{ nullptr };                 ///< 그래픽스 큐 제출 잠금(`sw::mutex*`, Vulkan). 큐는 외부 동기화 대상이라 외부 라이브러리가 이 큐에 제출하거나 대기할 때 잡아야 한다.
        uint32     _queueFamily{ 0 };                       ///< 그래픽스 큐 패밀리 인덱스(Vulkan)
        uint32     _minImageCount{ 0 };                     ///< 스왑체인 최소 이미지 수(Vulkan)
        uint32     _imageCount{ 0 };                        ///< 스왑체인 이미지 수(Vulkan)
        RHIBackend _backend{ RHIBackend::DirectX12 };       ///< 핸들을 채운 디바이스의 백엔드
    };
} // namespace sw

namespace sw
{
    /**
     * @class IRHIDevice
     * @brief DX11, DX12, Vulkan, OpenGL, WebGPU 하드웨어 디바이스의 추상화입니다.
     * @details 프레임 수명주기(beginFrame/endFrame/resize), 커맨드 리스트 생성과 제출, 능력 조회, 네이티브 핸들을
     *          담당한다. 리소스 생성은 `getResourceFactory()` 가 반환하는 `IRHIResourceFactory` 가, 파괴는 `releaseHandle` 이 담당한다.
     *          기록 스트림은 두 가지다. 하나는 디바이스가 소유한 프레임 스트림(`getFrameStreamContext`)이고,
     *          다른 하나는 패스마다 만드는 커맨드 리스트(`createCommandList`)다.
     *
     *          완료 · 동기화 계약 — 다섯 백엔드가 모두 같은 약속을 지킨다. 한 백엔드만 약하면 그 백엔드에서만 되읽기가 실패하거나 자원이 일찍 풀린다.
     *          각 줄을 `RHIDeviceTest` 의 네 백엔드 테스트가 건다(괄호 안).
     *          - `waitIdle`: 앞서 제출한 모든 GPU 작업이 끝난 뒤 돌아오고 해제 큐를 비운다. 돌아온 직후 읽기 버퍼를 콜백 없이 읽을 수 있다
     *            (`WaitIdleLeavesTheSubmittedCopyReadableOnEveryBackend`). 잃은 장치(DX12 제거, Vulkan 손실)는 끝나지 않을 일을 기다리지 않고 큐만 비운다.
     *            기다림을 확인했으면 남은 통지(`notifyFrameCompletion`)는 `Completed`, 못 기다렸으면(잃은 장치 · 시간 초과) `Abandoned` 다. 해제(`enqueueGPURelease`)는 어느 쪽이든 놓는다.
     *            구현: DX11 이벤트 쿼리(상한 10 초, 넘으면 오류), DX12 펜스, Vulkan `vkDeviceWaitIdle`, GL `glFinish`, WebGPU 낸 프레임마다 프레임 펜스(`wgpuInstanceWaitAny`).
     *            브라우저는 DOM 이벤트 콜백 스택을 멈출 수 없다 — 창 콜백에서 부르지 않는다(적어 두고 프레임에서, `WebWindow`).
     *          - `enqueueGPURelease`: 맡긴 프레임의 GPU 작업이 끝난 뒤에만 부른다. 프레임 수를 세어 짐작하지 않는다
     *            (`EnqueuedGPUReleaseRunsOnlyAfterTheFrameGPUWorkIsDone`, `EnqueuedGPUReleaseRunsOnceAfterItsFrame`). 구현: DX12 · Vulkan 펜스, DX11 프레임 끝 이벤트 쿼리 링, GL 프레임 끝 `glFenceSync` 링,
     *            WebGPU 프레임 펜스(`onSubmittedWorkDone` 퓨처). `notifyFrameCompletion` 의 `Completed` 도 같은 자리에서만 나간다.
     *          - 앞서가기 제한: GPU 가 `constant::render::kMaxFrameCountInFlight` 프레임보다 더 뒤처지지 못한다. 링이 차면 가장 오래된 프레임을 기다린다
     *            (공통 `RHIFrameFenceRing` — Vulkan · WebGPU `beginFrame` 의 칸 대기, DX11 · GL `endFrame` 의 칸 대기, DX12 `FrameSlotFenceRing` 의 펜스 값 대기). Present 를 하지 않는 반복에도 적용된다.
     *          - `IRHIResourceFactory::readReadbackBuffer`: 기다리지 않는다. 복사를 기록한 프레임이 끝난 뒤(위 콜백)에만 부르고, 읽기 버퍼가 아닌 핸들과
     *            버퍼를 넘는 크기는 오류를 남기고 false 다(`ReadReadbackBufferRejectsWhatIsNotAReadbackBuffer`).
     *          - `IRHIResourceFactory::submitTexture*` 와 `pollTransfer`: 제출은 소스를 복사하고 기다리지 않으며(다시 시도하면 될 때만 `Busy`, 안 되는 요청은 `Rejected`),
     *            제출한 전송은 앞서 제출된 프레임 뒤, 뒤에 제출될 프레임 앞에서 실행된다. `Complete` 는 완료 워터마크 이상이라 다시 물어도 `Complete` 이고, 잃은 장치는 `Failed` 다.
     *            읽기 결과는 `takeTextureReadback` 이나 `discardTextureReadback` 으로 놓는다. 기다리는 변형은 vtable 밖의 `RHITransferUtil::...AndWait` 뿐이다
     *            (`TextureReadbackMatchesUpload`, 계약 테스트는 U7).
     *          - `readTimestamps`: 기다리지 않고 마지막으로 모은 프레임을 준다. 묶음을 다시 쓰기 직전에 지난 결과를 모으는 자리(`beginFrame`)에서만
     *            GPU 를 기다린다(DX12 · Vulkan 펜스, DX11 쿼리 상한 대기, GL 은 준비된 슬롯만 읽는다). `GPUTimestampsMarkUnwrittenSlotsAllBackends`.
     *          - 백버퍼 크기 변경: 백버퍼를 가리키는 GPU 참조가 끝난 뒤에 놓는다(DX12 `waitForPreviousFrame`, Vulkan 재생성 때 `vkDeviceWaitIdle`, DX11 은 런타임이 참조 중인 버퍼를 지키고 GL 은 해당 없음).
     *          - 종료(`shutdown`): 위 `waitIdle` 을 거쳐 해제 큐가 빈 뒤에 네이티브 디바이스를 놓고, 빈 것을 단언한다.
     */
    class SW_API IRHIDevice
    {
    public:
        /** @brief 렌더 스레드가 받은 작업을 모두 끝낼 때까지 기다리는 함수의 타입입니다. 호출하는 쪽은 렌더 스레드가 아닙니다. */
        using RenderThreadFlushFunction = void ( * )( void* pContext );
        // ------------------------------------------------------------------------------
        // 1) 수명: initialize/shutdown, resize
        // ------------------------------------------------------------------------------
        /** @brief 가상 소멸자입니다. */
        virtual ~IRHIDevice();
        /** @brief 빈 디바이스를 만듭니다. initialize 전에 setRenderSurface 를 불러야 합니다. */
        /** @brief @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다, 0 이 아니다). */
        explicit IRHIDevice( uint32 deviceGeneration );
        /** @brief 복사를 금지합니다. */
        IRHIDevice( const IRHIDevice& ) = delete;
        /** @brief 대입을 금지합니다. */
        IRHIDevice& operator=( const IRHIDevice& ) = delete;

        /** @brief 표면(`setRenderSurface`)에서 스왑체인 서술(크기, 백버퍼 3개, 포맷, VSync)을 채우고 `initializeInternal` 을 부릅니다. */
        [[nodiscard]] virtual bool initialize();
        /**
         * @brief 마지막 `initialize` 의 결과입니다. 실패한 경우 원인이 환경(드라이버가 기능을 제공하지 않음)인지, 결함일 수 있는지를 구분합니다.
         * @details 백엔드는 환경 때문에 물러날 때만 `initializeInternal` 안에서 `_initResult` 를 `DriverUnsupported` 로 기록하고 false 를 반환한다.
         */
        RHIInitResult getInitResult() const { return _initResult; }
        /** @brief 실제로 소프트웨어 어댑터(WARP, CPU Vulkan)를 쓰는지 반환합니다(`_rhi._bSoftwareAdapter`, 환경 변수 `SW_RHI_SOFTWARE_ADAPTER`). */
        bool isRunningOnSoftwareAdapter() const { return _bSoftwareAdapter; }
        /**
         * @brief 이 장치가 GPU 브레드크럼(패스 표지 · Vulkan 체크포인트)을 켰는지입니다 — `initialize` 가 백엔드를 부르기 전에 한 번 정한다(EngineConfig `_rhi._gpuBreadcrumbs`, `-rhi-breadcrumbs`).
         * @details 체크포인트 확장은 장치를 만들기 전에만 켤 수 있어 기동 값이다 — 실행 중에 바꾸는 길이 없다. 장치가 실제로 표지를 쓰는지는 `RHICapabilities::_bGPUBreadcrumbs` 다.
         */
        bool isGPUBreadcrumbsEnabled() const { return _bGPUBreadcrumbs; }
        /**
         * @brief 디바이스를 종료합니다. 단계 순서는 이 함수 하나가 정하고, 백엔드는 단계별 훅만 채웁니다.
         * @details 1) 자원을 가진 쪽에 알린다(`RHIRenderResource::releaseAllForDevice`). 디바이스가 살아 있으므로 자원을 돌려줄 수 있다.
         *          2) GPU 를 기다리고 해제 큐를 비운다(`waitIdleInternal`). 1단계에서 넘긴 자원이 여기서 실제로 사라진다.
         *          3) 프레임 스트림 컨텍스트를 해제하고 살아 있는 커맨드 리스트를 디바이스에서 분리한다(`detachCommandRecordingInternal`).
         *          4) 백엔드 자원, 스왑체인, 네이티브 디바이스를 해제한다(`shutdownInternal`).
         *
         *          렌더 스레드는 이미 멈춰 있어야 한다. 이 함수는 렌더 스레드를 비우지 않는다(`waitIdle` 과 다른 점).
         *          2 · 4 단계 뒤에 해제 큐가 비었는지 단언한다(`getPendingReleaseCount`). 4 단계에서 넣은 해제나, 끝난 종료 뒤에 넣은 해제는
         *          네이티브 디바이스가 사라진 뒤(백엔드 소멸자 · 다음 `shutdown`)에 불리기 때문이다. 두 번째 `shutdown`(소멸자)은 그 사이에 쌓인 것을 먼저 단언한다.
         */
        void shutdown();

        /** @brief RHI 디바이스와 주 스왑체인을 초기화합니다(@p deviceDesc 의 `_swapChain` 이 주 스왑체인 서술). */
        [[nodiscard]] virtual bool initializeInternal( const RHIDeviceDesc& deviceDesc ) = 0;

        /** @brief 종료 4단계입니다. 백엔드 자원, 스왑체인, 네이티브 디바이스를 해제합니다. GPU 대기와 커맨드 리스트 분리는 이미 끝나 있습니다. */
        virtual void shutdownInternal() = 0;

        /**
         * @brief 백버퍼(스왑체인)를 새 크기로 다시 만듭니다. `resize` 가 크기를 기록한 뒤 부릅니다.
         * @details @p extent 는 논리 크기다. 이미지를 미리 돌리는 백엔드는 이미지 크기를 `getSurfaceRotation().getPhysicalExtent()` 로 구한다.
         */
        virtual void resizeInternal( RHILogicalExtent extent ) = 0;
        /**
         * @brief `setBackBufferColorSpace` 의 백엔드 훅입니다. GPU 는 이미 비었고 렌더 스레드 역할을 빌렸다. 능력 검사도 끝났다.
         * @details 기본은 SDR 만 내는 백엔드(GL · WebGPU)의 길이다 — 능력이 SDR 비트뿐이라 여기 오는 요청은 늘 `SRGBNonLinear` 이고 할 일이 없다.
         */
        [[nodiscard]] virtual bool setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata );
        /**
         * @brief 색 공간은 그대로 두고 HDR10 마스터링 값만 다시 알리는 백엔드 훅입니다(옵션 메뉴의 휘도 슬라이더 — 스왑체인을 다시 만들지 않는다). 렌더 스레드 역할을 빌렸다.
         * @details 기본은 알릴 것이 없는 백엔드(SDR 만)의 길이다.
         */
        [[nodiscard]] virtual bool setDisplayMetadataInternal( const RHIDisplayMetadata& /*metadata*/ ) { return true; }

        /**
         * @brief `setVSync` 가 값을 기록한 뒤 부릅니다. 동기화를 프레젠트 인자로 고르는 백엔드(DXGI, GL)는 할 일이 없습니다.
         * @details 스왑체인의 present 모드가 동기화를 정하는 백엔드(Vulkan)는 여기서 스왑체인을 다시 만들도록 표시합니다.
         */
        virtual void applyVSyncInternal() {}

        /**
         * @brief GPU 에 제출된 작업이 모두 끝날 때까지 기다립니다. 돌아오면 앞서 제출한 모든 작업이 GPU 에서 끝나 있고 해제 큐가 비어 있습니다(클래스 머리말의 완료 계약).
         * @details 렌더 스레드가 실행 중일 때 다른 스레드에서 부르면, 먼저 렌더 스레드가 받은 작업을 모두 끝낼 때까지 기다린다
         *          (`setRenderThreadFlush`). 실제 대기는 백엔드의 `waitIdleInternal` 이 한다. 자원을 바꿔 끼우는 일은 이것을 쓰지 않는다 — `flushRenderThread` 와 지연 해제가 그 길이다.
         * @warning 렌더 스레드가 프레임을 기록하거나 제출하는 도중에 펜스 Signal 과 해제 큐 비우기가 끼어들면, DX12 는 아직 실행 전인 커맨드
         *          얼로케이터를 재사용해 장치가 제거되고, Vulkan 은 큐 외부 동기화를 어긴다. 에디터 빌드는 UI 가 렌더 스레드를 먼저 비워
         *          이 문제를 가리므로, 이 경로는 에디터가 없는 빌드(Shipping)로 확인한다.
         * @param reason 기다리는 이유(필수, RHIAsyncUploads U14). 프레임마다 도는 경로에는 맞는 이유가 없다 — 이름이 있어야 호출처가 "왜" 를 적고 새 호출이 눈에 띈다(`RHIWaitIdleReason`).
         */
        void waitIdle( RHIWaitIdleReason reason );
        /**
         * @brief 렌더 스레드가 받은 패킷을 다 끝낼 때까지만 기다립니다. GPU 는 기다리지 않고 해제 큐도 비우지 않습니다. 렌더 스레드 자신이 부르거나 렌더 스레드가 없으면 할 일이 없습니다.
         * @details 게임 스레드가 씬 활성화 · 핫 리로드에서 표(bindless)와 자원을 바꿔 끼우는 동안 렌더 스레드가 기록하지 않게 하는 CPU 동기화다(패킷을 내는 쪽이 게임 스레드라 그동안 쉰다).
         *          옛 자원은 `releaseHandle` 로 놓으면 이미 만든 패킷 · GPU 가 끝난 뒤에 내려간다(`enqueueGPURelease` 의 펜스). WebGPU 는 GPU 를 동기로 기다릴 수 없어 이 길만 남는다.
         *          언리얼 `FlushRenderingCommands` + 지연 해제와 같은 짝이다(기억에 의존한 비교).
         */
        void flushRenderThread();
        /** @brief `waitIdle` 이 GPU 를 통째로 기다린 횟수(누적)입니다. 씬 활성화 · 에셋 핫 리로드 · 캡처가 늘리지 않는지 시나리오가 본다(감시 값 `RHI.GPUIdleWaits`). */
        const DevCounter& getGPUIdleWaitCount() const;

        /**
         * @brief 지금 기록 중인 프레임의 GPU 작업이 끝난 뒤에 @p releaseDelegate 를 부릅니다. 프레임 밖이면 다음에 제출하는 프레임을 기준으로 합니다.
         * @details 장치 해제 큐(`RHIReleaseQueue`)에 기록 중인 프레임의 시리얼(`RHIFrameFenceRing::getRecordingSerial`)로 넣는다. DX12 와 Vulkan 은 GPU 펜스를, DX11 은 프레임 끝 이벤트 쿼리를, GL 은 프레임 끝 `glFenceSync` 를 쓴다.
         *          네 백엔드 모두 GPU 가 그 프레임을 끝낸 뒤에만 부른다(프레임 수로 짐작하지 않는다). 그래서 콜백 안에서 `readReadbackBuffer` 를 기다리지 않고 부를 수 있다.
         *          엔진 바깥 모듈(에디터의 ImGui 렌더러)이 자기 네이티브 자원(디스크립터)을 엔진 자원과 같은 기준으로 해제할 때 쓰는 함수다.
         *          프레임을 기록하는 스레드(렌더 스레드)에서 불러야 한다. 펜스 값을 읽는 스레드가 그 값을 올리는 스레드여야 "이 프레임" 이 맞는다.
         *          콜백은 백엔드가 완료를 확인하는 스레드에서 불리고, `waitIdle` 과 `shutdown` 이 남은 콜백을 모두 부른다.
         *          놓기 전용이다 — 기다리지 못한 비우기(잃은 장치 · 시간 초과 · 종료)에서도 불린다. "GPU 가 끝났다" 를 믿고 읽거나 다시 쓰는 일은 `notifyFrameCompletion` 으로 한다.
         */
        void enqueueGPURelease( const RHIResourceReleaseDelegate& releaseDelegate ) { _releaseQueue.enqueueGPURelease( releaseDelegate, _frameFenceRing.getRecordingSerial() ); }
        /**
         * @brief 지금 기록 중인 프레임의 GPU 작업이 끝나면 @p completionDelegate 를 `Completed` 로, 끝났는지 모른 채 큐를 비우면 `Abandoned` 로 부릅니다.
         * @details 되읽기(`AsyncBufferReadback`)와 구간 재사용 펜스(`RHIFence`)가 쓴다. 기준 프레임 · 부르는 스레드 · 렌더 스레드 제약은 `enqueueGPURelease` 와 같다.
         *          `Completed` 는 대기를 확인한 경우(펜스 · 쿼리 · `glFinish` · `vkDeviceWaitIdle` · WebGPU 프레임 펜스)뿐이다. 언리얼 `FRHIGPUFence` 의 "끝났나" 질의와 같은 자리를 콜백으로 둔다.
         */
        void notifyFrameCompletion( const RHIFrameCompletionDelegate& completionDelegate ) { _releaseQueue.enqueueCompletion( completionDelegate, _frameFenceRing.getRecordingSerial() ); }
        /** @brief 해제 큐에서 아직 불리지 않은 해제 · 통지 수입니다(전송을 기다리는 해제는 그 전송이 끝난 뒤부터 센다). `waitIdle` 과 `shutdown` 뒤에는 0 이어야 합니다(`shutdown` 이 단언한다). */
        uint32 getPendingReleaseCount() const { return _releaseQueue.getPendingReleaseCount(); }
        /**
         * @brief 장치 제거(TDR)를 흉내 냅니다(개발 명령 `rhi.removeDevice`). 할 수 있는 백엔드만 true 를 반환합니다(DX12 는 `ID3D12Device5::RemoveDevice`, Vulkan · DX11 · GL 은 제거 API 가 없어 `VK_ERROR_DEVICE_LOST` · `DXGI_ERROR_DEVICE_REMOVED` · 실패한 펜스를 처음 본 뒤의 상태로 둔다. DX11 · GL 은 전송 제출이 거절되는 것만 만들고 GPU 는 살아 있다).
         * @details 실제 TDR 은 되풀이하면 어댑터가 망가지므로, 제거 뒤의 대기 · 종료 경로가 멈추지 않는지는 이것으로 확인한다. 어느 스레드에서 불러도 된다.
         */
        virtual bool debugRemoveDevice() { return false; }
        /**
         * @brief 장치를 잃었으면(TDR · 드라이버 재시작 · `debugRemoveDevice`) true 입니다. 어느 스레드에서나 읽습니다. 엔진 쪽(`EngineRenderDriver`)이 프레임마다 보고 Config 정책대로 답한다.
         * @details 저장소는 백엔드의 `RHITransferSerials` 손실 표시 하나다(`getTransferSerials`) — 백엔드가 자기 플래그를 따로 두면 한쪽만 표시돼 엔진이 놓친다.
         *          손실을 처음 본 자리(Present · 펜스 · 큐 결과)가 표시하고 브레드크럼을 보고한다. 이 질의는 드라이버에 묻지 않고 그 표시만 읽는다.
         *          언리얼 `GIsGPUCrashed` · Godot 의 장치 손실 치명 오류와 같은 자리다(기억에 의존한 비교).
         */
        [[nodiscard]] bool isDeviceLost() const;
        /**
         * @brief 장치 손실을 표시하고 보고합니다 — 다섯 백엔드가 손실을 처음 본 자리(Present · 펜스 · 큐 결과 · 제거 사유 · 개발 명령)에서 부르는 한 입구다.
         * @details 처음 표시한 호출만 보고한다: 오류 한 줄(`RHI.DeviceLost`, 원인 @p pCause), GPU 브레드크럼(`readLastBreadcrumbs` → `GPUBreadcrumbs::reportDeviceLost` — 표지가 없는 DX11 · GL · WebGPU 는
         *          CPU 가 마지막으로 기록한 패스), 백엔드 결함 상세(`reportDeviceFaultInternal` — DX12 DRED · Vulkan `VK_EXT_device_fault`). 뒤 호출은 아무것도 하지 않는다.
         *          예전에는 표시와 보고가 백엔드마다 따로였다(GL · WebGPU 는 브레드크럼 보고가 없었고 DX12 는 디버그 메시지 비우기에서만 보고했다). 어느 스레드에서 불러도 된다.
         */
        void reportDeviceLost( const utf8* pCause );
        /** @brief 버퍼 @p buffer 가 놓인 메모리를 나눠 쓰는 · 앞서 쓴 할당을 로그로 남깁니다(개발 진단 — `MeshVertexCheck`). 자리를 아는 백엔드(Vulkan)만 남긴다. */
        virtual void reportBufferPlacement( RHIBufferHandle buffer ) const { (void)buffer; }
        /**
         * @brief 장치를 잃은 뒤 GPU 가 마지막으로 닿은 브레드크럼 id 들을 읽습니다(`IRHICommandList::writeBreadcrumb` 가 남긴 값). DX12 는 [시작 칸, 끝 칸] 둘, Vulkan 은 파이프라인 단계마다 하나씩이다. 끝 표지는 `GPUBreadcrumbs::kEndMarkerBit` 을 가진다(푸는 일은 `GPUBreadcrumbs::parse`).
         * @param pOutID   id 를 받을 배열입니다. 0 이 아닌 값만 채운다.
         * @return 채운 개수입니다. GPU 표지를 쓰지 않는 백엔드(DX11 · OpenGL — `RHICapabilities::_bGPUBreadcrumbs` 가 거짓)와 표지가 없었으면 0 입니다.
         */
        /** @brief 손실 보고(`reportDeviceLost`)가 처음 한 번 부르는 백엔드 결함 상세 훅입니다(DX12 DRED · Vulkan `VK_EXT_device_fault`). 기본은 없다. */
        virtual void   reportDeviceFaultInternal() {}
        virtual uint32 readLastBreadcrumbs( uint32* pOutID, uint32 capacity )
        {
            (void)pOutID;
            (void)capacity;
            return 0;
        }
        /**
         * @brief 검증 레이어가 이 디바이스에 알린 경고 · 오류 수입니다. Debug 의 DX12 만 셉니다(D3D12 디버그 레이어, 메시지가 난 자리에서 로그로도 남긴다). 다른 백엔드와 배포본은 0 입니다.
         * @details 디버그 레이어의 메시지 큐는 장치 실패 때만 비우므로 평소 로그에 보이지 않는다. 테스트가 "이 그리기는 검증 경고를 내지 않는다" 를 단언할 때 쓴다.
         */
        virtual uint32 getValidationMessageCount() const { return 0; }

        /**
         * @brief 렌더 스레드가 이 디바이스로 기록을 시작할 때 설정하고(`RenderThread::start`), 멈춘 뒤 해제합니다(nullptr).
         * @param pfnFlush         다른 스레드의 `waitIdle` 이 먼저 부를 함수입니다. nullptr 이면 해제합니다.
         * @param pContext         그 함수에 넘길 값(렌더 스레드 객체)입니다.
         * @param renderThreadID   렌더 스레드입니다. 이 스레드에서 부른 `waitIdle` 은 자기 자신을 기다리지 않습니다.
         */
        void setRenderThreadFlush( RenderThreadFlushFunction pfnFlush, void* pContext, std::thread::id renderThreadID );
        /**
         * @brief 이 스레드가 렌더 스레드 역할을 가졌다고 적습니다. 렌더 쪽 객체(`GPUScene`, `MaterialRenderProxy`)의 진입이 부른다.
         * @details Debug 는 스레드를 확인한다 — 렌더 스레드가 떠 있으면 그 스레드여야 한다(다른 스레드의 렌더 일은 `RenderThread::executeAndWait` 로 넘긴다).
         *          렌더 스레드가 없는 구성(인라인 실행)은 패킷을 실행하는 스레드가 곧 렌더 스레드라 확인하지 않는다.
         */
        void assumeRenderThreadRole() const SW_ASSERT_CAPABILITY_LOCK( _renderThread ) { _renderThread.assumeHeld(); }

        /**
         * @brief 버퍼 하나를 해제합니다 — 자원 해제의 진입점은 이 오버로드 묶음 하나다(종류는 핸들 형식이 고른다, 팩터리의 파괴 함수는 장치만 부른다).
         *        렌더 스레드가 떠 있을 때 다른 스레드가 부르면, 다음에 넘길 프레임이 끝날 때(병렬 기록 밖)까지 미룹니다. 그 뒤 백엔드가 GPU 펜스가 지난 뒤 놓는다.
         *        핸들 0 은 무시하고, 이미 놓은(또는 모르는) 핸들은 검사 구성에서 단언한다(같은 핸들 두 번 해제).
         * @details 게임 스레드는 GPU 자원을 가진 객체(`Material`, `MaterialInstance`, `Texture2D`)의 마지막 소유를 아무 때나 놓을 수 있다.
         *          GPUScene 후보를 덮는 수집 잡, 핫 리로드로 정리한 뷰, 로드 중 텍스처를 진짜로 바꾸는 머티리얼이 그 예다. 그 순간 렌더 스레드가 기록 중이면 bindless 테이블을
         *          바꾸면 안 되고(`setParallelRecording`), 게임 스레드가 이미 지었지만 아직 넘기지 않은 패킷도 옛 인덱스를 값으로 들고 있다(배치의 머티리얼 텍스처 SRV).
         *          그래서 객체의 소멸은 그 자리에서, 핸들의 반환은 해제 시점의 "넘긴 수 + 1" 번째 프레임이 끝난 뒤에 한다 — 렌더 스레드가 쉬고 있어도 미룬다.
         *          언리얼의 `FDeferredCleanupInterface`, `BeginReleaseResource` 에 해당한다. 렌더 스레드 자신이 부르거나, 렌더 스레드가 없고 넘긴 프레임도 없으면 바로 해제한다.
         *          주의: 게임 스레드가 프레임을 넘기지 않는 동안에는 미룬 핸들이 쌓인다 — `waitIdle` · 렌더 스레드 해제 · `shutdown` 이 모두 내린다.
         */
        void releaseHandle( RHIBufferHandle buffer );
        /** @brief 텍스처 하나를 해제합니다. 시점 규칙은 버퍼와 같다. 그 텍스처의 bindless 번호도 백엔드가 모두 놓는다. */
        void releaseHandle( RHITextureHandle texture );
        /** @brief PSO 하나를 해제합니다. 시점 규칙은 버퍼와 같다. */
        void releaseHandle( RHIPipelineStateHandle pso );
        /** @brief 겹침 힙 하나를 해제합니다. 시점 규칙은 버퍼와 같다. */
        void releaseHandle( RHITransientHeapHandle heap );
        /**
         * @brief bindless 번호 하나를 놓습니다(`registerBindlessTexture` · `registerBindlessBufferSRV` 가 준 번호). 시점 규칙은 `releaseHandle` 과 같다.
         * @details 번호 공간은 형식이 안다 — 버퍼 번호는 `unregisterBindlessResource`, 텍스처 번호는 `unregisterBindlessTexture` 로 간다.
         */
        void releaseBindlessIndex( RHITextureSRVIndex index );
        void releaseBindlessIndex( RHIBufferSRVIndex index );
        /**
         * @brief 텍스처 번호 하나를 예약하고 @p placeholder 를 가리키게 할 일을 줄에 넣습니다. 어느 스레드에서든 부른다(감사 R-6 — 텍스처 캐시가 로드를 시작할 때).
         * @details 번호는 곧바로 돌려주지만 산 칸은 렌더 스레드가 `activateReservedBindlessTextures` 로 디스크립터를 쓴 뒤다. 그 함수는 프레임 시작(`beginFrame`)과
         *          텍스처 업로드 펌프가 기록 전에 부르므로, 그 번호를 실은 렌더 사본이 그려지기 전에 산다. 해제는 등록한 번호와 같다(`releaseBindlessIndex( RHITextureSRVIndex )`).
         * @return 표가 차면 kInvalidDescriptorIndex 입니다.
         */
        [[nodiscard]] RHITextureSRVIndex reserveBindlessTexture( RHITextureHandle placeholder );
        /** @brief 예약한 번호를 모두 살립니다(렌더 스레드, 병렬 기록 밖). 살리지 못한 번호는 오류를 남긴다(자리 텍스처가 없는 결함이라 번호는 돌려받지 않는다). */
        void activateReservedBindlessTextures();
        /** @brief 미뤄 둔 핸들을 기한과 무관하게 모두 해제합니다. `waitIdle` 에서, 렌더 스레드를 세우거나 해제할 때, `shutdown` 에서 부릅니다. */
        void flushDeferredHandleReleases();
        /** @brief 렌더 스레드에 프레임 하나를 넘겼음을 알립니다(`RenderThread::submit`). */
        void notifyRenderFrameQueued();
        /** @brief 렌더 스레드가 프레임 하나를 끝냈음을 알리고, 그 프레임까지 기다리던 핸들을 해제합니다. 렌더 스레드(기록 밖)에서 부릅니다. */
        void notifyRenderFrameRetired();

        // ------------------------------------------------------------------------------
        // 2) 능력과 스레드: 백엔드 종류, bindless, 컨텍스트 소유
        // ------------------------------------------------------------------------------
        /**
         * @brief 이 디바이스가 실제로 채택한 백버퍼 컬러 포맷입니다.
         * @details 기본은 계약값 `constant::render::kBackBufferFormat` 이다. 하드웨어나 서피스 제약 때문에 그 값을
         *          낼 수 없는 백엔드(Vulkan)만 override 해서 실제 값을 보고한다. 조용히 다른 포맷을
         *          쓰면 백버퍼를 타깃으로 하는 PSO 가 모두 렌더 패스 비호환이 된다.
         */
        virtual RHIFormat getBackBufferFormat() const { return constant::render::kBackBufferFormat; }
        /**
         * @brief 주 스왑체인 이미지를 엔진이 미리 돌려 써야 하는 각도입니다(pre-rotation). 기본은 돌리지 않음이다.
         * @details Vulkan 이 회전한 서피스(Android)에서 스왑체인을 `currentTransform` 으로 만들 때만 Identity 가 아니다.
         *          그때 `getBackBufferExtent` 는 논리 크기이고 실제 이미지는 `getSurfaceRotation().getPhysicalExtent()` 다. 렌더러는 화면에 쓰는 마지막 그리기
         *          (Present · Canvas · 개발 겹치기 · 에디터 UI)에서 클립 위치를 돌려 스왑체인 이미지에 바로 쓴다(`findTargetTransform`).
         */
        virtual RHISurfaceTransform getSurfaceTransform() const { return getForcedSurfaceTransform(); }
        /** @brief 주 스왑체인의 회전과 논리 크기(백버퍼 크기)입니다. 실제 이미지 크기(`RHIPhysicalExtent`)는 여기서만 나온다. */
        RHISurfaceRotation getSurfaceRotation() const { return RHISurfaceRotation{ getSurfaceTransform(), _backBufferExtent }; }
        /**
         * @brief 주 스왑체인에 그리는 대상 @p texture 의 회전입니다. 백버퍼(`kRHIBackBufferTexture`)면 서피스 회전, 텍스처면 Identity 다.
         * @details 화면에 쓰는 그리기는 모두 이 판정 하나로 클립 위치 · 뷰포트 · 가위를 돌린다(렌더러는 패스를 열기 전에, 열린 패스에 그리는 쪽은 `IRHICommandContext::getOpenPassSurfaceTransform`).
         */
        RHISurfaceTransform findTargetTransform( RHITextureHandle texture ) const { return texture == kRHIBackBufferTexture ? getSurfaceTransform() : RHISurfaceTransform::Identity; }
        /**
         * @brief 개발 강제 회전(`setForcedSurfaceTransform`)을 받는 백엔드인지입니다. 주 스왑체인 이미지를 창과 다른 크기로 만들 수 있어야 한다.
         * @details DXGI 는 이미지를 창에 맞춰 늘려 보인다(DXGI_SCALING_STRETCH). GL 은 돌린 크기의 FBO 를 백버퍼로 두고 표시 앞에 창으로 늘려 옮긴다.
         *          Vulkan 은 서피스의 currentTransform 을 따르고, WebGPU 캔버스는 브라우저가 크기를 정해 받지 않는다.
         */
        [[nodiscard]] virtual bool supportsForcedSurfaceTransform() const { return false; }
#if !defined( SW_SHIPPING )
        /**
         * @brief 데스크톱에서 화면 회전을 시험하려고 주 스왑체인 이미지를 @p transform 만큼 미리 돌린 크기로 다시 만듭니다(개발 전용, 배포에는 없다). 렌더 스레드에서 프레임 전에 부른다.
         * @details 렌더러는 Android 의 미리 돌린 서피스와 같은 길(화면 쓰기의 정점 회전)로 그린다. 값의 출처는 `-gv_forceScreenRotation` 이고
         *          RenderThread 가 프레임 설정 사본(`RenderFrameSettings::_forcedSurfaceTransform`)으로 넘긴다. 받지 않는 백엔드 · HDR 출력이면 알리고 돌리지 않는다.
         */
        void                setForcedSurfaceTransform( RHISurfaceTransform transform );
        RHISurfaceTransform getForcedSurfaceTransform() const { return _forcedSurfaceTransform; }
#else
        RHISurfaceTransform getForcedSurfaceTransform() const { return RHISurfaceTransform::Identity; }
#endif

        /** @brief 백엔드 능력을 조회합니다.
         * @note 정적 테이블은 RHIAvailability::query 입니다. DX12 와 Vulkan 의 네이티브 bindless 는
         *       supportsNativeBindlessSampling() 과 getCapabilities() override 가 런타임에 확정합니다.
         */
        virtual RHICapabilities getCapabilities() const;
        /**
         * @brief 이 장치가 @p format 의 텍스처를 만들어 샘플링할 수 있으면 true 입니다. 쿠킹 변형을 고를 때 묻습니다(`TextureFormatFamily`). 어느 스레드에서 불러도 됩니다.
         * @details 언리얼 `GPixelFormats[].Supported` · Godot `RenderingDevice::texture_is_format_supported_for_usage` 자리다(기억에 의존한 비교).
         */
        [[nodiscard]] virtual bool supportsTextureFormat( RHIFormat format ) const = 0;
        /**
         * @brief 프레임 기록을 엽니다. 프레임당 정확히 한 번, 그 프레임의 어떤 기록보다 먼저 부릅니다.
         * @details 수명주기 전용이다. 펜스 대기(GPU 백프레셔), 스왑체인 이미지 획득, 기록 시작만 하고 렌더 타깃은 바인딩하지 않는다.
         *          백버퍼 바인딩과 클리어는 `IRHICommandList::beginRenderPass`(타깃 `kRHIBackBufferTexture`)가 명시적으로 한다(`RenderThread::executeFrameBody`).
         *          프레임 수명주기(beginFrame, endFrame, resize)는 디바이스의 일이다. 스왑체인 쪽에 두면 디바이스의 private 상태를 건드려야 한다.
         * @note 스왑체인 자체(백버퍼, 이미지 인덱스, 동기화, present)는 `IRHISwapChain` 의 백엔드 구현이 소유합니다. 메인 창도 그 가운데 하나이고,
         *       `endFrame` 은 그 프레임에 그린 스왑체인을 모두 표시합니다(`createSwapChain`).
         */
        void beginFrame();
        /** @brief 지금까지 연 장치 프레임 수입니다(렌더 스레드). 렌더러가 여럿이어도 프레임에 한 번인 일(예산 · 계측)이 "이번 프레임에 이미 했나" 를 이 값으로 가른다. */
        uint64 getFrameNumber() const { return _frameNumber; }
        /**
         * @brief `beginFrame` 이 이번 프레임의 기록을 실제로 열었는지입니다. 렌더 스레드에서만 부른다.
         * @details 스왑체인 이미지를 얻지 못한 프레임(서피스 손실 · 크기 0 · 다시 만들기 실패)은 기록해도 제출되지 않는다 — 한 번만 기록하는 일(정점 풀 복사)은 이것을 보고 다음 프레임으로 미룬다.
         *          프레임을 늘 여는 백엔드(DX11 · GL — 즉시 컨텍스트)는 기본값이다.
         */
        virtual bool isFrameStarted() const { return true; }
        /**
         * @brief 기록을 닫고 큐에 제출합니다. bPresent=false 면 제출만 하고 Present 는 하지 않습니다. 렌더 스레드에서만 부른다(`beginFrame` 과 같다).
         * @details 프레임 스트림에 열린 렌더 패스를 먼저 닫는다 — 패스는 프레임을 넘지 못한다(네 백엔드가 같다, `IRHICommandContext`). 예전에는 DX12 · Vulkan 만 백엔드에서 닫아
         *          DX11 · GL 은 열린 패스가 다음 프레임으로 넘어갔다.
         */
        void endFrame( bool vsync = true, bool bPresent = true );

        // ------------------------------------------------------------------------------
        // GPU 타임스탬프 계측 — 기본값은 계측이 없는 디바이스(테스트 목)의 답이다. 기록은 `IRHICommandList::writeTimestamp` 가 한다.
        // 언리얼 `FDynamicRHI::RHIGetGPUFrameCycles` · Godot `RenderingDevice::get_captured_timestamp_*` 처럼 디바이스 가상에 둔다(따로 뽑은 어댑터는 넘기기만 했다).
        // 정책(언제 켜는가)은 엔진이 정하고 디바이스는 메커니즘만 준다.
        // ------------------------------------------------------------------------------
        /**
         * @brief 타임스탬프 계측을 켜고 끕니다. 끄면 백엔드는 아무 자원도 만들지 않고 아무것도 읽지 않습니다. 어느 스레드에서나 부른다.
         * @details 계측에는 쿼리 힙 · 풀과 프레임마다의 리셋 · resolve · 읽기가 따른다. 그래서 측정할 사람이 있을 때만 켠다. 켠 다음 프레임부터 슬롯이 열린다(자원은 그때 만든다).
         */
        virtual void setTimestampEnabled( bool bEnabled ) { (void)bEnabled; }
        /** @brief 이번 프레임에 쓸 수 있는 타임스탬프 슬롯 수입니다. 0 이면 계측이 없거나 드라이버가 지원하지 않거나 아직 자원을 만들지 않았습니다. 슬롯은 프레임마다 0 부터 다시 쓴다. */
        virtual uint32 getTimestampSlotCount() const { return 0; }
        /**
         * @brief 이미 끝난 프레임의 타임스탬프를 읽습니다. 슬롯마다 기준점 이후의 마이크로초와 기준점의 GPU 시계(나노초)가 들어 있습니다.
         * @return 읽을 값이 있으면 true 입니다. GPU 가 아직 끝내지 않았으면 false 이며, 다음 프레임에 다시 물으면 됩니다.
         * @details 결과는 몇 프레임 늦고 기다리지 않는다(기다리면 재려던 파이프라인을 멈춰 값이 거짓이 된다). 이번 프레임에 기록하지 않은 슬롯은 음수로 돌아온다.
         *          백엔드마다 기록하지 않은 슬롯에 남는 값이 달라서다(DX12 · DX11 은 지난 사이클 값, Vulkan · GL 은 미가용). 음수가 섞인 구간은 통째로 버린다.
         *          같은 값이 엔진 표(`GPU.<패스>`)와 외부 프로파일러(Tracy GPU 타임라인)로 간다.
         */
        [[nodiscard]] virtual bool readTimestamps( RHITimestampFrame& outFrame )
        {
            (void)outFrame;
            return false;
        }
        /**
         * @brief GPU 시계의 현재 값을 타임스탬프와 같은 영역의 나노초로 읽습니다. 외부 프로파일러가 GPU 시각을 CPU 시계에 맞출 때 씁니다.
         * @return 읽지 못하면 false 입니다. 렌더 스레드(GL 은 컨텍스트를 가진 스레드)에서 부른다. 비용은 `isGPUClockReadCheap` 가 알려 준다.
         */
        [[nodiscard]] virtual bool readGPUClockNanos( int64& outGPUNanos )
        {
            outGPUNanos = 0;
            return false;
        }
        /**
         * @brief `readGPUClockNanos` 가 기다리지 않으면 true 입니다(DX12 `GetClockCalibration`, GL `GL_TIMESTAMP`).
         * @details false 인 백엔드(DX11, Vulkan)는 타임스탬프를 하나 내고 GPU 가 지날 때까지 기다린다. 그래서 컨텍스트를 열 때 한 번만 부르고 주기적으로 다시 맞추지 않는다.
         */
        virtual bool isGPUClockReadCheap() const { return false; }
        /**
         * @brief 비동기 컴퓨트 큐 리스트(`createAsyncComputeCommandList`)의 타임스탬프를 그래픽스 큐의 것과 같은 시계 · 단위로 읽을 수 있으면 true 입니다.
         * @details 백엔드가 큐 사이의 순서와 시계(같은 카운터 · 같은 주파수)를 대조한 뒤에만 true 를 준다. false 면 프레임 그래프는 컴퓨트 큐 패스의 GPU 시간을 재지 않는다
         *          (`FrameRecorder::onFrameGraphPassExecute`). 비동기 컴퓨트 큐가 없는 백엔드(DX11 · GL · WebGPU)는 기본값이다.
         */
        virtual bool isComputeQueueTimestampComparable() const { return false; }
        /**
         * @brief 백버퍼 크기를 바꿉니다. 채택된 크기는 `getBackBufferExtent` 가 알려 줍니다. 창 크기(사용자가 보는 방향)를 받는다.
         * @details 크기를 여기에 기록하는 이유는 렌더러가 첨부 크기를 정할 때 창이 아니라 디바이스에 묻게
         *          하려는 것이다. 렌더러가 보는 것은 OS 창이 아니라 스왑체인이다(언리얼 `FRHIViewport` 에 해당한다).
         *          그래서 Graphics 는 Window 를 include 하지 않는다.
         */
        void resize( RHILogicalExtent extent );
        /**
         * @brief 스왑체인이 놓인 모니터의 출력 능력(`RHICapabilities::_displayOutputSupport`)을 다시 묻습니다 — 창이 다른 모니터로 옮겨졌을 때. 렌더 스레드가 쉬는 동안 게임 스레드가 부른다.
         * @details 스왑체인은 건드리지 않는다. 기본은 화면 출력을 고르지 않는 백엔드(SDR 만)의 길이다.
         */
        virtual void refreshDisplayOutputSupport() {}
        /**
         * @brief 주 스왑체인의 색 공간을 바꿉니다. 백버퍼 포맷이 함께 바뀐다(`RHISwapChainDesc::getFormatFor`). 렌더 스레드를 세운 뒤 부른다(창 크기 바뀜과 같은 길이고 이 함수가 GPU 를 비운다).
         * @details 능력(`RHICapabilities::_displayOutputSupport`)에 없는 색 공간이면 오류를 남기고 false 이며 색 공간은 그대로다 — 부르는 쪽이 `DisplayOutputDesc::resolve` 로 먼저 맞춘다.
         *          HDR10 이면 @p metadata 를 스왑체인에 알린다(DXGI `SetHDRMetaData` · Vulkan `vkSetHdrMetadataEXT`). 언리얼 `RHIHDRChangeColorSpace` 자리다.
         */
        [[nodiscard]] bool setBackBufferColorSpace( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata );
        /** @brief 주 스왑체인이 지금 내는 색 공간입니다. 백버퍼 포맷(`getBackBufferFormat`)과 짝이다. SDR 만 내는 백엔드는 늘 `SRGBNonLinear` 입니다. */
        virtual RHIColorSpace getBackBufferColorSpace() const { return RHIColorSpace::SRGBNonLinear; }
        /**
         * @brief 화면 UI(에디터 UI · Canvas · 개발 겹치기 · 렌더 스레드 UI)가 그리는 대상의 포맷입니다 — 그 PSO 와 대상 텍스처(HDR UI RT · UI 캡처)는 이 값 하나로 만든다.
         * @details SDR 이면 백버퍼가 실제로 채택한 포맷(EngineConfig `_rhi._backBufferFormat` 이 BGRA8 이거나 Vulkan 표면이 다른 포맷만 주면 그 값)이고, HDR 이면 HDR 로 바꾸기 직전의
         *          SDR 백버퍼 포맷이다(UI 는 HDR 에서도 SDR RT 에 그리고 끝에 합성한다 — `FrameDisplayEncode`). 백버퍼 포맷을 UI 포맷으로 가정할 자리를 남기지 않으려고 가상이 아니다.
         */
        RHIFormat getUITargetFormat() const { return getBackBufferColorSpace() == RHIColorSpace::SRGBNonLinear ? getBackBufferFormat() : _sdrBackBufferFormat; }
        /**
         * @brief 백버퍼 크기(논리 크기)입니다. initialize 때는 표면 크기이고, 그 뒤에는 마지막 `resize` 값입니다.
         * @details 렌더러 · UI · 입력이 쓰는 크기다. 회전한 서피스면 스왑체인 이미지와 너비 · 높이가 맞바뀌고, 그 크기는 `getSurfaceRotation().getPhysicalExtent()` 다.
         */
        RHILogicalExtent getBackBufferExtent() const { return _backBufferExtent; }
        /** @brief 리소스를 만들고 파괴하는 팩터리입니다. 팩터리가 없는 디바이스(테스트 목)는 nullptr 를 돌려줍니다. */
        virtual IRHIResourceFactory* getResourceFactory() = 0;

        /**
         * @brief 디바이스가 소유한 프레임 스트림에 기록하는 컨텍스트입니다.
         * @details beginFrame/endFrame 이 여는 디바이스 커맨드 리스트(버퍼)에 그대로 기록한다.
         *          RenderThread 가 백버퍼 렌더 패스를 여는 경로가 이것이다. 패스별 기록은 자기
         *          네이티브 버퍼를 소유하는 IRHICommandList 가 따로 한다. 프레임 스트림은 디바이스마다 하나다.
         */
        virtual IRHICommandContext* getFrameStreamContext() = 0;

        /** @brief 현재 RHI 백엔드 종류를 반환합니다. */
        virtual RHIBackend getBackendType() const = 0;
        /** @brief 이 장치가 읽는 셰이더 바이트코드 형식입니다(백엔드 표 `RHIBackendInfo::_shaderTarget`). 렌더러가 백엔드 종류로 갈라 묻지 않게 한다. */
        ShaderTargetFormat getShaderTargetFormat() const;

        /**
         * @brief 셰이더가 디스크립터 인덱스로 텍스처를 샘플링할 수 있는지 반환합니다(DX12 텍스처 배열 테이블, Vulkan 디스크립터 인덱싱).
         * @note false 면 CPU 가 그 인덱스로 슬롯을 바인딩해야 합니다(DX11, GL 에뮬레이션).
         */
        virtual bool supportsNativeBindlessSampling() const { return false; }

        /**
         * @brief @p index 가 @p space 에서 지금 살아 있는 리소스를 가리키면 true 입니다(Debug · Dev 진단 — 배포는 묻는 쪽 `BindlessIndexValidator` 가 꺼져 있다).
         * @details 해제했거나(해제 대기 포함) 발급한 적 없는 번호, 다른 종류(텍스처 자리에 버퍼)를 가리키는 번호는 false 다.
         *          셰이더에 그 번호를 넘기면 DX12 · Vulkan 은 무효 디스크립터를 읽어 디바이스를 잃을 수 있다. 정책(언제 묻고 무엇을 남기나)은
         *          Engine 의 `BindlessIndexValidator` 가, 생존 판정(등록 표 읽기)은 백엔드가 한다. `kInvalidDescriptorIndex` 는 묻지 않는다.
         *          병렬 기록 스레드에서 불러도 된다(등록 표를 읽기 잠금으로 읽는다). 등록 표가 없는 디바이스(테스트 목)는 늘 true 다.
         */
        virtual bool isBindlessIndexLive( RHIBindlessIndexSpace space, RHIDescriptorIndex index ) const
        {
            (void)space;
            (void)index;
            return true;
        }
        /** @brief 이 장치가 남긴 bindless 인덱스 보고 자리입니다(`BindlessIndexValidator` — 같은 자리는 한 번만). 병렬 기록 스레드에서 불러도 된다. */
        BindlessIndexReportLog& getBindlessIndexReportLog() const { return *_pBindlessIndexReportLog; }
        /** @brief 컴퓨트 디스패치가 건 버퍼의 기록입니다(개발 구성만 채운다 — 버퍼 보기). 병렬 기록 스레드에서 불러도 된다. */
        RHIComputeBindingLog& getComputeBindingLog() const { return *_pComputeBindingLog; }

        /**
         * @brief 그래픽스 VS 가 GPUScene 인스턴스 구조 버퍼(InstanceData)를 읽을 수 있으면 true 를 반환합니다.
         * @details true 면 FrameRenderer 가 인스턴스 버퍼를 바인딩하고 배치를 drawIndirect(멀티 드로우)로 그리며, 인스턴스마다의
         *          월드 행렬과 materialIndex 는 구조 버퍼에서 읽는다. false 면 씬 메시를 그릴 수 없다. 드로우마다 g_World 를 쓰는 폴백 경로는 없다.
         */
        virtual bool supportsInstancedSceneDraw() const = 0;

        // ------------------------------------------------------------------------------
        // 컨텍스트 스레드 바인딩 — DX11 즉시 컨텍스트와 OpenGL(wgl/egl MakeCurrent)만 덮는다. DX12 · Vulkan · WebGPU 는 컨텍스트가 스레드에 묶이지 않아 기본값이다.
        // 렌더 스레드 진입 · 이탈에서 한 번씩 부르는 일이라 가상 하나로 둔다(언리얼 `FDynamicRHI::RHIAcquireThreadOwnership` 자리).
        // ------------------------------------------------------------------------------
        /**
         * @brief 드로우와 Present 컨텍스트를 소유 스레드 하나에서만 써야 하면 true 를 반환합니다(DX11 · OpenGL).
         * @details true 인 디바이스만 `bindGraphicsContext` · `unbindGraphicsContext` 에 할 일이 있다.
         */
        virtual bool requiresExclusiveContextThread() const { return false; }
        /**
         * @brief 호출한 스레드에 그래픽스 컨텍스트를 붙입니다(RenderThread 진입). 다른 스레드에서 부르지 않는 것이 곧 배타성입니다.
         * @details OpenGL 은 wglMakeCurrent · glXMakeCurrent 를 부르고, DX11 은 MakeCurrent 가 없어 즉시 컨텍스트가 있는지만 답한다. 붙일 것이 없는 디바이스는 true 다.
         */
        [[nodiscard]] virtual bool bindGraphicsContext() { return true; }
        /** @brief 스레드 바인딩을 해제합니다(OpenGL 은 MakeCurrent(null)). 붙일 것이 없는 디바이스는 할 일이 없다. */
        virtual void unbindGraphicsContext() {}

        /** @brief 백엔드 이름 문자열을 반환합니다. */
        virtual const utf8* getBackendName() const = 0;
        /** @brief 이 디바이스의 드로우 기록 진단입니다(잘못된 바인딩 알림과 그 횟수 — 문맥 · 지오메트리 바인딩이 여기로 알린다). */
        const RHIDrawDiagnostics& getDrawDiagnostics() const { return _drawDiagnostics; }
        /** @brief 공통 입구의 개발 구성 계약 검사입니다(업로드 · 되읽기 차례, 상수 버퍼 이중 쓰기). 입구는 사실 하나를 한 줄로 넘긴다. 아무 스레드에서 불러도 된다. */
        RHIContractValidator& getContractValidator() { return *_pContractValidator; }

        // ------------------------------------------------------------------------------
        // 3) 네이티브 핸들: 디바이스, 컨텍스트, 스왑체인, 큐
        // ------------------------------------------------------------------------------
        /**
         * @brief 이 디바이스가 @p expectedBackend 이면 네이티브 컨텍스트(ID3D11DeviceContext, 프레임 커맨드 리스트, VkCommandBuffer, HGLRC 등)를
         *        그것을 지키는 잠금 안에서 @p visitor 에 넘기고 true 입니다. 다른 백엔드이면 부르지 않고 false 입니다(`queryNativeHandles` 와 같은 종류 확인).
         * @details 원 포인터를 돌려주는 getter 는 없다. 포인터는 콜백 안에서만 쓴다. DX11 은 즉시 컨텍스트의 임계 구역을 쥔 채 부른다 — 여러 호출이 다른 스레드의 전송과
         *          섞이지 않는다. DX12 · Vulkan 의 프레임 커맨드 리스트와 GL 컨텍스트는 렌더 스레드만 쓰므로 잡을 잠금이 없고, 렌더 스레드(present 훅)에서 불러야 한다.
         *          콜백 밖으로 포인터를 들고 나가야 하는 외부 라이브러리(ImGui 백엔드의 Init)는 그 포인터를 쓰는 호출을 렌더 스레드에서만 한다.
         *          컨텍스트가 없으면(초기화 전, 프레임 밖) nullptr 을 넘긴다.
         */
        [[nodiscard]] bool withNativeContext( RHIBackend expectedBackend, const RHINativeContextVisitor& visitor ) const;

        /**
         * @brief 이 디바이스가 @p expectedBackend 이면 외부 라이브러리를 초기화할 때 쓸 네이티브 핸들 묶음을 채웁니다.
         * @details 비가상 함수다. 버전 대조와 종류 확인은 Engine 이 이 한 곳에서 하고, 백엔드는 `queryNativeHandlesInternal` 만 채운다.
         *          핸들은 백엔드마다 뜻이 다른 `void*` 라서(`_pDevice` 는 `ID3D11Device*` · `ID3D12Device*` · `VkDevice` · GL 표시 장치) 종류를 확인하지 않고
         *          캐스트하면 다른 백엔드의 값을 읽는다. 그래서 핸들만 꺼내는 길(`getNativeDevice` 등)은 보호 구역에만 두고 바깥은 이 함수로만 읽는다
         *          — `GenericWindow::tryGetWin32Handle` 의 디바이스판이다. @p expectedBackend 는 호출처가 캐스트할 타입의 백엔드 상수로 적는다(`getBackendType()` 을 넘기지 않는다).
         * @return `inoutHandles` 의 `_version` 과 `_byteSize` 가 이 엔진의 `kRHINativeHandlesVersion`, `sizeof( RHINativeHandles )` 와 다르면(따로 빌드한 모듈이
         *         다른 버전의 구조체를 보낸 경우), 백엔드가 @p expectedBackend 가 아니면, 백엔드가 디바이스를 내놓지 못하면 아무것도 쓰지 않고 false 다.
         */
        [[nodiscard]] bool queryNativeHandles( RHIBackend expectedBackend, RHINativeHandles& inoutHandles ) const;

        /**
         * @brief 이 디바이스가 @p expectedBackend 이면 네이티브 텍스처를 포인터 형태로 반환합니다. 다른 백엔드이거나 없는 핸들이면 nullptr 입니다.
         * @details D3D12 는 `ID3D12Resource*`, D3D11 은 `ID3D11Texture2D*`, Vulkan 은 이미지 뷰, OpenGL 은 텍스처 이름(GLuint)을 포인터 폭으로 넓힌 값이다.
         *          뜻이 백엔드마다 달라 종류 확인과 값 조회를 이 함수 한 곳에 모은다(`queryNativeHandles` 와 같은 모양). 반환값을 버리면 안 되고, nullptr 이면 호출처가 그 텍스처를 건너뛴다.
         */
        [[nodiscard]] void* tryGetNativeTexturePointer( RHIBackend expectedBackend, RHITextureHandle texture ) const;

        /** @brief 스왑체인을 만들 표면을 저장합니다. `initialize` 가 핸들과 크기를 여기서 읽습니다. */
        void setRenderSurface( IRenderSurface* pSurface ) { _pSurface = pSurface; }
        /** @brief CLI 에 -vsync 가 없을 때 쓸 스왑체인 VSync 를 정합니다. `initialize` 전에 부릅니다. */
        void setPreferredVSync( bool bVSync ) { _bPreferredVSync = bVSync; }
        /**
         * @brief 실제로 채택된 VSync 값입니다. 설정값을 먼저 적용하고, CLI `-vsync` 가 있으면 그 값으로 덮어씁니다.
         * @details 프레젠트 경로가 읽어야 하는 값이 이것이다. 주의: `endFrame` 의 vsync 인자를 상수로 박으면 설정도
         *          CLI 도 효과가 없어 프레임이 모니터 주사율에 묶인다.
         */
        bool isVSyncEnabled() const { return _bPreferredVSync; }
        /**
         * @brief 실행 중에 VSync 를 바꿉니다. 렌더 스레드가 멈춘 상태에서만 부릅니다(`RenderThread::waitIdle` 뒤이며 리사이즈와 같은 규칙입니다).
         * @details 다음 `endFrame` 부터 새 값으로 프레젠트한다. DXGI 스왑체인은 티어링을 지원하면 항상 티어링을 허용하도록 만들어 두므로 다시 만들지
         *          않는다. Vulkan 은 present 모드가 바뀌므로 다음 `beginFrame` 에서 스왑체인을 다시 만든다.
         */
        void setVSync( bool bVSync );

        /**
         * @brief 창 하나에 스왑체인을 더 만듭니다(에디터 플로팅 창). 메인 창의 스왑체인은 `initialize` 가 만든다. 실패하면 이유를 남기고 nullptr 입니다.
         * @details 언리얼 `RHICreateViewport` 자리다. 그리기는 `RHIRenderPassInfo::_pSwapChain` 으로 고르고, 그 프레임의 `endFrame` 이 함께 표시한다.
         *          생성 · 크기 변경 · 파괴는 렌더 스레드와 GPU 를 비운 뒤에 한다(`waitIdle`). 창이 생기고 사라지는 일은 드물고, 렌더 스레드는 스왑체인 목록을
         *          잠금 없이 읽기 때문이다(목록을 바꾸는 쪽은 프레임을 넘기는 게임 스레드라, 비운 뒤에는 렌더 스레드가 다음 프레임 전까지 쉰다).
         *          @p desc 의 창 핸들 · 디스플레이 · 표면 종류 · 크기를 읽는다. 버퍼 수 · 포맷 · VSync 는 메인 창과 같은 값을 쓴다(같은 렌더 패스 · 파이프라인을 쓴다).
         */
        [[nodiscard]] IRHISwapChain* createSwapChain( const RHISwapChainDesc& desc );
        /**
         * @brief 주 창의 네이티브 표면을 잃었습니다(Android 의 onPause · 창 파괴 — `WindowLifecycleEvent::SurfaceLost`). 렌더 스레드를 비운 뒤 백엔드가 스왑체인 · 표면을 놓습니다.
         * @details 데스크톱 표면은 사라지지 않아 백엔드 기본은 아무것도 하지 않는다. 장치 · 자원은 그대로다 — 언리얼 Android 의 `FAndroidWindow` 표면 교체와 같은 자리다(기억).
         */
        void releaseSurface();
        /** @brief 주 창의 표면이 돌아왔습니다(`SurfaceRestored`). 표면(`setRenderSurface`)이 새 핸들을 준다. 다시 짓지 못하면 false 이고 그리지 못한다(오류는 백엔드가 남긴다). */
        [[nodiscard]] bool restoreSurface();
        /** @brief 스왑체인 크기(창 크기, 논리)를 바꿉니다. 크기가 같거나 한쪽이 0(최소화)이면 아무것도 하지 않습니다. 렌더 스레드와 GPU 를 비운 뒤에 바꿉니다. */
        void resizeSwapChain( IRHISwapChain& swapChain, RHILogicalExtent extent );
        /** @brief `createSwapChain` 이 만든 스왑체인을 부숩니다. nullptr 은 무시합니다. 창을 부수기 전에 부릅니다(표면이 창보다 먼저 사라져야 한다). */
        void destroySwapChain( IRHISwapChain* pSwapChain );
        /**
         * @brief 이 프레임에 @p swapChain 의 백버퍼 이미지를 잡습니다. 렌더 스레드에서 `beginFrame` 과 `endFrame` 사이에 부릅니다.
         * @details 잡았으면 true 다 — 그 뒤 `_pSwapChain` 으로 연 렌더 패스가 그 이미지에 그리고, `endFrame` 이 표시한다. 창이 최소화됐거나 다시 만들어야 해서
         *          이번 프레임에 그릴 수 없으면 false 이고, 부르는 쪽은 그 창의 그리기를 건너뛴다(패스 없이 기록하면 Vulkan 이 검증 오류다).
         */
        [[nodiscard]] bool acquireSwapChainImage( IRHISwapChain& swapChain )
        {
            assumeRenderThreadRole();
            return acquireSwapChainImageInternal( swapChain );
        }
        // ------------------------------------------------------------------------------
        // 4) 커맨드 리스트: 생성, 그래픽스 스레드에서만 execute
        // ------------------------------------------------------------------------------

        /** @brief 독립 커맨드 리스트를 만듭니다. 기록 전용이며, GPU 에 넘기는 것은 executeCommandList 입니다. */
        virtual unique_ptr<IRHICommandList> createCommandList() = 0;

        /**
         * @brief 커맨드 리스트를 프레임 스트림 순서에 맞춰 제출 대기열에 넣습니다.
         * @details beginFrame 과 endFrame 사이에서 쓴다. 디바이스는 이 지점에서 프레임 스트림을 잘라
         *          [지금까지의 세그먼트][이 리스트][새 세그먼트] 순서로 연결하고 endFrame 에서 한 번에
         *          큐로 넘긴다. 같은 큐의 제출 순서가 곧 실행 순서다. 그래픽스 실행 스레드 전용이다.
         */
        void executeCommandList( RHIClosedCommandList list ) { executeCommandListInternal( list.get() ); }

        /**
         * @brief 프레임 스트림과 무관하게 곧바로 큐에 제출합니다.
         * @details 프레임 밖의 일회성 작업(오프스크린 스모크, 리소스 업로드, 썸네일 렌더 등)에 쓴다.
         *          프레임 순서 보장이 필요 없고 beginFrame 이 열려 있지 않을 때만 써야 한다.
         *          프레임 중에 부르면 스트림 순서를 건너뛰므로 렌더 결과가 어긋난다.
         *          기본 구현은 executeCommandList 로 넘긴다(DX11/GL 처럼 기록이 곧 실행인 백엔드).
         */
        void executeCommandListImmediate( RHIClosedCommandList list )
        {
            executeCommandListImmediateInternal( list.get() );
            _frameFenceRing.markIdleWait(); // 큐가 빌 때까지 기다렸다 — 기록 중인 프레임이 없다
        }

        /**
         * @brief 비동기 컴퓨트 큐에 낼 커맨드 리스트를 만듭니다. 컴퓨트 명령(디스패치 · 버퍼 배리어 · 복사)만 기록합니다.
         * @details 능력 `_bAsyncCompute` 가 거짓인 백엔드(DX11 · GL · WebGPU · 큐가 하나인 Vulkan 장치)는 nullptr 이고 오류를 남긴다 — 부르는 쪽이 능력을 먼저 묻는다(렌더 그래프는
         *          능력이 없으면 AsyncCompute 패스를 그래픽스 큐로 돌린다). 리스트 객체는 프레임 안에서 여러 번 begin 해도 된다(얼로케이터 쌍을 바꾼다).
         */
        virtual unique_ptr<IRHICommandList> createAsyncComputeCommandList();
        /**
         * @brief 닫은 비동기 컴퓨트 리스트를 컴퓨트 큐에 냅니다(포크). 지금까지 `executeCommandList` 로 넘긴 그래픽스 일이 끝난 뒤에 시작한다.
         * @details 그래픽스 대기열과 프레임 스트림을 먼저 큐에 내고 그래픽스 큐가 신호한 값을 컴퓨트 큐가 기다린다. 돌려준 값은 `waitForAsyncCompute` 에 넘긴다.
         *          프레임 끝(`endFrame`)은 기다리지 않은 값을 모두 기다린 뒤 프레임 펜스를 신호한다 — 리스트 얼로케이터 · 지연 해제가 프레임 펜스 하나로 충분하다.
         *          프레임이 시작되지 않았으면(장치 손실로 beginFrame 이 프레임을 못 열었다) 내지 않고 빈 지점이다. 프레임 펜스가 덮지 않는 컴퓨트 일이 생기지 않게 백엔드마다가 아니라 여기서 본다.
         */
        RHIQueueSyncPoint submitAsyncCompute( RHIClosedCommandList list ) { return isFrameStarted() ? submitAsyncComputeInternal( list.get() ) : RHIQueueSyncPoint{}; }
        /**
         * @brief 그래픽스 큐가 @p point 까지의 비동기 컴퓨트 일을 기다리게 합니다(조인). 이 뒤에 넘기는 그래픽스 리스트부터 기다린다.
         * @details 그 전까지 넘긴 그래픽스 리스트는 기다리지 않도록 먼저 큐에 낸다 — 포크와 조인 사이의 그래픽스 일이 컴퓨트와 겹치는 자리다.
         */
        virtual void waitForAsyncCompute( RHIQueueSyncPoint point );

        /**
         * @brief 커맨드 리스트가 제출될 때마다 프레임 스트림을 곧바로 큐로 내보낼지 정합니다.
         * @details 기본값(false)은 프레임 끝에 한 번에 제출한다. 켜면 executeCommandList 마다 큐 제출이
         *          한 번씩 일어나 오버헤드가 크지만, 두 모드 모두 [세그먼트][리스트] 순서를 지키므로
         *          실행 순서는 같다. 달라지는 것은 제출 '시점'뿐이다. GPU 오류(DEVICE_HUNG, 검증 레이어)가
         *          어느 제출에서 났는지 좁힐 때 쓴다.
         * @note 백엔드마다 "즉시" 가 가리키는 것이 다르다. DX12/Vulkan 은 모아 둔 커맨드 리스트를 그
         *       자리에서 큐로 제출한다. DX11/GL 은 기록 스트림이 곧 제출 스트림이라 순서는
         *       이미 맞으므로 `Flush`/`glFlush` 로 GPU 에 밀어내기만 한다. 어느 쪽이든 효과는 같다.
         *       리스트 경계에서 GPU 작업이 끊긴다.
         * @note 값의 출처는 `-gv_rhiImmediateSubmit` 이고, RenderThread 가 프레임마다 패킷의 설정 사본(`RenderFrameSettings::_bRHIImmediateSubmit`)으로 전달한다.
         *       백엔드는 MODULE DLL 로 따로 빌드되므로 전역 변수를 그쪽까지 export 하지 않는다.
         *       정책은 Engine 이 정하고 디바이스는 메커니즘만 가진다.
         */
        void setImmediateSubmit( bool bEnable ) { _bImmediateSubmit = bEnable; }

        /**
         * @brief 지금이 여러 스레드가 동시에 패스를 기록하는 구간인지 알립니다.
         * @details 이 구간에서는 bindless 레지스트리를 바꿀 수 없다. 레지스트리는 기록 중에
         *          드로우마다 읽히는데, 그 사이에 register/unregister 가 resize 를 일으키면 읽는
         *          쪽이 잡아 둔 참조가 dangling 이 되고 GPU 가 쓰레기 디스크립터를 읽는다.
         *
         *          그래서 등록은 모두 기록 밖(그래프 셋업, 리소스 로드)에서 끝낸다. 그러면
         *          기록 중 레지스트리는 불변이라 읽기에 락이 필요 없다. 락을 잘 거는 대신 애초에
         *          공유하지 않는 쪽을 택한 것이고, 상용 엔진(UE RDG)도 같은 방식이다.
         * @note 이 플래그는 그 규칙을 감시하기 위한 것이다. 디버그 빌드에서 규칙이 깨지면
         *       백엔드가 로그로 알린다. 규칙이 조용히 무너지는 것을 막는 것이 목적이다.
         * @note 값의 출처는 `RenderGraph::executeParallel` 이다. 백엔드는 MODULE DLL 로 따로
         *       빌드되므로 전역 변수를 export 하지 않는다. 정책은 Engine, 메커니즘은 디바이스가 맡는다.
         */
        void setParallelRecording( bool bEnable ) { _bParallelRecording.store( bEnable, std::memory_order_relaxed ); }

        /**
         * @class PassRecordingScope
         * @brief 렌더 스레드가 렌더 그래프(패스 몸통)를 기록하는 구간입니다. 겹치지 않는다.
         * @details 구간을 연 스레드를 적는다. 그 스레드의 버퍼 갱신과 텍스처 다시 쓰기는 배포 구성에서도 거절된다(`routeBufferUpload` · `acceptTextureUpload`).
         *          업로드 구간(`RHIUploadPhase`)이 열린 채로 이 구간을 열면 개발 구성에서 멈춘다. 패스 람다가 토큰을 참조로 잡아 그래프 실행까지 끌고 가는 길이다.
         */
        class PassRecordingScope
        {
        public:
            explicit PassRecordingScope( IRHIDevice& device )
                : _device{ device }
            {
#if defined( SW_DO_CHECKS )
                SW_ASSERT( _device._openUploadPhaseCount == 0 );
#endif
                _device._passRecordingThreadID.store( std::this_thread::get_id(), std::memory_order_relaxed );
            }
            ~PassRecordingScope() { _device._passRecordingThreadID.store( std::thread::id{}, std::memory_order_relaxed ); }
            PassRecordingScope( const PassRecordingScope& )            = delete;
            PassRecordingScope& operator=( const PassRecordingScope& ) = delete;

        private:
            IRHIDevice& _device;
        };

        /** @brief 버퍼 갱신 하나가 갈 길입니다(`routeBufferUpload`). */
        enum class BufferUploadRoute : uint8
        {
            Record, ///< 부른 스레드가 지금 기록한다(렌더 스레드의 패스 밖, 또는 렌더 스레드가 없는 실행)
            Queue,  ///< 렌더 스레드 밖이다. 원본을 복사해 큐에 넣고 다음 `beginFrame` 이 기록한다
            Reject, ///< 렌더 그래프를 기록하는 스레드다. 쓰지 않는다
        };
        /**
         * @brief 버퍼 갱신 하나가 갈 길을 정합니다(다섯 백엔드가 같다). 갱신의 공통 입구(`IRHIResourceFactory::updateBufferRegions`)만 부릅니다.
         * @details 렌더 스레드 밖의 갱신은 기록하는 프레임과 순서가 없어 바로 내지 않는다. 팩토리가 원본을 복사해 큐에 두고 `beginFrame` 이 그 프레임의 어떤 기록보다 먼저 한 번 비운다
         *          (언리얼 `FRHIResourceUpdateBatcher` · RDG `QueueBufferUpload` 자리). 그래서 다른 스레드의 갱신이 그래프 실행 · 비동기 컴퓨트 포크와 겹칠 길이 없다.
         *          렌더 그래프를 기록하는 스레드(`PassRecordingScope`)의 갱신은 배포 구성에서도 거절하고 `RHI.UploadDuringPassRecording` 을 남긴다. 패스는 자기 리스트에 기록하는데 갱신은
         *          프레임 스트림에 기록되어 그 리스트 앞에 실행되므로, 그래프가 기록한 전이(추적 상태)와 어긋나고 앞 패스가 새 내용을 읽는다(Godot 도 draw list 안의 `buffer_update` 를 거절한다).
         *          지금 기록하는 갱신이 프레임 스트림의 열린 렌더 패스 안이면 알리고(`RHI.BufferUpdateInsideRenderPass`) 그 패스를 닫는다. Vulkan 은 패스 안에 복사를 기록할 수 없어서
         *          어느 백엔드에서든 같은 오류로 드러나게 한다.
         * @param buffer 갱신할 버퍼입니다.
         * @param pWhat  로그에 남길 호출 지점 이름입니다.
         */
        [[nodiscard]] BufferUploadRoute routeBufferUpload( RHIBufferHandle buffer, const utf8* pWhat );
        /**
         * @brief 텍스처 쓰기 전송 하나를 받을지 정합니다(다섯 백엔드가 같다). 전송의 공통 입구(`IRHIResourceFactory::submitTextureUpload` · `submitTextureRegionUpload`)만 부릅니다.
         * @details 전송은 이번 프레임이 기록한 것보다 먼저 실행된다(전송 계약 3). 이미 내용이 있는 텍스처의 다시 쓰기(@p bRewrite)는 배포 구성에서도 두 자리에서 거절한다:
         *          - 렌더 스레드가 떠 있는데 다른 스레드다(`RHI.TextureRewriteOffRenderThread`). 기록 중인 프레임이 그 텍스처를 읽을 수 있고, 전송은 그 프레임과 순서가 없다.
         *          - 렌더 그래프를 기록하는 스레드다(`PassRecordingScope`, `RHI.UploadDuringPassRecording`). 전송이 이미 기록한 패스 리스트 앞에 실행된다.
         *          첫 내용은 어느 스레드에서든 받는다(동기 로드 · 도구). 아직 어느 프레임도 읽지 않는 텍스처라 순서가 없어도 된다. 언리얼도 초기 데이터를 주는 생성은 어느 스레드에서든 되고
         *          `RHIUpdateTexture2D` 는 렌더 스레드에서만 부른다. 렌더 스레드 밖의 다시 쓰기는 렌더 스레드로 보내는 큐가 맡는다(`TextureCache::requestRegionUpdate`).
         *          개발 구성은 여기에 더해 이번 프레임이 그 텍스처의 전이 · 렌더 타깃을 기록한 뒤의 전송과, 다른 스레드가 기록하는 프레임이 쓰는 텍스처의 전송에서 멈춘다(`RHIContractValidator`).
         * @param texture  쓸 텍스처입니다.
         * @param bRewrite 이 텍스처에 받아들인 전송이 이미 있는지입니다(팩토리가 센다).
         * @param pWhat    로그에 남길 호출 지점 이름입니다.
         * @return 거절했으면 false 이고 아무것도 쓰지 않는다.
         */
        [[nodiscard]] bool acceptTextureUpload( RHITextureHandle texture, bool bRewrite, const utf8* pWhat );
        /**
         * @brief 이번 프레임에 올린 업로드 바이트에 @p bytes 를 더합니다. 텍스처 · 버퍼 업로드의 공통 입구(`IRHIResourceFactory`)가 부르고 어느 스레드에서든 된다.
         * @details 예산은 `EngineConfig::_rhi._uploadMegabytesPerFrame` 하나다(유니티 `QualitySettings.asyncUploadTimeSlice` 자리를 시간 대신 바이트로 센다).
         *          버퍼 갱신은 그 프레임이 그릴 내용이라 미루지 않고 세기만 하고, 미룰 수 있는 비동기 텍스처 로드 · 밉 스트리밍이 `isUploadBudgetSpent` 를 보고 다음 프레임으로 넘긴다.
         *          프레임 시작(`beginFrame`)은 예산을 넘친 몫을 다음 프레임으로 넘긴다. 큰 업로드 하나도 들어가되 그 뒤 프레임들의 몫에서 빠진다.
         */
        void chargeUploadBytes( uint64 bytes ) { (void)_uploadBytesThisFrame.fetch_add( bytes, std::memory_order_relaxed ); }
        /** @brief 이번 프레임의 업로드 예산을 다 썼는지입니다(`chargeUploadBytes`). 참이면 미룰 수 있는 업로드는 다음 프레임에 낸다. */
        [[nodiscard]] bool isUploadBudgetSpent() const { return _uploadBytesThisFrame.load( std::memory_order_relaxed ) >= _uploadBudgetBytesPerFrame; }
        /** @brief 이번 프레임에 센 업로드 바이트입니다(앞 프레임에서 넘어온 몫을 포함한다). */
        [[nodiscard]] uint64 getUploadBytesThisFrame() const { return _uploadBytesThisFrame.load( std::memory_order_relaxed ); }

        /**
         * @brief 텍스처 되읽기 하나를 받을지 정합니다(다섯 백엔드가 같다). 되읽기의 공통 입구(`IRHIResourceFactory::submitTextureReadback`)만 부릅니다.
         * @details 열린 프레임이 그 텍스처의 전이 · 복사 · 렌더 타깃을 기록했으면 배포 구성에서도 거절한다(`RHI.TextureReadbackAfterFrameUse`). 되읽기도 전송이라 그 기록보다 먼저 실행되어
         *          앞 상태가 어긋나고 지난 내용을 읽는다. 부르는 쪽은 다음 프레임(이 프레임의 `endFrame` 뒤)에 다시 낸다. 판정 사실은 `RHIContractValidator::hasRecordedTextureUse` 다.
         * @return 거절했으면 false 이고 아무것도 내지 않는다.
         */
        [[nodiscard]] bool acceptTextureReadback( RHITextureHandle texture, const utf8* pWhat );

        /**
         * @brief 병렬 기록 중에 배리어가 나왔음을 진단으로만 남깁니다(디버그 전용, 8회까지).
         * @details 배리어는 레벨 프롤로그(`RenderGraph::setLevelPrologue`)가 단일 스레드에서 미리
         *          발행하는 것이 원칙이다. 다만 프롤로그는 그래프가 선언한 입출력만 알 수 있어서
         *          선언이 빠진 자원(패스 콜백이 직접 바인딩하는 텍스처)은 놓친다. 그래서 이것은 assert 가 아니다 — 패스가 쓰기로 선언한 자원의 패스 안 왕복
         *          (`RenderGraphPassContext::transition`)도 여기 오는데 그것은 맞는 길이고, RHI 는 둘을 가를 수 없다.
         *          선언이 빠진 자원의 전이는 안전하지 않다 — 추적 상태의 비교 교환은 배리어를 낼 쪽 하나만 정하고 실행 순서를 정하지 않는다(뒤 리스트가 먼저 기록하면
         *          앞 리스트가 배리어 없이 먼저 실행된다). 여기 찍히는 이름이 곧 "패스 선언을 채워야 할 항목" 이다.
         * @note 레지스트리 쪽(`requireRegistryMutableNow`)은 불변식이 확실해서 멈춘다.
         *       두 감시의 강도가 다른 이유가 이것이다.
         */
        void reportBarrierDuringRecording( const utf8* pWhat ) const;

        // ------------------------------------------------------------------------------
        // 5) GPU 메모리: 자원 추적기
        // ------------------------------------------------------------------------------
        /**
         * @brief 이 디바이스가 만든 GPU 자원의 추적기입니다. 백엔드가 자원을 만들 때와 실제로 해제할 때 기록하고, 엔진(프로파일 보고, 에디터 패널)이 읽습니다.
         * @details 추적기는 디바이스와 수명이 같다. 백엔드를 바꾸면 새 디바이스가 빈 추적기로 시작한다.
         */
        RHIMemoryTracker& getMemoryTracker() { return *_memoryTracker; }
        /** @brief 읽기 전용 추적기입니다. */
        const RHIMemoryTracker& getMemoryTracker() const { return *_memoryTracker; }
        /**
         * @brief 작은 상수 버퍼(머티리얼 인스턴스)를 모으는 이 디바이스의 페이지 풀입니다(감사 R-4 — `MaterialRenderProxy` 가 쓴다).
         * @details 디바이스와 수명이 같다. `shutdown` 은 자원을 가진 쪽에 알린 뒤(구간이 모두 돌아온 뒤) 남은 페이지를 돌려준다.
         */
        ConstantBufferPagePool& getConstantBufferPagePool() { return *_pConstantBufferPagePool; }
        /**
         * @brief 드라이버에게 GPU 메모리 사용량과 예산을 물어 추적기에 기록합니다(`RHIMemoryTracker::getDriverBudget`). 백엔드가 물을 수 없으면 모든 항목이 "모름" 입니다.
         * @details 프레임을 기록하는 스레드(렌더 스레드)에서 불러야 한다. GL 은 컨텍스트를 가진 채 묻는데, 다른 스레드에서 부르면 렌더 스레드가 그 프레임의
         *          컨텍스트를 놓을 때까지 기다린다. 엔진은 Present 뒤 몇 프레임마다 부르고(`RenderThread`), 읽는 쪽(프로파일 보고, 에디터 패널)은
         *          추적기에 기록된 마지막 값을 본다.
         */
        void refreshGPUMemoryBudget();
        /**
         * @brief 할당기 힙마다의 통계(쓴 양 · 예산 · 가장 큰 빈 구간)를 묻습니다. 할당기가 없는 백엔드(DX11 · GL · WebGPU)는 비어 있다.
         * @details 할당기가 모든 블록을 도는 느린 질의라(VMA `vmaCalculateStatistics` · D3D12MA `CalculateStatistics` 문서: 디버그용) 프레임마다 부르지 않는다 — 에디터 Memory 창이 찍을 때 부른다.
         *          두 할당기 모두 안에서 잠그므로 어느 스레드에서 불러도 된다.
         */
        [[nodiscard]] virtual optional<vector<RHIMemoryHeapStats>> queryGPUMemoryHeaps() const;

    protected:
        /**
         * @brief 백엔드의 실제 GPU 대기입니다. 낸 일(프레임 · 전송)이 모두 끝난 것을 확인했으면 true, 모르면(잃은 장치 · 시간 초과) false 입니다.
         * @details `waitForGPUIdle` 만 부른다 — 해제 큐는 그 답으로 장치가 비운다(백엔드가 비우면 확인하지 못한 대기도 `Completed` 로 알리는 곳이 생긴다).
         */
        [[nodiscard]] virtual bool waitIdleInternal() = 0;
        /** @brief GPU 를 기다리고 해제 큐를 비웁니다 — 확인했으면 남은 통지는 `Completed`, 아니면 `Abandoned` 입니다. `waitIdle` · `shutdown` 과 프레임 안의 백엔드 대기가 부른다. */
        void waitForGPUIdle();
        /** @brief 끝난 프레임(`_frameFenceRing` 의 워터마크)까지의 해제 · 통지를 부릅니다(렌더 스레드). */
        void releaseCompletedFrames() { _releaseQueue.releaseCompleted( _frameFenceRing.getCompletedSerial() ); }
        /** @brief 끝난 전송(`_transferSerials` 의 워터마크)을 기다리던 해제를 다음 프레임 펜스로 넘깁니다(어느 스레드든). */
        void releaseCompletedTransfers() { _transferReleaseQueue.releaseCompleted( _transferSerials.getWatermark() ); }
        /** @brief 끝났는지 모른 채 남은 해제를 모두 부릅니다(백엔드 종료가 네이티브 장치를 부수기 앞에). */
        void abandonReleases();
        /**
         * @brief 종료 3단계입니다. 프레임 스트림 컨텍스트를 해제하고 살아 있는 커맨드 리스트를 디바이스에서 분리합니다.
         * @details 리스트는 디바이스보다 오래 살 수 있다(렌더 그래프가 프레임을 넘겨 보관한다). 분리하지 않으면 그쪽 소멸자가 이미 종료된 디바이스에 자원을 반납하려 한다.
         */
        virtual void detachCommandRecordingInternal() = 0;
        /**
         * @brief 백엔드가 자기 네이티브 핸들을 채웁니다. 버전 대조는 이미 끝났고 `outHandles` 는 기본값(`_backend` 만 채운 상태)입니다.
         * @details 기본 구현은 `getNativeDevice`, `getNativeCommandQueue` 두 항목을 채우고, 디바이스가 없으면 false 를 반환한다.
         *          더 내놓을 것이 있는 백엔드(Vulkan 의 인스턴스, 물리 디바이스, 큐 패밀리, 렌더 패스)가 재정의한다.
         */
        [[nodiscard]] virtual bool queryNativeHandlesInternal( RHINativeHandles& outHandles ) const;

        /**
         * @brief 네이티브 디바이스 포인터(ID3D12Device, VkDevice 등)를 반환합니다. 뜻은 `getBackendType` 이 정한다.
         * @details 보호 구역이다 — 바깥에서 백엔드 타입으로 캐스트할 수 있으면 종류를 확인하지 않은 호출이 다시 생긴다. 바깥은 `queryNativeHandles` 를 쓴다.
         */
        virtual void* getNativeDevice() const = 0;

        /** @brief 백엔드 안에서만 쓰는 네이티브 컨텍스트(ID3D11DeviceContext, HGLRC, 현재 커맨드 리스트 · 버퍼 등)입니다. 밖으로는 `withNativeContext` 로만 나갑니다. */
        virtual void* getNativeContext() const = 0;

        /** @brief 네이티브 커맨드 큐 포인터를 반환합니다. 보호 구역이다(`getNativeDevice` 와 같은 이유). */
        virtual void* getNativeCommandQueue() const = 0;

        /**
         * @brief 네이티브 텍스처를 포인터 형태로 반환합니다. 없는 핸들이면 nullptr 입니다. 보호 구역이다 — 바깥은 `tryGetNativeTexturePointer` 를 쓴다.
         * @note 에디터 MODULE 이 RHI_* 디바이스 MODULE 의 구체 타입에 링크하지 않도록 가상 함수로 둡니다.
         */
        virtual void* getNativeTexturePointer( RHITextureHandle texture ) const = 0;
        /**
         * @brief `withNativeContext` 의 백엔드 훅입니다. 기본 구현은 잠글 것이 없는 컨텍스트(렌더 스레드 전용)를 `getNativeContext` 로 꺼내 넘깁니다.
         * @details 다른 스레드와 같은 컨텍스트를 나눠 쓰는 백엔드(DX11 즉시 컨텍스트)는 재정의해 그 잠금 안에서 부른다.
         */
        virtual void withNativeContextInternal( const RHINativeContextVisitor& visitor ) const;
        /**
         * @brief 백엔드가 드라이버의 GPU 메모리 사용량과 예산을 채웁니다. `outBudget` 은 모든 항목이 "모름" 인 기본값으로 전달됩니다.
         * @details 물을 수 없으면(API 나 확장이 없음) false 를 반환한다. 아는 항목만 플래그를 켜고, 모르는 항목은 임의로 채우지 않는다.
         */
        [[nodiscard]] virtual bool queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget ) = 0;

        /** @brief 백엔드의 프레임 시작입니다(`beginFrame` 이 렌더 스레드 역할을 확인한 뒤 부른다). */
        virtual void beginFrameInternal() = 0;
        /** @brief 백엔드의 프레임 끝입니다(`endFrame` 이 렌더 스레드 역할을 확인한 뒤 부른다). */
        virtual void endFrameInternal( bool vsync, bool bPresent ) = 0;

        /** @brief 렌더 스레드 역할의 소유자가 바뀌었습니다(`setRenderThreadFlush`). 자기 역할을 따로 든 백엔드 부품(스왑체인)이 같은 소유자로 맞춥니다. 빈 id 면 풀렸다. */
        virtual void onRenderThreadRoleChanged( std::thread::id owner ) { (void)owner; }

        /** @brief `createSwapChain` 의 백엔드 훅입니다. 렌더 스레드와 GPU 는 이미 비었습니다. 백엔드가 소유하고 `destroySwapChainInternal` 까지 살립니다. */
        [[nodiscard]] virtual IRHISwapChain* createSwapChainInternal( const RHISwapChainDesc& desc ) = 0;
        /** @brief `resizeSwapChain` 의 백엔드 훅입니다. 렌더 스레드와 GPU 는 이미 비었습니다. */
        virtual void resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) = 0;
        /** @brief `destroySwapChain` 의 백엔드 훅입니다. 렌더 스레드와 GPU 는 이미 비었습니다. */
        virtual void destroySwapChainInternal( IRHISwapChain& swapChain ) = 0;
        /** @brief `releaseSurface` 의 백엔드 훅입니다. 렌더 스레드는 이미 비었다. 사라지는 표면이 없는 백엔드는 할 일이 없다. */
        virtual void releaseSurfaceInternal() {}
        /** @brief `restoreSurface` 의 백엔드 훅입니다. */
        [[nodiscard]] virtual bool restoreSurfaceInternal() { return true; }
        /** @brief `acquireSwapChainImage` 의 백엔드 훅입니다(렌더 스레드, 프레임 안). */
        [[nodiscard]] virtual bool acquireSwapChainImageInternal( IRHISwapChain& swapChain ) = 0;
        /** @brief `executeCommandList` 의 백엔드 몸통입니다. 빈 값(nullptr)은 무시한다. */
        virtual void executeCommandListInternal( IRHICommandList* pCmdList ) = 0;
        /** @brief `executeCommandListImmediate` 의 백엔드 몸통입니다. 기본은 `executeCommandListInternal` 이다(기록이 곧 실행인 백엔드). */
        virtual void executeCommandListImmediateInternal( IRHICommandList* pCmdList ) { executeCommandListInternal( pCmdList ); }
        /** @brief `submitAsyncCompute` 의 백엔드 몸통입니다. */
        virtual RHIQueueSyncPoint submitAsyncComputeInternal( IRHICommandList* pCmdList );
#if !defined( SW_SHIPPING )
        /** @brief bindless 등록표의 공간별 점유를 @p out 에 더합니다(배포 제외). 백엔드가 자기 `_bindlessMutex` 아래에서 읽는다. 등록표가 없는 백엔드는 비워 둔다. */
        virtual void collectBindlessOccupancy( RHIBindlessSpaceOccupancy& out ) const { (void)out; }
#endif

        /**
         * @brief `initializeInternal` 안에서 단계 하나가 끝났음을 찍습니다(이름은 문자열 상수). `initialize` 가 끝나면 단계별 ms 를 한 줄(`RHI.InitPhasesMs`)로 남긴다.
         * @details 기동의 60% 안팎이 RHI 다(실측). 어느 단계(인스턴스 · 어댑터 · 디바이스 · 스왑체인 · 디스크립터 · 파이프라인 캐시)가 무거운지 보고 비동기화를 정한다.
         */
        void markInitPhase( const utf8* pPhaseName ) { _initPhaseTimings.mark( pPhaseName ); }

        /**
         * @brief 프레임 도중 새 세그먼트(`executeCommandList` · 즉시 제출 뒤 이어 기록할 리스트)를 열었는지 봅니다. 못 열었으면 @p pBackend 이름으로 치명 오류로 멈춘다.
         * @details 프레임을 반쯤 버리는 길은 두지 않는다. 버리면 이미 꺼낸 acquire 대기를 아무도 기다리지 않고(Vulkan), 닫은 리스트에 이어 기록하거나 백버퍼를 PRESENT 로 옮기지 못하며(DX12),
         *          버린 세그먼트가 바꾼 상태 추적도 되돌릴 수 없다. Vulkan · DX12 가 같은 규칙으로 이 함수를 부른다.
         */
        static void requireFrameSegment( bool bOpened, const utf8* pBackend );

    private:
        friend class IRHIResourceFactory;  ///< 자원 표 감시(`requireRegistryMutableNow`)는 팩토리의 공통 입구만 부른다 — 백엔드는 따로 감시하지 않는다
        friend struct RHIDeviceTestAccess; ///< 테스트만 안을 본다 — 배포 공개 API 에 진단 조회를 두지 않는다
        friend class RHIUploadPhase;       ///< 열린 업로드 구간을 센다(개발 구성)
        friend class Texture2D;            ///< 셰이더로 가는 머티리얼 텍스처 번호는 표시 신호 표지를 얹는 `Texture2D::getMaterialTextureIndex` 한 곳에서만 낸다
        /**
         * @brief 머티리얼 텍스처 칸 @p ordinal 로 읽는 셰이더에 넘길 표지 없는 번호입니다. 네이티브 bindless 면 @p srv, 에뮬(DX11 · GL)이면 @p ordinal 이다(`bindTextureParameter` 와 같은 규약).
         * @details private 이다. 맨 번호가 머티리얼 데이터로 가면 표시 신호 렌더 타깃의 sRGB 를 셰이더가 풀지 못한다(데칼 · 렌즈 플레어가 그랬다).
         */
        [[nodiscard]] uint32 getRawMaterialTextureIndex( RHITextureSRVIndex srv, uint32 ordinal ) const
        {
            return RHITextureParameter::materialSlot( ordinal ).getShaderIndex( supportsNativeBindlessSampling(), srv );
        }
        /** @brief 아직 해제하지 않고 미뤄 둔 핸들 수입니다(테스트 — 줄의 형식이 cpp 안이라 본문도 cpp 에 있다). */
        size_t getDeferredHandleCount() const;
        /** @brief 모든 해제 오버로드의 본문입니다 — 지금 놓을지 다음에 넘길 프레임 뒤로 미룰지 정한다. 0 은 무시한다. */
        void releaseHandleInternal( RHIHandleKind kind, uint64 packed );
        /** @brief 핸들 하나를 지금 그 종류의 백엔드 파괴 함수로 내립니다. 백엔드가 산 핸들이 아니었다고 하면 단언한다(같은 핸들 두 번 해제). */
        void releaseNow( IRHIResourceFactory& factory, RHIHandleKind kind, uint64 packed );
        /**
         * @brief 지금 리소스 테이블(bindless 레지스트리 · 자원 해제)을 바꿔도 되는 시점인지 모든 구성에서 확인하고, 어기면 오류를 남기고 멈춥니다.
         * @details 등록 · 해제의 공통 입구(`IRHIResourceFactory`)와 핸들 해제(`releaseNow`)가 부른다. 어긴 호출이 곧 다른 스레드의 기록이 읽는 표를 바꾸는 데이터 경쟁이라
         *          한 프레임 낡은 바인딩으로 그리거나 GPU 가 쓰레기 디스크립터를 읽고 죽는다. 비용은 원자 읽기 한 번이라 Release 에서도 확인한다.
         *          디버그에서만 멈추는 단언 변형은 두지 않는다 — 강도가 둘이면 Release 에서만 어긋나는 경로가 생긴다.
         * @param pWhat 로그에 남길 호출 지점 이름입니다.
         */
        void requireRegistryMutableNow( const utf8* pWhat ) const;
        /** @brief 백엔드가 표에서 뺀 자원을 GPU(전송 · 프레임)가 다 쓴 뒤로 미룹니다. @p key 는 추적기에서 줄일 자원입니다. */
        void retireResource( const RHIReleasedResource& released, const RHIMemoryKey& key );
        /** @brief 미룬 핸들 중 기다리던 프레임이 끝난 것만 해제합니다(`notifyRenderFrameRetired`). */
        void releaseRetiredHandles();
        /** @brief 할당 수 지표(`RT.RHI.liveBuffers` · `RT.RHI.constantBufferPages`)를 냅니다. `beginFrame` 이 프레임에 한 번 부른다. */
        void reportResourceCounts() const;

    protected:
        /// @brief 프레임 시리얼 · 완료 워터마크 · 앞서가기 상한입니다. 백엔드가 프레임을 낼 때 올리고 끝난 것을 알린다 — 지연 해제의 키는 이 링의 기록 시리얼 하나다.
        RHIFrameFenceRing _frameFenceRing;
        /// @brief 전송 티켓의 시리얼 발급기와 완료 워터마크입니다. 장치 손실 표시의 유일한 저장소라 `isDeviceLost` 가 읽는다.
        RHITransferSerials _transferSerials;

        IRenderSurface* _pSurface;
        /// @brief 렌더 스레드 역할입니다(잠금이 아니라 분석용 능력). 프레임 진행 상태(백엔드의 프레임 링 · 스왑체인 깃발 · 진행 중 커맨드 버퍼)는 이 역할 아래에 있고,
        ///        그 상태를 만지는 함수는 렌더 스레드에서 돌거나 렌더 스레드를 세운 뒤(`RenderThread::waitIdle` · 초기화 · 종료) 불린다고 진입에서 `assumeHeld` 로 적는다.
        ThreadRole _renderThread;
        /// @brief SDR 이던 마지막 백버퍼 포맷입니다 — HDR 인 동안의 `getUITargetFormat` 이다(`initialize` 와 `setBackBufferColorSpace` 가 SDR 을 떠나기 전에 적는다).
        RHIFormat _sdrBackBufferFormat{ constant::render::kBackBufferFormat };
        /// @brief 기동 끝(`initialize`)에 채운 능력입니다 — PSO 앞단이 참조로 읽는다(`IRHIResourceFactory::bindDevice`). 화면 출력 칸처럼 실행 중 바뀌는 값은 `getCapabilities` 로 묻는다.
        RHICapabilities _startupCapabilities{};
        /// @brief 렌더 스레드 비우기 함수 등록입니다(`setRenderThreadFlush`). 렌더 스레드를 세우고 풀 때 쓰고 `releaseHandle` · `waitIdle` 이 아무 스레드에서나 읽으므로 atomic 입니다.
        /// @details 세울 때는 컨텍스트와 id 를 먼저 쓰고 함수를 release 로 마지막에, 풀 때는 함수를 먼저 지웁니다. 읽는 쪽은 함수를 acquire 로 먼저 읽습니다.
        atomic<RenderThreadFlushFunction> _pfnRenderThreadFlush;
        atomic<void*>                     _pRenderThreadFlushContext;
        atomic<std::thread::id>           _renderThreadID;
        RHILogicalExtent                  _backBufferExtent;
#if !defined( SW_SHIPPING )
        /// @brief 개발 강제 회전입니다(`setForcedSurfaceTransform`). 받는 백엔드에서만 Identity 가 아니다.
        RHISurfaceTransform _forcedSurfaceTransform{ RHISurfaceTransform::Identity };
        /// @brief 마지막으로 받은 강제 회전 요청입니다. 받지 않은 요청을 프레임마다 다시 알리지 않으려고 따로 둔다.
        RHISurfaceTransform _forcedSurfaceTransformRequest{ RHISurfaceTransform::Identity };
#endif
        uint8 _bPreferredVSync : 1;
        /// @brief 프레임 스트림을 자를 때마다 곧바로 제출할지 나타냅니다(setImmediateSubmit 참고).
        uint8 _bImmediateSubmit : 1;
        /// @brief 백엔드가 실제로 소프트웨어 어댑터(WARP, CPU Vulkan)를 쓰는지 나타냅니다. 백엔드가 `initializeInternal` 에서 실제 어댑터를 보고 기록합니다.
        uint8 _bSoftwareAdapter : 1;
        /// @brief `shutdown` 을 끝냈다. 그 뒤에 쌓인 해제는 다음 `shutdown`(백엔드 소멸자)이 단언한다. `initialize` 가 지운다.
        uint8 _bShutDown : 1;
        /// @brief GPU 브레드크럼을 켰다(`isGPUBreadcrumbsEnabled`). `initialize` 만 쓴다.
        uint8 _bGPUBreadcrumbs : 1;
        /// @brief 렌더 그래프를 기록하는 스레드입니다(`PassRecordingScope`, 구간 밖이면 빈 id). 다른 스레드의 갱신도 이 값을 읽으므로 atomic 입니다.
        atomic<std::thread::id> _passRecordingThreadID;
#if defined( SW_DO_CHECKS )
        /// @brief 열려 있는 업로드 구간(`RHIUploadPhase`) 수입니다. 렌더 스레드만 연다. `PassRecordingScope` 가 0 인지 본다.
        uint32 _openUploadPhaseCount{ 0 };
#endif
        /// @brief 지금이 병렬 패스 기록 구간인지 나타냅니다(setParallelRecording 참고). 렌더 스레드가 쓰고 등록 · 해제를 감시하는 다른 스레드가 읽으므로 atomic 입니다.
        atomic<bool>           _bParallelRecording;
        mutable atomic<uint32> _parallelBarrierReportCount; ///< 병렬 기록 중 배리어 진단을 남긴 횟수(장치마다 앞 8 번만 — `reportBarrierDuringRecording`)
        /// @brief 마지막 `initialize` 의 결과입니다(getInitResult 참고).
        RHIInitResult _initResult;
        /// @brief GPU 자원 추적기입니다(getMemoryTracker 참고). 해제 큐가 놓으며 줄이므로 큐보다 먼저 선언한다.
        unique_ptr<RHIMemoryTracker> _memoryTracker;
        /// @brief 지연 해제와 프레임 완료 통지입니다. 키 = 프레임 시리얼(`_frameFenceRing`).
        RHIReleaseQueue _releaseQueue;
        /// @brief 끝나지 않은 전송이 쓰는 자원의 해제입니다. 키 = 전송 시리얼이고, 끝나면 그때의 다음 프레임 펜스로 한 번 더 미룬다(`_releaseQueue`) — 그 자원을 그린 프레임도 지나게 한다.
        ///        `_releaseQueue` 보다 뒤에 선언한다(소멸은 역순이라 이 큐가 먼저 비워진다).
        RHIReleaseQueue _transferReleaseQueue;
        /// @brief 작은 상수 버퍼 페이지 풀입니다(getConstantBufferPagePool 참고).
        unique_ptr<ConstantBufferPagePool> _pConstantBufferPagePool;
        /// @brief 렌더 스레드가 프레임을 끝낼 때까지 미룬 핸들 반환과, 넘긴 · 끝낸 프레임 수입니다(releaseHandle 참고).
        unique_ptr<RHIDeferredHandleQueue> _pDeferredHandleQueue;
        /// @brief 예약했고 아직 살리지 않은 텍스처 번호입니다(`reserveBindlessTexture` · `activateReservedBindlessTextures`).
        unique_ptr<RHIBindlessReservationQueue> _pBindlessReservationQueue;
        /// @brief 남긴 bindless 인덱스 보고 자리입니다(getBindlessIndexReportLog 참고). 장치와 함께 생기고 사라진다.
        unique_ptr<BindlessIndexReportLog> _pBindlessIndexReportLog;
        /// @brief 컴퓨트 디스패치가 건 버퍼의 기록입니다(getComputeBindingLog 참고).
        unique_ptr<RHIComputeBindingLog> _pComputeBindingLog;
        /// @brief 공통 입구의 계약 검사입니다(`getContractValidator`).
        unique_ptr<RHIContractValidator> _pContractValidator;
        /// @brief 마지막 `initialize` 의 단계별 시간입니다(`markInitPhase`).
        PhaseTimings _initPhaseTimings;
        /// @brief 드로우 기록 진단입니다(`getDrawDiagnostics`). 장치와 함께 생기고 사라진다 — 백엔드를 바꾸면 횟수가 다시 시작한다.
        RHIDrawDiagnostics _drawDiagnostics;
        atomic<uint64>     _uploadBytesThisFrame{ 0 }; ///< 이번 프레임에 센 업로드 바이트(`chargeUploadBytes`, 앞 프레임에서 넘친 몫 포함)
        /// @brief 프레임당 업로드 바이트 예산입니다. `initialize` 가 `_rhi._uploadMegabytesPerFrame` 으로 정하고 0 이면 기동을 거절한다.
        ///        `initialize` 를 부르지 않는 테스트 가짜 장치만 처음 값(상한 없음)으로 남는다.
        uint64 _uploadBudgetBytesPerFrame{ UINT64_MAX };
        uint64 _frameNumber{ 0 }; ///< 연 프레임 수(`getFrameNumber`)
        /// @brief `beginFrame` 과 `endFrame` 사이인가. `waitIdle` 이 재사용 키를 풀지 정한다(열린 프레임의 기록은 아직 내지 않았다). 렌더 스레드를 세운 다른 스레드도 읽는다.
        atomic<bool> _bFrameOpen{ false };
    };
} // namespace sw
