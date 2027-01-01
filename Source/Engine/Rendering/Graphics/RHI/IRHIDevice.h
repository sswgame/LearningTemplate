/**
 * @file IRHIDevice.h
 * @brief RHI 디바이스 추상화입니다. 프레임 수명주기, 커맨드 리스트, 능력 조회, 네이티브 핸들을 담당합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/DevCounter.h"
#include "Core/Concurrency/ThreadRole.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Concurrency/spin_lock.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Diagnostics/PhaseTimings.h"
#include "Core/Memory/Memory.h"
#include "Core/Task/TaskHandle.h"

#include "Engine/Rendering/Graphics/RHI/Backend/RHIFenceWait.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIFrameFenceRing.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHIReleaseQueue.h"
#include "Engine/Rendering/Graphics/RHI/Backend/RHITimestampRing.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIDrawDiagnostics.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Rendering/Graphics/RHI/Pipeline/RHIThreadGroupSize.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/Rendering/Graphics/RHI/RHIInitResult.h"
#include "Engine/Rendering/Graphics/RHI/RHISurfaceTransform.h"
#include "Engine/Rendering/Graphics/RHI/RHIWaitIdleReason.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHIBufferDesc.h"
#include "Engine/Rendering/Graphics/RHI/Resource/RHITextureDesc.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/System/Config/RHIBackend.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct RHIBufferSlice;
    struct RHIDeviceDesc;
    struct RHIDisplayMetadata;
    struct RHISwapChainDesc;
    struct RHITransferSubmit;
    struct RHITransferTicket;

    struct RHIBindlessSpaceOccupancy;
    struct RHIMemoryBudget;
    struct RHIMemoryHeapStats;

    class IRenderSurface;
    class IRHICommandContext;
    class IRHICommandList;
    class IRHISwapChain;
    class RHIContractValidator;
    class ConstantBufferPagePool;

    class AsyncBufferReadback;
    class CanvasGlyphAtlasTexture;
    class RHICheckedBufferFill;
    class RHICheckedBufferRegions;
    class RHICheckedBufferWrite;
    class RHICheckedTextureReadback;
    class RHICheckedTextureRegionUpload;
    class RHICheckedTextureUpload;
    class MeshRenderData;
    class Texture2D;
    class TransientAttachmentPool;
    struct RHIConstantBuffer;
    struct RHIGeometryBuffer;
    struct RHIPipelineState;
    struct RHIReleasedResource;
    struct RHIStructuredBuffer;
    struct RHITextureSlot;
    struct RHIDeviceLimits;
    struct RHICompiledGraphicsStages;
    struct RHICompiledShaderStage;
    struct RHIPipelineStateDesc;

    enum class RHIHandleType : uint8; // 미룬 해제 줄의 칸 종류(IRHIDevice.cpp 안 — 부르는 쪽은 핸들 형식으로 오버로드를 고른다)

    /**
     * @class ScopedRHIDeviceMemoryTag
     * @brief 사는 동안 이 스레드의 할당을 장치 태그로 셉니다. 장치 안쪽 표(공용 입구의 추적 표, 백엔드의 핸들 표 · 뷰 · 레이아웃 · bindless 등록표)가 부른 쪽 태그로 자라지 않게 한다.
     * @details 여는 곳은 이 형식 하나이고 장치로 들어오는 문이 든다. 생성은 열쇠(`RHIResourceCreateKey`)의 멤버로, 등록 · 해제는 첫 줄 검사(`IRHIDevice::requireRegistryMutable`)가
     *          돌려준 값으로 든다. 문이 없는 입구 가운데 표가 남는 곳(텍스처 전송 · 핸들 해제 · 창 스왑체인 · 디버그 이름)은 몸통에 지역 값으로 세운다.
     *          백엔드(`…Native`)와 부르는 쪽은 열지 않는다. 언리얼은 RHI 함수마다 `LLM_SCOPE` 를 손으로 걸어 백엔드 함수 하나가 빠질 수 있다.
     */
    class ScopedRHIDeviceMemoryTag
    {
    public:
        /** @brief 장치의 태그입니다(태그 표 `SW_MEMORY_TAG_LIST` 가 RHI 디바이스를 이 줄에 둔다). */
        static constexpr MemoryTag kMemoryTag = MemoryTag::RenderCPU;

    private:
        ScopedMemoryTag _memoryScope{ kMemoryTag };
    };

    /**
     * @class RHIResourceCreateKey
     * @brief `IRHIDevice` 의 자원 생성이 받는 열쇠입니다 — 아래 소유 형식만 만들 수 있습니다.
     * @details 생성이 날 핸들을 돌려주므로, 아무나 부르면 자리마다 놓는 순서(뷰 등록 해제 → 자원) · 실패 때 되돌리기 · 다시 만들기를 손으로 적는다(빠뜨리면 자원이 새거나 bindless 표에
     *          죽은 번호가 남는다). 새 자리는 소유 형식(`RHITextureSlot` · `RHIStructuredBuffer` · `RHIConstantBuffer` · `RHIGeometryBuffer` · `RHIPipelineState`)을 쓰고, 이 목록에는 수명 규칙이 다른
     *          풀 · 에셋만 더한다. 생성자는 `explicit = default` 라 집합체가 아니다(PassKey.h).
     *          복사는 바탕(`PassKey`)이 막는다. 생성 함수는 `const RHIResourceCreateKey&` 로 받는다.
     *          열쇠는 임시(`RHIResourceCreateKey{}`)로만 넘기므로 수명이 곧 생성 호출이다. 그동안 장치 태그를 연다(`_memoryScope`) — 열쇠 없이는 생성을 부를 수 없어
     *          생성 입구나 백엔드를 더해도 빠지지 않는다.
     */
    class RHIResourceCreateKey : public PassKey
    {
    private:
        explicit RHIResourceCreateKey() = default;

    private:
        friend class AsyncBufferReadback;
        friend class CanvasGlyphAtlasTexture;
        friend class ConstantBufferPagePool;
        friend class IRHICommandContext; // 기록 중 구간 쓰기(`updateConstantBufferSlice`) — 구간 수명은 링이 든다
        friend class MeshRenderData;
        friend class EngineConstantRing;
        friend class Texture2D;
        friend class TransientAttachmentPool;
        friend struct RHIConstantBuffer;
        friend struct RHIGeometryBuffer;
        friend struct RHIPipelineState;
        friend struct RHIStructuredBuffer;
        friend struct RHITextureSlot;

    private:
        ScopedRHIDeviceMemoryTag _memoryScope; ///< 열쇠 임시가 사는 동안(생성 호출 하나)의 장치 태그
    };

    /** @brief 텍스처를 힙에 놓을 때의 크기 · 정렬입니다(`IRHIDevice::getTextureAllocationInfo`). 능력이 없으면 둘 다 0 이다. */
    struct RHITextureAllocationInfo
    {
        uint64 _sizeBytes{ 0 };
        uint64 _alignment{ 0 };
    };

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

    /** @brief `RHINativeHandles` 의 버전 번호입니다. 필드, 순서, 의미가 바뀌면 올립니다. */
    inline constexpr uint32 kRHINativeHandlesVersion = 0;

    /**
     * @struct RHINativeHandles
     * @brief 백엔드 위에서 동작하는 외부 라이브러리에 넘길 네이티브 핸들 묶음입니다(읽기 · 진단용).
     * @details 큐 제출 잠금은 넘기지 않는다. Vulkan 그래픽스 큐 제출은 복사 큐 업로드의 acquire 를 앞에 끼우는 `VulkanRHIDevice::submitToGraphicsQueue` 한 곳만 지나야 하므로
     *          바깥이 큐에 직접 내는 길을 두지 않는다. 에디터 UI 도 ImGui 렌더러 백엔드 대신 RHI 로 그린다(`editor::ImGuiRenderer`).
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
        uint32     _queueFamily{ 0 };                       ///< 그래픽스 큐 패밀리 인덱스(Vulkan)
        uint32     _minImageCount{ 0 };                     ///< 스왑체인 최소 이미지 수(Vulkan)
        uint32     _imageCount{ 0 };                        ///< 스왑체인 이미지 수(Vulkan)
        RHIBackend _backend{ RHIBackend::DirectX12 };       ///< 핸들을 채운 디바이스의 백엔드
    };

    /**
     * @class IRHIDevice
     * @brief DX11, DX12, Vulkan, OpenGL, WebGPU 하드웨어 디바이스의 추상화입니다.
     * @details 프레임 수명주기(beginFrame/endFrame/resize), 커맨드 리스트 생성과 제출, 능력 조회, 네이티브 핸들을
     *          담당한다. 리소스 생성 · 전송 · bindless 등록도 이 장치의 멤버이고(언리얼 `FDynamicRHI` · Godot `RenderingDevice` 와 같은 자리), 파괴는 `releaseHandle` 이 담당한다.
     *          기록 스트림은 두 가지다. 하나는 디바이스가 소유한 프레임 스트림(`getFrameStreamContext`)이고,
     *          다른 하나는 기록하는 쪽이 만드는 커맨드 리스트(`createCommandList`)다.
     *
     *          완료 · 동기화 계약 — 다섯 백엔드가 모두 같은 약속을 지킨다. 한 백엔드만 약하면 그 백엔드에서만 되읽기가 실패하거나 자원이 일찍 풀린다.
     *          각 줄을 `RHIDeviceTest` 의 다섯 백엔드 테스트가 건다(괄호 안).
     *          - `waitIdle`: 앞서 제출한 모든 GPU 작업이 끝난 뒤 돌아오고 해제 큐를 비운다. 돌아온 직후 읽기 버퍼를 콜백 없이 읽을 수 있다
     *            (`WaitIdleLeavesTheSubmittedCopyReadableOnEveryBackend`). 잃은 장치(DX12 제거, Vulkan 손실)는 끝나지 않을 일을 기다리지 않고 큐만 비운다.
     *            기다림을 확인했으면 남은 통지(`enqueueFrameCompletion`)는 `Completed`, 못 기다렸으면(잃은 장치 · 시간 초과) `Abandoned` 다. 해제(`enqueueGPURelease`)는 어느 쪽이든 놓는다.
     *            구현: DX11 이벤트 쿼리, DX12 펜스, Vulkan 큐마다 빈 제출의 펜스, GL 펜스, WebGPU 낸 프레임마다 프레임 펜스(`wgpuInstanceWaitAny`).
     *            펜스 · 쿼리 · 퓨처 대기는 모두 `waitForGPU` 하나로 간다(제한 시간 `_rhi._gpuWaitTimeout`, 넘으면 장치 소실).
     *            브라우저는 DOM 이벤트 콜백 스택을 멈출 수 없다 — 창 콜백에서 부르지 않는다(적어 두고 프레임에서, `WebWindow`).
     *          - `enqueueGPURelease`: 맡긴 프레임의 GPU 작업이 끝난 뒤에만 부른다. 프레임 수를 세어 짐작하지 않는다
     *            (`EnqueuedGPUReleaseRunsOnlyAfterTheFrameGPUWorkIsDone`, `EnqueuedGPUReleaseRunsOnceAfterItsFrame`). 구현: DX12 · Vulkan 펜스, DX11 프레임 끝 이벤트 쿼리 링, GL 프레임 끝 `glFenceSync` 링,
     *            WebGPU 프레임 펜스(`onSubmittedWorkDone` 퓨처). `enqueueFrameCompletion` 의 `Completed` 도 같은 자리에서만 나간다.
     *          - 앞서가기 제한: GPU 가 `constant::render::kMaxFrameCountInFlight` 프레임보다 더 뒤처지지 못한다. 링이 차면 가장 오래된 프레임을 기다린다
     *            (공통 `RHIFrameFenceRing` — Vulkan · WebGPU · DX12 `beginFrame` 의 칸 대기, DX11 · GL `endFrame` 의 칸 대기). Present 를 하지 않는 반복에도 적용된다.
     *          - `readReadbackBuffer`: 기다리지 않는다. 복사를 기록한 프레임이 끝난 뒤(위 콜백)에만 부르고, 읽기 버퍼가 아닌 핸들과
     *            버퍼를 넘는 크기는 오류를 남기고 false 다(`ReadReadbackBufferRejectsWhatIsNotAReadbackBuffer`).
     *          - `submitTexture*` 와 `pollTransfer`: 제출은 소스를 복사하고 기다리지 않으며(다시 시도하면 될 때만 `Busy`, 안 되는 요청은 `Rejected`),
     *            제출한 전송은 앞서 제출된 프레임 뒤, 뒤에 제출될 프레임 앞에서 실행된다. `Ready` 는 완료 워터마크 이상이라 다시 물어도 `Ready` 이고, 잃은 장치는 `Failed` 다.
     *            읽기 결과는 `takeTextureReadback` 이나 `discardTextureReadback` 으로 놓는다. 기다리는 변형은 vtable 밖의 `RHITransferUtil::...AndWait` 뿐이다
     *            (`TextureReadbackMatchesUpload`, 계약 테스트).
     *          - `readTimestamps`: 기다리지 않고 마지막으로 모은 프레임을 준다. 묶음을 다시 쓰기 직전에 지난 결과를 모으는 자리(`beginFrame`)에서만
     *            GPU 를 기다린다(DX12 · Vulkan 펜스, DX11 쿼리 상한 대기, GL 은 준비된 슬롯만 읽는다). `GPUTimestampsMarkUnwrittenSlotsAllBackends`.
     *          - 백버퍼 크기 변경: 백버퍼를 가리키는 GPU 참조가 끝난 뒤에 놓는다(DX12 `waitForPreviousFrame`, Vulkan 재생성 때 `waitForQueuesIdle`, DX11 은 런타임이 참조 중인 버퍼를 지키고 GL 은 해당 없음).
     *          - 종료(`shutdown`): 위 `waitIdle` 을 거쳐 해제 큐가 빈 뒤에 네이티브 디바이스를 놓고, 빈 것을 단언한다.
     */
    REFLECT( DevReflect )
    class SW_API IRHIDevice
    {
    public:
        /**
         * @brief PSO 하나의 셰이더 리플렉션에서 기록이 읽는 사실입니다(`IRHIDevice::getPipelineShaderInfo`). PSO 를 만들 때 한 번 적는다.
         * @details 루트 상수 바이트는 개발 구성의 드로우 · 디스패치가 C++ 가 쓴 칸과 견준다(`IRHICommandContext`). 언리얼 RHI 검증이 바인딩한 셰이더 매개변수를 셰이더의 매개변수 표와 견주는 자리다.
         */
        struct PipelineShaderInfo
        {
            RHIThreadGroupSize _groupSize{};            ///< 컴퓨트 스테이지의 스레드 그룹 크기(그래픽스 PSO 는 0)
            uint32             _rootConstantBytes{ 0 }; ///< 스테이지들이 읽는 루트 상수 바이트의 최대(`RHICompiledShaderStage::_rootConstantBytes`, 모르면 0)
        };

        REFLECT_BODY( DevReflect );

        /**
         * @brief 프레임당 업로드 바이트 예산입니다. 텍스처 · 버퍼 업로드의 공통 입구가 세고, 미룰 수 있는 업로드가 다 썼는지 묻는다(`isUploadBudgetSpent`). 어느 스레드에서든 부른다.
         * @details 상한은 `EngineConfig::_rhi._uploadMegabytesPerFrame` 하나다(유니티 `QualitySettings.asyncUploadTimeSlice` 자리를 시간 대신 바이트로 센다).
         *          버퍼 갱신은 그 프레임이 그릴 내용이라 미루지 않고 세기만 하고, 미룰 수 있는 비동기 텍스처 로드 · 밉 스트리밍이 다음 프레임으로 넘긴다.
         */
        REFLECT( DevReflect )
        class UploadBudget final
        {
        public:
            REFLECT_BODY( DevReflect );
            UploadBudget() = default;

            /** @brief 상한을 정하고 셈을 0 으로 되돌립니다(장치 기동). */
            void start( uint64 bytesPerFrame )
            {
                _bytesPerFrame = bytesPerFrame;
                _bytesThisFrame.store( 0, std::memory_order_relaxed );
            }
            /** @brief 새 프레임을 셉니다. 넘친 몫만 남긴다 — 큰 업로드 하나가 든 프레임 뒤에는 그만큼 미룰 수 있는 업로드가 쉰다(평균이 예산을 넘지 않는다). */
            void beginFrame()
            {
                uint64 bytes = _bytesThisFrame.load( std::memory_order_relaxed );
                while ( _bytesThisFrame.compare_exchange_weak( bytes, bytes > _bytesPerFrame ? bytes - _bytesPerFrame : 0, std::memory_order_relaxed, std::memory_order_relaxed ) == false )
                {
                }
            }
            void recordUpload( uint64 bytes ) { (void)_bytesThisFrame.fetch_add( bytes, std::memory_order_relaxed ); }
            bool isSpent() const { return _bytesThisFrame.load( std::memory_order_relaxed ) >= _bytesPerFrame; }

        private:
            PROPERTY( NoSave )
            atomic<uint64> _bytesThisFrame{ 0 };         ///< 이번 프레임에 센 바이트(앞 프레임에서 넘친 몫 포함. 테스트가 개발 구성 칸으로 읽는다)
            uint64         _bytesPerFrame{ UINT64_MAX }; ///< 기동하지 않는 테스트 가짜 장치만 처음 값(상한 없음)으로 남는다
        };

        /** @brief 렌더 스레드가 받은 작업을 모두 끝낼 때까지 기다리는 함수의 타입입니다. 호출하는 쪽은 렌더 스레드가 아닙니다. */
        using RenderThreadFlushFunction = void ( * )( void* pContext );
        // ------------------------------------------------------------------------------
        // 1) 수명: initialize/shutdown, resize
        // ------------------------------------------------------------------------------
        /** @brief 가상 소멸자입니다. */
        virtual ~IRHIDevice();
        /** @brief 빈 디바이스를 만듭니다. initialize 전에 setRenderSurface 를 불러야 합니다. @p deviceGeneration 은 등록표가 붙인 이 장치의 세대입니다(전송 티켓에 싣는다, 0 이 아니다). */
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
         * @return 버퍼를 새 크기로 못 만들어 옛 크기로 남았으면 false 입니다. `resize` 가 기록한 크기를 되돌려 버퍼와 짝을 맞춘다.
         */
        [[nodiscard]] virtual bool resizeInternal( RHILogicalExtent extent ) = 0;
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
         * @param reason 기다리는 이유(필수). 프레임마다 도는 경로에는 맞는 이유가 없다 — 이름이 있어야 호출처가 "왜" 를 적고 새 호출이 눈에 띈다(`RHIWaitIdleReason`).
         */
        void waitIdle( RHIWaitIdleReason reason );
        /**
         * @brief 렌더 스레드가 받은 패킷을 다 끝낼 때까지만 기다립니다. GPU 는 기다리지 않고 해제 큐도 비우지 않습니다. 렌더 스레드 자신이 부르거나 렌더 스레드가 없으면 할 일이 없습니다.
         * @details 게임 스레드가 씬 활성화 · 핫 리로드에서 표(bindless)와 자원을 바꿔 끼우는 동안 렌더 스레드가 기록하지 않게 하는 CPU 동기화다(패킷을 내는 쪽이 게임 스레드라 그동안 쉰다).
         *          옛 자원은 `releaseHandle` 로 놓으면 이미 만든 패킷 · GPU 가 끝난 뒤에 내려간다(`enqueueGPURelease` 의 펜스). WebGPU 는 GPU 를 동기로 기다릴 수 없어 이 길만 남는다.
         *          언리얼 `FlushRenderingCommands` + 지연 해제와 같은 짝이다(기억에 의존한 비교).
         */
        void flushRenderThread();

        /**
         * @brief 지금 기록 중인 프레임의 GPU 작업이 끝난 뒤에 @p releaseDelegate 를 부릅니다. 프레임 밖이면 다음에 제출하는 프레임을 기준으로 합니다.
         * @details 장치 해제 큐(`RHIReleaseQueue`)에 기록 중인 프레임의 시리얼(`RHIFrameFenceRing::getRecordingSerial`)로 넣는다. DX12 와 Vulkan 은 GPU 펜스를, DX11 은 프레임 끝 이벤트 쿼리를, GL 은 프레임 끝 `glFenceSync` 를 쓴다.
         *          다섯 백엔드 모두 GPU 가 그 프레임을 끝낸 뒤에만 부른다(프레임 수로 짐작하지 않는다). 그래서 콜백 안에서 `readReadbackBuffer` 를 기다리지 않고 부를 수 있다.
         *          엔진 바깥 모듈(에디터의 ImGui 렌더러)이 자기 네이티브 자원(디스크립터)을 엔진 자원과 같은 기준으로 해제할 때 쓰는 함수다.
         *          프레임을 기록하는 스레드(렌더 스레드)에서 불러야 한다. 펜스 값을 읽는 스레드가 그 값을 올리는 스레드여야 "이 프레임" 이 맞는다.
         *          콜백은 백엔드가 완료를 확인하는 스레드에서 불리고, `waitIdle` 과 `shutdown` 이 남은 콜백을 모두 부른다.
         *          놓기 전용이다 — 기다리지 못한 비우기(잃은 장치 · 시간 초과 · 종료)에서도 불린다. "GPU 가 끝났다" 를 믿고 읽거나 다시 쓰는 일은 `enqueueFrameCompletion` 으로 한다.
         */
        void enqueueGPURelease( RHIResourceReleaseDelegate releaseDelegate ) { _releaseQueue.enqueueGPURelease( std::move( releaseDelegate ), _frameFenceRing.getRecordingSerial() ); }
        /**
         * @brief 지금 기록 중인 프레임의 GPU 작업이 끝나면 @p completionDelegate 를 `Completed` 로, 끝났는지 모른 채 큐를 비우면 `Abandoned` 로 부릅니다.
         * @details 되읽기(`AsyncBufferReadback`)와 구간 재사용 펜스(`GPUFrameFence`)가 쓴다. 기준 프레임 · 부르는 스레드 · 렌더 스레드 제약은 `enqueueGPURelease` 와 같다.
         *          `Completed` 는 대기를 확인한 경우(펜스 · 쿼리 · WebGPU 프레임 펜스)뿐이다. 언리얼 `FRHIGPUFence` 의 "끝났나" 질의와 같은 자리를 콜백으로 둔다.
         */
        void enqueueFrameCompletion( RHIFrameCompletionDelegate completionDelegate ) { _releaseQueue.enqueueCompletion( std::move( completionDelegate ), _frameFenceRing.getRecordingSerial() ); }
        /**
         * @brief 장치 제거(TDR)를 흉내 냅니다(개발 명령 `rhi.removeDevice`). 할 수 있는 백엔드만 true 를 반환합니다(DX12 는 `ID3D12Device5::RemoveDevice`, Vulkan · DX11 · GL 은 제거 API 가 없어 `VK_ERROR_DEVICE_LOST` · `DXGI_ERROR_DEVICE_REMOVED` · 실패한 펜스를 처음 본 뒤의 상태로 둔다. DX11 · GL 은 전송 제출이 거절되는 것만 만들고 GPU 는 살아 있다).
         * @details 실제 TDR 은 되풀이하면 어댑터가 망가지므로, 제거 뒤의 대기 · 종료 경로가 멈추지 않는지는 이것으로 확인한다. 어느 스레드에서 불러도 된다.
         */
        virtual bool debugRemoveDevice() { return false; }
        /**
         * @brief 장치를 잃었으면(TDR · 드라이버 재시작 · `debugRemoveDevice`) true 입니다. 어느 스레드에서나 읽습니다. 엔진 쪽(`EngineRenderer`)이 프레임마다 보고 Config 정책대로 답한다.
         * @details 저장소는 백엔드의 `RHITransferSerials` 손실 표시 하나다(`_transferSerials`) — 백엔드가 자기 플래그를 따로 두면 한쪽만 표시돼 엔진이 놓친다.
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
        virtual void reportBufferPlacement( RHIBufferHandle /*buffer*/ ) const {}
        /** @brief 손실 보고(`reportDeviceLost`)가 처음 한 번 부르는 백엔드 결함 상세 훅입니다(DX12 DRED · Vulkan `VK_EXT_device_fault`). 기본은 없다. */
        virtual void reportDeviceFaultInternal() {}
        /**
         * @brief 장치를 잃은 뒤 GPU 가 마지막으로 닿은 브레드크럼 id 들을 읽습니다(`IRHICommandList::writeBreadcrumb` 가 남긴 값). DX12 는 [시작 칸, 끝 칸] 둘, Vulkan 은 파이프라인 단계마다 하나씩이다. 끝 표지는 `GPUBreadcrumbs::kEndMarkerBit` 을 가진다(푸는 일은 `GPUBreadcrumbs::parse`).
         * @param pOutID   id 를 받을 배열입니다. 0 이 아닌 값만 채운다.
         * @return 채운 개수입니다. GPU 표지를 쓰지 않는 백엔드(DX11 · OpenGL — `RHICapabilities::_bGPUBreadcrumbs` 가 거짓)와 표지가 없었으면 0 입니다.
         */
        virtual uint32 readLastBreadcrumbs( uint32* /*pOutID*/, uint32 /*capacity*/ ) { return 0; }

        /**
         * @brief 렌더 스레드가 이 디바이스로 기록을 시작할 때 설정하고(`RenderThread::start`), 멈춘 뒤 해제합니다(nullptr).
         * @param pfnFlush         다른 스레드의 `waitIdle` 이 먼저 부를 함수입니다. nullptr 이면 해제합니다.
         * @param pContext         그 함수에 넘길 값(렌더 스레드 객체)입니다.
         * @param renderThreadID   렌더 스레드입니다. 이 스레드에서 부른 `waitIdle` 은 자기 자신을 기다리지 않습니다.
         */
        void setRenderThreadFlush( RenderThreadFlushFunction pfnFlush, void* pContext, thread::id renderThreadID );
        /**
         * @brief 이 스레드가 렌더 스레드 역할을 가졌다고 적습니다. 렌더 쪽 객체(`GPUScene`, `MaterialRenderProxy`)의 진입이 부른다.
         * @details Debug 는 스레드를 확인한다 — 렌더 스레드가 떠 있으면 그 스레드여야 한다(다른 스레드의 렌더 일은 `RenderThread::executeAndWait` 로 넘긴다).
         *          렌더 스레드가 없는 구성(인라인 실행)은 패킷을 실행하는 스레드가 곧 렌더 스레드라 확인하지 않는다.
         */
        void assumeRenderThreadRole() const SW_ASSERT_CAPABILITY_LOCK( _renderThread ) { _renderThread.assertHeld(); }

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
         * @brief bindless 번호 하나를 놓습니다(`registerBindlessTexture` · `registerBindlessBufferSRV` · UAV 등록이 준 번호). 시점 규칙은 `releaseHandle` 과 같다.
         * @details 번호 공간은 형식이 안다 — 버퍼 번호는 `unregisterBindlessResource`, 텍스처 번호는 `unregisterBindlessTexture`, UAV 번호는 `unregisterBindlessUAV` 로 간다.
         */
        void releaseBindlessIndex( RHITextureSRVIndex index );
        void releaseBindlessIndex( RHIBufferSRVIndex index );
        void releaseBindlessIndex( RHIUnorderedAccessIndex index );
        /**
         * @brief 텍스처 번호 하나를 예약하고 @p placeholder 를 가리키게 할 일을 줄에 넣습니다. 어느 스레드에서든 부른다(감사 R-6 — 텍스처 캐시가 로드를 시작할 때).
         * @details 번호는 곧바로 돌려주지만 산 칸은 렌더 스레드가 `activateReservedBindlessTextures` 로 디스크립터를 쓴 뒤다. 그 함수는 프레임 시작(`beginFrame`)과
         *          텍스처 업로드 펌프가 기록 전에 부르므로, 그 번호를 실은 렌더 사본이 그려지기 전에 산다. 해제는 등록한 번호와 같다(`releaseBindlessIndex( RHITextureSRVIndex )`).
         * @return 표가 차면 kInvalidDescriptorIndex 입니다.
         */
        [[nodiscard]] RHITextureSRVIndex reserveBindlessTexture( RHITextureHandle placeholder );
        /** @brief 예약한 번호를 모두 살립니다(렌더 스레드, 병렬 기록 밖). 살리지 못한 번호는 오류를 남긴다(자리 텍스처가 없는 결함이라 번호는 돌려받지 않는다). */
        void activateReservedBindlessTextures();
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
         *          (Present · Canvas · 개발 겹치기 · 에디터 UI)에서 클립 위치를 돌려 스왑체인 이미지에 바로 쓴다(`getTargetTransform`).
         */
        virtual RHISurfaceTransform getSurfaceTransform() const { return getForcedSurfaceTransform(); }
        /** @brief 주 스왑체인의 회전과 논리 크기(백버퍼 크기)입니다. 렌더러가 이 프레임을 짠 이미지 크기(`RHIPhysicalExtent`)는 여기서 나온다. */
        RHISurfaceRotation getSurfaceRotation() const { return RHISurfaceRotation{ getSurfaceTransform(), _backBufferExtent }; }
        /**
         * @brief 지금 쥔 주 스왑체인 이미지의 실제 크기입니다. 백버퍼와 주고받는 복사(`IRHICommandContext::blitTexture`)는 이 값으로 크기를 견준다.
         * @details 보통 `getSurfaceRotation().getPhysicalExtent()` 와 같다. 다른 때는 창 크기가 엔진의 `resize` 보다 먼저 바뀐 프레임이다. Vulkan 은 OUT_OF_DATE 로
         *          스왑체인을 다시 만들 때 서피스의 currentExtent(지금 창 크기)를 따르므로 이미지가 먼저 바뀐다
         *          (https://docs.vulkan.org/refpages/latest/refpages/source/VkSurfaceCapabilitiesKHR.html). DXGI 는 `ResizeBuffers` 가 실패하면 옛 크기로 남는다.
         *          스왑체인을 가진 백엔드는 그 스왑체인의 이미지 크기를 돌려준다.
         */
        virtual RHIPhysicalExtent getBackBufferImageExtent() const { return getSurfaceRotation().getPhysicalExtent(); }
        /**
         * @brief 주 스왑체인에 그리는 대상 @p texture 의 회전입니다. 백버퍼(`kRHIBackBufferTexture`)면 서피스 회전, 텍스처면 Identity 다.
         * @details 화면에 쓰는 그리기는 모두 이 판정 하나로 클립 위치 · 뷰포트 · 가위를 돌린다(렌더러는 패스를 열기 전에, 열린 패스에 그리는 쪽은 `IRHICommandContext::getOpenPassSurfaceRotation`).
         */
        RHISurfaceTransform getTargetTransform( RHITextureHandle texture ) const { return texture == kRHIBackBufferTexture ? getSurfaceTransform() : RHISurfaceTransform::Identity; }
        /**
         * @brief 개발 강제 회전(`setForcedSurfaceTransform`)을 받는 백엔드인지입니다. 주 스왑체인 이미지를 창과 다른 크기로 만들 수 있어야 한다.
         * @details DXGI 는 이미지를 창에 맞춰 늘려 보인다(DXGI_SCALING_STRETCH). GL 은 돌린 크기의 FBO 를 백버퍼로 두고 표시 앞에 창으로 늘려 옮긴다.
         *          Vulkan 은 서피스의 currentTransform 을 따르고, WebGPU 캔버스는 브라우저가 크기를 정해 받지 않는다.
         */
        [[nodiscard]] virtual bool supportsForcedSurfaceTransform() const { return false; }
        /**
         * @brief 개발 강제 HDR 출력(`RenderDiagnosticsPolicy::_bForcedHDROutput`)을 받는 백엔드인지입니다. 스왑체인 포맷 · 색 공간을 모니터 능력과 따로 정할 수 있어야 한다.
         * @details DXGI(DX11 · DX12)만 받는다. Vulkan 은 표면이 내놓은 포맷 · 색 공간 짝만 만들 수 있고, GL · WebGPU 는 HDR 백버퍼가 없다.
         *          받는 백엔드의 스왑체인은 정책 값을 직접 읽는다(`DXGISwapChain`) — 장치에 넘기는 setter 는 없다.
         */
        [[nodiscard]] virtual bool supportsForcedHDROutput() const { return false; }
        /**
         * @brief 데스크톱에서 화면 회전을 시험하려고 주 스왑체인 이미지를 @p transform 만큼 미리 돌린 크기로 다시 만듭니다. 렌더 스레드에서 프레임 전에 부른다.
         * @details 렌더러는 Android 의 미리 돌린 서피스와 같은 길(화면 쓰기의 정점 회전)로 그린다. 값의 출처는 `-gv_forceScreenRotation` 이고
         *          RenderThread 가 패킷의 진단 정책 사본(`RenderDiagnosticsPolicy::_forcedSurfaceTransform`)으로 넘긴다 — 배포는 늘 Identity 라 처음 견줌에서 끝난다.
         *          받지 않는 백엔드면 알리고 돌리지 않는다.
         */
        void setForcedSurfaceTransform( RHISurfaceTransform transform );

        /** @brief 백엔드 능력을 조회합니다.
         * @note 정적 테이블은 RHIAvailability::getStaticCapabilities 입니다. DX12 와 Vulkan 의 네이티브 bindless 는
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
         * @details 프레임 스트림에 열린 렌더 패스를 먼저 닫는다 — 패스는 프레임을 넘지 못한다(다섯 백엔드가 같다, `IRHICommandContext`). 예전에는 DX12 · Vulkan 만 백엔드에서 닫아
         *          DX11 · GL 은 열린 패스가 다음 프레임으로 넘어갔다.
         */
        void endFrame( bool bVsync = true, bool bPresent = true );

        // ------------------------------------------------------------------------------
        // GPU 타임스탬프 계측 — 기본값은 계측이 없는 디바이스(테스트 목)의 답이다. 기록은 `IRHICommandList::writeTimestamp` 가 한다.
        // 언리얼 `FDynamicRHI::RHIGetGPUFrameCycles` · Godot `RenderingDevice::get_captured_timestamp_*` 처럼 디바이스 가상에 둔다(따로 뽑은 어댑터는 넘기기만 했다).
        // 정책(언제 켜는가)은 엔진이 정하고 디바이스는 메커니즘만 준다.
        // ------------------------------------------------------------------------------
        /**
         * @brief 타임스탬프 계측을 켜고 끕니다. 끄면 백엔드는 아무 자원도 만들지 않고 아무것도 읽지 않습니다. 어느 스레드에서나 부른다.
         * @details 계측에는 쿼리 힙 · 풀과 프레임마다의 리셋 · resolve · 읽기가 따른다. 그래서 측정할 사람이 있을 때만 켠다. 켠 다음 프레임부터 슬롯이 열린다(자원은 그때 만든다).
         */
        void setTimestampEnabled( bool bEnabled ) { _bTimestampEnabled.store( bEnabled ? SW_TRUE : SW_FALSE, std::memory_order_relaxed ); }
        /** @brief 이번 프레임에 쓸 수 있는 타임스탬프 슬롯 수입니다. 0 이면 계측이 없거나 드라이버가 지원하지 않거나 아직 자원을 만들지 않았습니다. 슬롯은 프레임마다 0 부터 다시 쓴다. */
        virtual uint32 getTimestampSlotCount() const { return 0; }
        /**
         * @brief 이미 끝난 프레임의 타임스탬프를 읽습니다. 슬롯마다 기준점 이후의 마이크로초와 기준점의 GPU 시계(나노초)가 들어 있습니다.
         * @return 읽을 값이 있으면 true 입니다. GPU 가 아직 끝내지 않았으면 false 이며, 다음 프레임에 다시 물으면 됩니다.
         * @details 결과는 몇 프레임 늦고 기다리지 않는다(기다리면 재려던 파이프라인을 멈춰 값이 거짓이 된다). 이번 프레임에 기록하지 않은 슬롯은 음수로 돌아온다.
         *          백엔드마다 기록하지 않은 슬롯에 남는 값이 달라서다(DX12 · DX11 은 지난 사이클 값, Vulkan · GL 은 미가용). 음수가 섞인 구간은 통째로 버린다.
         *          같은 값이 엔진 표(`GPU.<패스>`)와 외부 프로파일러(Tracy GPU 타임라인)로 간다.
         */
        [[nodiscard]] bool readTimestamps( RHITimestampFrame& outFrame )
        {
            outFrame = _timestampFrame;
            return outFrame._listMicro.empty() == false;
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
         *          (`FrameGraphExecutor::onFrameGraphPassExecute`). 비동기 컴퓨트 큐가 없는 백엔드(DX11 · GL · WebGPU)는 기본값이다.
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
        // ------------------------------------------------------------------------------
        // 리소스: PSO, 렌더 패스, 버퍼, 텍스처
        // ------------------------------------------------------------------------------
        /**
         * @brief 그래픽스 PSO 의 앞단입니다: 서술체 해석 · 선택 스테이지 거절 · 컴파일 · 정점 리플렉션 · 장치 기능 대조를 해 @p outStages 에 싣습니다. 실패면 오류를 남기고 false 다.
         * @details 장치 자원을 만지지 않고 기동 뒤 바뀌지 않는 셰이더 형식 · 능력만 읽어 작업 풀에서 나눠 불러도 된다. 렌더 스레드에서 부르면 컴파일 · 리플렉션과
         *          그 디스크 읽기가 프레임을 멈추므로, PSO 를 만드는 쪽은 이것을 풀에서 먼저 돌리고 생성(아래)만 차례로 부른다(언리얼 PSO 프리캐시가 셰이더를 먼저 모으는 자리).
         */
        [[nodiscard]] bool compilePipelineStages( const RHIPipelineStateDesc& desc, RHICompiledGraphicsStages& outStages ) const;
        /**
         * @brief 앞단을 마친 @p stages(`compilePipelineStages` 가 지은 것, 서술은 `stages._desc`)로 PSO 를 만듭니다. 실패는 오류 로그와 핸들 0 이다.
         * @details 모든 그래픽스 PSO 생성이 지나는 한 입구다 — 드라이버 링크 · 특수화(GL 은 프레임 하나에 수십 초)를 컴파일 바쁜 시간(`ShaderCacheSubsystem::getCompileBusyTimeAccumulator`)에 센다.
         *          자동화 시한이 그 시간을 뺀다. 백엔드는 그 바이트코드 서술(`RHICompiledGraphicsStages`)만 받는다(`createPipelineStateNative`).
         *          핸들 칸 번호가 부른 차례를 따르므로 결정적 실행은 한 스레드가 늘 같은 차례로 부른다(병렬로 부르면 핸들 값이 실행마다 달라진다).
         */
        RHIPipelineStateHandle createPipelineState( const RHIResourceCreateKey&, const RHICompiledGraphicsStages& stages );

        /**
         * @brief 컴퓨트 PSO 의 앞단(컴파일 · 리플렉션 · 장치 기능 · groupshared 대조)입니다. 작업 풀에서 불러도 된다(`compilePipelineStages` 와 같은 까닭). 빈 경로 · 실패면 false 다.
         * @param listDefine 컴파일 매크로("NAME" 또는 "NAME=VALUE")입니다 — 그래픽스 PSO 의 `RHIPipelineStateDesc::_listShaderDefine` 과 같은 퍼뮤테이션입니다(셰이더 assert 변형이 쓴다).
         */
        [[nodiscard]] bool compileComputeStage( string_view shaderPath, string_view entryPoint, const vector<string>& listDefine, RHICompiledShaderStage& outStage ) const;
        /** @brief 앞단을 마친 @p stage 로 컴퓨트 PSO 를 만듭니다(@p label 은 셰이더 경로 — 라벨 · 로그). 차례는 `createPipelineState` 와 같은 규칙이다. */
        RHIPipelineStateHandle createComputePipelineState( const RHIResourceCreateKey&, const RHICompiledShaderStage& stage, string_view label );
        /** @brief PSO @p pso 의 셰이더 사실(컴퓨트 그룹 크기 · 루트 상수 바이트)입니다. 이 장치가 만든 PSO 가 아니면 모두 0 입니다(`IRHICommandContext` 가 PSO 를 걸 때 읽는다). */
        PipelineShaderInfo getPipelineShaderInfo( RHIPipelineStateHandle pso ) const;

        /**
         * @brief 버퍼를 만듭니다. 종류(`RHIBufferDesc::_type`)마다 읽는 칸 · 검사 · 백엔드 생성이 갈린다. 입구는 이 하나다(언리얼 `RHICreateBuffer( FRHIBufferCreateDesc )` 자리).
         * @details 종류마다:
         *          - `Constant`: 통째로 묶는 상수 버퍼. 쓰는 길은 기록 경로(`IRHICommandList::updateConstantBuffer`) 하나이고, 기록 밖에서 쓰는 값은 페이지 구간(`writeConstantBufferSlice`)이다.
         *          - `ConstantPage`: 구간(`RHIBufferSlice`)으로 나눠 쓰는 상수 버퍼 페이지(감사 R-4). 프레임 칸 복제는 `Constant` 와 같고 구간마다 따로 갱신 · 등록한다.
         *            넷(DX12 · Vulkan · GL · WebGPU)은 `Constant` 와 같은 버퍼이고, DX11 은 구간 갱신(`UpdateSubresource1`)이 되는 기본 용도 버퍼다(동적 버퍼의 WRITE_DISCARD 는 페이지 전체를 버린다).
         *          - `Structured`: 범용 GPU 버퍼(구조화 · UAV · 간접 인자 · raw). 서술은 `isValidBufferDesc` 를 지켜야 한다(원소 크기 · 원소 수가 0 이 아니고 바이트 수가 그 곱).
         *            처음 내용은 생성 때 받는 백엔드(DX11 원시 버퍼 · GL SSBO)가 아니면 만든 뒤 올린다(`uploadInitialContent`).
         *          - `Vertex`: 내용을 담아 만드는 정점 버퍼. 레이아웃은 PSO 의 입력 레이아웃(`constant::render::MeshVertexTable::getAttributes`)이 정한다.
         *          - `GPUVertex`: 내용 없이 GPU 쪽에만 있는 정점 버퍼. GPU 복사(`IRHICommandList::copyBufferRegion`)의 도착이다(감사 R-15, 정점 풀이 CPU 정점 대신 GPU 원본에서 채운다).
         *            내용은 GPU 복사나, 동적 메시면 `updateBufferRegions` 의 스테이징 복사로 들어온다(`GPUMeshVertexPool::queueMeshFill`). 백엔드: DX12 default 힙(상태 추적, COMMON 으로 시작) ·
         *            Vulkan 전송 도착 · 원본 용도(호스트 보임 메모리) · DX11 DEFAULT · GL 빈 `glBufferData` · WebGPU CopyDst · CopySrc. 처음 내용은 정해지지 않는다 — 채우기 전에는 읽지 않는다.
         *          - `GPUIndex`: 내용 없이 GPU 쪽에만 있는 인덱스 버퍼. `GPUVertex` 와 같은 길로 채운다(정점 풀의 인덱스 버퍼).
         *          - `Index`: 내용을 담아 만드는 인덱스 버퍼(uint16, uint32). 인덱스 크기는 바인딩할 때(`setIndexBuffer`) 다시 알려 준다. 백엔드마다 인덱스 버퍼 용도로 만든다 — 구조화 버퍼로
         *            대신하면 D3D11 은 BUFFER_STRUCTURED 에 BIND_INDEX_BUFFER 를 붙일 수 없고 Vulkan 은 검증 레이어가 용도 위반으로 잡는다.
         *          - `Readback`: GPU 에서 CPU 로 되읽을 버퍼(원소 크기 x 원소 수 바이트). `IRHICommandList::copyBufferToReadback` 이 채우고, 그 프레임이 끝난 뒤(`enqueueFrameCompletion` 의 `Completed`)
         *            `readReadbackBuffer` 로 읽는다. 원본이 구조화 버퍼면 같은 원소 크기로 만든다(DX11 은 구조화 버퍼끼리만 복사한다).
         * @return 만들지 못하면 0 입니다(이유는 로그). 지우는 것은 `releaseHandle` 이다.
         */
        [[nodiscard]] RHIBufferHandle createBuffer( const RHIResourceCreateKey&, const RHIBufferDesc& desc );

        /**
         * @brief 새로 받은 페이지 구간 @p slice 에 내용을 씁니다(이번 프레임 칸 — 나머지 칸은 링이 그 칸으로 돌아올 때 같은 오프셋에 채운다, `RHIConstantBufferMirror`).
         * @details 쓴 구간은 놓을 때까지 고치지 않는다 — 값이 바뀌면 새 구간을 받아 쓴다(`ConstantBufferPagePool::write`, 키를 받는 곳이 그 풀이다). 그래서 이미 기록한 드로우 · GPU 가 읽는 중인
         *          구간을 덮지 않고, 쓰기는 기록과 순서를 맞추지 않아도 된다(WebGPU 큐 쓰기 · DX11 `D3D11_COPY_NO_OVERWRITE` 가 이 규칙에 기댄다).
         * @param size `slice._size` 이하여야 합니다(풀이 크기로 구간을 고른다). 넘거나 구간이 페이지 밖이면 쓰지 않고 오류다(`RHICheckedBufferWrite`).
         */
        void writeConstantBufferSlice( const RHIResourceCreateKey&, const RHIBufferSlice& slice, const void* pData, uint32 size );

        /**
         * @brief CPU 접근(구간 갱신 · 상수 버퍼 쓰기 · 되읽기 버퍼 읽기)이 닿을 수 있는 바이트입니다. 상수 버퍼(페이지 포함)는 프레임 칸 하나이고 그 밖은 버퍼 크기다. 모르는(놓은) 핸들이면 0 입니다.
         * @details 범위 검사가 백엔드마다 갈리지 않게 공용 입구(`updateBufferRegions` · `readReadbackBuffer` · `IRHICommandContext::updateConstantBuffer` …)가 이 값으로 본다.
         */
        [[nodiscard]] uint64 findBufferAccessBytes( RHIBufferHandle buffer ) const { return findBufferAccessBytesNative( buffer ); }

        /**
         * @brief 버퍼 @p buffer 를 만든 입구의 종류가 @p allowed 안인지 봅니다. 아니거나 모르는(놓은) 핸들이면 `RHI.BufferTypeRejected` 를 남기고 false 입니다. 어느 스레드에서든 부른다.
         * @details 복사 · 간접 인자 · 되읽기 · 정점 갱신 입구가 이 하나로 본다. 다섯 백엔드가 네이티브 객체(힙 형식 · 용도 비트 · STAGING)로 따로 가리던 것을 대신한다.
         */
        [[nodiscard]] bool validateBufferType( RHIBufferHandle buffer, RHIBufferTypeSet allowed, const utf8* pCaller ) const;

        /**
         * @brief 구조 · 스토리지 버퍼, 내용을 담아 만든 정점 · 인덱스 버퍼, GPU 정점 풀 버퍼의 여러 조각을 한 번에 갱신합니다.
         * @param pBaseSource 조각들의 `_sourceOffset` 이 가리키는 원본 블롭입니다.
         *
         * @details 오프셋이 필요한 이유는 하나다. 바뀐 것만 올리기 위해서다. 인스턴스 8000개 중 10개만
         *          움직였는데 버퍼 전체를 올리면 800개가 움직일 때와 같은 비용이 든다.
         *
         *          메모리는 백엔드마다 다르다. DX12 · Vulkan 은 기기 로컬이라 스테이징 복사, DX11 · GL 은 즉시 컨텍스트의 갱신(UpdateSubresource, glBufferSubData), WebGPU 는 큐 쓰기다.
         *          버퍼 종류마다 몸통이 같아 입구도 하나다(언리얼 `RHIUpdateBuffer` 도 종류로 나누지 않는다).
         *
         *          순서. 프레임을 기록하는 스레드의 갱신은 기록 순서대로 실행된다 — 앞서 낸 리스트의 읽기 뒤, 뒤에 내는 리스트 앞이다(DX12 · Vulkan 은 프레임 스트림의 복사, DX11 · GL 은
         *          즉시 컨텍스트, WebGPU 는 앞 기록을 먼저 낸 큐 쓰기). 언리얼 RHI 도 명령 리스트 안의 `UpdateBuffer` 로 순서를 지킨다. 렌더 스레드의 프레임 밖 갱신은
         *          다음 제출의 맨 앞에 실행된다. 렌더 스레드 밖의 갱신은 원본을 복사해 큐에 넣고 `Accepted` 를 돌려준다. 다음 `beginFrame` 이 그 프레임의 기록보다 먼저 내고,
         *          거기서 `Busy` 면 큐에 남아 그다음 프레임에 다시 낸다. 렌더 그래프를 기록하는 스레드에서 부르면 `Rejected` 다(배포 구성 포함, `routeBufferUpload`).
         *
         *          범위 · 정렬은 이 입구가 본다. 한 조각이라도 버퍼나 원본(@p sourceBytes)을 넘거나 오프셋 · 크기가 4 의 배수가 아니면 다섯 백엔드 모두 아무것도 쓰지 않고
         *          `RHI.BufferWriteOutside` · `RHI.BufferRegionUnaligned` 를 남긴다(`RHICheckedBufferRegions`). 프레임 업로드 예산(`UploadBudget`)은
         *          `Accepted` 인 갱신의 조각 크기 합만 센다.
         * @return 텍스처 제출과 같은 결과다. `Accepted` 는 원본을 이미 복사했다. `Busy` 는 스테이징을 못 얻어 아무것도 쓰지 않았고, 부르는 쪽이 다음 프레임에 다시 낸다.
         *         `Rejected` 는 종류 · 범위 · 정렬 · 핸들 · 장치가 틀려 다시 내도 안 된다. 조각이 0 개면 할 일이 없어 `Accepted` 다.
         */
        [[nodiscard]] RHISubmitResult updateBufferRegions( RHIBufferHandle buffer, const void* pBaseSource, uint64 sourceBytes, const RHIBufferCopyRegion* pRegions, uint32 regionCount );

        /**
         * @brief 버퍼의 조각들을 @p fill 이 채운 내용으로 갈아 씁니다. 프레임을 기록하는 DX12 · Vulkan 은 매핑한 업로드 메모리에 바로 채우고(언리얼 `RHILockBuffer`),
         *        그 밖은 임시 배열에 채워 `updateBufferRegions` 와 같은 길로 올립니다. 부르는 쪽은 둘을 가리지 않습니다.
         * @details 본문(`RHIBufferFillDelegate`)은 조각을 차례로 빈틈없이 이은 바이트를 모두 채운다. 조각의 `_sourceOffset` 은 그 안의 자리라 앞 조각 크기의 합이어야 한다(`RHI.BufferFillSourceGap`).
         *          종류 · 순서 · 범위 · 정렬 · 결과 · 예산은 `updateBufferRegions` 와 같다. 본문은 이 호출 안에서 부른 스레드가 백엔드 잠금 없이 많아야 한 번 부른다.
         *          `Busy` · `Rejected` 면 버퍼는 그대로이고 본문은 불렸을 수도 아닐 수도 있다. 조각이 없거나 크기 합이 0 이면 할 일이 없어 `Accepted` 다.
         */
        [[nodiscard]] RHISubmitResult fillBufferRegions( RHIBufferHandle buffer, const RHIBufferCopyRegion* pRegions, uint32 regionCount, const RHIBufferFillDelegate& fill );

        /** @brief 버퍼 앞 @p byteSize 바이트를 채웁니다(`fillBufferRegions` 의 조각 1 개). */
        [[nodiscard]] RHISubmitResult fillBuffer( RHIBufferHandle buffer, uint32 byteSize, const RHIBufferFillDelegate& fill )
        {
            const RHIBufferCopyRegion region{ 0, 0, byteSize };
            return fillBufferRegions( buffer, &region, 1, fill );
        }

        /** @brief 한 조각만 갱신합니다(`updateBufferRegions` 의 영역 1개). */
        [[nodiscard]] RHISubmitResult updateBufferRange( RHIBufferHandle buffer, const void* pData, uint32 size, uint32 byteOffset )
        {
            const RHIBufferCopyRegion region{ 0, byteOffset, size };
            return updateBufferRegions( buffer, pData, size, &region, 1 );
        }

        /** @brief 버퍼를 앞에서부터 갱신합니다(`updateBufferRange` 의 오프셋 0). */
        [[nodiscard]] RHISubmitResult updateBuffer( RHIBufferHandle buffer, const void* pData, uint32 size ) { return updateBufferRange( buffer, pData, size, 0 ); }

        /**
         * @brief 읽기 버퍼의 앞쪽 @p sizeBytes 를 @p pDestination 에 복사합니다. 끝난 작업을 기다리지 않습니다(DX11 은 드라이버의 사용 추적을 맞추려 짧게 기다리는 Map 이다).
         * @details 복사를 기록한 프레임의 GPU 작업이 끝난 뒤에만 부른다 — `enqueueFrameCompletion` 의 `Completed` 통지 안이 그 자리다. 콜백은 완료를 확인하는 스레드에서 불리므로
         *          이 함수는 어느 스레드에서 불러도 안전하다(DX11 은 즉시 컨텍스트를 잠그고 GL 은 컨텍스트를 빌린다). 끝나기 전에 부르면 결과가 정해져 있지 않다(DX11 은 GPU 가 끝나기를 기다리고, DX12 · Vulkan 은 이전 내용이거나 0, GL 은 드라이버가 암묵적으로 기다린다).
         * @return 핸들이 읽기 버퍼가 아니거나 크기가 버퍼를 넘거나 내용을 가져오지 못하면 false 입니다(이유는 로그). 읽기 버퍼인지는 이 입구가 종류로 본다(`validateBufferType`).
         */
        [[nodiscard]] bool readReadbackBuffer( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination );

        /**
         * @brief 텍스처(렌더 타깃 포함)를 만듭니다. 아직 아무도 모르는 자원이라 어느 스레드에서든 부른다(능력 `_bThreadSafeResourceCreation`) — 패스를 병렬로 기록하는 동안 막는 것은
         *        등록 · 해제뿐이다(기록 워커가 읽는 표를 바꾼다).
         * @details 모양(`RHITextureDesc::isShapeValid`)이 틀렸거나 이 장치가 샘플링하지 못하는 압축 형식이면 다섯 백엔드가 같은 오류로 거절한다(`RHI.TextureShapeInvalid` · `RHI.TextureFormatUnsupported`).
         *          `RHITextureDesc::_placement` 에 힙이 있으면 그 힙의 오프셋에 놓는다(능력 `_bPlacedTextures` — 없으면 `RHI.TexturePlacementUnsupported` 로 거절). 같은 바이트를 쓰는 다른 텍스처가
         *          앞서 쓰였을 수 있으므로 프레임의 첫 쓰기 앞에 `IRHICommandList::beginTextureAlias` 를 부르고, 첫 쓰기는 지우기여야 한다(내용이 정해져 있지 않다).
         */
        [[nodiscard]] RHITextureHandle createTexture( const RHIResourceCreateKey&, const RHITextureDesc& desc );

        /**
         * @brief @p desc 텍스처를 힙에 놓을 때의 크기 · 정렬입니다(DX12 `GetResourceAllocationInfo`). 능력 `_bPlacedTextures` 가 없으면 {0, 0} 이다.
         * @details 트랜지언트 풀이 수명이 겹치지 않는 첨부를 힙의 같은 바이트에 놓는 계획(`RenderGraphMemoryPlan`)에 쓴다.
         */
        RHITextureAllocationInfo getTextureAllocationInfo( const RHITextureDesc& desc ) const;
        /** @brief 렌더 타깃 · 깊이 텍스처를 겹쳐 놓을 힙을 만듭니다. 능력이 없거나 못 만들면 0 입니다(오류는 백엔드가 남긴다). */
        [[nodiscard]] RHITransientHeapHandle createTransientHeap( const RHIResourceCreateKey&, uint64 sizeBytes );

        /**
         * @brief 텍스처에 디버그 이름을 붙입니다 — RenderDoc · PIX 캡처, DRED 페이지 폴트, 검증 레이어 메시지가 이 이름으로 리소스를 보여 준다(파이프라인 XML 의 첨부 이름).
         * @details DX12 `ID3D12Object::SetName`, DX11 `SetPrivateData( WKPDID_D3DDebugObjectName )`, Vulkan `vkSetDebugUtilsObjectNameEXT`(VK_EXT_debug_utils 가 있을 때), GL `glObjectLabel`.
         *          메모리 추적기의 같은 자원에도 적는다(메모리 스냅숏 · RT 목록). 붙일 수단이 없는 백엔드(WebGPU · 테스트 목)는 추적기에만 적힌다. 텍스처를 만든 스레드에서 부른다.
         */
        void setTextureDebugName( RHITextureHandle texture, const utf8* pName );

        /**
         * @brief 텍스처가 실제로 만들어진 RHIFormat 을 반환합니다(없는 핸들이면 Unknown).
         * @details 렌더 타깃에 그리는 PSO 는 대상의 실제 포맷으로 만들어야 한다. 언리얼이 PSO 초기화자의
         *          RenderTargetFormats 를 바인딩된 FRHITexture::GetFormat() 에서 뽑는 것과 같은 방식이다.
         *          백버퍼(`kRHIBackBufferTexture`)는 여기가 아니라 `getBackBufferFormat()` 이 알려 준다.
         */
        [[nodiscard]] RHIFormat getTextureFormat( RHITextureHandle texture ) const;

        /**
         * @brief 산 텍스처의 형식 · 크기 · 용도를 채웁니다. 모르는(놓은) 핸들 · 백버퍼면 false 이고 로그를 남기지 않습니다. 기록 워커를 포함해 어느 스레드에서든 부른다.
         * @details 텍스처 모양을 보는 판정(bindless 등록 · 블릿 · 업로드)은 모두 이 값을 쓴다. 백엔드마다 네이티브 서술을 따로 읽으면 같은 입력이 백엔드마다 다르게 끝난다.
         */
        [[nodiscard]] bool describeTexture( RHITextureHandle texture, RHITextureInfo& outInfo ) const { return texture != kRHIBackBufferTexture && describeTextureNative( texture, outInfo ); }

        // ------------------------------------------------------------------------------
        // 전송: 제출 → 티켓 → 폴링
        // ------------------------------------------------------------------------------
        // 규칙: 이 인터페이스에는 GPU 완료를 기다리는 가상 함수를 새로 만들지 않는다. 기다리는 변형은 Engine 의 `RHITransferUtil::...AndWait` 헬퍼이고
        //       vtable 밖에 있다. 소비자는 `pollTransfer` 가 `Ready` 를 돌려준 뒤에야 텍스처를 bindless 에 등록한다 — 백엔드가 레코드의 첫 업로드 시리얼로
        //       이를 확인하고, 첫 업로드가 끝나지 않은 텍스처의 등록은 오류를 남기고 `kInvalidDescriptorIndex` 를 돌려준다(주석이 아니라 코드가 막는다). 그 뒤의 구간 갱신은
        //       아래 3(b) 가 순서를 지키므로 등록을 막지 않는다(`RHITextureTransferSerials`).
        // 계약 (제출 함수 공통):
        //   1. 반환하기 전에 소스 메모리를 복사한다. 호출자는 바로 버퍼를 재사용한다.
        //   2. GPU 완료를 기다리지 않는다. 결과는 세 가지다.
        //      - `Accepted`: 티켓이 유효하다.
        //      - `Busy`: 다시 시도하면 될 수 있을 때만 쓴다(지금은 스테이징 링이나 단독 버퍼 총량이 차 있지만 GPU 가 진행하면 비는 경우). 티켓은 무효이고 호출자가 다음 프레임에 다시 제출한다.
        //      - `Rejected`: 다시 시도해도 안 되는 요청이다. 검사에 걸린 것(포맷, 범위, 데이터 크기, 잘못된 핸들)과 링 · 단독 버퍼 총량 상한보다 큰 요청, 장치 손실이 여기에 든다.
        //        이유는 로그로 남는다.
        //   3. 순서는 양방향이다. (a) 이 전송은 앞서 제출된 프레임(`endFrame` 이 이미 반환한 프레임) 뒤에 실행되고, (b) 뒤에 제출될 모든 프레임 커맨드 앞에 실행된다.
        //      (c) 같은 텍스처에 대한 제출끼리는 제출 순서대로 실행된다. (d) 되읽기는 요청 시점까지 제출된 프레임(직전 프레임까지)의 쓰기를 본다.
        //      진행 중인 프레임 안에서 `executeCommandList` 로 넘긴 리스트는 (a) 에 들지 않는다: DX12 · Vulkan 은 그 리스트들을 `endFrame` 까지 모아 두었다가 한 번에 내므로
        //      전송이 그 앞에 끼고, DX11 · GL 은 곧바로 실행한다. 아직 제출하지 않고 기록 중인 커맨드 리스트가 어느 내용을 보는지도 백엔드마다 달라 정해져 있지 않으므로
        //      호출자는 전송을 그리기 기록 전에 제출한다.
        //      렌더 타깃처럼 프레임 커맨드가 상태(레이아웃 · 리소스 상태)를 바꾸는 텍스처의 전송은 RT 기록 밖 구간에서만 제출한다. 기록 중인 프레임과 같은 텍스처의 상태를 두 곳에서 바꾸지 않게 하는 규칙이다.
        //      공통 입구가 판정한다(`acceptTextureUpload` · `acceptTextureReadback`). 내용이 있는 텍스처의 다시 쓰기는 렌더 스레드의 패스 기록 밖에서만 받고, 열린 프레임이 기록한 텍스처의
        //      되읽기는 거절한다(둘 다 배포 구성도). 나머지는 개발 구성에서 멈춘다. 이미 낸 프레임이 읽는 내용은 덮지 않는다 — 다섯 백엔드 모두 전송을 그래픽스 큐에
        //      순서대로 내고(DX12 배리어 · Vulkan ALL_COMMANDS 배리어 · WebGPU 큐 순서 · DX11 · GL 은 드라이버), 비동기 컴퓨트 큐의 일은 `endFrame` 이 그래픽스 큐에서 기다린다.
        //   4. 스레드: 제출 함수는 어느 스레드에서나 부를 수 있다. DX12 · Vulkan 은 자기 락으로, DX11 은 렌더 스레드의 프레임 스트림도 지나는 즉시 컨텍스트의
        //      런타임 임계 구역(`D3D11ImmediateContext::lock()`)으로 직렬화하고, GL 은 제출 함수가 `OpenGLRHIDevice::ScopedContext` 로 컨텍스트를 빌린다
        //      (렌더 스레드가 쥐고 있으면 프레임 끝에 놓을 때까지 기다린다). GL 의 비 RT 스레드 제출은 컨텍스트를 두고 RT 와 겨루므로 프레임 경로 밖(동기 `acquire`, 도구)에서만 쓴다.
        //   5. 시리얼은 큐에 낸 순서대로 같은 락 안에서 매긴다(`RHITransferSerials::issue`). 락 밖에서 매기면 시리얼 순서가 큐 실행 순서와 어긋나 워터마크가 끝나지 않은 제출을 덮는다.
        //      티켓에는 장치 세대가 실려 있어, 백엔드를 바꾼 뒤의 옛 티켓은 새 장치에서 `Failed` 다.
        //   6. 전송 중인 텍스처를 해제(`releaseHandle`)하면 백엔드가 GPU 자원 해제를 전송이 끝난 뒤로 미룬다(해제 큐). 호출자는 전송 중에도 안전하게 파괴할 수 있지만 그 티켓의 결과는 쓸 수 없다.
        //   7. 진행: 프레임을 돌리지 않아도 `pollTransfer` 를 되풀이하면 결국 `Ready` 나 `Failed` 가 된다. 아직 GPU 에 내보내지 않은 일(DX12 의 열린 복사 리스트, GL 의 flush 안 된 명령)은
        //      제출이나 폴링이 내보낸다. 단 GL 은 컨텍스트를 기다리지 않으므로(`pollTransfer` 참고) 컨텍스트를 가진 스레드의 폴링 · 제출 · `endFrame` 이 워터마크를 올린다.

        /**
         * @brief 2D 텍스처에 픽셀을 올리도록 제출합니다. 밉 0 부터 차례로, 행은 빈틈없이(DDS 배치) 받습니다.
         * @details createTexture 가 _bIsShaderResource 로 만든 컬러 포맷(비압축, BC)만 받고, 깊이와 Unknown 은
         *          받지 않는다(RHIFormatInfo::getBlockInfo 참고). 밉 크기와 오프셋 규칙은 이 입구의 `RHICheckedTextureUpload` 한 곳이 정한다.
         *          매 프레임 갱신하는 용도가 아니다.
         * @return `Accepted` 면 티켓으로 `pollTransfer` 한다. 포맷이 업로드할 수 없는 것이거나 데이터가 모자라면 `Rejected` 다.
         */
        [[nodiscard]] RHITransferSubmit submitTextureUpload( RHITextureHandle texture, const RHITextureUploadDesc& desc );

        /**
         * @brief 2D 텍스처의 밉 하나, 면 하나의 사각형 구간에 픽셀을 올리도록 제출합니다(비압축 컬러 포맷만). 나머지 픽셀은 그대로 둡니다.
         * @details 글리프 아틀라스처럼 가끔, 작게 바뀌는 텍스처용이고, 매 프레임 큰 구간을 올리는 용도가 아니다.
         *          검사(포맷, 범위, 데이터 크기)는 이 입구의 `RHICheckedTextureRegionUpload` 한 곳이 한다.
         * @return 검사에 걸리면 `Rejected` 입니다(이유는 로그에 남깁니다).
         */
        [[nodiscard]] RHITransferSubmit submitTextureRegionUpload( RHITextureHandle texture, const RHITextureRegionUploadDesc& desc );

        /**
         * @brief 텍스처의 면(`arraySlice`: 배열 원소 또는 큐브 면, 2D 는 0) 하나의 밉 하나를 CPU 로 읽도록 요청합니다. 행은 빈틈없이(업로드와 같은 배치,
         *        BC 는 블록 행) 채웁니다.
         * @param outLayout 밉 크기와 행 바이트입니다. 제출 시점에 바로 채웁니다(_pData 는 쓰지 않는다). 결과 바이트는 `takeTextureReadback` 이 준다.
         * @details 깊이 텍스처는 다섯 백엔드 모두 `kRHIDepthReadbackFormat` 배치(텍셀마다 0..1 깊이 float32, 스텐실 없음)로 채운다.
         *          요청 시점까지 제출된 이 텍스처의 쓰기가 읽기에 보인다(순서 규칙 3).
         * @return 포맷이 대상이 아니거나 밉이나 면이 범위 밖이면 `Rejected` 다. 열린 프레임이 이 텍스처를 기록했어도 `Rejected` 다(`acceptTextureReadback`, 다음 프레임에 다시 낸다).
         */
        [[nodiscard]] RHITransferSubmit submitTextureReadback( RHITextureHandle texture, uint32 mip, uint32 arraySlice, RHITextureMipSpan& outLayout );

        /**
         * @brief 제출한 전송의 진행 상태를 값싸게 묻습니다. 기다리지 않습니다.
         * @details `Ready` 는 완료 워터마크 이상으로 판정하므로 `Ready` 를 본 뒤 같은 티켓을 다시 물어도 `Ready` 이고, 티켓을 해제하는 함수는 없다.
         *          무효 티켓, 다른 장치 세대의 티켓, 발급한 적 없는 시리얼은 오류를 남기고 `Failed` 다. 어느 스레드에서나 부를 수 있고, 프레임을 돌리지 않아도 되풀이하면 결국
         *          `Ready` 나 `Failed` 가 된다(계약 7).
         *          GL 은 컨텍스트를 기다리며 빌리지 않는다: 원자 워터마크를 읽고, 이 스레드가 이미 컨텍스트를 가졌을 때만 GL 에 물어 워터마크를 올린다.
         *          컨텍스트가 없는 스레드의 폴링은 컨텍스트를 가진 쪽(RT 의 `endFrame`, 제출 스레드)이 올려 둔 워터마크만 본다.
         */
        [[nodiscard]] virtual AsyncLoadState pollTransfer( RHITransferTicket ticket ) = 0;

        /**
         * @brief 완료된 읽기 결과를 한 번 가져갑니다.
         * @param ticket `submitTextureReadback` 이 돌려준 티켓입니다. `pollTransfer` 가 `Ready` 를 돌려준 뒤에 부릅니다.
         * @param outBytes 결과 바이트입니다(제출 때 받은 `outLayout` 의 배치).
         * @return 읽기 티켓이 아니거나(업로드 티켓), 아직 `Ready` 가 아니거나, 이미 가져갔거나 버렸으면 false 입니다(이유는 로그).
         */
        [[nodiscard]] virtual bool takeTextureReadback( RHITransferTicket ticket, vector<uint8>& outBytes ) = 0;

        /**
         * @brief 가져가지 않을 읽기 결과를 버립니다. 시간 초과, `Failed`, 호출자가 더는 필요 없을 때 부릅니다.
         * @details 읽기 티켓은 결과(또는 결과를 담은 스테이징)를 백엔드가 들고 있으므로 `take` 나 이 함수로 놓지 않으면 새어 나간다. 아직 `Pending` 이어도 부를 수 있다 —
         *          진행 중인 GPU 복사가 쓰는 자원은 백엔드가 복사가 끝난 뒤에 해제한다. 업로드 티켓, 무효 티켓, 이미 가져갔거나 버린 티켓은 아무 일도 하지 않는다.
         *          Engine 쪽 호출은 `RHITransferUtil::PendingReadback` 의 소멸자가 맡는다(손으로 짝을 맞추지 않는다).
         */
        virtual void discardTextureReadback( RHITransferTicket ticket ) = 0;

        // ------------------------------------------------------------------------------
        // Bindless: 텍스처/버퍼/UAV 등록과 해제
        // ------------------------------------------------------------------------------
        // 다섯 백엔드가 같은 검사를 지난다: 패스를 병렬로 기록하는 동안은 멈추고(`requireRegistryMutableNow` — 예약만 예외), 모르는 핸들 · 등록할 수 없는 형태 · 끝나지 않은 첫 업로드 ·
        // 페이지 밖 구간은 같은 로그 ID(`RHI.Bindless…`)로 거절한다. 백엔드(`…Native`)는 검사한 자원의 번호와 뷰만 만든다.
        /**
         * @brief Bindless 테이블에 텍스처를 등록하고 SRV 인덱스를 발급합니다.
         * @details 텍스처 인덱스와 버퍼 인덱스는 서로 다른 공간이다. DX12 만 하나의 셰이더 가시
         *          힙을 공유하고, DX11/OpenGL/Vulkan 은 텍스처 테이블과 버퍼 테이블을 따로 둔다. 같은 정수가
         *          양쪽에서 각각 다른 리소스를 가리킬 수 있다. 그래서 해제도 종류별로 나뉜다.
         *          첫 업로드가 끝나지 않은 텍스처는 등록하지 않는다. 공통 입구가 레코드의 첫 업로드 시리얼이 완료 워터마크 아래인지 확인하고, 아니면 오류를 남기고
         *          `kInvalidDescriptorIndex` 를 돌려준다(소비자는 `pollTransfer` 가 `Ready` 를 돌려준 뒤에 등록한다). 뒤의 구간 갱신이 남아도 막지 않는다 — 이미 내보낸
         *          텍스처를 다른 쪽(에디터 UI)이 등록할 수 있다(`RHITextureTransferSerials`).
         *          등록마다 새 번호다(다섯 백엔드가 같다). 같은 텍스처를 여러 쪽(엔진 · 에디터 UI)이 등록해도 각자의 번호를 각자 해제한다 — 번호를 나눠 주면 한쪽의 해제가
         *          다른 쪽이 쓰는 번호를 놓는다(Vulkan 이 그랬다, 2026-11-02 에디터 RHI 렌더러). 텍스처 해제(`releaseHandle`)는 그 텍스처의 번호를 모두 놓는다(다섯 백엔드가 같다 —
         *          DX12 만 번호를 남겨 늦은 해제가 다시 발급된 번호를 놓았다). 텍스처 주인이 아닌 쪽은 번호를 해제하지 않고 파괴에 맡긴다.
         */
        RHITextureSRVIndex registerBindlessTexture( RHITextureHandle texture );
        /**
         * @brief 산 텍스처 번호 @p index 가 @p texture 를 가리키게 합니다. 번호는 그대로다(감사 R-6 — 밉 올리기 · 내리기 · 크기 변경 · 핫 리로드가 머티리얼을 다시 묶지 않는다).
         * @details 조건은 등록과 같다(첫 업로드가 끝난 Texture2D, 병렬 기록 밖). 번호와 주인별 번호 목록의 자리만 옮기고 옛 텍스처는 부르는 쪽이 부순다(그 파괴는 이 번호를 놓지 않는다).
         *          에뮬레이션(DX11 · GL · WebGPU)은 기록 때 번호를 자원으로 풀므로 등록표 값만 바꾼다. 네이티브 bindless(DX12 · Vulkan)는 진행 중 프레임이 읽는
         *          디스크립터를 덮지 않도록 링 슬롯마다의 사본에 그 슬롯의 차례에 쓴다(`RHIDescriptorRingMirror`) — 늦어도 다음 프레임부터 보인다.
         *          언리얼 `RHIUpdateTextureReference` · Godot `texture_replace` 자리다.
         * @return 산 번호가 아니거나 텍스처가 조건에 맞지 않으면 false 이고 아무것도 바꾸지 않는다.
         */
        [[nodiscard]] bool rebindBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture );
        /**
         * @brief 살아 있는 텍스처의 첫 업로드가 끝나 등록 · 샘플해도 되는지 묻습니다(전송한 적이 없으면 true, 없는 핸들이면 false). 오류를 남기지 않습니다.
         * @details 받은 핸들의 내력을 모르는 쪽(에디터 UI 가 패널에서 받는 텍스처)이 등록 전에 묻는다 — 끝날 때까지 그 텍스처를 그리지 않고 다음 프레임에 다시 묻는다.
         *          예전에는 "넘기는 쪽이 첫 업로드를 끝낸 것만 넘긴다" 는 약속뿐이라 창 실행의 체인에서 가끔 `RHI.RegisterBeforeTransferDone` 가 났다.
         */
        [[nodiscard]] bool isTextureReadyToSample( RHITextureHandle texture ) const;

        /**
         * @brief registerBindlessTexture 가 발급한 텍스처 SRV 인덱스를 해제합니다.
         * @details 버퍼 인덱스를 여기에 넘기거나 텍스처 인덱스를 unregisterBindlessResource 에 넘기면
         *          안 된다. 후자는 실제로 사고가 난 적이 있다. 트랜지언트 텍스처 SRV 0, 1, 2 가 버퍼
         *          프리리스트로 들어가 살아 있는 엔진 상수 버퍼 슬롯 0, 1, 2 를 빈 것으로 만들었고, 다음에
         *          등록된 인스턴스 구조 버퍼가 슬롯 2 를 차지해 Vulkan set 0 에 STORAGE 세트가 바인딩되었다.
         *          텍스처 해제는 등록을 스스로 정리하므로 파괴 직전이라면 이 호출은 생략해도 된다.
         */
        void unregisterBindlessTexture( RHITextureSRVIndex index );

        /** @brief Bindless 테이블에 버퍼를 등록하고 인덱스를 발급합니다. */
        RHIBufferSRVIndex registerBindlessBufferSRV( RHIBufferHandle buffer );
        /**
         * @brief 상수 버퍼 페이지의 구간 하나를 상수 버퍼로 등록합니다(감사 R-4). 셰이더는 버퍼 하나를 등록한 것과 같은 상수 버퍼를 읽는다.
         * @details DX12 루트 CBV 주소 + 오프셋, Vulkan 디스크립터 offset · range, GL `glBindBufferRange`, WebGPU 바인딩 오프셋, DX11 `*SetConstantBuffers1`.
         *          해제는 `unregisterBindlessResource` 이고, 페이지를 부수면 그 구간 번호가 모두 함께 놓인다.
         */
        RHIBufferSRVIndex registerBindlessBufferSRV( const RHIBufferSlice& slice );

        /**
         * @brief registerBindlessBufferSRV 가 발급한 버퍼 인덱스를 해제합니다.
         * @details 이미 비어 있는 슬롯(다른 종류의 인덱스, 이중 해제)은 프리리스트에 다시 넣지 않는다.
         *          한 번이라도 넣으면 같은 인덱스가 두 리소스에 발급되어 조용히 엉뚱한 버퍼가 바인딩된다.
         */
        void unregisterBindlessResource( RHIBufferSRVIndex index );

        /** @brief bindless UAV 를 등록하고 인덱스를 발급합니다. */
        RHIUnorderedAccessIndex registerBindlessBufferUAV( RHIBufferHandle buffer );

        /**
         * @brief 텍스처(생성 시 _bIsUnorderedAccess)를 컴퓨트 RW 텍스처로 등록하고 인덱스를 발급합니다.
         * @details DX12 와 Vulkan 은 RW 텍스처 배열(g_SwBindlessRWTexture2D)의 원소 인덱스라 셰이더가 그 값으로 고른다(루트 상수 등으로 넘긴다).
         *          DX11 과 GL 은 bindComputeUAV( index, shaderslot::kComputeTextureUAV0 + 서수 ) 로 슬롯에 바인딩하고 셰이더는 서수를 쓴다.
         *          해제는 unregisterBindlessUAV 이고, 버퍼 UAV 와 같은 인덱스 공간을 쓴다.
         */
        RHIUnorderedAccessIndex registerBindlessTextureUAV( RHITextureHandle texture );

        /** @brief bindless UAV 등록을 해제합니다. */
        void unregisterBindlessUAV( RHIUnorderedAccessIndex index );

    protected:
        // ------------------------------------------------------------------------------
        // 자원 생성: 백엔드 구현. 부르는 쪽은 키를 받는 공개 판이다(`RHIResourceCreateKey`, 설명도 거기 있다). 크기 · 모양 · 형식 검사는 거기서 했다
        // ------------------------------------------------------------------------------
        /**
         * @brief 버퍼를 만듭니다. 백엔드는 종류(`RHIBufferDesc::_type`)를 switch 로 가른다(언리얼 `FDynamicRHI::RHICreateBuffer` 도 서술 하나를 받는 가상 하나다).
         * @details 입구가 검사한 서술만 온다. `Vertex` · `Index` 는 복사 정렬로 늘린 크기와 끝을 0 으로 채운 내용이, `GPUVertex` · `GPUIndex` 는 늘린 크기가 온다.
         *          `ConstantPage` 는 그 종류로 오고, 입구가 만든 뒤 `Constant` 로 적는다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        virtual RHIBufferHandle createBufferNative( const RHIBufferDesc& desc ) = 0;
        /**
         * @brief 방금 만든 `Structured` 버퍼 @p buffer 에 서술의 처음 내용을 올리고 그 버퍼를 돌려줍니다. 내용이 없거나 버퍼가 0 이면 그대로 돌려준다.
         * @details 생성 때 내용을 받지 않는 백엔드가 쓴다. 첫 내용 갱신이 종류를 보므로 입구의 `trackCreated` 보다 먼저 종류를 적는다.
         */
        RHIBufferHandle uploadInitialContent( RHIBufferHandle buffer, const RHIBufferDesc& desc );
        /**
         * @brief 첫 내용 올리기의 끝입니다. @p bUploaded 면 @p buffer 를, 아니면 @p pCaller 로 `RHI.BufferInitialContentFailed` 를 남기고 버퍼를 놓은 뒤 0 을 돌려준다.
         * @details 내용이 정해지지 않은 버퍼를 성공으로 내주지 않는다. 아직 추적 전이라 공용 해제 한 길(`releaseHandle`)로 놓는다(추적기는 모르는 키의 해제를 건너뛴다).
         *          `uploadInitialContent` 와 DX12 · Vulkan 의 기기 로컬 정점 · 인덱스 버퍼가 부른다.
         */
        RHIBufferHandle releaseIfUploadFailed( RHIBufferHandle buffer, bool bUploaded, uint32 sizeBytes, const utf8* pCaller );
        /**
         * @brief 방금 만든 버퍼의 할당 바이트입니다(추적기 — 모르면 `kRHIMemoryUnknownBytes`). 추적은 입구가 하므로 백엔드가 빠뜨릴 수 없다.
         * @details 기본은 `findBufferAccessBytesNative` 다(상수 버퍼 칸이 하나인 백엔드). 링 상수 버퍼로 칸이 여럿인 백엔드(DX12 · Vulkan)는 재정의한다.
         */
        [[nodiscard]] virtual uint64 findAllocationBytesNative( RHIBufferHandle buffer ) const;
        /** @brief 방금 @p desc 로 만든 텍스처의 할당 바이트입니다. 기본은 서술로 계산한 크기다(`RHIMemorySizeBasis::Logical`). 할당 크기를 물을 API 가 있는 백엔드가 재정의한다. */
        [[nodiscard]] virtual uint64 findAllocationBytesNative( RHITextureHandle texture, const RHITextureDesc& desc ) const;
        [[nodiscard]] virtual bool   readReadbackBufferNative( RHIBufferHandle readback, uint32 sizeBytes, void* pDestination ) = 0;
        [[nodiscard]] FUNCTION( TestCallable )
        virtual RHITextureHandle createTextureNative( const RHITextureDesc& desc ) = 0;
        /** @brief 네이티브 객체에 디버그 이름을 붙입니다. 진단용이라 수단이 없는 백엔드는 할 일이 없다. */
        virtual void                                   setTextureDebugNameNative( RHITextureHandle /*texture*/, const utf8* /*pName*/ ) {}
        [[nodiscard]] virtual RHITextureAllocationInfo getTextureAllocationInfoNative( const RHITextureDesc& /*desc*/ ) const { return {}; }
        [[nodiscard]] virtual RHITransientHeapHandle   createTransientHeapNative( uint64 /*sizeBytes*/ ) { return nullptr; }

        // ------------------------------------------------------------------------------
        // bindless — 백엔드 구현. 부르는 쪽은 공통 입구이고, 감시 · 핸들 · 형태 검사는 거기서 했다. 무효 번호 · false 는 "표가 찼거나 뷰를 만들지 못했다"(등록) · "산 번호가 아니다"(해제 · 다시 묶기)다
        // ------------------------------------------------------------------------------
        /** @brief `describeTexture` 의 백엔드 몸통입니다. 모르는 핸들이면 false 입니다(로그는 입구가 남긴다). 상태를 바꾸지 않는다(기록 중에도 불린다). */
        [[nodiscard]] virtual bool                    describeTextureNative( RHITextureHandle texture, RHITextureInfo& outInfo ) const            = 0;
        [[nodiscard]] virtual RHITextureSRVIndex      registerBindlessTextureNative( RHITextureHandle texture )                                   = 0;
        [[nodiscard]] virtual bool                    rebindBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture )           = 0;
        [[nodiscard]] virtual RHITextureSRVIndex      reserveBindlessTextureIndexNative()                                                         = 0;
        [[nodiscard]] virtual bool                    activateReservedBindlessTextureNative( RHITextureSRVIndex index, RHITextureHandle texture ) = 0;
        [[nodiscard]] virtual bool                    unregisterBindlessTextureNative( RHITextureSRVIndex index )                                 = 0;
        [[nodiscard]] virtual RHIBufferSRVIndex       registerBindlessBufferSRVNative( RHIBufferHandle buffer )                                   = 0;
        [[nodiscard]] virtual RHIBufferSRVIndex       registerBindlessBufferSRVNative( const RHIBufferSlice& slice )                              = 0;
        [[nodiscard]] virtual bool                    unregisterBindlessResourceNative( RHIBufferSRVIndex index )                                 = 0;
        [[nodiscard]] virtual RHIUnorderedAccessIndex registerBindlessBufferUAVNative( RHIBufferHandle buffer )                                   = 0;
        [[nodiscard]] virtual RHIUnorderedAccessIndex registerBindlessTextureUAVNative( RHITextureHandle texture )                                = 0;
        [[nodiscard]] virtual bool                    unregisterBindlessUAVNative( RHIUnorderedAccessIndex index )                                = 0;

        // ------------------------------------------------------------------------------
        // 버퍼 쓰기 — 백엔드 구현. 부르는 쪽은 공통 입구(키를 받는 `writeConstantBufferSlice` · `updateBufferRegions`)이고, 순서 · 범위 검사는 거기서 했다.
        // 인자는 검사를 지나야만 생기는 형식이라 백엔드는 범위를 다시 보지 않고, 빈 값은 받지 않는다
        // ------------------------------------------------------------------------------
        /** @brief `findBufferAccessBytes` 의 백엔드 몸통입니다. 어느 스레드에서든 불린다(쓰기 입구와 같은 스레드). */
        [[nodiscard]] virtual uint64 findBufferAccessBytesNative( RHIBufferHandle buffer ) const          = 0;
        virtual void                 writeConstantBufferSliceNative( const RHICheckedBufferWrite& write ) = 0;
        /** @brief `updateBufferRegions` 의 백엔드 몸통입니다. 스테이징을 못 얻으면 `Busy`, 장치 · 핸들이 없으면 `Rejected` 이고 둘 다 아무것도 쓰지 않는다. */
        [[nodiscard]] virtual RHISubmitResult updateBufferRegionsNative( const RHICheckedBufferRegions& regions ) = 0;
        /**
         * @brief `fillBufferRegions` 의 백엔드 몸통입니다. 채울 바이트는 0 이 아니다. 기본은 임시 배열에 채워 `updateBufferRegionsNative` 로 냅니다. 업로드 메모리를 매핑해 두는 백엔드만 재정의합니다(예약 → 채움 → 확정).
         * @details 재정의하면: 채우는 동안 잠금을 놓는다. 예약한 업로드 메모리(힙 · 버퍼)는 번호로 다시 찾지 않고 값으로 쥔다(그사이 커지면 칸의 것이 바뀐다). 확정은 예약과 같은
         *          펜스 구간이어야 하고 아니면 `Busy` 다.
         */
        [[nodiscard]] virtual RHISubmitResult fillBufferNative( const RHICheckedBufferFill& write );
        /// @brief 이 크기 이상의 갱신은 `fillFromRegions` 로 냅니다. 스테이징 복사는 렌더 스레드 하나로 4 GB/s 쯤이라(인스턴스 1 만 개에 524 us) 이보다 작으면 나누는 비용(7~34 us)에 견줘 남는 것이 없다.
        static constexpr uint64 kParallelUploadBytes = 256u * 1024u;
        /**
         * @brief 큰 갱신의 스테이징 복사를 워커에 나눠 냅니다. 같은 조각을 채우기(`fillBufferNative`)로 바꿔 내므로 기록되는 복사 명령 · 배리어는 그대로다.
         * @details `fillBufferNative` 를 재정의한 백엔드의 `updateBufferRegionsNative` 만, 잠금을 쥐지 않고 부른다. 기본 채우기는 임시 배열을 거쳐 `updateBufferRegionsNative` 로 돌아온다.
         */
        [[nodiscard]] RHISubmitResult fillFromRegions( const RHICheckedBufferRegions& regions );

        // ------------------------------------------------------------------------------
        // 텍스처 전송 — 백엔드 구현. 부르는 쪽은 공통 입구(`submitTextureUpload` · `submitTextureRegionUpload` · `submitTextureReadback`)이고, 순서 검사는 거기서 했다.
        // 인자는 검사(업로드: 형식 · 면 · 밉 · 행 · 데이터 크기, 되읽기: 밉 · 면 · 형식 · 결과 배치)를 지나야만 생기는 형식이라 백엔드는 그것을 다시 보지 않는다
        // ------------------------------------------------------------------------------
        /**
         * @brief 텍스처 전송을 지금 낼 수 있는지입니다. 장치 · 큐가 없거나 잃었으면 false 이고, 공통 입구가 로그를 남기고 거절한다.
         * @details 잃은 장치에 전송을 받아 주면 끝나지 않아 스테이징 예산이 돌아오지 않고 호출자가 끝없이 기다린다(계약 2). DX 는 여기서 장치 제거를 능동으로 확인한다(`pollDeviceLost`).
         */
        [[nodiscard]] virtual bool              pollTextureTransferReadyNative()                                               = 0;
        [[nodiscard]] virtual RHITransferSubmit submitTextureUploadNative( const RHICheckedTextureUpload& upload )             = 0;
        [[nodiscard]] virtual RHITransferSubmit submitTextureRegionUploadNative( const RHICheckedTextureRegionUpload& upload ) = 0;
        [[nodiscard]] virtual RHITransferSubmit submitTextureReadbackNative( const RHICheckedTextureReadback& readback )       = 0;

        // ------------------------------------------------------------------------------
        // 자원 해제 — 백엔드 구현. 부르는 쪽은 `releaseHandle( 핸들 )` 하나다(종류는 핸들 형식이 고른다).
        // 장치가 해제 시점(렌더 스레드 · 넘긴 프레임 · 끝나지 않은 전송 · 프레임 펜스)과 메모리 추적을 맡고, 백엔드는 표에서 빼고 네이티브 객체를 놓는 일(`RHIReleasedResource`)만 넘긴다.
        // 반환은 "산 핸들이었다" 다 — 거짓이면 이미 놓았거나 모르는 핸들이라 장치가 검사 구성에서 단언한다(같은 핸들 두 번 해제).
        // ------------------------------------------------------------------------------

        /** @brief GPU 버퍼 리소스를 표에서 뺍니다. 그 버퍼의 bindless 번호도 모두 놓는다. */
        [[nodiscard]] virtual bool destroyBufferNative( RHIBufferHandle buffer, RHIReleasedResource& outReleased ) = 0;
        /** @brief GPU 텍스처 리소스를 표에서 뺍니다. 그 텍스처의 bindless 번호도 모두 놓는다. 전송 중이면 그 시리얼을 함께 넘긴다(전송 계약 6). */
        [[nodiscard]] virtual bool destroyTextureNative( RHITextureHandle texture, RHIReleasedResource& outReleased ) = 0;
        /** @brief 파이프라인 상태 객체를 표에서 뺍니다. */
        [[nodiscard]] virtual bool destroyPipelineStateNative( RHIPipelineStateHandle pso, RHIReleasedResource& outReleased ) = 0;
        /** @brief 힙 핸들을 놓습니다. 그 위에 놓인 텍스처는 각자 힙을 붙들므로(텍스처 파괴가 끝날 때까지) 텍스처보다 먼저 불러도 된다. 힙이 없는 백엔드는 핸들을 내지 않는다. */
        [[nodiscard]] virtual bool destroyTransientHeapNative( RHITransientHeapHandle /*heap*/ ) { return false; }

        /**
         * @brief 백엔드의 그래픽스 PSO 생성입니다 — 부르는 쪽은 `createPipelineState` 를 쓴다(컴파일 시계).
         * @param desc   렌더 상태 · RT 형식 · 정점 형식을 읽는다. 셰이더 경로는 라벨 · 로그에만 쓴다(컴파일하지 않는다).
         * @param stages 앞단이 컴파일한 스테이지 바이트코드와 판정(픽셀 스테이지 유무 · RT 수 · 선택 스테이지 · 정점 속성 마스크)입니다.
         */
        [[nodiscard]] virtual RHIPipelineStateHandle createPipelineStateNative( const RHIPipelineStateDesc& desc, const RHICompiledGraphicsStages& stages ) = 0;

        /** @brief 백엔드의 컴퓨트 PSO 생성입니다 — 부르는 쪽은 `createComputePipelineState` 를 쓴다(컴파일 시계). @p label 은 셰이더 경로(라벨 · 로그)입니다. */
        [[nodiscard]] virtual RHIPipelineStateHandle createComputePipelineStateNative( const RHICompiledShaderStage& computeStage, string_view label ) = 0;

        /**
         * @brief 자원 공통 입구가 읽을 셰이더 형식과 기동 능력을 적습니다. `initialize` 가 백엔드 초기화 뒤 한 번 부르고, `initialize` 를 부르지 않는 테스트 가짜가 직접 부른다.
         * @details 묶기 전의 PSO 생성은 오류다. 묶기 전의 버퍼 갱신 · 텍스처 전송(백엔드 기동)은 프레임이 없어 볼 순서가 없고, 메모리 추적 · 예산 셈도 하지 않는다.
         */
        void bindResourceFront( RHIBackend shaderTargetFormat, const RHICapabilities& startupCapabilities );
        /** @brief 버퍼 @p buffer 의 종류를 적습니다. 생성 입구(`trackCreated`)가 부르고, 입구를 거치지 않고 핸들을 내는 테스트 가짜도 부른다(핸들 0 은 적지 않는다). */
        void recordBufferType( RHIBufferHandle buffer, RHIBufferType type );
        /**
         * @brief 이 장치가 GPU 브레드크럼(패스 표지 · Vulkan 체크포인트)을 켰는지입니다 — `initialize` 가 백엔드를 부르기 전에 한 번 정한다(EngineConfig `_rhi._gpuBreadcrumbs`, `-rhi-breadcrumbs`).
         * @details 체크포인트 확장은 장치를 만들기 전에만 켤 수 있어 기동 값이다 — 실행 중에 바꾸는 길이 없다. 장치가 실제로 표지를 쓰는지는 `RHICapabilities::_bGPUBreadcrumbs` 다.
         */
        bool                isGPUBreadcrumbsEnabled() const { return _bGPUBreadcrumbs; }
        RHISurfaceTransform getForcedSurfaceTransform() const { return _forcedSurfaceTransform; }
        /** @brief 해제 큐에서 아직 불리지 않은 해제 · 통지 수입니다(전송을 기다리는 해제는 그 전송이 끝난 뒤부터 센다). `waitIdle` 과 `shutdown` 뒤에는 0 이어야 합니다(`shutdown` 이 단언한다). */
        FUNCTION( TestCallable )
        uint32 getPendingReleaseCount() const { return _releaseQueue.getPendingReleaseCount(); }

    public:
        /**
         * @brief 디바이스가 소유한 프레임 스트림에 기록하는 컨텍스트입니다.
         * @details beginFrame/endFrame 이 여는 디바이스 커맨드 리스트(버퍼)에 그대로 기록한다.
         *          RenderThread 가 백버퍼 렌더 패스를 여는 경로가 이것이다. 패스별 기록은 자기
         *          네이티브 버퍼를 소유하는 IRHICommandList 가 따로 한다. 프레임 스트림은 디바이스마다 하나다.
         */
        virtual IRHICommandContext* getFrameStreamContext() = 0;

        /** @brief 현재 RHI 백엔드 종류를 반환합니다. */
        virtual RHIBackend getBackendType() const = 0;

        /**
         * @brief 셰이더가 디스크립터 인덱스로 텍스처를 샘플링할 수 있는지 반환합니다(DX12 텍스처 배열 테이블, Vulkan 디스크립터 인덱싱).
         * @note false 면 CPU 가 그 인덱스로 슬롯을 바인딩해야 합니다(DX11, GL 에뮬레이션).
         */
        virtual bool supportsNativeBindlessSampling() const { return false; }

        /**
         * @brief @p index 가 @p space 에서 지금 살아 있는 리소스를 가리키면 true 입니다(진단 질의 — 셰이더에 넘기는 번호를 받는 쪽(`IShaderResourceSink`)이 묻는다).
         * @details 해제했거나(해제 대기 포함) 발급한 적 없는 번호, 다른 종류(텍스처 자리에 버퍼)를 가리키는 번호는 false 다.
         *          셰이더에 그 번호를 넘기면 DX12 · Vulkan 은 무효 디스크립터를 읽어 디바이스를 잃을 수 있다. 런타임은 생존 판정(등록 표 읽기)만 답하고,
         *          언제 묻고 무엇을 남기는지는 묻는 쪽이 정한다. `kInvalidDescriptorIndex` 는 묻지 않는다.
         *          병렬 기록 스레드에서 불러도 된다(등록 표를 읽기 잠금으로 읽는다). 등록 표가 없는 디바이스(테스트 목)는 늘 true 다.
         */
        virtual bool isBindlessIndexLive( RHIViewableType /*space*/, RHIDescriptorIndex /*index*/ ) const { return true; }
        /**
         * @brief 셰이더 메시지 링(`GPUMessageChannel`)의 쓰기 번호입니다. 무효면 링이 없다. 컨텍스트가 PSO 를 걸 때마다 두 단계의 `kGPUMessageUAV` 칸에 건다.
         * @details 패스마다 링을 걸면 거는 것을 빠뜨린 패스의 메시지가 조용히 사라진다. 한 곳에서 걸어 어느 셰이더든 메시지를 쓸 수 있게 한다.
         *          렌더러가 여럿이면 렌더 스레드가 프레임 기록 앞에 그 렌더러의 링으로 바꾼다. 병렬 기록 스레드는 기록 구간 안에서 읽기만 한다.
         */
        RHIUnorderedAccessIndex getGPUMessageUAV() const { return _gpuMessageUAV; }
        void                    setGPUMessageUAV( RHIUnorderedAccessIndex index ) { _gpuMessageUAV = index; }

        // ------------------------------------------------------------------------------
        // 컨텍스트 스레드 바인딩 — DX11 즉시 컨텍스트와 OpenGL(wgl/egl MakeCurrent)만 덮는다. DX12 · Vulkan · WebGPU 는 컨텍스트가 스레드에 묶이지 않아 기본값이다.
        // 렌더 스레드 진입 · 이탈에서 한 번씩 부르는 일이라 가상 하나로 둔다(언리얼 `FDynamicRHI::RHIAcquireThreadOwnership` 자리).
        // ------------------------------------------------------------------------------
        /**
         * @brief 드로우와 Present 컨텍스트를 소유 스레드 하나에서만 써야 하면 true 를 반환합니다(DX11 · OpenGL).
         * @details true 인 디바이스만 `bindGraphicsContext` · `unbindGraphicsContext` 에 할 일이 있다.
         */
        virtual bool needsExclusiveContextThread() const { return false; }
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
        /** @brief GPU 대기 하나의 제한 시간입니다(`EngineConfig::_rhi._gpuWaitTimeout`). 펜스 대기(`waitForGPU`)와 동기 전송(`RHITransferUtil`)이 함께 쓴다. */
        Duration getGPUWaitTimeout() const { return _gpuWaitTimeout; }

        // ------------------------------------------------------------------------------
        // 3) 네이티브 핸들: 디바이스, 컨텍스트, 스왑체인, 큐
        // ------------------------------------------------------------------------------
        // 아래 셋(`withNativeContext` · `queryNativeHandles` · `tryGetNativeTexturePointer`)은 엔진 안에 호출처가 없어도 지우지 않는다 — 외부 SDK(업스케일러 · 캡처 · 비디오)를 붙이는 창구다(언리얼의 네이티브 리소스 접근, 유니티 `GetNativeTexturePtr`).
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
        /**
         * @brief 실제로 채택된 VSync 값입니다. `setVSync` 값을 먼저 적용하고, `initialize` 때 CLI `-vsync` 가 있으면 그 값으로 덮어씁니다.
         * @details 프레젠트 경로가 읽어야 하는 값이 이것이다. 주의: `endFrame` 의 vsync 인자를 상수로 박으면 설정도
         *          CLI 도 효과가 없어 프레임이 모니터 주사율에 묶인다.
         */
        bool isVSyncEnabled() const { return _bVSync; }
        /**
         * @brief VSync 를 정합니다. 입구는 이것 하나다. `initialize` 전이면 값만 적고(스왑체인을 만들 때 쓴다), 뒤면 백엔드 훅(`applyVSyncInternal`)까지 부릅니다.
         * @details 실행 중에는 렌더 스레드가 멈춘 상태에서만 부릅니다(`RenderThread::waitIdle` 뒤이며 리사이즈와 같은 규칙입니다).
         *          다음 `endFrame` 부터 새 값으로 프레젠트한다. DXGI 스왑체인은 티어링을 지원하면 항상 티어링을 허용하도록 만들어 두므로 다시 만들지
         *          않는다. Vulkan 은 present 모드가 바뀌므로 다음 `beginFrame` 에서 스왑체인을 다시 만든다.
         */
        void setVSync( bool bVSync );

        /**
         * @brief 창 하나에 스왑체인을 더 만듭니다(에디터 플로팅 창). 메인 창의 스왑체인은 `initialize` 가 만든다. 실패하면 이유를 남기고 nullptr 입니다.
         * @details 언리얼 `RHICreateViewport` 자리다. 그리기는 `RHIRenderPassInfo::_pSwapChain` 으로 고르고, 그 프레임의 `endFrame` 이 함께 표시한다.
         *          부른 스레드가 다 지을 때까지 선다. 게임 스레드가 서지 않는 길은 둘이다 — 전용 스레드의 `buildSwapChain` · `attachSwapChain`, 렌더 스레드의 명령(`RenderThread::enqueueCommand`).
         *          생성은 렌더 스레드만 비우고(`flushRenderThread`), 크기 변경 · 파괴는 GPU 까지 비운 뒤에 한다(`waitIdle` — 옛 버퍼를 놓는다). 렌더 스레드가 프레임마다 스왑체인을 읽기
         *          때문이다. 셋 다 게임 스레드나 렌더 스레드의 프레임 사이에서 부른다(렌더 스레드 자신은 비울 것이 없다).
         *          @p desc 의 창 핸들 · 디스플레이 · 표면 종류 · 크기를 읽는다. 버퍼 수 · 포맷 · VSync 는 메인 창과 같은 값을 쓴다(같은 렌더 패스 · 파이프라인을 쓴다).
         */
        [[nodiscard]] IRHISwapChain* createSwapChain( const RHISwapChainDesc& desc );
        /**
         * @brief @p desc 의 창 스왑체인을 이 스레드에서 짓기만 합니다(능력 `_bThreadSafeSwapChainCreation` 인 장치만). 실패하면 이유를 남기고 nullptr 입니다.
         * @details OS 가 스왑체인을 만드는 데 수십 ms 가 걸려(DX12 실측 54 ms) 창을 띄운 게임 스레드가 서지 않게 전용 스레드에서 부른다. 렌더 스레드도 비우지 않는다 — 지은 것은
         *          `attachSwapChain` 까지 이 장치의 목록에 없다. @p desc 는 게임 스레드가 `makeWindowSwapChainDesc` 로 채운다.
         *          창 메시지를 도는 스레드가 이 호출을 기다리면 그동안 보낸 메시지를 처리해야 한다(`WindowMessageWait` — 드라이버가 그 창에 `SendMessage` 할 수 있다).
         */
        [[nodiscard]] unique_ptr<IRHISwapChain> buildSwapChain( const RHISwapChainDesc& desc );
        /** @brief `buildSwapChain` 이 지은 것을 장치가 넘겨받습니다(게임 스레드. 렌더 스레드가 도는 동안 불러도 된다). 그 뒤로 `createSwapChain` 이 만든 것과 같습니다. */
        [[nodiscard]] IRHISwapChain* attachSwapChain( unique_ptr<IRHISwapChain> pSwapChain );
        /** @brief 창 핸들 · 크기를 적은 @p desc 에 다른 창이 메인 창에서 따르는 값(UI 포맷 · SDR · VSync)을 채웁니다. 게임 스레드에서 부릅니다. */
        [[nodiscard]] RHISwapChainDesc makeWindowSwapChainDesc( const RHISwapChainDesc& desc ) const;
        /**
         * @brief 주 창의 네이티브 표면을 잃었습니다(Android 의 onPause · 창 파괴 — `WindowLifecycleEvent::SurfaceLost`). 렌더 스레드를 비운 뒤 백엔드가 스왑체인 · 표면을 놓습니다.
         * @details 데스크톱 표면은 사라지지 않아 백엔드 기본은 아무것도 하지 않는다. 장치 · 자원은 그대로다 — 언리얼 Android 의 `FAndroidWindow` 표면 교체와 같은 자리다(기억).
         */
        void releaseSurface();
        /**
         * @brief 디스크 파이프라인 캐시를 지금 씁니다(앱이 배경으로 갈 때 — `WindowLifecycleEvent::AppSuspended`). 렌더 스레드를 비운 뒤 부른 스레드에서 쓰고 캐시는 열어 둡니다.
         * @details 배경의 프로세스는 통보 없이 죽을 수 있어 종료 저장을 기대할 수 없다. 디스크 캐시가 없는 백엔드는 아무것도 하지 않는다.
         */
        void savePipelineCache();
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
        [[nodiscard]] bool prepareSwapChainImage( IRHISwapChain& swapChain )
        {
            assumeRenderThreadRole();
            return prepareSwapChainImageInternal( swapChain );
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
         *
         *          이 구간에서 시작한(`beginCommandList`) 리스트는 자원 상태도 공유하지 않는다. 제 사본에서 배리어를 만들고 `executeCommandList` 가 제출 순서대로 레코드에 옮긴다
         *          (`RHIListTrackedState` — DX12 · Vulkan). 그래서 기록 순서와 상관없이 같은 배리어가 나온다.
         * @note 이 플래그는 그 규칙을 감시하기 위한 것이다. 디버그 빌드에서 규칙이 깨지면
         *       백엔드가 로그로 알린다. 규칙이 조용히 무너지는 것을 막는 것이 목적이다.
         * @note 값의 출처는 `RenderGraph::executeParallel` 이다. 백엔드는 MODULE DLL 로 따로
         *       빌드되므로 전역 변수를 export 하지 않는다. 정책은 Engine, 메커니즘은 디바이스가 맡는다.
         */
        void setParallelRecording( bool bEnable ) { _bParallelRecording.store( bEnable, std::memory_order_relaxed ); }
        /** @brief 지금 병렬 기록 구간인지입니다. 이 구간에서는 버퍼 생성 · bindless 등록이 멈춤 오류다(`setParallelRecording`). 기록 중에 늘어나는 풀(`EngineConstantRing`)이 늘려도 되는지 가른다. */
        bool isParallelRecording() const { return _bParallelRecording.load( std::memory_order_relaxed ); }

        /**
         * @class ScopedPassRecording
         * @brief 렌더 스레드가 렌더 그래프(패스 몸통)를 기록하는 구간입니다. 겹치지 않는다.
         * @details 구간을 연 스레드를 적는다. 그 스레드의 버퍼 갱신과 텍스처 다시 쓰기는 배포 구성에서도 거절된다(`routeBufferUpload` · `acceptTextureUpload`).
         *          업로드 구간(`RHIUploadPhase`)이 열린 채로 이 구간을 열면 개발 구성에서 멈춘다. 패스 람다가 토큰을 참조로 잡아 그래프 실행까지 끌고 가는 길이다.
         */
        class ScopedPassRecording
        {
        public:
            explicit ScopedPassRecording( IRHIDevice& device )
                : _device{ device }
            {
#if defined( SW_DO_CHECKS )
                SW_ASSERT( _device._openUploadPhaseCount == 0 );
#endif
                _device._passRecordingThreadID.store( ThreadUtil::getCurrentThreadID(), std::memory_order_relaxed );
            }
            ~ScopedPassRecording() { _device._passRecordingThreadID.store( thread::id{}, std::memory_order_relaxed ); }
            ScopedPassRecording( const ScopedPassRecording& )            = delete;
            ScopedPassRecording& operator=( const ScopedPassRecording& ) = delete;

        private:
            IRHIDevice& _device;
        };

        /** @brief 버퍼 갱신 하나가 갈 길입니다(`routeBufferUpload`). */
        ENUM()
        enum class BufferUploadRoute : uint8
        {
            Record, ///< 부른 스레드가 지금 기록한다(렌더 스레드의 패스 밖, 또는 렌더 스레드가 없는 실행)
            Queue,  ///< 렌더 스레드 밖이다. 원본을 복사해 큐에 넣고 다음 `beginFrame` 이 기록한다
            Reject, ///< 렌더 그래프를 기록하는 스레드다. 쓰지 않는다
        };
        /** @brief 이번 프레임의 업로드 예산을 다 썼는지입니다. 참이면 미룰 수 있는 업로드는 다음 프레임에 낸다. */
        [[nodiscard]] bool isUploadBudgetSpent() const { return _uploadBudget.isSpent(); }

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
         * @brief 장치 제거 API 가 없는 백엔드(DX11 · GL · Vulkan)의 `debugRemoveDevice` 몸통입니다. 손실을 처음 본 뒤의 상태로 표시하고 경고를 남긴다.
         * @param bHasDevice 장치가 있는지입니다. 없으면 아무것도 하지 않고 false 입니다.
         */
        [[nodiscard]] bool simulateDeviceLost( bool bHasDevice );
        /**
         * @brief 백엔드의 실제 GPU 대기입니다. 낸 일(프레임 · 전송)이 모두 끝난 것을 확인했으면 true, 모르면(잃은 장치 · 시간 초과) false 입니다.
         * @details `waitForGPUIdle` · `waitForGPUIdleAtShutdown` 만 부른다 — 해제 큐는 그 답으로 장치가 비운다(백엔드가 비우면 확인하지 못한 대기도 `Completed` 로 알리는 곳이 생긴다).
         */
        [[nodiscard]] virtual bool waitIdleInternal() = 0;
        /** @brief GPU 를 기다리고 해제 큐를 비웁니다 — 확인했으면 남은 통지는 `Completed`, 아니면 `Abandoned` 입니다. `waitIdle` 과 프레임 안의 백엔드 대기가 부른다. */
        void waitForGPUIdle();
        /** @brief 끝난 프레임(`_frameFenceRing` 의 워터마크)까지의 해제 · 통지를 부릅니다(렌더 스레드). */
        void releaseCompletedFrames() { _releaseQueue.releaseCompleted( _frameFenceRing.getCompletedSerial() ); }
        /** @brief 끝난 전송(`_transferSerials` 의 워터마크)을 기다리던 해제를 다음 프레임 펜스로 넘깁니다(어느 스레드든). */
        void releaseCompletedTransfers() { _transferReleaseQueue.releaseCompleted( _transferSerials.getWatermark() ); }
        /** @brief 업로드 하나를 복사 큐에 냈다고 셉니다(감시 값 `RHI.CopyQueueSubmits`). 백엔드의 전송 제출이 부른다. */
        void recordCopyQueueSubmit() { _copyQueueSubmitCount.add(); }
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
        virtual void endFrameInternal( bool bVsync, bool bPresent ) = 0;

        /**
         * @brief 동시에 기록할 리스트가 @p recordedListCount 개일 때 모자라는 여유 네이티브 리스트 수입니다. 리스트를 풀에서 빌려 주는 백엔드(DX12 · Vulkan)만 재정의합니다.
         * @details 리스트 하나를 내는 데 네이티브 리스트가 몇 개 드는지는 백엔드가 안다. `beginFrame` 이 렌더 스레드에서 부르므로 세기만 한다.
         */
        [[nodiscard]] virtual uint32 countMissingSpareCommandListsInternal( uint32 /*recordedListCount*/ ) const { return 0; }
        /** @brief 여유 네이티브 리스트를 @p listCount 개 만들어 풀에 넣습니다. 배경 워커에서 불리고, 그동안 렌더 스레드와 기록 워커가 같은 풀에서 빌립니다. */
        virtual void createSpareCommandListsInternal( uint32 /*listCount*/ ) {}

        /** @brief 렌더 스레드 역할의 소유자가 바뀌었습니다(`setRenderThreadFlush`). 자기 역할을 따로 든 백엔드 부품(스왑체인)이 같은 소유자로 맞춥니다. 빈 id 면 풀렸다. */
        virtual void onRenderThreadRoleChanged( thread::id /*owner*/ ) {}

        /**
         * @brief `createSwapChain` · `buildSwapChain` 의 백엔드 훅입니다. 짓기만 하고 목록에 올리지 않습니다. GPU 는 앞 프레임을 그리는 중일 수 있습니다.
         * @details 능력 `_bThreadSafeSwapChainCreation` 이 거짓인 백엔드는 렌더 스레드의 프레임 사이나 렌더 스레드가 빈 게임 스레드에서만 불린다. 참인 백엔드는 렌더 스레드가 도는 동안 다른 스레드에서도 불리므로
         *          프레임마다 바뀌는 장치 상태를 읽지 않는다(메인 창에서 따를 값은 @p desc 에 들어 있다).
         */
        [[nodiscard]] virtual unique_ptr<IRHISwapChain> buildSwapChainInternal( const RHISwapChainDesc& desc ) = 0;
        /** @brief `createSwapChain` · `buildSwapChain` 이 함께 쓰는 몸통입니다 — 백엔드 훅을 부르고 실패하면 이유를 남깁니다. */
        [[nodiscard]] unique_ptr<IRHISwapChain> buildAndReportSwapChain( const RHISwapChainDesc& desc );
        /** @brief `attachSwapChain` 의 백엔드 훅입니다. 백엔드가 소유하고 `destroySwapChainInternal` 까지 살립니다. 렌더 스레드가 도는 중일 수 있습니다. */
        [[nodiscard]] virtual IRHISwapChain* attachSwapChainInternal( unique_ptr<IRHISwapChain> pSwapChain ) = 0;
        /** @brief `resizeSwapChain` 의 백엔드 훅입니다. 렌더 스레드와 GPU 는 이미 비었습니다. */
        virtual void resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent ) = 0;
        /** @brief `destroySwapChain` 의 백엔드 훅입니다. 렌더 스레드와 GPU 는 이미 비었습니다. */
        virtual void destroySwapChainInternal( IRHISwapChain& swapChain ) = 0;
        /** @brief `releaseSurface` 의 백엔드 훅입니다. 렌더 스레드는 이미 비었다. 사라지는 표면이 없는 백엔드는 할 일이 없다. */
        virtual void releaseSurfaceInternal() {}
        /** @brief `savePipelineCache` 의 백엔드 훅입니다. 렌더 스레드는 이미 비었다. */
        virtual void savePipelineCacheInternal() {}
        /** @brief `restoreSurface` 의 백엔드 훅입니다. */
        [[nodiscard]] virtual bool restoreSurfaceInternal() { return true; }
        /** @brief `prepareSwapChainImage` 의 백엔드 훅입니다(렌더 스레드, 프레임 안). */
        [[nodiscard]] virtual bool prepareSwapChainImageInternal( IRHISwapChain& swapChain ) = 0;
        /** @brief `executeCommandList` 의 백엔드 몸통입니다. 빈 값(nullptr)은 무시한다. */
        virtual void executeCommandListInternal( IRHICommandList* pCmdList ) = 0;
        /** @brief `submitAsyncCompute` 의 백엔드 몸통입니다. */
        virtual RHIQueueSyncPoint submitAsyncComputeInternal( IRHICommandList* pCmdList );
        /** @brief bindless 등록표의 공간별 점유를 @p out 에 더합니다. 백엔드가 자기 `_bindless._mutex` 아래에서 읽는다. 등록표가 없는 백엔드는 비워 둔다. */
        virtual void collectBindlessOccupancy( RHIBindlessSpaceOccupancy& /*out*/ ) const {}

        /**
         * @brief `initializeInternal` 안에서 단계 하나가 끝났음을 찍습니다(이름은 문자열 상수). `initialize` 가 끝나면 단계별 ms 를 한 줄(`RHI.InitPhasesMs`)로 남긴다.
         * @details 기동의 60% 안팎이 RHI 다(실측). 어느 단계(인스턴스 · 어댑터 · 디바이스 · 스왑체인 · 디스크립터 · 파이프라인 캐시)가 무거운지 보고 비동기화를 정한다.
         */
        void markInitPhase( const utf8* pPhaseName ) { _initPhaseTimings.mark( pPhaseName ); }
        /**
         * @brief 종료 단계 하나가 끝났음을 바로 한 줄(`ShutdownPhaseLog`, 주인 `RHI <백엔드>`)로 남깁니다. 단계의 시간은 앞 줄과의 시각 차이다.
         * @details 초기화처럼 모아서 끝에 적지 않는다 — 종료가 늦은 프로세스는 부모가 시한에 강제로 끝내므로(`NetPlay.DidNotExitWithin`) 끝에 적는 요약은 남지 않는다.
         *          이미 끝난 장치의 두 번째 `shutdown`(백엔드 소멸자)은 적지 않는다.
         */
        void logShutdownPhase( const utf8* pPhaseName ) const;

        /**
         * @brief 프레임 도중 새 세그먼트(`executeCommandList` · 즉시 제출 뒤 이어 기록할 리스트)를 열었는지 봅니다. 못 열었으면 @p pBackend 이름으로 치명 오류로 멈춘다.
         * @details 프레임을 반쯤 버리는 길은 두지 않는다. 버리면 이미 꺼낸 acquire 대기를 아무도 기다리지 않고(Vulkan), 닫은 리스트에 이어 기록하거나 백버퍼를 PRESENT 로 옮기지 못하며(DX12),
         *          버린 세그먼트가 바꾼 상태 추적도 되돌릴 수 없다. Vulkan · DX12 가 같은 규칙으로 이 함수를 부른다.
         */
        static void requireFrameSegment( bool bOpened, const utf8* pBackend );

        /**
         * @brief 이 장치로 기록하는 렌더 스레드와의 연결입니다(`setRenderThreadFlush`). 렌더 스레드를 세우고 풀 때 쓰고 `releaseHandle` · `waitIdle` 이 아무 스레드에서나 읽는다.
         * @details 세울 때는 컨텍스트와 id 를 먼저 쓰고 함수를 release 로 마지막에, 풀 때는 함수를 먼저 지운다. 읽는 쪽은 함수를 acquire 로 먼저 읽는다.
         *          역할(`_renderThread`)은 따로 둔다 — 백엔드의 프레임 상태가 능력 주석으로 그 이름을 든다. 백엔드 모듈이 부르므로 몸통은 모두 인라인이다(안쪽 클래스는 내보내지 않는다).
         */
        class RenderThreadLink final
        {
        public:
            void attach( RenderThreadFlushFunction pfnFlush, void* pContext, thread::id threadID )
            {
                _pContext.store( pContext, std::memory_order_relaxed );
                _threadID.store( threadID, std::memory_order_relaxed );
                _pfnFlush.store( pfnFlush, std::memory_order_release );
            }
            void detach()
            {
                _pfnFlush.store( nullptr, std::memory_order_release );
                _pContext.store( nullptr, std::memory_order_relaxed );
                _threadID.store( thread::id{}, std::memory_order_relaxed );
            }
            /** @brief 렌더 스레드가 떠 있는지입니다(함수를 걸어 둔 동안). 렌더 스레드가 없는 실행은 부른 스레드가 그 역할이다. */
            bool isRunning() const { return _pfnFlush.load( std::memory_order_acquire ) != nullptr; }
            /** @brief 부른 스레드가 렌더 스레드인지입니다. 떠 있는지를 함께 보려면 `isRunning` 을 먼저 읽는다. */
            bool isCurrentThread() const { return ThreadUtil::getCurrentThreadID() == _threadID.load( std::memory_order_relaxed ); }
            /** @brief 렌더 스레드가 떠 있고 부른 스레드가 그것이 아닌지입니다. 렌더 스레드가 없으면 "밖" 이 없어 false 다. 업로드 · 해제가 이것으로 프레임 세그먼트와 큐를 가른다. */
            bool isCurrentThreadOutside() const { return isRunning() && isCurrentThread() == false; }
            /** @brief 렌더 스레드의 id 입니다. 없으면 빈 id 입니다. */
            thread::id getThreadID() const { return _threadID.load( std::memory_order_acquire ); }
            /** @brief 렌더 스레드가 받은 일을 모두 끝낼 때까지 기다립니다. 렌더 스레드 자신이 부르거나 렌더 스레드가 없으면 할 일이 없습니다. */
            void flush() const
            {
                if ( isCurrentThreadOutside() == false )
                    return;
                // 판정 뒤에 풀렸을 수 있다(풀 때는 함수를 먼저 지운다) — 함수를 다시 읽어 비었으면 비울 것이 없다.
                const RenderThreadFlushFunction pfnFlush = _pfnFlush.load( std::memory_order_acquire );
                if ( pfnFlush != nullptr )
                    pfnFlush( _pContext.load( std::memory_order_relaxed ) );
            }

        private:
            atomic<RenderThreadFlushFunction> _pfnFlush{ nullptr };
            atomic<void*>                     _pContext{ nullptr };
            atomic<thread::id>                _threadID{ thread::id{} };
        };

    private:
        friend class IRHICommandContext; ///< 통째 상수 버퍼 쓰기의 기본 구현(`updateConstantBufferNative`)이 검사한 쓰기를 장치 몸통에 넘긴다
        friend class RHIUploadPhase;     ///< 열린 업로드 구간을 센다(개발 구성)
        friend class Texture2D;          ///< 셰이더로 가는 머티리얼 텍스처 번호는 표시 신호 표지를 얹는 `Texture2D::getMaterialTextureIndex` 한 곳에서만 낸다
        /**
         * @brief 머티리얼 텍스처 칸 @p ordinal 로 읽는 셰이더에 넘길 표지 없는 번호입니다. 네이티브 bindless 면 @p srv, 에뮬(DX11 · GL)이면 @p ordinal 이다(`bindTextureParameter` 와 같은 규약).
         * @details private 이다. 맨 번호가 머티리얼 데이터로 가면 표시 신호 렌더 타깃의 sRGB 를 셰이더가 풀지 못한다(데칼 · 렌즈 플레어가 그랬다).
         */
        [[nodiscard]] uint32 getRawMaterialTextureIndex( RHITextureSRVIndex srv, uint32 ordinal ) const
        {
            return RHITextureParameter::makeMaterialSlot( ordinal ).getShaderIndex( supportsNativeBindlessSampling(), srv );
        }
        /** @brief 모든 해제 오버로드의 본문입니다 — 지금 놓을지 다음에 넘길 프레임 뒤로 미룰지 정한다. 0 은 무시한다. */
        void releaseHandleInternal( RHIHandleType type, uint64 packed );
        /** @brief 핸들 하나를 지금 그 종류의 백엔드 파괴 함수로 내립니다. 백엔드가 산 핸들이 아니었다고 하면 단언한다(같은 핸들 두 번 해제). */
        void releaseNow( RHIHandleType type, uint64 packed );
        /**
         * @brief 패스를 병렬로 기록하는 동안이면 멈춥니다(`requireRegistryMutableNow`). 장치를 묶기 전(백엔드 기동)이면 기록이 없다.
         * @return 등록 · 해제 입구가 몸통 끝까지 쥐는 장치 태그 범위입니다. 등록표와 주인 목록이 등록한 쪽 태그로 자라지 않는다.
         */
        [[nodiscard]] ScopedRHIDeviceMemoryTag requireRegistryMutable( const utf8* pCaller ) const;
        /** @brief 만들 수 있는 텍스처 서술인지 봅니다. 아니면 다섯 백엔드가 같은 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateTextureDesc( const RHITextureDesc& desc, const utf8* pCaller ) const;
        /**
         * @brief 생성 입구가 견주는 장치 한도입니다. 묶은 뒤에는 기동 능력의 한도이고, 묶기 전(백엔드 기동 · 장치 없는 테스트)에는 모든 장치가 주는 하한(`RHIDeviceLimits` 기본값)이다.
         * @details 하한은 기동이 장치를 고를 때 보장한 값이라 묶기 전 요청을 그보다 넓게 받을 근거가 없다.
         */
        [[nodiscard]] const RHIDeviceLimits& getDeviceLimits() const;
        /** @brief SRV 로 등록할 수 있는 텍스처인지 봅니다(산 Texture2D · 셰이더 리소스 · 첫 업로드 끝). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool validateBindlessTexture( RHITextureHandle texture, const utf8* pCaller ) const;
        /**
         * @brief 상수 버퍼 @p buffer 의 구간이 들어갈 바이트(프레임 칸 하나 = `findBufferAccessBytes`)입니다. 상수 버퍼가 아니거나 모르는 핸들이면 0 입니다. 로그를 남기지 않는다.
         * @details 다섯 백엔드 모두 상수 버퍼 · 페이지가 구간을 받는다. DX11 은 D3D11.1 상수 버퍼 오프셋이 없으면 기동하지 않고, GL 은 GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 가
         *          256 의 약수인지 초기화가 확인한다. 그래서 백엔드에 묻지 않는다.
         */
        [[nodiscard]] uint32 findConstantPageBytes( RHIBufferHandle buffer ) const;
        /** @brief 버퍼 갱신 입구(`updateBufferRegions` · `fillBufferRegions`)가 함께 지나는 문입니다. 갈 길(`routeBufferUpload`)을 정하고, 받는 버퍼 종류가 아니면 `Reject` 입니다. */
        [[nodiscard]] BufferUploadRoute acceptBufferUpload( RHIBufferHandle buffer, const utf8* pWhat );
        /** @brief 검사를 지난 갱신을 백엔드에 내고, 받았으면 프레임 예산에 셉니다. */
        [[nodiscard]] RHISubmitResult submitBufferRegions( const RHICheckedBufferRegions& regions );
        /** @brief 텍스처 전송을 받을지 장치에 묻습니다(`acceptTextureUpload`). 받아들인 전송이 이미 있으면 다시 쓰기다. 장치를 묶기 전이면 받는다. */
        [[nodiscard]] bool acceptTextureUpload( RHITextureHandle texture, const utf8* pWhat );
        /** @brief 장치가 텍스처 전송을 받을 수 있는지 봅니다(`pollTextureTransferReadyNative`). 못 받으면 로그를 남기고 false 입니다. 세 전송 입구가 처음에 부른다. */
        [[nodiscard]] bool acceptTextureTransfer( RHITextureHandle texture, const utf8* pWhat );
        /** @brief 받아들인 텍스처 전송이면 그 텍스처를 내용이 있다고 적고 프레임 예산에 셉니다. 결과는 그대로 돌려준다. */
        [[nodiscard]] RHITransferSubmit recordUploadedTexture( RHITextureHandle texture, uint64 bytes, const RHITransferSubmit& submit );
        /** @brief 만든 자원을 GPU 메모리 추적기에 올리고 그대로 돌려줍니다(핸들 0 은 올리지 않는다). 장치를 묶기 전이면 올리지 않는다(백엔드 기동). 버퍼 종류는 묶기와 상관없이 적는다. */
        RHIBufferHandle  trackCreated( RHIBufferHandle buffer, RHIBufferType type );
        RHITextureHandle trackCreated( RHITextureHandle texture, const RHITextureDesc& desc );
        /** @brief (개발 구성) 첫 내용 @p pContent 와 함께 만든 @p buffer 를 장치의 갱신 기록에 적고 그대로 돌려줍니다. @p pContent 가 nullptr 이면 적지 않는다. */
        RHIBufferHandle recordContent( RHIBufferHandle buffer, const void* pContent );
        /** @brief 렌더 스레드 밖에서 큐에 넣은 버퍼 갱신을 냅니다. `beginFrame` 만 부른다. `Busy` 인 갱신은 큐 앞에 남긴다. */
        void flushQueuedBufferUploads();
        /**
         * @brief 지금 리소스 테이블(bindless 레지스트리 · 자원 해제)을 바꿔도 되는 시점인지 모든 구성에서 확인하고, 어기면 오류를 남기고 멈춥니다.
         * @details 등록 · 해제의 공통 입구와 핸들 해제(`releaseNow`)가 부른다. 어긴 호출이 곧 다른 스레드의 기록이 읽는 표를 바꾸는 데이터 경쟁이라
         *          한 프레임 낡은 바인딩으로 그리거나 GPU 가 쓰레기 디스크립터를 읽고 죽는다. 비용은 원자 읽기 한 번이라 Release 에서도 확인한다.
         *          디버그에서만 멈추는 단언 변형은 두지 않는다 — 강도가 둘이면 Release 에서만 어긋나는 경로가 생긴다.
         * @param pWhat 로그에 남길 호출 지점 이름입니다.
         */
        void requireRegistryMutableNow( const utf8* pWhat ) const;
        /** @brief 백엔드가 표에서 뺀 자원을 GPU(전송 · 프레임)가 다 쓴 뒤로 미룹니다. @p key 는 추적기에서 줄일 자원입니다. */
        void retireResource( RHIReleasedResource released, const RHIMemoryKey& key );
        /** @brief 미룬 핸들 중 기다리던 프레임이 @p retiredFrameCount 이하인 것만 해제합니다(`notifyRenderFrameRetired`). 기한과 무관하게 모두 놓을 때(`flushDeferredHandleReleases`)는 uint64 최댓값을 준다. */
        void releaseRetiredHandles( uint64 retiredFrameCount );
        /** @brief `waitForGPUIdle` 과 같고, GPU 대기와 해제 큐 비우기를 종료 단계로 따로 남깁니다. `shutdown` 과 종료 이유의 `waitIdle` 이 부른다. */
        void waitForGPUIdleAtShutdown();
        /** @brief GPU 대기 뒤 해제 큐를 비웁니다. @p bIdle 은 `waitIdleInternal` 의 답이다. */
        void releaseAfterGPUWait( bool bIdle );
        /** @brief 할당 수 지표(`RT.RHI.liveBuffers` · `RT.RHI.constantBufferPages`)를 내고 bindless 점유를 개발 도구에 알립니다. `beginFrame` 이 프레임에 한 번 부른다. */
        void reportResourceCounts() const;
        /**
         * @brief 네이티브 리스트의 여유분이 모자라면 배경 워커에 만들기를 맡깁니다(`beginFrame` 이 프레임에 한 번 부른다).
         * @details 그래프 하나는 많아야 스레드마다 조각 하나로 나뉘고, 빌린 리스트는 GPU 가 그 프레임을 끝내야 돌아온다. 그래서 조각 수가 한꺼번에 최대로 뛰어도
         *          첫 리스트가 돌아올 때까지 버티는 스레드 수 x 인플라이트 프레임 수를 여유로 둔다(D3D12 문서의 풀 크기 `numCommandLists * MaxFrameLatency`,
         *          https://learn.microsoft.com/en-us/windows/win32/direct3d12/recording-command-lists-and-bundles#recording-command-lists).
         *          풀이 비면 렌더 스레드가 제출 도중에 하나씩 만들어, 씬 전환 직후 조각이 는 두세 프레임의 `RT.Graph.submitParallel` 이 5~15 ms 였다.
         */
        void refillSpareCommandLists();
        /**
         * @brief 텍스처 번호 하나만 예약합니다. 어느 스레드에서든 부른다(병렬 기록 중에도 — 번호 발급기만 짧은 잠금으로 건드리고 기록 경로가 읽는 칸은 바꾸지 않는다).
         * @details 예약한 번호는 아직 산 칸이 아니다 — `activateReservedBindlessTexture` 가 렌더 스레드에서 디스크립터를 쓰고 살린다(`reserveBindlessTexture` 가 둘을 잇는다).
         *          텍스처 캐시가 로드를 시작할 때 번호를 정해 두어, 로드가 끝나도 번호가 바뀌지 않게 한다(감사 R-6 — 언리얼 `FD3D12BindlessDescriptorManager` 도 할당은 스레드 안전이고 갱신은 뒤에 한다).
         * @return 표가 차면 kInvalidDescriptorIndex 입니다.
         */
        [[nodiscard]] RHITextureSRVIndex reserveBindlessTextureIndex();
        /**
         * @brief 버퍼 갱신 하나가 갈 길을 정합니다(다섯 백엔드가 같다). 갱신의 공통 입구(`acceptBufferUpload` · `flushQueuedBufferUploads`)만 부릅니다.
         * @details 렌더 스레드 밖의 갱신은 기록하는 프레임과 순서가 없어 바로 내지 않는다. 팩토리가 원본을 복사해 큐에 두고 `beginFrame` 이 그 프레임의 어떤 기록보다 먼저 한 번 비운다
         *          (언리얼 `FRHIResourceUpdateBatcher` · RDG `QueueBufferUpload` 자리). 그래서 다른 스레드의 갱신이 그래프 실행 · 비동기 컴퓨트 포크와 겹칠 길이 없다.
         *          렌더 그래프를 기록하는 스레드(`ScopedPassRecording`)의 갱신은 배포 구성에서도 거절하고 `RHI.UploadDuringPassRecording` 을 남긴다. 패스는 자기 리스트에 기록하는데 갱신은
         *          프레임 스트림에 기록되어 그 리스트 앞에 실행되므로, 그래프가 기록한 전이(추적 상태)와 어긋나고 앞 패스가 새 내용을 읽는다(Godot 도 draw list 안의 `buffer_update` 를 거절한다).
         *          지금 기록하는 갱신이 프레임 스트림의 열린 렌더 패스 안이면 알리고(`RHI.BufferUpdateInsideRenderPass`) 그 패스를 닫는다. Vulkan 은 패스 안에 복사를 기록할 수 없어서
         *          어느 백엔드에서든 같은 오류로 드러나게 한다.
         * @param buffer 갱신할 버퍼입니다.
         * @param pWhat  로그에 남길 호출 지점 이름입니다.
         */
        [[nodiscard]] BufferUploadRoute routeBufferUpload( RHIBufferHandle buffer, const utf8* pWhat );
        /**
         * @brief 텍스처 쓰기 전송 하나를 받을지 정합니다(다섯 백엔드가 같다). 전송의 공통 입구(`submitTextureUpload` · `submitTextureRegionUpload`)만 부릅니다.
         * @details 전송은 이번 프레임이 기록한 것보다 먼저 실행된다(전송 계약 3). 이미 내용이 있는 텍스처의 다시 쓰기(@p bRewrite)는 배포 구성에서도 두 자리에서 거절한다:
         *          - 렌더 스레드가 떠 있는데 다른 스레드다(`RHI.TextureRewriteOffRenderThread`). 기록 중인 프레임이 그 텍스처를 읽을 수 있고, 전송은 그 프레임과 순서가 없다.
         *          - 렌더 그래프를 기록하는 스레드다(`ScopedPassRecording`, `RHI.UploadDuringPassRecording`). 전송이 이미 기록한 패스 리스트 앞에 실행된다.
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
         * @brief 텍스처 되읽기 하나를 받을지 정합니다(다섯 백엔드가 같다). 되읽기의 공통 입구(`submitTextureReadback`)만 부릅니다.
         * @details 열린 프레임이 그 텍스처의 전이 · 복사 · 렌더 타깃을 기록했으면 배포 구성에서도 거절한다(`RHI.TextureReadbackAfterFrameUse`). 되읽기도 전송이라 그 기록보다 먼저 실행되어
         *          앞 상태가 어긋나고 지난 내용을 읽는다. 부르는 쪽은 다음 프레임(이 프레임의 `endFrame` 뒤)에 다시 낸다. 판정 사실은 `RHIContractValidator::hasRecordedTextureUse` 다.
         * @return 거절했으면 false 이고 아무것도 내지 않는다.
         */
        [[nodiscard]] bool acceptTextureReadback( RHITextureHandle texture, const utf8* pWhat );
        /** @brief 미뤄 둔 핸들을 기한과 무관하게 모두 해제합니다. `waitIdle` 에서, 렌더 스레드를 세우거나 해제할 때, `shutdown` 에서 부릅니다. */
        FUNCTION( TestCallable )
        void flushDeferredHandleReleases();
        /** @brief @p desc 가 범용(`Structured`) 버퍼 서술로 맞으면 true, 아니면 무엇이 틀렸는지 @p pCaller 와 함께 오류로 남기고 false 입니다. 값을 대신 채우지 않는다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool isValidBufferDesc( const RHIBufferDesc& desc, const utf8* pCaller );
        /**
         * @brief 예약한 번호 @p index 에 @p texture 를 등록해 산 칸으로 만듭니다(렌더 스레드, 병렬 기록 밖 — 등록과 같은 조건). 실패하면 false 이고 번호는 예약된 채 남는다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool activateReservedBindlessTexture( RHITextureSRVIndex index, RHITextureHandle texture );

    protected:
        /**
         * @brief GPU 의 한 지점을 기다립니다. 다섯 백엔드의 펜스 · 이벤트 쿼리 · 퓨처 대기가 모두 이 입구를 쓴다.
         * @details @p fnWaitSlice( Duration slice ) → `RHIFenceWaitStep` 은 조각 시간만큼 기다려 보고, 지나지 않았으면 장치 소실 여부를 물어 답한다.
         *          제한 시간(`_gpuWaitTimeout`)을 넘기거나 장치를 잃었으면 진단 로그를 남기고 `reportDeviceLost` 로 넘긴 뒤 false 다. 이미 잃은 장치는 기다리지 않는다.
         * @param pWhat 무엇을 기다렸는지(로그 · 장치 소실 원인 글)
         */
        template <typename FnWaitSlice>
        [[nodiscard]] bool waitForGPU( const utf8* pWhat, FnWaitSlice&& fnWaitSlice )
        {
            if ( isDeviceLost() )
                return false;
            const RHIWaitResult result = RHIFenceWait::run( ClockReference::realTime(), _gpuWaitTimeout, fnWaitSlice );
            if ( result == RHIWaitResult::Completed )
                return true;
            reportGPUWaitFailure( pWhat, result );
            return false;
        }
        /** @brief `waitForGPU` 가 시한을 넘겼거나 장치를 잃었을 때의 진단 로그와 장치 소실 보고입니다. */
        void reportGPUWaitFailure( const utf8* pWhat, RHIWaitResult result );
        /**
         * @brief 닫은 리스트를 내지 못하고 버렸다고 알립니다(`RHI.CommandListDropped`, 한 번). 백엔드의 `executeCommandListInternal` 이 빈 값이 아닌 리스트를 버리는 모든 자리에서 부른다.
         * @details 프레임 밖 제출(낼 프레임 조각이 없다), 네이티브 리스트가 없는 리스트가 여기 온다. 기록 쪽 거절(`IRHICommandContext::isRecordable`)과 짝이다.
         */
        void reportCommandListDropped( const utf8* pReason ) const;

    protected:
        /// @brief 프레임 시리얼 · 완료 워터마크 · 앞서가기 상한입니다. 백엔드가 프레임을 낼 때 올리고 끝난 것을 알린다 — 지연 해제의 키는 이 링의 기록 시리얼 하나다.
        RHIFrameFenceRing _frameFenceRing;
        /// @brief GPU 대기 하나의 제한 시간입니다(`EngineConfig::_rhi._gpuWaitTimeout`). `initialize` 가 백엔드 초기화 전에 채운다.
        Duration _gpuWaitTimeout{};
        /// @brief 전송 티켓의 시리얼 발급기와 완료 워터마크입니다. 장치 손실 표시의 유일한 저장소라 `isDeviceLost` 가 읽는다.
        RHITransferSerials _transferSerials;

        IRenderSurface* _pSurface;
        /// @brief 렌더 스레드 역할입니다(잠금이 아니라 분석용 능력). 프레임 진행 상태(백엔드의 프레임 링 · 스왑체인 깃발 · 진행 중 커맨드 버퍼)는 이 역할 아래에 있고,
        ///        그 상태를 만지는 함수는 렌더 스레드에서 돌거나 렌더 스레드를 세운 뒤(`RenderThread::waitIdle` · 초기화 · 종료) 불린다고 진입에서 `assertHeld` 로 적는다.
        SW_DEV_MEMBER( ThreadRole )
        _renderThread;
        /// @brief SDR 이던 마지막 백버퍼 포맷입니다 — HDR 인 동안의 `getUITargetFormat` 이다(`initialize` 와 `setBackBufferColorSpace` 가 SDR 을 떠나기 전에 적는다).
        RHIFormat _sdrBackBufferFormat{ constant::render::kBackBufferFormat };
        /// @brief 지금 기록하는 렌더러의 셰이더 메시지 링입니다(getGPUMessageUAV 참고).
        RHIUnorderedAccessIndex _gpuMessageUAV{};
        /// @brief 기동 끝(`initialize`)에 채운 능력입니다 — PSO 앞단이 읽는다(`bindResourceFront`). 화면 출력 칸처럼 실행 중 바뀌는 값은 `getCapabilities` 로 묻는다.
        RHICapabilities  _startupCapabilities{};
        RenderThreadLink _renderThreadLink;
        RHILogicalExtent _backBufferExtent;
        /// @brief 개발 강제 회전입니다(`setForcedSurfaceTransform`). 받는 백엔드에서만 Identity 가 아니다.
        RHISurfaceTransform _forcedSurfaceTransform{ RHISurfaceTransform::Identity };
        /// @brief 마지막으로 받은 강제 회전 요청입니다. 받지 않은 요청을 프레임마다 다시 알리지 않으려고 따로 둔다.
        RHISurfaceTransform _forcedSurfaceTransformRequest{ RHISurfaceTransform::Identity };
        uint8               _bVSync : 1;
        /// @brief 프레임 스트림을 자를 때마다 곧바로 제출할지 나타냅니다(setImmediateSubmit 참고).
        uint8 _bImmediateSubmit : 1;
        /// @brief 백엔드가 실제로 소프트웨어 어댑터(WARP, CPU Vulkan)를 쓰는지 나타냅니다. 백엔드가 `initializeInternal` 에서 실제 어댑터를 보고 기록합니다.
        uint8 _bSoftwareAdapter : 1;
        /// @brief `shutdown` 을 끝냈다. 그 뒤에 쌓인 해제는 다음 `shutdown`(백엔드 소멸자)이 단언한다. `initialize` 가 지운다.
        uint8 _bShutDown : 1;
        /// @brief GPU 브레드크럼을 켰다(`isGPUBreadcrumbsEnabled`). `initialize` 만 쓴다.
        uint8 _bGPUBreadcrumbs : 1;
        /// @brief 자원 공통 입구를 묶었다(`bindResourceFront`). 묶기 전(백엔드 기동 · 기동하지 않는 테스트 가짜)에는 프레임 순서 · 메모리 추적 · 업로드 예산을 보지 않는다.
        uint8 _bResourceFrontBound : 1;
        /// @brief 렌더 그래프를 기록하는 스레드입니다(`ScopedPassRecording`, 구간 밖이면 빈 id). 다른 스레드의 갱신도 이 값을 읽으므로 atomic 입니다.
        atomic<thread::id> _passRecordingThreadID;
#if defined( SW_DO_CHECKS )
        /// @brief 열려 있는 업로드 구간(`RHIUploadPhase`) 수입니다. 렌더 스레드만 연다. `ScopedPassRecording` 가 0 인지 본다.
        uint32 _openUploadPhaseCount{ 0 };
#endif
        /// @brief 지금이 병렬 패스 기록 구간인지 나타냅니다(setParallelRecording 참고). 렌더 스레드가 쓰고 등록 · 해제를 감시하는 다른 스레드가 읽으므로 atomic 입니다.
        atomic<bool> _bParallelRecording;
        /// @brief 마지막 `initialize` 의 결과입니다(getInitResult 참고).
        RHIInitResult _initResult;
        /// @brief `beginFrame` 과 `endFrame` 사이인가. `waitIdle` 이 재사용 키를 풀지 정한다(열린 프레임의 기록은 아직 내지 않았다). 렌더 스레드를 세운 다른 스레드도 읽는다.
        atomic<bool> _bFrameOpen{ false };
        /// @brief 엔진이 켜기 전에는 쿼리 자원을 만들지 않는다. `setTimestampEnabled` 는 어느 스레드에서나 부르고 기록 워커가 읽어서 atomic 이다.
        PROPERTY( NoSave )
        atomic<uint8> _bTimestampEnabled{ SW_FALSE };
        /// @brief GPU 자원 추적기입니다(getMemoryTracker 참고). 해제 큐가 놓으며 줄이므로 큐보다 먼저 선언한다.
        unique_ptr<RHIMemoryTracker> _memoryTracker;
        /// @brief 지연 해제와 프레임 완료 통지입니다. 키 = 프레임 시리얼(`_frameFenceRing`).
        PROPERTY( NoSave ) ///< 테스트가 프레임 완료 통지를 하나씩 꺼낸다(개발 구성 칸)
        RHIReleaseQueue _releaseQueue;
        /// @brief 끝나지 않은 전송이 쓰는 자원의 해제입니다. 키 = 전송 시리얼이고, 끝나면 그때의 다음 프레임 펜스로 한 번 더 미룬다(`_releaseQueue`) — 그 자원을 그린 프레임도 지나게 한다.
        ///        `_releaseQueue` 보다 뒤에 선언한다(소멸은 역순이라 이 큐가 먼저 비워진다).
        RHIReleaseQueue _transferReleaseQueue;
        /// @brief 작은 상수 버퍼 페이지 풀입니다(getConstantBufferPagePool 참고).
        unique_ptr<ConstantBufferPagePool> _pConstantBufferPagePool;
        /// @brief 공통 입구의 계약 검사입니다(`getContractValidator`).
        unique_ptr<RHIContractValidator> _pContractValidator;
        /// @brief 마지막 `initialize` 의 단계별 시간입니다(`markInitPhase`).
        PhaseTimings _initPhaseTimings;
        /// @brief 드로우 기록 진단입니다(`getDrawDiagnostics`). 장치와 함께 생기고 사라진다 — 백엔드를 바꾸면 횟수가 다시 시작한다.
        RHIDrawDiagnostics _drawDiagnostics;
        uint64             _frameNumber{ 0 }; ///< 연 프레임 수(`getFrameNumber`)
        /// @brief 칸마다 적은 타임스탬프 슬롯입니다. 칸은 `_frameFenceRing` 의 칸이고, 네이티브 쿼리와 결과 읽기는 백엔드가 한다.
        RHITimestampRing _timestampRing;
        /// @brief 백엔드가 마지막으로 모은 프레임입니다(`readTimestamps` 가 준다).
        RHITimestampFrame _timestampFrame;

    private:
        /**
         * @brief 렌더 스레드 밖에서 낸 버퍼 갱신의 줄입니다. 넣기는 어느 스레드에서나, 꺼내기 · 되넣기는 렌더 스레드(`flushQueuedBufferUploads`)만 한다.
         * @details 백엔드에 내는 일은 장치가 한다 — 줄은 무엇을 어떤 차례로 낼지만 안다.
         */
        class BufferUploadQueue final
        {
        public:
            /** @brief 갱신 하나입니다. 원본은 복사해 들고 조각의 `_sourceOffset` 은 그 사본 안의 자리다. */
            struct Entry
            {
                RHIBufferHandle             _buffer{ 0 };
                vector<uint8>               _bytes;
                vector<RHIBufferCopyRegion> _listRegion;
            };

            /** @brief 검사를 지난 갱신의 원본을 복사해 넣습니다. */
            void push( const RHICheckedBufferRegions& regions );
            /** @brief 쌓인 갱신을 모두 꺼냅니다(넣은 순서). 없으면 nullptr 입니다. 받은 목록은 `finishTaken` 까지 산다. */
            [[nodiscard]] const vector<Entry>* takeAll();
            /** @brief 꺼낸 목록의 앞 @p sentCount 개를 냈습니다. 나머지는 그사이 들어온 것보다 앞에 되넣는다. */
            void finishTaken( size_t sentCount );
            /** @brief @p buffer 의 갱신을 뺍니다(놓은 버퍼). 핸들 칸이 다시 쓰여도 옛 갱신이 새 버퍼에 닿지 않는다. */
            void removeBuffer( RHIBufferHandle buffer );

        private:
            mutex                    _mutex;
            vector<Entry> _listEntry SW_GUARDED_BY( _mutex );
            vector<Entry>            _listTaken; ///< 꺼내 내는 동안의 목록(렌더 스레드만). 비워도 용량을 남겨 줄과 맞바꾼다
        };

        /**
         * @brief 버퍼를 만든 입구의 종류 표입니다. 만드는 스레드가 쓰고 기록 워커(복사 · 간접 인자 입구)가 잠금 없이 읽는다.
         * @details 칸은 핸들의 칸 번호이고 세대가 맞아야 산 핸들이다. 놓은 핸들 · 칸을 다시 쓴 핸들은 세대가 달라 모르는 핸들로 읽힌다.
         */
        class BufferTypeTable final
        {
        public:
            /** @brief 종류를 적습니다. 핸들 0 은 적지 않는다. */
            void record( RHIBufferHandle buffer, RHIBufferType type );
            /** @brief 놓은 버퍼의 칸을 비웁니다. */
            void remove( RHIBufferHandle buffer );
            /** @brief 버퍼의 종류입니다. 모르는(놓은) 핸들이면 false 입니다. 기록 명령마다 불리는 길이라 칸 하나를 acquire 로 한 번 읽는다(핸들 표의 `find` 와 같은 계약). */
            [[nodiscard]] bool tryGet( RHIBufferHandle buffer, RHIBufferType& outType ) const;

        private:
            // 칸의 값은 세대 << kTypeBits | (종류 + 1) 이다. 아래 바이트 0 은 빈 칸이다(종류에 1 을 더해 0 번 종류와 가르고, 세대 0 인 핸들도 담는다).
            static uint64 makeEntry( uint32 generation, RHIBufferType type ) { return ( uint64{ generation } << kTypeBits ) | ( static_cast<uint64>( type ) + 1u ); }
            static bool   isEntryOf( uint64 entry, uint32 generation ) { return ( entry & kTypeMask ) != 0 && ( entry >> kTypeBits ) == generation; }

        private:
            static constexpr uint32 kTypeBits = 8;
            static constexpr uint64 kTypeMask = 0xFF;

            PagedArray<atomic<uint64>> _listEntry;
        };

        /** @brief PSO 핸들 → 셰이더 사실 표입니다. 만드는 스레드(PSO 워커)와 기록 스레드들이 함께 본다(기록은 읽기만 한다). */
        class PipelineShaderTable final
        {
        public:
            /** @brief 만든 PSO 의 사실을 적습니다(핸들 0 은 적지 않는다). */
            void record( RHIPipelineStateHandle pso, const PipelineShaderInfo& info );
            void remove( RHIPipelineStateHandle pso );
            /** @brief 모르는 PSO 면 모두 0 입니다. */
            PipelineShaderInfo get( RHIPipelineStateHandle pso ) const;

        private:
            mutable spin_lock                                  _mutex;
            unordered_map<uint64, PipelineShaderInfo> _mapInfo SW_GUARDED_BY( _mutex ); ///< 열쇠는 핸들의 packed 값
        };

        /** @brief 받아들인 전송이 있는 산 텍스처의 집합입니다(배포 구성에서도 다시 쓰기를 가린다). 전송을 내는 스레드들과 놓는 스레드가 함께 본다. */
        class UploadedTextureSet final
        {
        public:
            void add( RHITextureHandle texture );
            /** @brief 놓은 텍스처를 뺍니다. 핸들 칸이 다시 쓰여도 새 텍스처의 첫 업로드가 다시 쓰기로 보이지 않는다. */
            void remove( RHITextureHandle texture );
            bool contains( RHITextureHandle texture ) const;

        private:
            mutable mutex                                  _mutex;
            unordered_set<RHITextureHandle> _uniqueTexture SW_GUARDED_BY( _mutex );
        };

        class DeferredHandleQueue;      ///< 렌더 스레드가 프레임을 끝낼 때까지 미룬 핸들 반환(`releaseHandle`)
        class BindlessReservationQueue; ///< 예약했고 아직 살리지 않은 텍스처 번호(`reserveBindlessTexture` · `activateReservedBindlessTextures`)

        static constexpr uint32 kFillBlockBytes = 16;
        /** @brief 임시 배열의 원소입니다. 채우는 본문이 받는 포인터의 16 바이트 정렬을 지킵니다. */
        struct alignas( kFillBlockBytes ) FillBlock
        {
            uint8 _arrByte[kFillBlockBytes];
        };

    private:
        mutex                                              _fillScratchMutex;                  ///< 아래 임시 배열 둘을 꺼내고 돌려놓는 동안만 쥔다
        RHIBackend                                         _shaderTargetFormat{};              ///< 기동 때 묶은 셰이더 형식(`bindResourceFront`)
        vector<FillBlock> _listFillScratch                 SW_GUARDED_BY( _fillScratchMutex ); ///< `fillBufferNative` 기본 구현의 임시 배열. 용량을 남긴다
        vector<RHIBufferCopyRegion> _listFillRegionScratch SW_GUARDED_BY( _fillScratchMutex ); ///< `fillFromRegions` 의 조각 배열. 용량을 남긴다

        unique_ptr<DeferredHandleQueue>      _pDeferredHandleQueue;
        unique_ptr<BindlessReservationQueue> _pBindlessReservationQueue;
        BufferUploadQueue                    _bufferUploadQueue;
        BufferTypeTable                      _bufferTypeTable;
        PipelineShaderTable                  _pipelineShaderTable;
        UploadedTextureSet                   _uploadedTextureSet;
        TaskGroupHandle                      _spareListTaskGroup; ///< 여유 리스트를 만드는 태스크(`refillSpareCommandLists`). `shutdown` 이 기다린다
        PROPERTY( NoSave )                                        ///< 테스트가 센 바이트를 읽는다(개발 구성 칸)
        UploadBudget _uploadBudget;
        PROPERTY( NoSave ) ///< `waitIdle` 이 GPU 를 통째로 기다린 횟수(누적). 씬 활성화 · 에셋 핫 리로드 · 캡처가 늘리지 않는지 시나리오와 테스트가 본다(감시 값 `RHI.GPUIdleWaits`)
        SW_DEV_MEMBER( DevCounter )
        _gpuIdleWaitCount;
        SW_DEV_MEMBER( DevCounter )
        _copyQueueSubmitCount; ///< 업로드를 전용 복사 큐에 낸 횟수(누적). 능력 `_bCopyQueue` 가 참인 장치만 늘어난다(감시 값 `RHI.CopyQueueSubmits`)
    };
} // namespace sw
