#include "pch.h"

#include "Engine/Graphics/RHI/Vulkan/VulkanRHIDevice.h"

#include "Core/Concurrency/mutex.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Foundation/PlatformOSHeaders.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/MathUtil.h"
#include "Core/Process/Process.h"

#include "Engine/Config/EngineDefaultAssets.h"
#include "Engine/Foundation/EngineSubsystems.h"
#include "Engine/Graphics/RHI/Backend/RHILiveCommandListTracker.h"
#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanPhysicalDeviceProbe.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanPhysicalDeviceRank.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHICommandContext.h"
#include "Engine/Graphics/Shader/Compile/ShaderCacheSubsystem.h"

#include <vulkan/vulkan.h>

#if defined( SW_PLATFORM_WINDOWS )
    #include <vulkan/vulkan_win32.h>
#elif defined( SW_PLATFORM_LINUX )
    #include "Core/Foundation/X11Headers.h"

    #include <X11/Xlib-xcb.h>
    #include <vulkan/vulkan_xcb.h>
    #include <vulkan/vulkan_xlib.h>
    #include <xcb/xcb.h>

    #include "Core/Foundation/X11MacroUndef.h"
#elif defined( SW_PLATFORM_ANDROID )
    #include <vulkan/vulkan_android.h>
#else
    #error "Unsupported platform"
#endif
#include "Core/Diagnostics/CrashHandler.h"
#include "Core/Foundation/BuildConfig.h"
#include "Core/Foundation/StdHeaders.h"
#include "Core/Log/ScopedDeferredLog.h"

#include "Engine/Graphics/Debug/GPUBreadcrumbs.h"
#include "Engine/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Graphics/RHI/Diagnostics/RHITimestampFrame.h"
#include "Engine/Graphics/RHI/RHIPipelineStateDesc.h"
#include "Engine/Graphics/RHI/RHIStaticSamplerDesc.h"
#include "Engine/Graphics/RHI/Transfer/RHITransferSerials.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIRequiredVersion.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanRHIUtil.h"
#include "Engine/Graphics/RHI/Vulkan/VulkanResultCheck.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Reflection/EnumNameCache.h"
#include "Engine/Window/IRenderSurface.h"

namespace sw
{
    namespace
    {
        /**
         * @struct VulkanRHISamplerPreset
         * @brief 자주 쓰는 샘플러 설정을 이름으로 반환합니다.
         */
        struct VulkanRHISamplerPreset
        {
            /**
             * @brief 선형 보간 + 가장자리 고정 샘플러 설정입니다.
             * @details UI 텍스처와 기본 씬 텍스처처럼 타일링하지 않고 부드럽게 읽고 싶은 것에 씁니다.
             *          `maxLod` 를 크게 열어 두어 밉이 있는 텍스처도 그대로 쓸 수 있습니다.
             */
            static VkSamplerCreateInfo linearClamp()
            {
                VkSamplerCreateInfo samplerInfo{};
                samplerInfo.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
                samplerInfo.magFilter    = VK_FILTER_LINEAR;
                samplerInfo.minFilter    = VK_FILTER_LINEAR;
                samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
                // 비등방을 켜지 않았으므로 1.0 이 곧 "쓰지 않는다"는 뜻이다.
                samplerInfo.maxAnisotropy = 1.0f;
                samplerInfo.maxLod        = 1000.0f;
                return samplerInfo;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    namespace
    {
        /**
         * @class VulkanOneShotCommands
         * @brief 일회용 커맨드 버퍼 하나입니다. 할당과 시작은 생성자가, 해제는 소멸자가 합니다.
         *
         * @details 프레임 밖 버퍼 갱신(`updateBufferRegions`)과 디바이스의 GPU 시계 읽기(`readGPUClockNanos`, 타임스탬프 하나를 내고 기다립니다)가 씁니다
         *          (할당 → begin → … → end → submit → 펜스 대기 → free). 텍스처 전송은 기다리지 않는 전송 작업(`VulkanRHIDevice::VulkanTransferJob`)을 쓴다.
         *          해제를 손으로 적으면 중간에 검사(`return`)를 하나 더하는 날 커맨드 버퍼가 누수됩니다. 풀에서 조용히
         *          자라다가 나중에 할당이 실패합니다. 해제를 소멸자에 두면 그 실수가 생길 수 없습니다.
         *
         * @note 장치 핸들과 락을 인자로 받습니다. `VulkanRHIDevice` 의 그 멤버들은 private 이고
         *       `VulkanRHIDevice` 만 friend 라, 이 클래스가 장치를 직접 알 수는 없습니다.
         *       일회성 풀 락은 이 객체가 사는 동안 잡고 있습니다(풀은 외부 동기화 대상이고 게임 스레드와 로더 스레드가 함께 업로드합니다).
         *       큐 제출은 장치가 넘긴 함수가 큐 락 안에서 합니다(그래픽스 큐 제출은 모두 `VulkanRHIDevice::submitToGraphicsQueue` 를 거친다).
         */
        class VulkanOneShotCommands
        {
        public:
            /** @brief 일회성 풀 락을 잡고 커맨드 버퍼를 하나 할당해 기록을 시작합니다. 실패하면 `isValid()` 가 false 입니다. */
            // 멤버 가드(`_poolLock`)는 객체 수명 동안 쥔다. 분석이 함수 범위로 따라가지 못해 생성자 · 소멸자 · endSubmitAndWait 는 분석을 끈다.
            VulkanOneShotCommands( VkDevice device, VkCommandPool commandPool, mutex& poolMutex ) SW_NO_THREAD_SAFETY_ANALYSIS
                : _deferredLog{},
                  _poolLock{ poolMutex },
                  _device{ device },
                  _commandPool{ commandPool },
                  _commandBuffer{ VK_NULL_HANDLE }
            {
                VkCommandBufferAllocateInfo allocInfo{};
                allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                allocInfo.commandPool        = _commandPool;
                allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                allocInfo.commandBufferCount = 1;
                if ( vkAllocateCommandBuffers( _device, &allocInfo, &_commandBuffer ) != VK_SUCCESS )
                {
                    _commandBuffer = VK_NULL_HANDLE;
                    return;
                }

                VkCommandBufferBeginInfo beginInfo{};
                beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
                beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
                // 시작하지 못한 버퍼에 기록하면 검증 오류 · 드라이버 크래시다 — 풀에 돌려주고 무효로 둔다(부르는 쪽은 isValid 로 거른다).
                if ( isVkSuccess( vkBeginCommandBuffer( _commandBuffer, &beginInfo ), "vkBeginCommandBuffer (one-shot)" ) == false )
                {
                    vkFreeCommandBuffers( _device, _commandPool, 1, &_commandBuffer );
                    _commandBuffer = VK_NULL_HANDLE;
                }
            }

            ~VulkanOneShotCommands() SW_NO_THREAD_SAFETY_ANALYSIS
            {
                if ( _commandBuffer != VK_NULL_HANDLE )
                    vkFreeCommandBuffers( _device, _commandPool, 1, &_commandBuffer );
            }

            VulkanOneShotCommands( const VulkanOneShotCommands& )            = delete;
            VulkanOneShotCommands& operator=( const VulkanOneShotCommands& ) = delete;

            /** @brief 커맨드 버퍼를 얻었는지 여부입니다. */
            bool isValid() const { return _commandBuffer != VK_NULL_HANDLE; }
            /** @brief 기록 대상 커맨드 버퍼입니다. */
            VkCommandBuffer get() const { return _commandBuffer; }

            /**
             * @brief 기록을 끝내고 제출한 뒤 이 제출의 펜스가 신호할 때까지 기다립니다(RHIAsyncUploads U2).
             * @details 큐 전체를 비우는 `vkQueueWaitIdle` 대신 제출에 단 `VkFence` 를 기다린다. 대기 범위가 큐에 쌓인 이전 프레임 전체에서 내 제출로 줄고, 큐 락은 제출하는
             *          동안만 쥐며 대기는 락 밖에서 한다(다른 스레드의 프레임 제출을 막지 않는다). 일회성 풀 락은 커맨드 버퍼 기록과 해제에 필요하므로(Vulkan 사양의 외부 동기화 규칙)
             *          제출이 끝나면 놓고 대기한 뒤 다시 잡는다 — 해제는 소멸자가 한다.
             *          호출 스레드는 자기 제출이 끝날 때까지 기다린다. 제출은 @p submit ( const VkSubmitInfo&, VkFence ) → VkResult 가 하고(장치의 그래픽스 큐 제출 도우미),
             *          대기는 @p waitFence ( VkFence ) → bool 이 한다(장치의 공통 GPU 대기 `VulkanRHIDevice::waitForFence` — 실패면 장치 소실을 이미 보고했다).
             */
            template <typename FnSubmit, typename FnWaitFence>
            bool endSubmitAndWait( FnSubmit&& submit, FnWaitFence&& waitFence ) SW_NO_THREAD_SAFETY_ANALYSIS
            {
                if ( isValid() == false )
                    return false;

                // 프레임 밖 버퍼 갱신 · 시계 읽기가 제출을 기다리는 지점이다(대기 계측). 제출 락 대기와 펜스 대기를 함께 잰다.
                SW_PROFILE_SCOPE( "RT.Upload.waitIdle" );
                _lastResult = vkEndCommandBuffer( _commandBuffer );
                if ( isVkSuccess( _lastResult, "vkEndCommandBuffer (one-shot)" ) == false )
                    return false;

                VkFenceCreateInfo fenceInfo{};
                fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                VkFence fence{ VK_NULL_HANDLE };
                _lastResult = vkCreateFence( _device, &fenceInfo, nullptr, &fence );
                if ( _lastResult != VK_SUCCESS )
                    return false;

                VkSubmitInfo submitInfo{};
                submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                submitInfo.commandBufferCount = 1;
                submitInfo.pCommandBuffers    = &_commandBuffer;
                _lastResult                   = submit( submitInfo, fence );
                if ( _lastResult == VK_SUCCESS )
                {
                    _poolLock.unlock();
                    _lastResult = waitFence( fence ) ? VK_SUCCESS : VK_ERROR_DEVICE_LOST; // 시한을 넘긴 대기도 장치 소실로 보고됐다
                    _poolLock.lock();
                }
                vkDestroyFence( _device, fence, nullptr );
                return _lastResult == VK_SUCCESS;
            }

            /** @brief 마지막 `endSubmitAndWait` 가 본 `VkResult` 입니다(제출 실패의 이유이며 `VK_ERROR_DEVICE_LOST` 인지 가립니다). */
            [[nodiscard]] VkResult getLastResult() const { return _lastResult; }

        private:
            const ScopedDeferredLog _deferredLog; ///< 풀 잠금보다 먼저 — 잠금을 쥔 동안 남긴 줄은 놓은 뒤에 쓴다
            UniqueLock<mutex>       _poolLock;
            VkDevice                _device;
            VkCommandPool           _commandPool;
            VkCommandBuffer         _commandBuffer;
            VkResult                _lastResult{ VK_SUCCESS };
        };
    } // namespace
} // namespace sw

namespace sw
{
    VulkanRHIDevice::VulkanRHIDevice( uint32 deviceGeneration )
        : IRHIDevice{ deviceGeneration }
        , _instance{ nullptr }
        , _debugMessenger{ nullptr }
        , _physicalDevice{ nullptr }
        , _device{ nullptr }
        , _graphicsQueue{ nullptr }
        , _graphicsQueueFamilyIndex{ 0 }
        , _asyncComputeQueue{ nullptr }
        , _swapChain{}
        , _offscreenRenderPass{ nullptr }
        , _commandPool{ nullptr }
        , _oneShotCommandPool{ nullptr }
        , _oneShotMutex{}
        , _queueMutex{}
        , _liveCommandLists{}
        , _frameSegmentCursor{ 0 }
        , _timestampPeriod{ 0.0f }
        , _activeFrameBuffer{ nullptr }
        , _timestampPool{ nullptr }
        , _clockQueryPool{ nullptr }
        , _timestampFrame{}
        , _listCommandBuffer{}
        , _listInFlightFence{}
        , _windowSwapChains{}
        , _listPendingAcquireWait{}
        , _listPendingComputeWait{}
        , _listSubmitWaitSemaphore{}
        , _listSubmitWaitStage{}
        , _listSubmitSignalSemaphore{}
        , _listAsyncSignal{}
        , _listAsyncSignalWaited{}
        , _listAsyncSemaphorePool{}
        , _asyncSemaphoreCursor{ 0 }
        , _pHWnd{ nullptr }
        , _pDisplayHandle{ nullptr }
        , _surfaceKind{ NativeSurfaceKind::Win32 }
        , _wsiKind{ VulkanWsiKind::None }
        , _requestedExtent{}
        , _depthFormat{ 0 }
        , _surfaceLostCount{ 0 }
        , _bFrameStarted{ SW_FALSE }
        , _bEnableValidationLayers{ SW_FALSE }
        , _bMultiDrawIndirect{ SW_FALSE }
        , _bDrawIndirectCount{ SW_FALSE }
        , _bFastIndirectDraw{ SW_FALSE }
        , _bTileBasedRenderer{ SW_FALSE }
        , _bLazilyAllocatedMemory{ SW_FALSE }
        , _bFragmentShadingRate{ SW_FALSE }
        , _bRasterOrderAttachmentAccess{ SW_FALSE }
        , _bSamplerAnisotropy{ SW_FALSE }
        , _bFillModeNonSolid{ SW_FALSE }
        , _bDepthClamp{ SW_FALSE }
        , _bIndependentBlend{ SW_FALSE }
        , _bGeometryShader{ 0 }
        , _bTessellationShader{ 0 }
        , _bSwapChainDirty{ SW_FALSE }
        , _bDepthHasStencil{ SW_FALSE }
        , _bSwapChainColorSpace{ SW_FALSE }
        , _bMemoryBudget{ SW_FALSE }
        , _bSurfaceLost{ SW_FALSE }
        , _bDeviceFault{ SW_FALSE }
        , _bFragmentStores{ SW_FALSE }
        , _bWaveOperations{ SW_FALSE }
        , _bGPUAssistedValidationRequested{ SW_FALSE }
        , _bSynchronizationValidationRequested{ SW_FALSE }
        , _bWriteAllRingSetsNow{ SW_FALSE }
        , _bSwapChainRecreateFailing{ SW_FALSE }
        , _breadcrumbMode{ VulkanBreadcrumbMode::None }
        , _pCmdSetCheckpoint{ nullptr }
        , _pGetCheckpointData{ nullptr }
        , _pCmdWriteBufferMarker{ nullptr }
        , _pSetHDRMetadata{ nullptr }
        , _pCmdDrawIndirectCount{ nullptr }
        , _pCmdDrawIndexedIndirectCount{ nullptr }
        , _breadcrumbBuffer{ VK_NULL_HANDLE }
        , _breadcrumbMemory{}
        , _pBreadcrumbMapped{ nullptr }
        , _bTimestampEnabled{ SW_FALSE }
        , _timestampRing{}
        , _defaultSampler{ nullptr }
        , _pipelineLayout{ nullptr }
        , _descriptorPool{ nullptr }
        , _arrStaticSampler{}
        , _gpuBuffers{ _frameFenceRing }
        , _constantBufferMirror{}
        , _bufferRegistry{ kBindlessBufferCapacity }
        , _uavRegistry{ kBindlessBufferCapacity, kBindlessStorageImageCount }
        , _textureUAVRegistry{ kBindlessStorageImageCount }
        , _arrBufferReadSlot{ makeFixedCountArray<atomic<RHIBufferHandle>, kBindlessBufferCapacity>() }
        , _arrUAVBufferReadSlot{ makeFixedCountArray<atomic<RHIBufferHandle>, kBindlessBufferCapacity>() }
        , _arrBufferReadSlice{ makeFixedCountArray<atomic<uint64>, kBindlessBufferCapacity>() }
        , _gpuTextures{ _frameFenceRing }
        , _renderPassCache{}
        , _textureRegistry{ kBindlessTextureCount }
        , _slotSetLayout{ nullptr }
        , _textureSetLayout{ nullptr }
        , _arrTextureSet{}
        , _arrFrameDescriptorPoolSet{}
        , _listCmdListDescriptorPoolSet{}
        , _bindlessDummyImage{ nullptr }
        , _bindlessDummyView{ nullptr }
        , _bindlessDummyMemory{}
        , _dummyStorage{ nullptr }
        , _dummyStorageMemory{}
        , _dummyUBO{ nullptr }
        , _dummyUBOMemory{}
        , _pipelineStates{ _frameFenceRing }
        , _pipelineCache{ nullptr }
        , _readbackTable{}
        , _transferFenceQueue{ _transferSerials }
        , _uploadRing{}
        , _readbackRing{}
        , _transferMutex{}
        , _transferCommandPool{ nullptr }
        , _transferJobMutex{}
        , _listFreeTransferJob{}
        , _frameStreamContext{ nullptr }
        , _lastSubmittedEventMarker{}
        , _submittedMarkerMutex{}
    {
    }

    VulkanRHIDevice::~VulkanRHIDevice()
    {
        shutdown();
    }

    VulkanRHIDevice::VulkanHeapMemory::~VulkanHeapMemory()
    {
        if ( _pOwner != nullptr )
            _pOwner->freeHeap( _memory );
    }

    IRHICommandContext* VulkanRHIDevice::getFrameStreamContext()
    {
        return _frameStreamContext.get();
    }

    // 길이 유지(긴 함수 정리 기준): 인스턴스 · 물리 디바이스 · 논리 디바이스 · 스왑체인 생성의 순서가 곧 의미라 나누지 않는다.
    bool VulkanRHIDevice::initializeInternal( const RHIDeviceDesc& deviceDesc )
    {
        const RHISwapChainDesc& desc = deviceDesc._swapChain;
#if defined( SW_PLATFORM_WINDOWS )
        // Windows 의 표면은 Win32 `HWND` 다 — 핸들이 Win32 표면의 것이 아니면 HWND 로 읽지 않고 오류로 멈춘다.
        if ( desc.tryGetWin32Handle( _pHWnd ) == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.VulkanWindowsNeedsWin32", "Vulkan on Windows needs a Win32 surface" );
            return false;
        }
#elif defined( SW_PLATFORM_POSIX )
        _pHWnd = desc._pWindowHandle; // 종류별 읽기는 `createSurface` 의 `_wsiKind` 가 고른다(`_surfaceKind` 에서 정한다)
#else
    #error "Unsupported platform"
#endif
        _pDisplayHandle  = desc._pWindowDisplay;
        _surfaceKind     = desc._surfaceKind;
        _requestedExtent = desc._extent;

        // 업로드 스테이징 크기는 EngineConfig 의 `_rhi` 값이다. 없으면(0) 짐작하지 않고 멈춘다.
        if ( deviceDesc._uploadStagingBytes == 0 )
        {
            SW_LOG_ERROR_ID( "Vulkan.UploadStagingMissing", "EngineConfig _rhi._uploadStagingMegabytes must be > 0 - the Vulkan backend does not start" );
            return false;
        }
        _uploadStagingBytes = deviceDesc._uploadStagingBytes;
        if ( deviceDesc._uploadStagingIdleFrames == 0 )
        {
            SW_LOG_ERROR_ID( "Vulkan.UploadStagingIdleFramesMissing", "EngineConfig _rhi._uploadStagingIdleFrames must be > 0 - the Vulkan backend does not start" );
            return false;
        }
        _uploadStagingIdleFrames = deviceDesc._uploadStagingIdleFrames;
        if ( deviceDesc._pipelineCacheSaveIntervalSeconds <= Duration::zero() )
        {
            SW_LOG_ERROR_ID( "Vulkan.PipelineCacheSaveIntervalMissing", "EngineConfig _rhi._pipelineCacheSaveIntervalSeconds must be > 0 - the Vulkan backend does not start" );
            return false;
        }
        _pipelineCacheSaveIntervalSeconds = deviceDesc._pipelineCacheSaveIntervalSeconds;

        // 검증 레이어는 배포가 아닌 구성(레이어를 싣는 구성, `SW_VULKAN_VALIDATION`)에 컴파일돼 있고 켤지는 장치를 만들 때 정한다
        // (EngineConfig `_rhi._validationLayer`, `-rhi-validation` — 언리얼 `-vulkandebug`). 레이어가 없으면 아래 레이어 확인이 끈다.
#if defined( SW_VULKAN_VALIDATION )
        _bEnableValidationLayers = deviceDesc._bValidationLayer ? SW_TRUE : SW_FALSE;
#endif
        // 검증 스위치(EngineConfig _rhi)는 검증 레이어를 켠 실행에서만 듣는다. 끈 실행에서 켜 두었으면 듣지 않는다고 알린다.
        _bGPUAssistedValidationRequested     = deviceDesc._bGPUBasedValidation ? SW_TRUE : SW_FALSE;
        _bSynchronizationValidationRequested = deviceDesc._bSynchronizationValidation ? SW_TRUE : SW_FALSE;
        if ( _bEnableValidationLayers == SW_FALSE && ( deviceDesc._bGPUBasedValidation || deviceDesc._bSynchronizationValidation ) )
            SW_LOG_WARNING_ID( "Vulkan.ValidationSwitchWithoutLayer", "EngineConfig _rhi asks for GPU-assisted or synchronization validation, but the Vulkan validation layer is off (_rhi._validationLayer, -rhi-validation) - ignored" );

        // 백버퍼 포맷 · 개수는 백엔드 간 계약값이다. 스왑체인 재생성 때도 같은 요청을 써야 하므로 보관한다.
        _swapChain.setRequested( desc._sdrFormat, desc._bufferCount );

        BLOCK( "Validation Layer Setup" )
        {
#if defined( SW_PLATFORM_WINDOWS )
            if ( _bEnableValidationLayers == SW_TRUE )
            {
                AbsolutePath execDir       = ProcessRoots::get()._binary;
                bool         bLayerPathSet = true;
                if ( FileUtil::exists( execDir.join( "VkLayer_khronos_validation.json" ) ) )
                {
                    bLayerPathSet = Process::trySetEnvironment( "VK_ADD_LAYER_PATH", execDir.str() ) && Process::trySetEnvironment( "VK_LAYER_PATH", execDir.str() );
                }
                else
                {
                    string vulkanSdkEnv;
                    if ( Process::tryReadEnvironmentNonEmpty( "VULKAN_SDK", vulkanSdkEnv ) )
                        bLayerPathSet = Process::trySetEnvironment( "VK_ADD_LAYER_PATH", FileUtil::toDiskPath( vulkanSdkEnv ).join( "Bin" ).str() );
                }
                if ( bLayerPathSet == false )
                    SW_LOG_WARNING_ID( "Vulkan.CouldNotPointVulkan", "Could not point the Vulkan loader at the validation layer - the layer check below decides" );
            }
#endif

            if ( _bEnableValidationLayers == SW_TRUE && supportsValidationLayer() == false )
            {
                // 리눅스는 시스템 패키지(vulkan-validationlayers)의 레이어를 찾는다 — vcpkg 포트는 Windows 만 짓는다(Bin 옆 VK_LAYER_PATH).
                SW_LOG_WARNING_ID( "Vulkan.VulkanValidationLayersRequested", "Vulkan Validation Layers requested, but VK_LAYER_KHRONOS_validation was not found - running without validation "
                                                                             "(Linux: install the vulkan-validationlayers package)" );
                _bEnableValidationLayers = SW_FALSE;
            }
        }
        markInitPhase( "validation" );

        BLOCK( "Instance / Surface / Logical Device" )
        {
            if ( createInstance() == false )
                return false;

            createDebugMessenger();
            markInitPhase( "instance" );

            if ( _swapChain.createSurface( _instance, _pHWnd, _pDisplayHandle, _wsiKind ) == false )
                return false;
            markInitPhase( "surface" );

            if ( pickPhysicalDevice( deviceDesc._bSoftwareAdapter, deviceDesc._bPreferMinimumPower ) == false )
                return false;
            markInitPhase( "adapter" );

            if ( selectDepthFormat() == false )
            {
                SW_LOG_ERROR_ID( "Vulkan.NoSupportedDepthStencil", "No supported depth/stencil format on this GPU." );
                return false;
            }

            if ( createLogicalDevice() == false )
                return false;
            markInitPhase( "device" );
        }

        BLOCK( "Swapchain / RenderPass / Framebuffers" )
        {
            // 색 공간 확장은 인스턴스가 정했다 — 주 스왑체인은 SDR 로 만들고 `setBackBufferColorSpace` 가 바꾼다.
            _swapChain.setRequestedColorSpace( desc._colorSpace, _bSwapChainColorSpace != SW_FALSE );
            if ( _swapChain.create( _physicalDevice, _device, _requestedExtent, isVSyncEnabled() ) == false )
                return false;

            if ( _swapChain.createFramebuffers( _device ) == false )
                return false;
            markInitPhase( "swapchain" );
        }

        BLOCK( "Command Pool / Sync Objects" )
        {
            if ( createCommandPool() == false )
                return false;

            if ( createCommandBuffers() == false )
                return false;

            if ( _swapChain.createSemaphores( _device, constant::render::kMaxFrameCountInFlight ) == false )
                return false;

            if ( createFrameFences() == false )
                return false;
            markInitPhase( "commands" );
        }

        BLOCK( "Transfer Pool / Staging Rings" )
        {
            if ( initializeTransfers( deviceDesc ) == false )
                return false;
            markInitPhase( "transfers" );
        }

        BLOCK( "Descriptor / Pipeline Layout" )
        {
            if ( createDescriptorResources() == false )
            {
                SW_LOG_ERROR_ID( "Vulkan.FailedCreateDescriptorPipeline", "Failed to create descriptor / pipeline layout resources." );
                return false;
            }
            if ( ensureTextureSet() == false )
            {
                SW_LOG_ERROR_ID( "Vulkan.FailedCreateBindlessTexture", "Failed to create the bindless texture set." );
                return false;
            }
            markInitPhase( "descriptors" );
        }

        (void)initializePipelineCache(); // 캐시가 없으면 파이프라인을 처음부터 만들 뿐이다 — 실패는 initializePipelineCache 가 경고로 남긴다
        markInitPhase( "pipelineCache" );
        _frameStreamContext = sw::make_unique<VulkanRHICommandContext>( this, false );

        SW_LOG_INFO_ID( "Vulkan.VulkanRHIBackendDevice", "Vulkan RHI Backend Device Initialized Successfully (Validation Layers: %#)", _bEnableValidationLayers == SW_TRUE ? "ENABLED" : "DISABLED" );
        return true;
    }

    void VulkanRHIDevice::writeConstantBufferSlot( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size )
    {
        VulkanBufferRecord* pRecord                     = resolveAllocatedBuffer( buffer );
        const bool          bCannotUpdateConstantBuffer = pRecord == nullptr || pRecord->_cbSlotSize == 0 || pRecord->_memory._pMapped == nullptr || pData == nullptr || size == 0 ||
                                                 offset >= pRecord->_cbSlotSize;
        if ( bCannotUpdateConstantBuffer )
            return;
        const uint32 slotSize    = pRecord->_cbSlotSize;
        const uint32 copyBytes   = MathUtil::min( size, slotSize - offset ); // 페이지 구간이면 그 칸 안에서 자른다
        const size_t writeOffset = static_cast<size_t>( slot ) * slotSize + offset;
        Memory::copy( pRecord->_memory._pMapped + writeOffset, pData, copyBytes );
        _memoryAllocator.flush( pRecord->_memory, writeOffset, copyBytes );
    }

    void VulkanRHIDevice::fillConstantBufferSlot()
    {
        // 칸 크기는 버퍼 레코드에서 락 없이 읽는다(`VulkanBufferRecord::_cbSlotSize`). 그림자 표는 제 뮤텍스가 지킨다.
        _constantBufferMirror.fillSlot( getFrameSlot() % constant::render::kMaxFrameCountInFlight,
                                        [this]( RHIBufferHandle buffer, uint32 slot, uint32 offset, const void* pData, uint32 size )
        { writeConstantBufferSlot( buffer, slot, offset, pData, size ); } );
    }

    void VulkanRHIDevice::detachCommandRecordingInternal()
    {
        // 뗀 리스트는 제 커맨드 버퍼 쌍을 부순다. 안 그러면 그쪽 소멸자가 죽은 디바이스에 반납하려 들고, 풀은 새어 검증 레이어가 잡는다.
        _frameStreamContext.reset();
        _liveCommandLists.detachAll();
    }

    // 길이 유지(긴 함수 정리 기준): 생성의 역순으로 놓는 해제 목록(GPU 유휴 대기 뒤)이라 나누지 않는다.
    void VulkanRHIDevice::shutdownInternal()
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        if ( _device )
        {
            // 전송을 기다리던 해제는 프레임 해제 큐로 넘어가므로 아래의 `abandonReleases` 보다 먼저 놓는다.
            shutdownTransfers();
            for ( vector<VkSemaphore>& listPool : _listAsyncSemaphorePool )
            {
                for ( VkSemaphore semaphore : listPool )
                {
                    vkDestroySemaphore( _device, semaphore, nullptr );
                }
                listPool.clear();
            }
            _asyncComputeQueue = VK_NULL_HANDLE;
            if ( _commandPool )
            {
                vkDestroyCommandPool( _device, _commandPool, nullptr );
                _commandPool = VK_NULL_HANDLE;
            }
            if ( _oneShotCommandPool )
            {
                vkDestroyCommandPool( _device, _oneShotCommandPool, nullptr );
                _oneShotCommandPool = VK_NULL_HANDLE;
            }
            // 해제 큐를 버퍼 표를 비우기 전에 한 번 비운다 — 업로드 배치 · 버퍼 해제 대리자가 표를 해석하므로, 표가 빈 뒤에 돌면 해석 실패 길이 생긴다.
            // GPU 는 종료 2 단계(waitIdle)에서 쉬었다. 아래 텍스처 정리가 새로 거는 프레임버퍼 해제는 뒤의 flushAll 이 놓는다.
            abandonReleases();
            shutdownUploads();

            _gpuBuffers.forEach( [this]( VulkanBufferRecord& record )
            {
                _memoryAllocator.destroyBuffer( record._buffer, record._memory );
            } );
            _gpuBuffers.clear();
            _constantBufferMirror.clear();
            for ( StructuredUploadSlot& slot : _arrStructuredUploadSlot )
            {
                _memoryAllocator.destroyBuffer( slot._buffer, slot._memory );
                slot = StructuredUploadSlot{};
            }
            _recordingState = VulkanRecordingState{};

            _gpuTextures.forEach( [this]( VulkanTextureRecord& record )
            {
                destroyOffscreenFramebuffer( record );
                for ( VkImageView sliceView : record._listSliceView )
                {
                    vkDestroyImageView( _device, sliceView, nullptr );
                }
                record._listSliceView.clear();
                // 뷰는 이미지보다 반드시 먼저 없앤다. 깊이 텍스처의 `_sampleView` 도 포함한다(빠뜨리면 살아 있는 뷰를
                // 두고 vkDestroyImage 를 부른다). destroyTexture 경로도 둘 다 지운다.
                if ( record._imageView != VK_NULL_HANDLE )
                    vkDestroyImageView( _device, record._imageView, nullptr );
                if ( record._sampleView != VK_NULL_HANDLE )
                    vkDestroyImageView( _device, record._sampleView, nullptr );
                _memoryAllocator.destroyImage( record._image, record._memory );
            } );
            // 힙 핸들 표를 텍스처 표보다 먼저 비운다 — 이미지는 위에서 모두 지웠고, 남은 참조(레코드 · 해제 대리자)가 놓일 때 장치가 아직 살아 있다.
            _mapTransientHeap.clear();
            _gpuTextures.clear();
            // 오프스크린 프레임버퍼는 해제 큐로 놓인다(`enqueueFramebufferRelease`). GPU 는 2 단계에서 이미 쉬고 있으니 디바이스가 살아 있는 지금 부른다 —
            // 남기면 해제 큐의 소멸자가 부순 VkDevice 로 vkDestroyFramebuffer 를 부른다(`IRHIDevice::shutdown` 이 단언한다).
            abandonReleases();
            _bufferRegistry.clear(); // 빈 목록도 함께 — 남기면 다음 장치가 표 밖 번호를 낸다
            _uavRegistry.clear();
            _textureUAVRegistry.clear();
            for ( uint32 index = 0; index < kBindlessBufferCapacity; ++index )
            {
                publishBufferReadSlot( RHIDescriptorIndex{ index }, false, nullptr );
                publishBufferReadSlot( RHIDescriptorIndex{ index }, true, nullptr );
            }
            // 합성 프레임버퍼 · PSO 호환 RP · desc RP 는 캐시가 한 번에 놓는다. 스왑체인 RP 는 아래에서 스왑체인이 놓는다.
            _renderPassCache.destroyAll( _device );
            _textureRegistry.clear();

            for ( VkDescriptorSet& textureSet : _arrTextureSet )
            {
                textureSet = VK_NULL_HANDLE; // 디스크립터 풀이 소유한다
            }
            {
                UniqueLock<RHIBindlessMutex> registryLock{ _bindlessMutex };
                _bindlessRingMirror.clear();
                _storageRingMirror.clear();
            }
            if ( _textureSetLayout )
            {
                vkDestroyDescriptorSetLayout( _device, _textureSetLayout, nullptr );
                _textureSetLayout = nullptr;
            }
            if ( _slotSetLayout )
            {
                vkDestroyDescriptorSetLayout( _device, _slotSetLayout, nullptr );
                _slotSetLayout = nullptr;
            }
            for ( VulkanDescriptorPoolSet& poolSet : _arrFrameDescriptorPoolSet )
            {
                destroyDescriptorPoolSet( poolSet );
            }
            // 목록은 잠금 아래에서 꺼내고 장치 호출(풀 부수기)은 잠금 밖에서 한다(잠금은 잎 잠금, 결정 5-3).
            vector<unique_ptr<VulkanDescriptorPoolSet>> listPoolSet;
            {
                ScopedLock<mutex> lock{ _commandListPoolMutex };
                listPoolSet.swap( _listCmdListDescriptorPoolSet );
            }
            for ( unique_ptr<VulkanDescriptorPoolSet>& pPoolSet : listPoolSet )
            {
                if ( pPoolSet != nullptr )
                    destroyDescriptorPoolSet( *pPoolSet );
            }
            _memoryAllocator.destroyBuffer( _dummyUBO, _dummyUBOMemory );
            _dummyUBO       = nullptr;
            _dummyUBOMemory = VulkanAllocation{};
            _memoryAllocator.destroyBuffer( _dummyStorage, _dummyStorageMemory );
            _dummyStorage       = nullptr;
            _dummyStorageMemory = VulkanAllocation{};
            if ( _bindlessDummyView )
            {
                vkDestroyImageView( _device, _bindlessDummyView, nullptr );
                _bindlessDummyView = nullptr;
            }
            _memoryAllocator.destroyImage( _bindlessDummyImage, _bindlessDummyMemory );
            _bindlessDummyImage  = nullptr;
            _bindlessDummyMemory = VulkanAllocation{};

            // 타임스탬프 쿼리 풀은 계측을 켠 적이 있으면 있다. 안 부수면 검증 레이어가 종료 때 새는 객체로 잡는다.
            if ( _timestampPool != VK_NULL_HANDLE )
            {
                vkDestroyQueryPool( _device, _timestampPool, nullptr );
                _timestampPool = VK_NULL_HANDLE;
            }
            if ( _clockQueryPool != VK_NULL_HANDLE )
            {
                vkDestroyQueryPool( _device, _clockQueryPool, nullptr );
                _clockQueryPool = VK_NULL_HANDLE;
            }

            if ( _defaultSampler )
            {
                vkDestroySampler( _device, _defaultSampler, nullptr );
                _defaultSampler = nullptr;
            }
            {
                ScopedLock<mutex> lock{ _commandListPoolMutex };
                for ( const VulkanCommandListEntry& entry : _listFreeCmdListEntry )
                {
                    if ( entry._pool != VK_NULL_HANDLE )
                        vkDestroyCommandPool( _device, entry._pool, nullptr );
                }
                _listFreeCmdListEntry.clear();
            }

            _pipelineStates.forEach( [this]( VulkanPipelineStateRecord& pso )
            {
                if ( pso._pipeline != VK_NULL_HANDLE )
                    vkDestroyPipeline( _device, pso._pipeline, nullptr );
            } );
            _pipelineStates.clear();

            if ( _pipelineLayout )
                vkDestroyPipelineLayout( _device, _pipelineLayout, nullptr );
            if ( _descriptorPool )
            {
                getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( _descriptorPool ) );
                vkDestroyDescriptorPool( _device, _descriptorPool, nullptr );
            }
            for ( VkSampler& sampler : _arrStaticSampler )
            {
                if ( sampler != VK_NULL_HANDLE )
                    vkDestroySampler( _device, sampler, nullptr );
                sampler = VK_NULL_HANDLE;
            }

            for ( const unique_ptr<VulkanRHISwapChain>& pWindow : _windowSwapChains.getOwnedList() )
            {
                pWindow->destroy( _device );
                pWindow->destroyRenderPasses( _device );
                pWindow->destroySemaphores( _device );
                pWindow->destroySurface( _instance );
            }
            _windowSwapChains.clear();
            _swapChain.destroy( _device );
            _swapChain.destroyRenderPasses( _device );
            _swapChain.destroySemaphores( _device );
            destroyFrameFences();

            if ( _offscreenRenderPass )
            {
                vkDestroyRenderPass( _device, _offscreenRenderPass, nullptr );
                _offscreenRenderPass = nullptr;
            }
            savePipelineCache();
            destroyBreadcrumbBuffer();
            _memoryAllocator.shutdown(); // 자원 · 해제 큐가 모두 놓은 뒤다 — 남은 할당은 이름과 함께 오류로 남는다
            vkDestroyDevice( _device, nullptr );
            _device = nullptr;
        }

        if ( _bEnableValidationLayers == SW_TRUE && _debugMessenger )
        {
            DestroyDebugUtilsMessengerEXT( _instance, _debugMessenger, nullptr );
            _debugMessenger = nullptr;
        }
        _swapChain.destroySurface( _instance );
        if ( _instance )
        {
            vkDestroyInstance( _instance, nullptr );
            _instance = nullptr;
        }
    }

    void* VulkanRHIDevice::getNativeTexturePointer( RHITextureHandle texture ) const
    {
        const VulkanTextureRecord* pTextureRecord = resolveTexture( texture );
        return ( pTextureRecord != nullptr && pTextureRecord->_imageView != VK_NULL_HANDLE ) ? reinterpret_cast<void*>( pTextureRecord->_imageView ) : nullptr;
    }

    void VulkanRHIDevice::reportBufferPlacement( RHIBufferHandle buffer ) const
    {
        const VulkanBufferRecord* const pRecord = resolveAllocatedBuffer( buffer );
        if ( pRecord != nullptr )
            _memoryAllocator.reportPlacement( pRecord->_memory );
    }

    VulkanRHIDevice::VulkanBufferRecord* VulkanRHIDevice::resolveAllocatedBuffer( RHIBufferHandle handle )
    {
        return _gpuBuffers.get( handle );
    }

    const VulkanRHIDevice::VulkanBufferRecord* VulkanRHIDevice::resolveAllocatedBuffer( RHIBufferHandle handle ) const
    {
        return _gpuBuffers.get( handle );
    }

    VulkanRHIDevice::VulkanTextureRecord* VulkanRHIDevice::resolveTexture( RHITextureHandle handle )
    {
        return _gpuTextures.get( handle );
    }

    const VulkanRHIDevice::VulkanTextureRecord* VulkanRHIDevice::resolveTexture( RHITextureHandle handle ) const
    {
        return _gpuTextures.get( handle );
    }

    bool VulkanRHIDevice::queryGPUMemoryBudgetInternal( RHIMemoryBudget& outBudget )
    {
        return _memoryAllocator.queryBudget( outBudget );
    }

    optional<vector<RHIMemoryHeapStats>> VulkanRHIDevice::queryGPUMemoryHeaps() const
    {
        return _memoryAllocator.queryHeaps();
    }

    RHIBufferHandle VulkanRHIDevice::createVulkanBuffer( uint64 sizeBytes, uint32 usageFlags, uint32 cbSlotSize, VulkanBufferMemory placement, const utf8* pName )
    {
        if ( _device == nullptr || sizeBytes == 0 )
            return nullptr;

        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size        = MathUtil::align( sizeBytes, static_cast<uint64>( constant::render::kConstantBufferAlignment ) );
        bufferInfo.usage       = usageFlags;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;

        VulkanBufferRecord record{};
        if ( _memoryAllocator.createBuffer( bufferInfo, placement, pName, record._buffer, record._memory ) == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.FailedCreateVkBufferUsage", "Failed to create the VkBuffer '%#' (%# bytes, usage=0x%#).", pName, sizeBytes, usageFlags );
            return nullptr;
        }
        record._sizeBytes  = sizeBytes;
        record._usage      = usageFlags;
        record._cbSlotSize = cbSlotSize;

        return _gpuBuffers.insert( record );
    }

    namespace
    {
        /**
         * @brief @p physicalDevice 의 파이프라인 캐시 파일(`<Bin>/Saved/ShaderCacheSubsystem/vk_pipeline_cache_…bin` — `RHIPipelineCacheFile::makeRelativePath`)입니다.
         * @details 작업 폴더가 아니라 실행 파일 폴더 기준이다 — 병렬 실행(ctest -j · 시나리오 행렬)도 같은 `Bin` 을 쓰고, 이 캐시는 같은 빌드의 실행끼리 나누는 것이 목적이다(쓰기는 원자적 바꿔치기라 겹쳐도 깨지지 않는다).
         *          장치 · 드라이버마다 파일이 따로다(`RHIPipelineCacheFile`, R-13).
         */
        AbsolutePath getVulkanPipelineCachePath( VkPhysicalDevice physicalDevice )
        {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties( physicalDevice, &properties );
            return ProcessRoots::get()._saved.join( RHIPipelineCacheFile::makeRelativePath( "vk_pipeline_cache", properties.vendorID, properties.deviceID, properties.driverVersion ) );
        }

        struct VulkanRHIDeviceInternal
        {
            /**
             * @brief 장치 고르기 · 능력 깃발이 읽는 값을 @p device 에서 묻습니다. 1.1 · 1.2 속성 구조체를 쓰므로 요구 판(1.2) 이상인 장치만 부른다.
             * @details 서브그룹 · 드라이버 ID 는 VkPhysicalDeviceVulkan11Properties · VkPhysicalDeviceVulkan12Properties 의 멤버다
             *          (https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceVulkan11Properties.html ·
             *          https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceVulkan12Properties.html).
             */
            static VulkanPhysicalDeviceProbe readProbe( VkPhysicalDevice device )
            {
                VkPhysicalDeviceVulkan12Properties properties12{};
                properties12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_PROPERTIES;
                VkPhysicalDeviceVulkan11Properties properties11{};
                properties11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_PROPERTIES;
                properties11.pNext = &properties12;
                VkPhysicalDeviceProperties2 properties2{};
                properties2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2;
                properties2.pNext = &properties11;
                vkGetPhysicalDeviceProperties2( device, &properties2 );
                VkPhysicalDeviceFeatures features{};
                vkGetPhysicalDeviceFeatures( device, &features );
                VkPhysicalDeviceMemoryProperties memory{};
                vkGetPhysicalDeviceMemoryProperties( device, &memory );

                const VkPhysicalDeviceLimits& limits = properties2.properties.limits;
                VulkanPhysicalDeviceProbe     probe;
                probe._maxComputeWorkGroupInvocations      = limits.maxComputeWorkGroupInvocations;
                probe._maxComputeWorkGroupSizeX            = limits.maxComputeWorkGroupSize[0];
                probe._maxPerStageDescriptorStorageBuffers = limits.maxPerStageDescriptorStorageBuffers;
                probe._maxSetUniformBuffersDynamic         = limits.maxDescriptorSetUniformBuffersDynamic;
                probe._minUniformBufferOffsetAlignment     = static_cast<uint32>( limits.minUniformBufferOffsetAlignment );
                probe._maxPushConstantsSize                = limits.maxPushConstantsSize;
                probe._maxColorAttachments                 = limits.maxColorAttachments;
                // 텍스처 세트 한도는 1.2 속성 구조체에 있다(VkPhysicalDeviceDescriptorIndexingProperties 와 같은 칸).
                probe._maxPerStageUpdateAfterBindSampledImages    = properties12.maxPerStageDescriptorUpdateAfterBindSampledImages;
                probe._maxSetUpdateAfterBindSampledImages         = properties12.maxDescriptorSetUpdateAfterBindSampledImages;
                probe._maxPerStageUpdateAfterBindStorageImages    = properties12.maxPerStageDescriptorUpdateAfterBindStorageImages;
                probe._maxSetUpdateAfterBindStorageImages         = properties12.maxDescriptorSetUpdateAfterBindStorageImages;
                probe._maxSetUpdateAfterBindUniformBuffersDynamic = properties12.maxDescriptorSetUpdateAfterBindUniformBuffersDynamic;
                probe._limits._maxComputeSharedMemoryBytes        = limits.maxComputeSharedMemorySize;
                probe._limits._maxConstantBufferBytes             = limits.maxUniformBufferRange;
                probe._limits._maxStorageBufferBytes              = limits.maxStorageBufferRange;
                probe._limits._maxTextureDimension2D              = MathUtil::min( limits.maxImageDimension2D, limits.maxImageDimensionCube );
                probe._limits._maxTextureArrayLayers              = limits.maxImageArrayLayers;
                probe._subgroupSupportedStages                    = properties11.subgroupSupportedStages;
                probe._subgroupSupportedOperations                = properties11.subgroupSupportedOperations;
                probe._driverID                                   = static_cast<uint32>( properties12.driverID );
                probe._bMultiDrawIndirect                         = features.multiDrawIndirect == VK_TRUE ? SW_TRUE : SW_FALSE;
                for ( uint32 typeIndex = 0; typeIndex < memory.memoryTypeCount; ++typeIndex )
                {
                    if ( ( memory.memoryTypes[typeIndex].propertyFlags & VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT ) != 0 )
                        probe._bLazilyAllocatedMemory = SW_TRUE;
                }
                return probe;
            }

            /** @brief 표 기능 하나의 Vulkan 짝입니다. 코어 · 1.1 · 1.2 기능 구조체의 멤버이고, 모두 없으면 짝이 없는(늘 있는) 기능이다. */
            struct FeatureSlot
            {
                VkBool32 VkPhysicalDeviceFeatures::* _pCore{ nullptr };
                VkBool32 VkPhysicalDeviceVulkan11Features::* _p11{ nullptr };
                VkBool32 VkPhysicalDeviceVulkan12Features::* _p12{ nullptr };
                VkBool32 VkPhysicalDeviceVulkan12Features::* _p12Alternative{ nullptr }; ///< 둘 중 하나로 켜지는 capability(Int64Atomics)의 다른 멤버
                VkBool32 VkPhysicalDeviceVulkan12Features::* _p12Companion{ nullptr };   ///< `_p12` 와 함께 있어야만 켜는 멤버. 켜면 다른 셰이더를 제약하는 기능(VulkanMemoryModel)은 그 제약을 푸는 짝 없이 켜지 않는다

                bool isUnpaired() const { return _pCore == nullptr && _p11 == nullptr && _p12 == nullptr && _p12Alternative == nullptr; }
            };
            static FeatureSlot makeCore( VkBool32 VkPhysicalDeviceFeatures::* pMember )
            {
                FeatureSlot slot;
                slot._pCore = pMember;
                return slot;
            }
            static FeatureSlot make11( VkBool32 VkPhysicalDeviceVulkan11Features::* pMember )
            {
                FeatureSlot slot;
                slot._p11 = pMember;
                return slot;
            }
            static FeatureSlot make12( VkBool32 VkPhysicalDeviceVulkan12Features::* pMember, VkBool32 VkPhysicalDeviceVulkan12Features::* pAlternative = nullptr )
            {
                FeatureSlot slot;
                slot._p12            = pMember;
                slot._p12Alternative = pAlternative;
                return slot;
            }

            /**
             * @brief 표 기능의 Vulkan 짝입니다. 셰이더 기능은 명세 부록 "SPIR-V Capabilities" 표의 짝이다(https://docs.vulkan.org/spec/latest/appendices/spirvenv.html).
             * @details 셰이더 기능은 PSO 공용 입구가 셰이더와 대조한다. Float32Filterable 은 Vulkan 에선 형식 기능이라 짝이 없다.
             */
            static FeatureSlot findFeatureSlot( RHIDeviceFeature feature )
            {
                using Core = VkPhysicalDeviceFeatures;
                using V11  = VkPhysicalDeviceVulkan11Features;
                using V12  = VkPhysicalDeviceVulkan12Features;
                switch ( feature )
                {
                    case RHIDeviceFeature::IndirectFirstInstance:
                    {
                        return makeCore( &Core::drawIndirectFirstInstance );
                    }
                    case RHIDeviceFeature::IndependentBlend:
                    {
                        return makeCore( &Core::independentBlend );
                    }
                    case RHIDeviceFeature::Float32Filterable:
                    {
                        return FeatureSlot{};
                    }
                    case RHIDeviceFeature::ShaderGeometry:
                    {
                        return makeCore( &Core::geometryShader );
                    }
                    case RHIDeviceFeature::ShaderTessellation:
                    {
                        return makeCore( &Core::tessellationShader );
                    }
                    case RHIDeviceFeature::ShaderPointSize:
                    {
                        return makeCore( &Core::shaderTessellationAndGeometryPointSize );
                    }
                    case RHIDeviceFeature::ShaderFloat64:
                    {
                        return makeCore( &Core::shaderFloat64 );
                    }
                    case RHIDeviceFeature::ShaderInt64:
                    {
                        return makeCore( &Core::shaderInt64 );
                    }
                    case RHIDeviceFeature::ShaderInt16:
                    {
                        return makeCore( &Core::shaderInt16 );
                    }
                    case RHIDeviceFeature::ShaderClipDistance:
                    {
                        return makeCore( &Core::shaderClipDistance );
                    }
                    case RHIDeviceFeature::ShaderCullDistance:
                    {
                        return makeCore( &Core::shaderCullDistance );
                    }
                    case RHIDeviceFeature::ShaderSampleRate:
                    {
                        return makeCore( &Core::sampleRateShading );
                    }
                    case RHIDeviceFeature::ShaderImageCubeArray:
                    {
                        return makeCore( &Core::imageCubeArray );
                    }
                    case RHIDeviceFeature::ShaderImageGatherExtended:
                    {
                        return makeCore( &Core::shaderImageGatherExtended );
                    }
                    case RHIDeviceFeature::ShaderResourceMinLOD:
                    {
                        return makeCore( &Core::shaderResourceMinLod );
                    }
                    case RHIDeviceFeature::ShaderStorageImageMultisample:
                    {
                        return makeCore( &Core::shaderStorageImageMultisample );
                    }
                    case RHIDeviceFeature::ShaderStorageImageReadNoFormat:
                    {
                        return makeCore( &Core::shaderStorageImageReadWithoutFormat );
                    }
                    case RHIDeviceFeature::ShaderStorageImageWriteNoFormat:
                    {
                        return makeCore( &Core::shaderStorageImageWriteWithoutFormat );
                    }
                    case RHIDeviceFeature::ShaderMultiViewport:
                    {
                        return makeCore( &Core::multiViewport );
                    }
                    case RHIDeviceFeature::VertexPipelineStores:
                    {
                        return makeCore( &Core::vertexPipelineStoresAndAtomics );
                    }
                    case RHIDeviceFeature::FragmentStores:
                    {
                        return makeCore( &Core::fragmentStoresAndAtomics );
                    }
                    case RHIDeviceFeature::ShaderDrawParameters:
                    {
                        return make11( &V11::shaderDrawParameters );
                    }
                    case RHIDeviceFeature::StorageBuffer16BitAccess:
                    {
                        return make11( &V11::storageBuffer16BitAccess );
                    }
                    case RHIDeviceFeature::UniformAndStorageBuffer16BitAccess:
                    {
                        return make11( &V11::uniformAndStorageBuffer16BitAccess );
                    }
                    case RHIDeviceFeature::StoragePushConstant16:
                    {
                        return make11( &V11::storagePushConstant16 );
                    }
                    case RHIDeviceFeature::StorageInputOutput16:
                    {
                        return make11( &V11::storageInputOutput16 );
                    }
                    case RHIDeviceFeature::ShaderMultiview:
                    {
                        return make11( &V11::multiview );
                    }
                    case RHIDeviceFeature::VariablePointersStorageBuffer:
                    {
                        return make11( &V11::variablePointersStorageBuffer );
                    }
                    case RHIDeviceFeature::VariablePointers:
                    {
                        return make11( &V11::variablePointers );
                    }
                    case RHIDeviceFeature::ShaderFloat16:
                    {
                        return make12( &V12::shaderFloat16 );
                    }
                    case RHIDeviceFeature::ShaderInt8:
                    {
                        return make12( &V12::shaderInt8 );
                    }
                    case RHIDeviceFeature::StorageBuffer8BitAccess:
                    {
                        return make12( &V12::storageBuffer8BitAccess );
                    }
                    case RHIDeviceFeature::UniformAndStorageBuffer8BitAccess:
                    {
                        return make12( &V12::uniformAndStorageBuffer8BitAccess );
                    }
                    case RHIDeviceFeature::StoragePushConstant8:
                    {
                        return make12( &V12::storagePushConstant8 );
                    }
                    case RHIDeviceFeature::ShaderInt64Atomics:
                    {
                        return make12( &V12::shaderBufferInt64Atomics, &V12::shaderSharedInt64Atomics );
                    }
                    case RHIDeviceFeature::ShaderOutputLayer:
                    {
                        return make12( &V12::shaderOutputLayer );
                    }
                    case RHIDeviceFeature::ShaderOutputViewportIndex:
                    {
                        return make12( &V12::shaderOutputViewportIndex );
                    }
                    case RHIDeviceFeature::RuntimeDescriptorArray:
                    {
                        return make12( &V12::runtimeDescriptorArray );
                    }
                    case RHIDeviceFeature::UniformBufferArrayNonUniformIndexing:
                    {
                        return make12( &V12::shaderUniformBufferArrayNonUniformIndexing );
                    }
                    case RHIDeviceFeature::SampledImageArrayNonUniformIndexing:
                    {
                        return make12( &V12::shaderSampledImageArrayNonUniformIndexing );
                    }
                    case RHIDeviceFeature::StorageBufferArrayNonUniformIndexing:
                    {
                        return make12( &V12::shaderStorageBufferArrayNonUniformIndexing );
                    }
                    case RHIDeviceFeature::StorageImageArrayNonUniformIndexing:
                    {
                        return make12( &V12::shaderStorageImageArrayNonUniformIndexing );
                    }
                    case RHIDeviceFeature::UniformTexelBufferArrayNonUniformIndexing:
                    {
                        return make12( &V12::shaderUniformTexelBufferArrayNonUniformIndexing );
                    }
                    case RHIDeviceFeature::StorageTexelBufferArrayNonUniformIndexing:
                    {
                        return make12( &V12::shaderStorageTexelBufferArrayNonUniformIndexing );
                    }
                    case RHIDeviceFeature::VulkanMemoryModel:
                    {
                        // vulkanMemoryModel 을 켜면 vulkanMemoryModelDeviceScope 없이는 Device 범위를 쓸 수 없다(VUID-RuntimeSpirv-vulkanMemoryModel-06265).
                        // DXC 는 GLSL450 메모리 모델에서도 InterlockedAdd 를 Device 범위 OpAtomicIAdd 로 내므로, 짝이 없는 장치(dzn)에서는 둘 다 켜지 않는다.
                        FeatureSlot slot   = make12( &V12::vulkanMemoryModel );
                        slot._p12Companion = &V12::vulkanMemoryModelDeviceScope;
                        return slot;
                    }
                    case RHIDeviceFeature::BufferDeviceAddress:
                    {
                        return make12( &V12::bufferDeviceAddress );
                    }
                }
                return FeatureSlot{};
            }

            /** @brief 큐 호출이 돌려주는 실패 값의 이름입니다. 모르는 값은 "unknown" 이고 숫자는 로그에 같이 적힌다. */
            static const utf8* getResultName( VkResult result )
            {
                switch ( result )
                {
                    case VK_ERROR_DEVICE_LOST:
                        return "VK_ERROR_DEVICE_LOST";
                    case VK_ERROR_OUT_OF_HOST_MEMORY:
                        return "VK_ERROR_OUT_OF_HOST_MEMORY";
                    case VK_ERROR_OUT_OF_DEVICE_MEMORY:
                        return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
                    case VK_TIMEOUT:
                        return "VK_TIMEOUT";
                    default:
                        return "unknown";
                }
            }

            /** @brief VK_EXT_device_fault 의 주소 종류 이름입니다. */
            static const utf8* getFaultAddressTypeName( VkDeviceFaultAddressTypeEXT type )
            {
                switch ( type )
                {
                    case VK_DEVICE_FAULT_ADDRESS_TYPE_READ_INVALID_EXT:
                        return "read-invalid";
                    case VK_DEVICE_FAULT_ADDRESS_TYPE_WRITE_INVALID_EXT:
                        return "write-invalid";
                    case VK_DEVICE_FAULT_ADDRESS_TYPE_EXECUTE_INVALID_EXT:
                        return "execute-invalid";
                    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_UNKNOWN_EXT:
                        return "instruction-pointer-unknown";
                    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_INVALID_EXT:
                        return "instruction-pointer-invalid";
                    case VK_DEVICE_FAULT_ADDRESS_TYPE_INSTRUCTION_POINTER_FAULT_EXT:
                        return "instruction-pointer-fault";
                    default:
                        return "none";
                }
            }
        };

        constexpr VkDeviceSize kDummyUboSize = 256;
    } // namespace

    static_assert( VulkanRHIRequiredVersion::makeAPIVersion( 1, 3 ) == VK_MAKE_API_VERSION( 0, 1, 3, 0 ),
                   "VulkanRHIRequiredVersion::makeAPIVersion must encode like VK_MAKE_API_VERSION" );
    static_assert( VulkanPhysicalDeviceProbe::kShaderStageCompute == VK_SHADER_STAGE_COMPUTE_BIT && VulkanPhysicalDeviceProbe::kSubgroupBasic == VK_SUBGROUP_FEATURE_BASIC_BIT &&
                       VulkanPhysicalDeviceProbe::kSubgroupBallot == VK_SUBGROUP_FEATURE_BALLOT_BIT && VulkanPhysicalDeviceProbe::kARMProprietaryDriverID == VK_DRIVER_ID_ARM_PROPRIETARY &&
                       VulkanPhysicalDeviceProbe::kQueueGraphics == VK_QUEUE_GRAPHICS_BIT && VulkanPhysicalDeviceProbe::kQueueCompute == VK_QUEUE_COMPUTE_BIT &&
                       VulkanPhysicalDeviceProbe::kQueueTransfer == VK_QUEUE_TRANSFER_BIT && VulkanPhysicalDeviceProbe::kNoQueueFamily == VK_QUEUE_FAMILY_IGNORED,
                   "VulkanPhysicalDeviceProbe 의 비트 값이 vulkan_core.h 와 다르다" );

    static const vector<const utf8*> s_listValidationLayers = {
        "VK_LAYER_KHRONOS_validation" };

    static const vector<const utf8*> s_listDeviceExtensions = {
        VK_KHR_SWAPCHAIN_EXTENSION_NAME };

    [[maybe_unused]] static VKAPI_ATTR VkBool32 VKAPI_CALL debugCallback(
        VkDebugUtilsMessageSeverityFlagBitsEXT messageSeverity,
        VkDebugUtilsMessageTypeFlagsEXT,
        const VkDebugUtilsMessengerCallbackDataEXT* pCallbackData,
        void* )
    {
        if ( pCallbackData->pMessage != nullptr )
        {
            if ( strstr( pCallbackData->pMessage, "image has not been acquired" ) != nullptr &&
                 strstr( pCallbackData->pMessage, "performs a layout transition" ) != nullptr )
                return VK_FALSE;
        }
        // 정점 셰이더가 내보내고 픽셀 셰이더가 읽지 않는 출력은 명세상 허용된다(보간 슬롯 하나가 노는 것뿐). 셰이더 하나를 여러 픽셀 셰이더와
        // 짝지우면 늘 생기므로 언리얼 VulkanRHI 도 이 메시지를 거른다.
        if ( pCallbackData->pMessageIdName != nullptr && strstr( pCallbackData->pMessageIdName, "OutputNotConsumed" ) != nullptr )
            return VK_FALSE;

        if ( messageSeverity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT )
            SW_LOG_ERROR_ID( "Vulkan.ValidationError", "%#", pCallbackData->pMessage );
        else if ( messageSeverity >= VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT )
            SW_LOG_WARNING_ID( "Vulkan.ValidationWarning", "%#", pCallbackData->pMessage );
        else
            SW_LOG_INFO_ID( "Vulkan.ValidationInfo", "%#", pCallbackData->pMessage );
        return VK_FALSE;
    }

    void VulkanRHIDevice::syncWindowSwapChainFormats()
    {
        // 다른 창은 늘 SDR 이고 UI PSO 의 포맷(`getUITargetFormat`)을 따른다 — 주 창의 SDR 포맷이 바뀌었을 때만 그 포맷으로 다시 짓는다. HDR 전환은 창을 건드리지 않는다.
        if ( _swapChain.getColorSpace() != RHIColorSpace::SRGBNonLinear )
            return;
        for ( const unique_ptr<VulkanRHISwapChain>& pWindow : _windowSwapChains.getOwnedList() )
        {
            if ( pWindow->getActualBackBufferFormat() == _swapChain.getActualBackBufferFormat() )
                continue;
            pWindow->setRequested( _swapChain.getActualBackBufferFormat(), 0 );
            (void)rebuildWindowSwapChain( *pWindow, pWindow->getLogicalExtent() ); // 실패 알림은 안에서 남긴다. 다음 획득이 다시 본다
        }
    }

    bool VulkanRHIDevice::supportsValidationLayer()
    {
        vector<VkLayerProperties> listAvailableLayer;
        if ( enumerateVk( listAvailableLayer, "vkEnumerateInstanceLayerProperties", []( uint32* pCount, VkLayerProperties* pData )
        { return vkEnumerateInstanceLayerProperties( pCount, pData ); } ) == false )
            return false;

        for ( const utf8* pLayerName : s_listValidationLayers )
        {
            bool layerFound{ false };
            for ( const VkLayerProperties& layerProperties : listAvailableLayer )
            {
                if ( StringUtil::equals( pLayerName, layerProperties.layerName ) )
                {
                    layerFound = true;
                    break;
                }
            }
            if ( layerFound == false )
                return false;
        }
        return true;
    }

    // 길이를 나누지 않는다: 확장 · 레이어를 확인한 뒤 생성하는 백엔드 API 호출 순서가 곧 뜻이다(창 시스템 길 분기는 짧다).
    bool VulkanRHIDevice::createInstance()
    {
        VkApplicationInfo appInfo{};
        appInfo.sType              = VK_STRUCTURE_TYPE_APPLICATION_INFO;
        appInfo.pApplicationName   = "SW App";
        appInfo.applicationVersion = VK_MAKE_VERSION( 1, 0, 0 );
        appInfo.pEngineName        = "SW Engine";
        appInfo.engineVersion      = VK_MAKE_VERSION( 1, 0, 0 );
        appInfo.apiVersion         = VulkanRHIRequiredVersion::kRequiredAPIVersion;

        VkInstanceCreateInfo createInfo{};
        createInfo.sType            = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
        createInfo.pApplicationInfo = &appInfo;

        vector<const utf8*> listExtension;
        listExtension.push_back( VK_KHR_SURFACE_EXTENSION_NAME );

        vector<VkExtensionProperties> listAvailableExt;
        if ( enumerateVk( listAvailableExt, "vkEnumerateInstanceExtensionProperties", []( uint32* pCount, VkExtensionProperties* pData )
        { return vkEnumerateInstanceExtensionProperties( nullptr, pCount, pData ); } ) == false )
            return false;

#if defined( SW_PLATFORM_WINDOWS )
        if ( VulkanRHIUtil::hasExtension( listAvailableExt, VK_KHR_WIN32_SURFACE_EXTENSION_NAME ) == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.VKKHRWin32Surface", "VK_KHR_win32_surface is not available." );
            return false;
        }
        listExtension.push_back( VK_KHR_WIN32_SURFACE_EXTENSION_NAME );
        _wsiKind = VulkanWsiKind::Win32;
#elif defined( SW_PLATFORM_LINUX )
        // WSLg · gfxstream 은 흔히 xcb 만 내놓고 xlib 는 없다.
        _wsiKind = VulkanWsiKind::None;
        if ( _surfaceKind == NativeSurfaceKind::Win32 )
        {
            // 아래 X11 길로 떨어지면 HWND 를 창 ID 로 읽게 된다 — 대신하지 않고 멈춘다.
            SW_LOG_ERROR_ID( "Vulkan.VulkanLinuxNeedsX11", "Vulkan on Linux needs an X11 or Wayland surface, but the window is a Win32 surface" );
            return false;
        }
        if ( _surfaceKind == NativeSurfaceKind::Wayland )
        {
            // Wayland 창(`WaylandWindow`) — 표면은 wl_surface 라 X11 확장으로는 만들 수 없다. 대신할 것 없이 이 확장만 받는다.
            if ( VulkanRHIUtil::hasExtension( listAvailableExt, "VK_KHR_wayland_surface" ) == false )
            {
                SW_LOG_ERROR_ID( "Vulkan.WindowWaylandSurfaceBut", "The window is a Wayland surface but the Vulkan loader has no VK_KHR_wayland_surface (rebuild vulkan-loader with [wayland])" );
                return false;
            }
            listExtension.push_back( "VK_KHR_wayland_surface" );
            _wsiKind = VulkanWsiKind::Wayland;
            SW_LOG_TRACE_ID( "Vulkan.VulkanWSIVKKHR", "Vulkan WSI: VK_KHR_wayland_surface" );
        }
        else if ( VulkanRHIUtil::hasExtension( listAvailableExt, VK_KHR_XLIB_SURFACE_EXTENSION_NAME ) )
        {
            listExtension.push_back( VK_KHR_XLIB_SURFACE_EXTENSION_NAME );
            _wsiKind = VulkanWsiKind::Xlib;
            SW_LOG_TRACE_ID( "Vulkan.VulkanWSIVKKHR2", "Vulkan WSI: VK_KHR_xlib_surface" );
        }
        else if ( VulkanRHIUtil::hasExtension( listAvailableExt, VK_KHR_XCB_SURFACE_EXTENSION_NAME ) )
        {
            listExtension.push_back( VK_KHR_XCB_SURFACE_EXTENSION_NAME );
            _wsiKind = VulkanWsiKind::Xcb;
            SW_LOG_TRACE_ID( "Vulkan.VulkanWSIVKKHR3", "Vulkan WSI: VK_KHR_xcb_surface (xlib unavailable)" );
        }
        else
        {
            SW_LOG_ERROR_ID( "Vulkan.NoVulkanX11WSI", "No Vulkan X11 WSI extension (VK_KHR_xlib_surface / VK_KHR_xcb_surface). Enumerated %# instance extensions.",
                             listAvailableExt.size() );
            for ( const VkExtensionProperties& ext : listAvailableExt )
            {
                (void)ext;
                SW_LOG_TRACE_ID( "Vulkan.InstanceExt", "  instance ext: %#", ext.extensionName );
            }
            SW_LOG_ERROR_ID( "Vulkan.InstallLibxcb1DevLibx11", "Install libxcb1-dev / libx11-xcb-dev, and rebuild vcpkg vulkan-loader with [xcb,xlib]." );
            return false;
        }
#elif defined( SW_PLATFORM_ANDROID )
        // NDK 의 libvulkan.so 가 로더다 — 표면 확장은 Android 1.0 부터 늘 있다(그래도 없으면 장치가 Vulkan 을 주지 않는 것이다).
        if ( VulkanRHIUtil::hasExtension( listAvailableExt, VK_KHR_ANDROID_SURFACE_EXTENSION_NAME ) == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.NoAndroidSurfaceExtension", "VK_KHR_android_surface is not available." );
            _initResult = RHIInitResult::DriverUnsupported;
            return false;
        }
        listExtension.push_back( VK_KHR_ANDROID_SURFACE_EXTENSION_NAME );
        _wsiKind = VulkanWsiKind::Android;
#else
    #error "Unsupported platform"
#endif
        // HDR10 · scRGB 표면 색 공간(선택 — 없으면 SDR 만 낸다, `RHICapabilities::_displayOutputSupport`).
        _bSwapChainColorSpace = VulkanRHIUtil::hasExtension( listAvailableExt, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME ) ? SW_TRUE : SW_FALSE;
        if ( _bSwapChainColorSpace != SW_FALSE )
            listExtension.push_back( VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME );
        if ( _bEnableValidationLayers == SW_TRUE && VulkanRHIUtil::hasExtension( listAvailableExt, VK_EXT_DEBUG_UTILS_EXTENSION_NAME ) )
        {
            listExtension.push_back( VK_EXT_DEBUG_UTILS_EXTENSION_NAME );
        }
        else if ( _bEnableValidationLayers == SW_TRUE )
        {
            SW_LOG_WARNING_ID( "Vulkan.VulkanValidationLayerFound", "Vulkan validation layer found but VK_EXT_debug_utils is not available - running without validation" );
            _bEnableValidationLayers = SW_FALSE;
        }

        // 검증 기능(동기화 · GPU 보조)은 검증 레이어가 주는 VK_EXT_validation_features 로 켠다 — VkValidationFeaturesEXT 를 인스턴스 생성의 pNext 에 단다
        // (https://docs.vulkan.org/refpages/latest/refpages/source/VkValidationFeaturesEXT.html). 켜 달라고 했는데 레이어가 그 확장을 주지 않으면 짐작하지 않고 멈춘다.
        VkValidationFeatureEnableEXT arrValidationFeature[2]{};
        uint32                       validationFeatureCount{ 0 };
        VkValidationFeaturesEXT      validationFeatures{};
        const bool                   bValidationFeaturesRequested = _bEnableValidationLayers == SW_TRUE && ( _bGPUAssistedValidationRequested == SW_TRUE || _bSynchronizationValidationRequested == SW_TRUE );
        if ( bValidationFeaturesRequested )
        {
            vector<VkExtensionProperties> listLayerExt;
            const bool                    bLayerExtRead = enumerateVk( listLayerExt, "vkEnumerateInstanceExtensionProperties (validation layer)", []( uint32* pCount, VkExtensionProperties* pData )
                               { return vkEnumerateInstanceExtensionProperties( "VK_LAYER_KHRONOS_validation", pCount, pData ); } );
            if ( bLayerExtRead == false || VulkanRHIUtil::hasExtension( listLayerExt, VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME ) == false )
            {
                SW_LOG_ERROR_ID( "Vulkan.ValidationFeaturesMissing", "EngineConfig _rhi asks for GPU-assisted or synchronization validation, but the validation layer does not offer VK_EXT_validation_features" );
                return false;
            }
            listExtension.push_back( VK_EXT_VALIDATION_FEATURES_EXTENSION_NAME );
            if ( _bGPUAssistedValidationRequested == SW_TRUE )
                arrValidationFeature[validationFeatureCount++] = VK_VALIDATION_FEATURE_ENABLE_GPU_ASSISTED_EXT;
            if ( _bSynchronizationValidationRequested == SW_TRUE )
                arrValidationFeature[validationFeatureCount++] = VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT;
            validationFeatures.sType                         = VK_STRUCTURE_TYPE_VALIDATION_FEATURES_EXT;
            validationFeatures.enabledValidationFeatureCount = validationFeatureCount;
            validationFeatures.pEnabledValidationFeatures    = arrValidationFeature;
            createInfo.pNext                                 = &validationFeatures;
        }

        createInfo.enabledExtensionCount   = static_cast<uint32>( listExtension.size() );
        createInfo.ppEnabledExtensionNames = listExtension.data();

        if ( _bEnableValidationLayers == SW_TRUE )
        {
            createInfo.enabledLayerCount   = static_cast<uint32>( s_listValidationLayers.size() );
            createInfo.ppEnabledLayerNames = s_listValidationLayers.data();
        }
        else
        {
            createInfo.enabledLayerCount = 0;
        }

        VkResult result = vkCreateInstance( &createInfo, nullptr, &_instance );
        if ( result != VK_SUCCESS )
        {
            SW_LOG_ERROR_ID( "Vulkan.FailedCreateVulkanInstance", "Failed to create Vulkan instance! Error code: %#", static_cast<int32>( result ) );
            return false;
        }
        return true;
    }

    void VulkanRHIDevice::createDebugMessenger()
    {
        if ( _bEnableValidationLayers == SW_FALSE )
            return;
        VkDebugUtilsMessengerCreateInfoEXT createInfo{};
        createInfo.sType           = VK_STRUCTURE_TYPE_DEBUG_UTILS_MESSENGER_CREATE_INFO_EXT;
        createInfo.messageSeverity = VK_DEBUG_UTILS_MESSAGE_SEVERITY_VERBOSE_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_WARNING_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_SEVERITY_ERROR_BIT_EXT;
        createInfo.messageType     = VK_DEBUG_UTILS_MESSAGE_TYPE_GENERAL_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_VALIDATION_BIT_EXT | VK_DEBUG_UTILS_MESSAGE_TYPE_PERFORMANCE_BIT_EXT;
        createInfo.pfnUserCallback = debugCallback;

        // 검증 메시지 수신은 진단용이라 실패해도 장치는 이어 간다 — 오류로 남기고 핸들을 비운다(파괴 쪽이 빈 핸들을 건너뛴다).
        if ( isVkSuccess( CreateDebugUtilsMessengerEXT( _instance, &createInfo, nullptr, &_debugMessenger ), "vkCreateDebugUtilsMessengerEXT" ) == false )
            _debugMessenger = VK_NULL_HANDLE;
    }

    bool VulkanRHIDevice::pickPhysicalDevice( bool bSoftwareAdapter, bool bPreferMinimumPower )
    {
        vector<VkPhysicalDevice> listDevice;
        const bool               bEnumerated = enumerateVk( listDevice, "vkEnumeratePhysicalDevices", [this]( uint32* pCount, VkPhysicalDevice* pData )
                      { return vkEnumeratePhysicalDevices( _instance, pCount, pData ); } );
        if ( bEnumerated == false || listDevice.empty() )
            return false;
        // 외장 GPU(저전력 선호면 내장 GPU)를 먼저, CPU 구현을 마지막에 본다 — 열거 순서는 드라이버 마음이라 하이브리드 노트북에서 내장 GPU 가, 리눅스에서 lavapipe 가 먼저 나온다
        // (DX 의 OS 선호 순서 · RHIDxgiAdapter.h 와 같은 규칙, 제조사와 무관).
        static_assert( VulkanPhysicalDeviceRank::kOther == VK_PHYSICAL_DEVICE_TYPE_OTHER && VulkanPhysicalDeviceRank::kIntegratedGPU == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU &&
                           VulkanPhysicalDeviceRank::kDiscreteGPU == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU && VulkanPhysicalDeviceRank::kVirtualGPU == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU &&
                           VulkanPhysicalDeviceRank::kCPU == VK_PHYSICAL_DEVICE_TYPE_CPU,
                       "VulkanPhysicalDeviceRank 의 종류 값이 VkPhysicalDeviceType 과 다르다" );
        const auto computeRank = [bPreferMinimumPower]( VkPhysicalDevice device ) -> uint32
        {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties( device, &properties );
            return VulkanPhysicalDeviceRank::compute( static_cast<uint32>( properties.deviceType ), bPreferMinimumPower );
        };
        VectorUtil::sort<SortStability::Stable>( listDevice, [&computeRank]( VkPhysicalDevice left, VkPhysicalDevice right )
        { return computeRank( left ) < computeRank( right ); } );

        for ( const VkPhysicalDevice& device : listDevice )
        {
            // 셰이더는 요구 판(VulkanRHIRequiredVersion) 타깃의 SPIR-V 로 쿠킹한다. 그보다 낮은 디바이스는 그 모듈을 하나도 받지 못한다.
            VkPhysicalDeviceProperties candidateProperties{};
            vkGetPhysicalDeviceProperties( device, &candidateProperties );
            if ( VulkanRHIRequiredVersion::isAPIVersionSupported( candidateProperties.apiVersion ) == false )
            {
                SW_LOG_WARNING_ID( "Vulkan.SkippingVulkanDeviceAPI", "Skipping Vulkan device '%#': API %#.%# is below the required %#.%# (shaders are SPIR-V for that target)",
                                   candidateProperties.deviceName, VK_API_VERSION_MAJOR( candidateProperties.apiVersion ),
                                   VK_API_VERSION_MINOR( candidateProperties.apiVersion ), constant::render::kVulkanRequiredMajor,
                                   constant::render::kVulkanRequiredMinor );
                continue;
            }
            // 소프트웨어 어댑터를 요청했으면(_rhi._bSoftwareAdapter) CPU 디바이스(lavapipe · SwiftShader)만 후보다.
            if ( bSoftwareAdapter && candidateProperties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU )
                continue;
            // 셰이더는 네이티브 bindless(SW_BINDLESS)로만 쿠킹한다 — 기능 · 한도가 모자란 장치(모바일에 흔하다)는 텍스처 세트를 만들지 못하고 그리지 못한다.
            if ( isBindlessCapable( device, candidateProperties.deviceName ) == false )
                continue;
            // 필수 장치 한도(컴퓨트 그룹 · 단계당 저장 버퍼 · 푸시 상수 · MRT 수 · 텍스처 세트 · 버퍼 · 텍스처 크기)는 Probe 한 곳이 본다. 모자란 장치에서는 PSO · 자원이 만들어지지 않는다(docs/agents/Platform.md 필수 기능 표).
            const utf8* pMissingRequirement = VulkanRHIDeviceInternal::readProbe( device ).findMissingRequirement();
            if ( pMissingRequirement != nullptr )
            {
                SW_LOG_WARNING_ID( "Vulkan.SkippingDeviceLimits", "Skipping Vulkan device '%#': %# is below the renderer's floor", candidateProperties.deviceName, pMissingRequirement );
                continue;
            }
            // 장치 확장 · 고정 첨부 형식이 모자란 장치도 여기서 건너뛴다 — 고른 뒤에 알면 다음 장치를 볼 길이 없다(장치 생성이 멈춘다).
            if ( hasRequiredDeviceExtensions( device, candidateProperties.deviceName ) == false || hasRequiredColorAttachments( device, candidateProperties.deviceName ) == false )
                continue;

            uint32 queueFamilyCount{ 0 };
            vkGetPhysicalDeviceQueueFamilyProperties( device, &queueFamilyCount, nullptr );
            vector<VkQueueFamilyProperties> queueFamilies( queueFamilyCount );
            vkGetPhysicalDeviceQueueFamilyProperties( device, &queueFamilyCount, queueFamilies.data() );

            uint32 queueFamilyIndex{ 0 };
            bool   bFound{ false };
            for ( const VkQueueFamilyProperties& queueFamily : queueFamilies )
            {
                // 프레임의 컴퓨트 패스를 그래픽스 큐에 내므로 둘 다 되는 패밀리여야 한다(명세: 그래픽스를 하는 장치에 둘 다 되는 패밀리가 하나 이상 있지만, 모든 그래픽스 패밀리가 그런 것은 아니다).
                // https://docs.vulkan.org/spec/latest/chapters/devsandqueues.html#VkQueueFlagBits
                constexpr VkQueueFlags kNeededQueueFlags = VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT;
                if ( ( queueFamily.queueFlags & kNeededQueueFlags ) == kNeededQueueFlags )
                {
                    VkBool32   presentSupport{ false };
                    const bool bQueried = isVkSuccess( vkGetPhysicalDeviceSurfaceSupportKHR( device, queueFamilyIndex, _swapChain.getSurface(), &presentSupport ),
                                                       "vkGetPhysicalDeviceSurfaceSupportKHR" );
                    if ( bQueried && presentSupport )
                    {
                        _graphicsQueueFamilyIndex = queueFamilyIndex;
                        _physicalDevice           = device;
                        bFound                    = true;
                        break;
                    }
                }
                queueFamilyIndex++;
            }
            if ( bFound )
                break;
        }

        // 크래시 리포트에 어댑터 · 드라이버를 남긴다. "어느 GPU · 어느 드라이버에서만 난다" 는 판단이
        // 이것 없이는 불가능하고, 그게 범위를 좁히는 첫 질문이다.
        if ( _physicalDevice != nullptr )
        {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties( _physicalDevice, &properties );
            utf8 arrGPU[constant::buffer::kMax256]{};
            formatstring( arrGPU, constant::buffer::kMax256, "%# (driver %#, api %#.%#.%#)", properties.deviceName,
                          properties.driverVersion, VK_VERSION_MAJOR( properties.apiVersion ),
                          VK_VERSION_MINOR( properties.apiVersion ), VK_VERSION_PATCH( properties.apiVersion ) );
            engine::getSubsystem<CrashHandler>().setContextValue( "GPU", arrGPU );
            _bSoftwareAdapter = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        }
        if ( _physicalDevice == nullptr && bSoftwareAdapter )
        {
            // 환경 탓이다(CPU 구현이 설치되지 않았다) — 결함으로 알리지 않는다.
            SW_LOG_WARNING_ID( "Vulkan.NoCPUVulkanDevice", "No CPU Vulkan device (lavapipe / SwiftShader) for _rhi._bSoftwareAdapter - Vulkan does not start" );
            _initResult = RHIInitResult::DriverUnsupported;
        }
#if defined( SW_PLATFORM_ANDROID )
        else if ( _physicalDevice == nullptr )
        {
            // 휴대 기기는 GPU 를 바꿀 수 없다. 하한(docs/agents/Platform.md)에 못 미치는 기기이므로 결함이 아닌 "지원하지 않는 기기" 로 알린다.
            // 데스크톱은 오류로 남긴다. 드라이버 · 렌더러 회귀가 건너뜀(종료 코드 77)에 묻히지 않게 한다.
            SW_LOG_WARNING_ID( "Vulkan.UnsupportedDevice", "This device has no Vulkan %#.%# GPU that meets the renderer's floor - unsupported device", constant::render::kVulkanRequiredMajor,
                               constant::render::kVulkanRequiredMinor );
            _initResult = RHIInitResult::DeviceUnsupported;
        }
#endif
        else if ( _physicalDevice == nullptr )
        {
            SW_LOG_ERROR_ID( "Vulkan.NoVulkanDeviceGraphics", "No Vulkan %#.%# device meets the renderer's requirements and has a graphics and compute queue that can present to this surface", constant::render::kVulkanRequiredMajor,
                             constant::render::kVulkanRequiredMinor );
        }
        return _physicalDevice != nullptr;
    }

    bool VulkanRHIDevice::isBindlessCapable( VkPhysicalDevice device, const utf8* pDeviceName )
    {
        VkPhysicalDeviceVulkan12Features features12{};
        features12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &features12;
        vkGetPhysicalDeviceFeatures2( device, &features2 );

        // 텍스처 세트(set 1)의 두 배열이 쓰는 기능이다(createDescriptorResources). 데스크톱 드라이버는 모두 있고, 모바일은 장치마다 다르다(docs/agents/Platform.md).
        // 같은 배열의 update-after-bind 한도는 다른 필수 한도와 함께 `VulkanPhysicalDeviceProbe::findMissingRequirement` 가 본다.
        const bool bFeatures = features12.runtimeDescriptorArray == VK_TRUE && features12.descriptorBindingPartiallyBound == VK_TRUE &&
                               features12.descriptorBindingSampledImageUpdateAfterBind == VK_TRUE && features12.descriptorBindingStorageImageUpdateAfterBind == VK_TRUE &&
                               features12.shaderSampledImageArrayNonUniformIndexing == VK_TRUE;
        if ( bFeatures )
            return true;
        SW_LOG_WARNING_ID( "Vulkan.SkippingDeviceBindless", "Skipping Vulkan device '%#': descriptor indexing features for the bindless sets are missing", pDeviceName );
        return false;
    }

    bool VulkanRHIDevice::selectDepthFormat()
    {
        if ( _physicalDevice == nullptr )
            return false;

        const VkFormat arrCandidate[] = {
            VK_FORMAT_D24_UNORM_S8_UINT,
            VK_FORMAT_D32_SFLOAT_S8_UINT,
            VK_FORMAT_D32_SFLOAT,
        };
        for ( VkFormat format : arrCandidate )
        {
            VkFormatProperties props{};
            vkGetPhysicalDeviceFormatProperties( _physicalDevice, format, &props );
            if ( ( props.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT ) == 0 )
                continue;
            _depthFormat      = static_cast<uint32>( format );
            _bDepthHasStencil = ( format == VK_FORMAT_D32_SFLOAT ) ? 0 : 1;
            SW_LOG_TRACE_ID( "Vulkan.SelectedDepthFormatStencil", "Selected depth format %# (stencil=%#)", static_cast<uint32>( format ),
                             static_cast<uint32>( _bDepthHasStencil ) );
            return true;
        }
        _depthFormat      = 0;
        _bDepthHasStencil = 0;
        return false;
    }

    bool VulkanRHIDevice::hasRequiredDeviceExtensions( VkPhysicalDevice device, const utf8* pDeviceName )
    {
        vector<VkExtensionProperties> listAvailableExt;
        if ( enumerateVk( listAvailableExt, "vkEnumerateDeviceExtensionProperties", [device]( uint32* pCount, VkExtensionProperties* pData )
        { return vkEnumerateDeviceExtensionProperties( device, nullptr, pCount, pData ); } ) == false )
            return false;
        for ( const utf8* pExtension : s_listDeviceExtensions )
        {
            if ( VulkanRHIUtil::hasExtension( listAvailableExt, pExtension ) )
                continue;
            SW_LOG_WARNING_ID( "Vulkan.SkippingDeviceExtension", "Skipping Vulkan device '%#': it has no %#", pDeviceName, pExtension );
            return false;
        }
        return true;
    }

    bool VulkanRHIDevice::hasRequiredColorAttachments( VkPhysicalDevice device, const utf8* pDeviceName )
    {
        // MRT 수는 다른 필수 한도와 함께 `VulkanPhysicalDeviceProbe::findMissingRequirement` 가 본다. 여기는 형식만 묻는다.
        // 화면 속도 · 왜곡 첨부(R16G16 실수)도 G버퍼 노멀(R16G16 부호 정규화)처럼 샘플 가능한 컬러 첨부여야 한다.
        const VkFormat arrRequired[] = { VK_FORMAT_R16G16_SNORM, VK_FORMAT_R16G16_SFLOAT };
        for ( const VkFormat format : arrRequired )
        {
            VkFormatProperties props{};
            vkGetPhysicalDeviceFormatProperties( device, format, &props );
            const VkFormatFeatureFlags kNeeded = VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
            if ( ( props.optimalTilingFeatures & kNeeded ) != kNeeded )
            {
                SW_LOG_WARNING_ID( "Vulkan.GPUCannotUseVulkan", "Skipping Vulkan device '%#': it cannot use format %# as a sampled color attachment (G-buffer normal)", pDeviceName,
                                   static_cast<uint32>( format ) );
                return false;
            }
        }
        return true;
    }

    bool VulkanRHIDevice::supportsTextureFormat( RHIFormat format ) const
    {
        const VkFormat vkFormat = VulkanRHIUtil::toVulkanTextureFormat( format );
        if ( vkFormat == VK_FORMAT_UNDEFINED )
            return false;
        VkFormatProperties props{};
        vkGetPhysicalDeviceFormatProperties( _physicalDevice, vkFormat, &props );
        return ( props.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT ) != 0;
    }

    uint32 VulkanRHIDevice::depthAspectMask() const
    {
        return _bDepthHasStencil != 0
                 ? ( VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT )
                 : VK_IMAGE_ASPECT_DEPTH_BIT;
    }

    // 길이 유지(긴 함수 정리 기준): 기능 확인 · 큐 · 확장 · 생성의 순서가 곧 의미라 나누지 않는다.
    bool VulkanRHIDevice::createLogicalDevice()
    {
        // 비동기 컴퓨트는 그래픽스 패밀리의 두 번째 큐다(같은 패밀리라 소유권 이전이 없다). 큐가 하나뿐인 패밀리(일부 AMD · 모바일)는 능력이 거짓이다.
        uint32 familyCount{ 0 };
        vkGetPhysicalDeviceQueueFamilyProperties( _physicalDevice, &familyCount, nullptr );
        vector<VkQueueFamilyProperties> listFamily( familyCount );
        vkGetPhysicalDeviceQueueFamilyProperties( _physicalDevice, &familyCount, listFamily.data() );
        const bool              bFamilyKnown       = _graphicsQueueFamilyIndex < familyCount;
        const bool              bSecondQueue       = bFamilyKnown && listFamily[_graphicsQueueFamilyIndex].queueCount >= 2 && ( listFamily[_graphicsQueueFamilyIndex].queueFlags & VK_QUEUE_COMPUTE_BIT ) != 0;
        const float32           arrQueuePriority[] = { 1.0f, 1.0f };
        VkDeviceQueueCreateInfo queueCreateInfo{};
        queueCreateInfo.sType            = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        queueCreateInfo.queueFamilyIndex = _graphicsQueueFamilyIndex;
        queueCreateInfo.queueCount       = bSecondQueue ? 2u : 1u;
        queueCreateInfo.pQueuePriorities = arrQueuePriority;

        VkPhysicalDeviceFeatures availableFeatures{};
        vkGetPhysicalDeviceFeatures( _physicalDevice, &availableFeatures );

        VkPhysicalDeviceFeatures deviceFeatures{};
        deviceFeatures.multiDrawIndirect = availableFeatures.multiDrawIndirect;
        // 블록 압축 형식은 기능을 켜야 쓸 수 있다(Vulkan 명세). 장치가 지원하는 것을 켠다 — 실제 고르기는 `supportsTextureFormat` 의 형식 조회가 본다.
        deviceFeatures.textureCompressionBC       = availableFeatures.textureCompressionBC;
        deviceFeatures.textureCompressionETC2     = availableFeatures.textureCompressionETC2;
        deviceFeatures.textureCompressionASTC_LDR = availableFeatures.textureCompressionASTC_LDR;
        // 범위 밖 버퍼 읽기가 0 이 되도록 한다. DX11/GL 과 같은 결과를 내고, 잘못된 인스턴스 · 머티리얼 인덱스가 GPU 폴트 대신
        // 검은 픽셀로 드러난다(셰이더 쪽 클램프도 따로 있다: binding.hlsli InstanceData::load).
        deviceFeatures.robustBufferAccess = availableFeatures.robustBufferAccess;
        deviceFeatures.samplerAnisotropy  = availableFeatures.samplerAnisotropy; // 정적 샘플러 세트의 ANISO_WRAP (없으면 createDescriptorResources 가 1.0 으로 만든다)
        // 와이어프레임(VK_POLYGON_MODE_LINE). DX11/DX12/GL 은 별도 기능 플래그가 없어 그냥 되는데
        // Vulkan 만 디바이스 생성 때 켜야 한다. 안 켜면 파이프라인 생성이 검증 오류로 거절되고,
        // 그 PSO 가 0 으로 돌아와 조용히 솔리드로 그려진다.
        deviceFeatures.fillModeNonSolid = availableFeatures.fillModeNonSolid;
        // 깊이 클립을 끄는 렌더 상태(depthClampEnable)도 마찬가지다.
        deviceFeatures.depthClamp = availableFeatures.depthClamp;
        // pickPhysicalDevice 가 요구 판(1.2) 미만 디바이스를 건너뛰므로 1.1 · 1.2 기능 구조체는 늘 체인에 넣을 수 있다. 개별 1.1 구조체(16BitStorage 등)는 함께 넣지 않는다(명세 VUID-VkDeviceCreateInfo-pNext-02829).
        VkPhysicalDeviceVulkan12Features available12{};
        available12.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceVulkan11Features available11{};
        available11.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        available11.pNext = &available12;
        VkPhysicalDeviceFeatures2 features2{};
        features2.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
        features2.pNext = &available11;
        vkGetPhysicalDeviceFeatures2( _physicalDevice, &features2 );
        VkPhysicalDeviceVulkan12Features vulkan12Features{};
        vulkan12Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES;
        VkPhysicalDeviceVulkan11Features vulkan11Features{};
        vulkan11Features.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES;
        vulkan11Features.pNext = &vulkan12Features;

        // 엔진이 요구하는 기능은 공용 표(`RHIDeviceFeatureTable`)로 묻고 켠다 — 필수가 없으면 장치를 만들지 않는다. 짝이 없는 표 기능(Float32Filterable 은 Vulkan 에선 형식 기능)은 있는 것으로 답한다.
        // 짝은 세 기능 구조체(코어 · 1.1 · 1.2)의 멤버다. https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceFeatures.html (drawIndirectFirstInstance · independentBlend)
        const auto hasVulkanFeature = [&]( const VulkanRHIDeviceInternal::FeatureSlot& slot )
        {
            const bool bCore      = slot._pCore != nullptr && availableFeatures.*slot._pCore == VK_TRUE;
            const bool b11        = slot._p11 != nullptr && available11.*slot._p11 == VK_TRUE;
            const bool bCompanion = slot._p12Companion == nullptr || available12.*slot._p12Companion == VK_TRUE;
            const bool b12        = ( slot._p12 != nullptr && available12.*slot._p12 == VK_TRUE && bCompanion ) ||
                             ( slot._p12Alternative != nullptr && available12.*slot._p12Alternative == VK_TRUE );
            return slot.isUnpaired() || bCore || b11 || b12;
        };
        const bool bRequiredFeatures = RHIDeviceFeatureTable::apply(
            "Vulkan", [&]( RHIDeviceFeature feature )
        { return hasVulkanFeature( VulkanRHIDeviceInternal::findFeatureSlot( feature ) ); }, [&]( RHIDeviceFeature feature )
        {
            // 켤 수 있는 멤버만 켠다(Int64Atomics 는 버퍼 · 공유 메모리 둘 가운데 있는 쪽).
            const VulkanRHIDeviceInternal::FeatureSlot slot = VulkanRHIDeviceInternal::findFeatureSlot( feature );
            if ( slot._pCore != nullptr )
                deviceFeatures.*slot._pCore = availableFeatures.*slot._pCore;
            if ( slot._p11 != nullptr )
                vulkan11Features.*slot._p11 = available11.*slot._p11;
            if ( slot._p12 != nullptr )
                vulkan12Features.*slot._p12 = available12.*slot._p12;
            if ( slot._p12Alternative != nullptr )
                vulkan12Features.*slot._p12Alternative = available12.*slot._p12Alternative;
            if ( slot._p12Companion != nullptr )
                vulkan12Features.*slot._p12Companion = available12.*slot._p12Companion;
        }, _deviceFeatures );
        if ( bRequiredFeatures == false )
            return false;
        _bIndependentBlend = deviceFeatures.independentBlend ? 1 : 0;
        // 선택 스테이지(파이프라인 XML)와 픽셀 단계 쓰기(셰이더 메시지 채널 `SW_GPU_PRINT`)는 표가 켰다. 없는 장치에서 그런 PSO 는 오류로 만들어지지 않는다.
        _bGeometryShader     = deviceFeatures.geometryShader;
        _bTessellationShader = deviceFeatures.tessellationShader;
        // RW 텍스처 배열(RWTexture2D<float4>[])의 동적 인덱싱.
        deviceFeatures.shaderStorageImageArrayDynamicIndexing = availableFeatures.shaderStorageImageArrayDynamicIndexing;
        // 네이티브 bindless: 배열을 푸시 상수 · CB 값으로 인덱싱한다(동적 인덱싱 코어 기능).
        deviceFeatures.shaderUniformBufferArrayDynamicIndexing = availableFeatures.shaderUniformBufferArrayDynamicIndexing;
        deviceFeatures.shaderStorageBufferArrayDynamicIndexing = availableFeatures.shaderStorageBufferArrayDynamicIndexing;
        deviceFeatures.shaderSampledImageArrayDynamicIndexing  = availableFeatures.shaderSampledImageArrayDynamicIndexing;
        _bMultiDrawIndirect                                    = availableFeatures.multiDrawIndirect ? 1 : 0;
        _bSamplerAnisotropy                                    = availableFeatures.samplerAnisotropy ? 1 : 0;
        _bFillModeNonSolid                                     = availableFeatures.fillModeNonSolid ? 1 : 0;
        _bDepthClamp                                           = availableFeatures.depthClamp ? 1 : 0;
        _bFragmentStores                                       = availableFeatures.fragmentStoresAndAtomics ? 1 : 0;
        {
            const VulkanPhysicalDeviceProbe probe = VulkanRHIDeviceInternal::readProbe( _physicalDevice );
#if defined( SW_PLATFORM_ANDROID )
            constexpr bool kMobilePlatform = true;
#elif defined( SW_PLATFORM_WINDOWS ) || defined( SW_PLATFORM_LINUX )
            constexpr bool kMobilePlatform = false;
#else
    #error "Unsupported platform"
#endif
            _bFastIndirectDraw      = probe.isFastIndirectDraw() ? 1 : 0;
            _bTileBasedRenderer     = probe.isTileBasedRenderer( kMobilePlatform ) ? 1 : 0;
            _bLazilyAllocatedMemory = probe._bLazilyAllocatedMemory;
            _bWaveOperations        = probe.hasWaveOperations() ? 1 : 0;
            _deviceLimits           = probe._limits;
        }
        // 채널 순서만 다른 블릿(계약 형식 RGBA8 캡처 → BGRA8 스왑체인)은 vkCmdBlitImage 의 형식 변환이다. 두 형식의 BLIT_SRC · BLIT_DST 를 물어 없으면 캡처를 스왑체인 형식으로 만든다
        // (`RHICheckedTextureBlit::findCopyableFormat`). 스왑체인 이미지는 최적 타일링이다. https://docs.vulkan.org/refpages/latest/refpages/source/vkCmdBlitImage.html
        const auto hasBlitFeatures = [this]( VkFormat format )
        {
            constexpr VkFormatFeatureFlags kBlitFeatures = VK_FORMAT_FEATURE_BLIT_SRC_BIT | VK_FORMAT_FEATURE_BLIT_DST_BIT;
            VkFormatProperties             properties{};
            vkGetPhysicalDeviceFormatProperties( _physicalDevice, format, &properties );
            return ( properties.optimalTilingFeatures & kBlitFeatures ) == kBlitFeatures;
        };
        _bBlitChannelSwizzle = hasBlitFeatures( VK_FORMAT_R8G8B8A8_UNORM ) && hasBlitFeatures( VK_FORMAT_B8G8R8A8_UNORM ) ? SW_TRUE : SW_FALSE;

        // 묶음 비트(descriptorIndexing)도 켠다 — 개별 비트를 대신하지 않는 "descriptor indexing 을 쓴다" 선언이다(VkPhysicalDeviceVulkan12Features 명세:
        // "does not imply the other minimum descriptor indexing features are also enabled"). dzn(Mesa 26 Vulkan-on-D3D12)은 이 비트나 그 확장을 보고서야
        // bindless 디스크립터 경로로 셰이더를 내린다 — 개별 비트만 켜면 크기 없는 텍스처 배열(g_SwBindless*)을 SRV 로 선언하지 못해 컴퓨트 PSO 컴파일에서 죽었다.
        vulkan12Features.descriptorIndexing                            = available12.descriptorIndexing;
        vulkan12Features.descriptorBindingPartiallyBound               = available12.descriptorBindingPartiallyBound;
        vulkan12Features.descriptorBindingUniformBufferUpdateAfterBind = available12.descriptorBindingUniformBufferUpdateAfterBind;
        vulkan12Features.descriptorBindingStorageBufferUpdateAfterBind = available12.descriptorBindingStorageBufferUpdateAfterBind;
        vulkan12Features.descriptorBindingUpdateUnusedWhilePending     = available12.descriptorBindingUpdateUnusedWhilePending;
        // 링 세트 쓰기 길을 여기서 고정한다 — 기능이 있으면 새 번호를 세 세트에 바로, 없으면(모바일 일부) 지금 슬롯만 쓰고 나머지는 슬롯의 차례에(bindless 에서 빼지 않는다).
        _bWriteAllRingSetsNow = available12.descriptorBindingUpdateUnusedWhilePending == VK_TRUE ? SW_TRUE : SW_FALSE;
        // 배열 비균일 인덱싱 · 크기 없는 배열은 셰이더 capability 라 위의 표가 켰다.
        vulkan12Features.descriptorBindingSampledImageUpdateAfterBind = available12.descriptorBindingSampledImageUpdateAfterBind;
        vulkan12Features.descriptorBindingStorageImageUpdateAfterBind = available12.descriptorBindingStorageImageUpdateAfterBind;
        vulkan12Features.drawIndirectCount                            = available12.drawIndirectCount;
        // 셰이더는 DX 패킹(-fvk-use-dx-layout)으로 쿠킹한다. relaxed block layout(1.1 코어)으로 대부분 충분하지만
        // 스칼라 정렬까지 허용해 두면 어떤 구조체든 DX 와 같은 오프셋을 쓸 수 있다.
        vulkan12Features.scalarBlockLayout = available12.scalarBlockLayout;
        _bDrawIndirectCount                = available12.drawIndirectCount ? 1 : 0;

        // 셰이더는 -fspv-target-env=vulkan1.2 로 쿠킹하고, 그 타깃에서 DXC 는 HLSL `discard` 를 OpKill 로 낸다 — 기능을 켤 것이 없다.
        // 셰이더가 미분 읽기를 다 마친 뒤 버리므로(binding.hlsli 8-1 절) 1.3 의 shaderDemoteToHelperInvocation 없이 그림이 같다.

        // 복사 큐: 전송 전용 패밀리가 있고 타임라인 세마포어(그래픽스 큐가 복사 큐를 기다린다)가 있을 때만 그 패밀리의 큐 하나를 더 받는다. 없으면(Android 대부분) 업로드는 그래픽스 큐다.
        vector<uint32> listFamilyFlags( familyCount );
        for ( uint32 family = 0; family < familyCount; ++family )
        {
            listFamilyFlags[family] = listFamily[family].queueFlags;
        }
        const uint32 copyFamily            = available12.timelineSemaphore == VK_TRUE ? VulkanPhysicalDeviceProbe::findTransferOnlyQueueFamily( listFamilyFlags.data(), familyCount )
                                                                                      : VulkanPhysicalDeviceProbe::kNoQueueFamily;
        const bool   bCopyQueue            = copyFamily != VulkanPhysicalDeviceProbe::kNoQueueFamily;
        vulkan12Features.timelineSemaphore = bCopyQueue ? VK_TRUE : VK_FALSE;
        VkDeviceQueueCreateInfo arrQueueCreateInfo[2]{ queueCreateInfo, queueCreateInfo };
        arrQueueCreateInfo[1].queueFamilyIndex = copyFamily;
        arrQueueCreateInfo[1].queueCount       = 1;

        VkDeviceCreateInfo createInfo{};
        createInfo.sType                = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        createInfo.pNext                = &vulkan11Features; // → vulkan12Features → (진단 확장)
        createInfo.pQueueCreateInfos    = arrQueueCreateInfo;
        createInfo.queueCreateInfoCount = bCopyQueue ? 2u : 1u;
        createInfo.pEnabledFeatures     = &deviceFeatures;
        // VK_EXT_memory_budget 은 선택이다. 있으면 켜서 드라이버의 사용량 · 예산을 읽고(queryGPUMemoryBudgetInternal), 없으면 그 값은 "모름" 이다.
        vector<const utf8*>           listDeviceExtension( s_listDeviceExtensions.begin(), s_listDeviceExtensions.end() );
        vector<VkExtensionProperties> listAvailableExt;
        {
            if ( enumerateVk( listAvailableExt, "vkEnumerateDeviceExtensionProperties", [this]( uint32* pCount, VkExtensionProperties* pData )
            { return vkEnumerateDeviceExtensionProperties( _physicalDevice, nullptr, pCount, pData ); } ) == false )
                return false;
            _bMemoryBudget = VulkanRHIUtil::hasExtension( listAvailableExt, VK_EXT_MEMORY_BUDGET_EXTENSION_NAME ) ? SW_TRUE : SW_FALSE;
            if ( _bMemoryBudget == SW_TRUE )
                listDeviceExtension.push_back( VK_EXT_MEMORY_BUDGET_EXTENSION_NAME );
            // HDR10 마스터링 값 알리기(선택 — 표면 색 공간 확장을 켠 인스턴스만 쓸 일이 있다).
            if ( _bSwapChainColorSpace != SW_FALSE && VulkanRHIUtil::hasExtension( listAvailableExt, VK_EXT_HDR_METADATA_EXTENSION_NAME ) )
                listDeviceExtension.push_back( VK_EXT_HDR_METADATA_EXTENSION_NAME );
        }
        // VK_EXT_device_fault(진단 전용): 디바이스를 잃었을 때 결함 주소 · 공급사 코드를 읽는다(reportDeviceFaultInternal). 기능 비트까지 있어야 켠다.
        VkPhysicalDeviceFaultFeaturesEXT faultFeatures{};
        faultFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FAULT_FEATURES_EXT;
        if ( build::kGraphicsDeviceFaultReport && VulkanRHIUtil::hasExtension( listAvailableExt, VK_EXT_DEVICE_FAULT_EXTENSION_NAME ) )
        {
            VkPhysicalDeviceFeatures2 faultQuery{};
            faultQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            faultQuery.pNext = &faultFeatures;
            vkGetPhysicalDeviceFeatures2( _physicalDevice, &faultQuery );
            faultFeatures.pNext = nullptr;
            if ( faultFeatures.deviceFault == VK_TRUE )
            {
                faultFeatures.deviceFaultVendorBinary = VK_FALSE; // 공급사 바이너리 덤프는 읽지 않는다
                vulkan12Features.pNext                = &faultFeatures;
                listDeviceExtension.push_back( VK_EXT_DEVICE_FAULT_EXTENSION_NAME );
                _bDeviceFault = SW_TRUE;
            }
        }
        // 선택 기능 둘은 있으면 켠다. 능력 깃발(`RHICapabilities::_bFragmentShadingRate` · `_bRasterOrderAttachmentAccess`)은 켠 장치에서만 참이라 쓰는 쪽이 따로 확장을 확인하지 않는다.
        // 확장의 기능 구조체는 그 확장이 있는 장치에서만 질의 체인에 넣는다(VkPhysicalDeviceFeatures2 의 pNext 규칙).
        // https://docs.vulkan.org/refpages/latest/refpages/source/VK_KHR_fragment_shading_rate.html · https://docs.vulkan.org/refpages/latest/refpages/source/VK_EXT_rasterization_order_attachment_access.html
        VkPhysicalDeviceFragmentShadingRateFeaturesKHR shadingRateFeatures{};
        shadingRateFeatures.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FRAGMENT_SHADING_RATE_FEATURES_KHR;
        if ( VulkanRHIUtil::hasExtension( listAvailableExt, VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME ) )
        {
            VkPhysicalDeviceFeatures2 shadingRateQuery{};
            shadingRateQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            shadingRateQuery.pNext = &shadingRateFeatures;
            vkGetPhysicalDeviceFeatures2( _physicalDevice, &shadingRateQuery );
            if ( shadingRateFeatures.pipelineFragmentShadingRate == VK_TRUE )
            {
                shadingRateFeatures.primitiveFragmentShadingRate = VK_FALSE; // 정점마다 비율을 쓰지 않는다(켜면 multiViewport 와 얽힌 제약이 붙는다)
                shadingRateFeatures.pNext                        = vulkan12Features.pNext;
                vulkan12Features.pNext                           = &shadingRateFeatures;
                listDeviceExtension.push_back( VK_KHR_FRAGMENT_SHADING_RATE_EXTENSION_NAME );
                _bFragmentShadingRate = SW_TRUE;
            }
        }
        // ARM 판은 EXT 판과 같은 기능 구조체를 쓴다(VK_STRUCTURE_TYPE_..._FEATURES_ARM 이 EXT 의 별칭). Mali 드라이버는 ARM 판만 알리기도 한다.
        VkPhysicalDeviceRasterizationOrderAttachmentAccessFeaturesEXT rasterOrderFeatures{};
        rasterOrderFeatures.sType         = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_FEATURES_EXT;
        const utf8* pRasterOrderExtension = VulkanRHIUtil::hasExtension( listAvailableExt, VK_EXT_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME ) ? VK_EXT_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME
                                          : VulkanRHIUtil::hasExtension( listAvailableExt, VK_ARM_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME ) ? VK_ARM_RASTERIZATION_ORDER_ATTACHMENT_ACCESS_EXTENSION_NAME
                                                                                                                                                         : nullptr;
        if ( pRasterOrderExtension != nullptr )
        {
            VkPhysicalDeviceFeatures2 rasterOrderQuery{};
            rasterOrderQuery.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2;
            rasterOrderQuery.pNext = &rasterOrderFeatures;
            vkGetPhysicalDeviceFeatures2( _physicalDevice, &rasterOrderQuery );
            if ( rasterOrderFeatures.rasterizationOrderColorAttachmentAccess == VK_TRUE )
            {
                rasterOrderFeatures.pNext = vulkan12Features.pNext;
                vulkan12Features.pNext    = &rasterOrderFeatures;
                listDeviceExtension.push_back( pRasterOrderExtension );
                _bRasterOrderAttachmentAccess = SW_TRUE;
            }
        }
        // VK_NV_device_diagnostic_checkpoints(진단 전용): GPU 브레드크럼 - 패스마다 `vkCmdSetCheckpointNV` 로 id 를 남기고 소실 뒤 큐에서 읽는다(`readLastBreadcrumbs`).
        // 그래픽스 큐 패밀리가 체크포인트를 지원하는 단계(checkpointExecutionStageMask)가 있어야 쓴다. 없으면 켜지 않는다 - 이 능력이 없는 드라이버는 CPU 가 마지막으로 기록한 패스만 보고한다.
        if ( isGPUBreadcrumbsEnabled() && VulkanRHIUtil::hasExtension( listAvailableExt, VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME ) )
        {
            uint32 familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties2( _physicalDevice, &familyCount, nullptr );
            vector<VkQueueFamilyCheckpointPropertiesNV> listCheckpointProperties( familyCount );
            vector<VkQueueFamilyProperties2>            listFamilyProperties( familyCount );
            for ( uint32 familyIndex = 0; familyIndex < familyCount; ++familyIndex )
            {
                listCheckpointProperties[familyIndex].sType = VK_STRUCTURE_TYPE_QUEUE_FAMILY_CHECKPOINT_PROPERTIES_NV;
                listFamilyProperties[familyIndex].sType     = VK_STRUCTURE_TYPE_QUEUE_FAMILY_PROPERTIES_2;
                listFamilyProperties[familyIndex].pNext     = &listCheckpointProperties[familyIndex];
            }
            vkGetPhysicalDeviceQueueFamilyProperties2( _physicalDevice, &familyCount, listFamilyProperties.data() );
            const bool bFamilySupports = _graphicsQueueFamilyIndex < familyCount && listCheckpointProperties[_graphicsQueueFamilyIndex].checkpointExecutionStageMask != 0;
            if ( bFamilySupports )
            {
                listDeviceExtension.push_back( VK_NV_DEVICE_DIAGNOSTIC_CHECKPOINTS_EXTENSION_NAME );
                _breadcrumbMode = VulkanBreadcrumbMode::NVCheckpoints;
            }
        }
        // VK_AMD_buffer_marker(진단 전용): NV 체크포인트가 없는 드라이버(AMD · 인텔 Mesa)의 GPU 브레드크럼 — 패스 id 를 호스트 보임 버퍼에 쓰고 소실 뒤 매핑으로 읽는다.
        // https://registry.khronos.org/vulkan/specs/latest/man/html/vkCmdWriteBufferMarkerAMD.html (dstOffset 은 4 의 배수, 버퍼는 TRANSFER_DST 용도)
        if ( isGPUBreadcrumbsEnabled() && _breadcrumbMode == VulkanBreadcrumbMode::None && VulkanRHIUtil::hasExtension( listAvailableExt, VK_AMD_BUFFER_MARKER_EXTENSION_NAME ) )
        {
            listDeviceExtension.push_back( VK_AMD_BUFFER_MARKER_EXTENSION_NAME );
            _breadcrumbMode = VulkanBreadcrumbMode::AMDBufferMarker;
        }
        createInfo.enabledExtensionCount   = static_cast<uint32>( listDeviceExtension.size() );
        createInfo.ppEnabledExtensionNames = listDeviceExtension.data();

        createInfo.enabledLayerCount = 0;

        if ( vkCreateDevice( _physicalDevice, &createInfo, nullptr, &_device ) != VK_SUCCESS )
            return false;
        if ( _memoryAllocator.initialize( _instance, _physicalDevice, _device, _bMemoryBudget != SW_FALSE ) == false )
            return false;

        vkGetDeviceQueue( _device, _graphicsQueueFamilyIndex, 0, &_graphicsQueue );
        // 켜지 않았으면 nullptr 이다(장치에 없는 함수를 물으면 nullptr — 명세).
        _pSetHDRMetadata = reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkSetHdrMetadataEXT" ) );
        if ( _bDrawIndirectCount != 0 )
        {
            _pCmdDrawIndirectCount        = reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkCmdDrawIndirectCount" ) );
            _pCmdDrawIndexedIndirectCount = reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkCmdDrawIndexedIndirectCount" ) );
            if ( _pCmdDrawIndirectCount == nullptr || _pCmdDrawIndexedIndirectCount == nullptr )
            {
                SW_LOG_WARNING_ID( "Vulkan.DrawIndirectCountUnavailable", "drawIndirectCount is reported but the device gives no vkCmdDraw*IndirectCount - GPU draw counts are off" );
                _bDrawIndirectCount = 0;
            }
        }
        _asyncComputeQueue = VK_NULL_HANDLE;
        if ( bSecondQueue )
            vkGetDeviceQueue( _device, _graphicsQueueFamilyIndex, 1, &_asyncComputeQueue );
        else
            SW_LOG_INFO_ID( "Vulkan.AsyncComputeQueueUnavailable", "The graphics queue family has one queue - AsyncCompute passes run on the graphics queue" );
        _copyQueue                 = VK_NULL_HANDLE;
        _copyQueueFamilyIndex      = copyFamily;
        _pGetSemaphoreCounterValue = bCopyQueue ? reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkGetSemaphoreCounterValue" ) ) : nullptr;
        if ( bCopyQueue && _pGetSemaphoreCounterValue != nullptr )
            vkGetDeviceQueue( _device, copyFamily, 0, &_copyQueue );
        else
            SW_LOG_INFO_ID( "Vulkan.CopyQueueUnavailable", "No transfer-only queue family with timeline semaphores - texture uploads go to the graphics queue" );
        _listAsyncSemaphorePool.assign( constant::render::kMaxFrameCountInFlight, vector<VkSemaphore>{} );
        initBreadcrumbs();
        return true;
    }

    void VulkanRHIDevice::initBreadcrumbs()
    {
        switch ( _breadcrumbMode )
        {
            case VulkanBreadcrumbMode::None:
            {
                return;
            }
            case VulkanBreadcrumbMode::NVCheckpoints:
            {
                _pCmdSetCheckpoint  = reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkCmdSetCheckpointNV" ) );
                _pGetCheckpointData = reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkGetQueueCheckpointDataNV" ) );
                if ( _pCmdSetCheckpoint == nullptr || _pGetCheckpointData == nullptr )
                {
                    SW_LOG_WARNING_ID( "Vulkan.VKNVDeviceDiagnostic", "VK_NV_device_diagnostic_checkpoints is enabled but its functions did not load - GPU breadcrumbs are off" );
                    _breadcrumbMode = VulkanBreadcrumbMode::None;
                    return;
                }
                SW_LOG_INFO_ID( "Vulkan.VulkanGPUBreadcrumbsEnabled", "Vulkan GPU breadcrumbs enabled (VK_NV_device_diagnostic_checkpoints)" );
                return;
            }
            case VulkanBreadcrumbMode::AMDBufferMarker:
            {
                _pCmdWriteBufferMarker = reinterpret_cast<void*>( vkGetDeviceProcAddr( _device, "vkCmdWriteBufferMarkerAMD" ) );
                if ( _pCmdWriteBufferMarker == nullptr || createBreadcrumbBuffer() == false )
                {
                    SW_LOG_WARNING_ID( "Vulkan.AMDBufferMarkerUnavailable", "VK_AMD_buffer_marker is enabled but its function or marker buffer is missing - GPU breadcrumbs are off" );
                    destroyBreadcrumbBuffer();
                    _breadcrumbMode = VulkanBreadcrumbMode::None;
                    return;
                }
                SW_LOG_INFO_ID( "Vulkan.VulkanGPUBreadcrumbsAMD", "Vulkan GPU breadcrumbs enabled (VK_AMD_buffer_marker)" );
                return;
            }
        }
    }

    bool VulkanRHIDevice::createBreadcrumbBuffer()
    {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size        = kBreadcrumbSlotCount * sizeof( uint32 );
        bufferInfo.usage       = VK_BUFFER_USAGE_TRANSFER_DST_BIT; // vkCmdWriteBufferMarkerAMD 의 도착지 조건
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        // 소실 뒤에도 CPU 가 매핑으로 읽어야 하므로 호스트 일관 메모리다(flush · invalidate 없이 GPU 의 마지막 쓰기가 보인다).
        if ( _memoryAllocator.createBuffer( bufferInfo, VulkanBufferMemory::HostCoherent, "Breadcrumbs", _breadcrumbBuffer, _breadcrumbMemory ) == false )
            return false;
        // 0 은 표지가 아니다 — 아직 쓰지 않은 칸을 소실 보고에 싣지 않는다.
        uint32* const pSlot = reinterpret_cast<uint32*>( _breadcrumbMemory._pMapped );
        for ( uint32 slot = 0; slot < kBreadcrumbSlotCount; ++slot )
        {
            pSlot[slot] = 0;
        }
        _pBreadcrumbMapped = pSlot;
        return true;
    }

    void VulkanRHIDevice::destroyBreadcrumbBuffer()
    {
        _pBreadcrumbMapped = nullptr;
        _memoryAllocator.destroyBuffer( _breadcrumbBuffer, _breadcrumbMemory );
        _breadcrumbBuffer = VK_NULL_HANDLE;
        _breadcrumbMemory = VulkanAllocation{};
    }

    bool VulkanRHIDevice::createCommandPool()
    {
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = _graphicsQueueFamilyIndex;
        if ( vkCreateCommandPool( _device, &poolInfo, nullptr, &_commandPool ) != VK_SUCCESS )
            return false;
        // 일회성 제출 전용 풀. 짧게 살다 버려지는 버퍼라 TRANSIENT 를 준다.
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        if ( vkCreateCommandPool( _device, &poolInfo, nullptr, &_oneShotCommandPool ) != VK_SUCCESS )
            return false;
        // 업로드 커맨드버퍼 전용 풀(아무 스레드나 `_uploadMutex` 아래 기록한다) — 프레임 펜스 뒤에 하나씩 놓으므로 TRANSIENT 다.
        if ( vkCreateCommandPool( _device, &poolInfo, nullptr, &_uploadCommandPool ) != VK_SUCCESS )
            return false;
        return true;
    }

    bool VulkanRHIDevice::createCommandBuffers()
    {
        _listCommandBuffer.resize( constant::render::kMaxFrameCountInFlight );
        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool        = _commandPool;
        allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = static_cast<uint32>( _listCommandBuffer.size() );

        if ( vkAllocateCommandBuffers( _device, &allocInfo, _listCommandBuffer.data() ) != VK_SUCCESS )
            return false;

        // 씬 텍스처의 기본 샘플러다. 지금 원하는 성질은 "선형 + 가장자리 고정" 이므로 그 조리법을
        // 쓴다. 비등방 같은 다른 성질이 필요해지면 여기서 조리법을 바꾸거나 직접 채우면 된다.
        VkSamplerCreateInfo samplerInfo = VulkanRHISamplerPreset::linearClamp();
        if ( vkCreateSampler( _device, &samplerInfo, nullptr, &_defaultSampler ) != VK_SUCCESS )
            return false;

        return true;
    }

    bool VulkanRHIDevice::createFrameFences()
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        // 펜스는 인플라이트 슬롯마다 하나다. 스왑체인 이미지 개수와 무관하다.
        // 이미지별 세마포어는 스왑체인이 만든다(VulkanRHISwapChain::createSemaphores).
        _listInFlightFence.resize( constant::render::kMaxFrameCountInFlight );

        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;

        for ( VkFence& fence : _listInFlightFence )
        {
            if ( vkCreateFence( _device, &fenceInfo, nullptr, &fence ) != VK_SUCCESS )
                return false;
        }
        return true;
    }

    void VulkanRHIDevice::destroyFrameFences()
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        if ( _device == nullptr )
            return;

        for ( VkFence fence : _listInFlightFence )
        {
            if ( fence != VK_NULL_HANDLE )
                vkDestroyFence( _device, fence, nullptr );
        }
        _listInFlightFence.clear();

        // 스왑체인의 이미지별 펜스 표는 위 펜스의 사본이므로 비우기만 한다.
        _swapChain.removeImageFences();
        for ( const unique_ptr<VulkanRHISwapChain>& pWindow : _windowSwapChains.getOwnedList() )
        {
            pWindow->removeImageFences();
        }
    }

    void VulkanRHIDevice::resizeInternal( RHILogicalExtent extent )
    {
        if ( _requestedExtent == extent )
            return;

        _requestedExtent = extent;

        // 아무 스레드에서나 재생성하지 않고 beginFrame 까지 미룬다.
        if ( extent.isEmpty() == false )
            _bSwapChainDirty = 1;
    }

    bool VulkanRHIDevice::setBackBufferColorSpaceInternal( RHIColorSpace colorSpace, const RHIDisplayMetadata& metadata )
    {
        // 크기 바꿈과 같은 재생성 길(GPU 대기 · 옛 스왑체인 물려주기 · 포맷이 바뀌면 렌더 패스 다시 만들기)을 지금 탄다 — 부르는 쪽이 렌더 스레드를 세웠다.
        // 다른 창(에디터 도구 창)은 자기 SDR 렌더 패스를 들어 이 전환과 무관하다(`VulkanRHISwapChain::getRenderPass`).
        const RHIColorSpace      previous         = _swapChain.getColorSpace();
        const bool               bColorSpaceExt   = _bSwapChainColorSpace != SW_FALSE;
        const RHIDisplayMetadata previousMetadata = _displayMetadata;
        _displayMetadata                          = metadata; // 재생성 끝(`applyHDRMetadata`)이 이 값을 알린다
        _swapChain.setRequestedColorSpace( colorSpace, bColorSpaceExt );
        const bool bRecreated = recreateSwapChain();
        if ( bRecreated && _swapChain.getColorSpace() == colorSpace )
            return true;
        // 요청을 지금 실제 색 공간(다시 만들지 못했으면 옛 값)으로 되돌린다 — 다음 재생성(창 크기 바뀜)이 실패한 요청을 다시 쓰지 않게.
        _swapChain.setRequestedColorSpace( bRecreated ? _swapChain.getColorSpace() : previous, bColorSpaceExt );
        _displayMetadata = previousMetadata;
        return false;
    }

    bool VulkanRHIDevice::setDisplayMetadataInternal( const RHIDisplayMetadata& metadata )
    {
        _displayMetadata = metadata;
        applyHDRMetadata();
        return true;
    }

    void VulkanRHIDevice::refreshDisplayOutputSupport()
    {
        _swapChain.refreshDisplayOutputSupport( _physicalDevice );
    }

    void VulkanRHIDevice::applyHDRMetadata()
    {
        // 확장이 없으면 표시 엔진의 기본값이다(알릴 길이 없다 — 능력이 정한 길). 스왑체인을 다시 만들면 메타데이터가 사라지므로 재생성마다 부른다.
        if ( _swapChain.getColorSpace() != RHIColorSpace::HDR10ST2084 || _pSetHDRMetadata == nullptr || _swapChain.isValid() == false )
            return;
        VkHdrMetadataEXT hdrMetadata{};
        hdrMetadata.sType                     = VK_STRUCTURE_TYPE_HDR_METADATA_EXT;
        hdrMetadata.displayPrimaryRed         = VkXYColorEXT{ RHIDisplayMetadata::kRedPrimaryX, RHIDisplayMetadata::kRedPrimaryY };
        hdrMetadata.displayPrimaryGreen       = VkXYColorEXT{ RHIDisplayMetadata::kGreenPrimaryX, RHIDisplayMetadata::kGreenPrimaryY };
        hdrMetadata.displayPrimaryBlue        = VkXYColorEXT{ RHIDisplayMetadata::kBluePrimaryX, RHIDisplayMetadata::kBluePrimaryY };
        hdrMetadata.whitePoint                = VkXYColorEXT{ RHIDisplayMetadata::kWhitePointX, RHIDisplayMetadata::kWhitePointY };
        hdrMetadata.maxLuminance              = _displayMetadata._maxLuminanceNits;
        hdrMetadata.minLuminance              = _displayMetadata._minLuminanceNits;
        hdrMetadata.maxContentLightLevel      = _displayMetadata._maxLuminanceNits;
        hdrMetadata.maxFrameAverageLightLevel = _displayMetadata._maxFrameAverageNits;
        const VkSwapchainKHR arrSwapChain[]   = { _swapChain.getSwapChain() };
        reinterpret_cast<PFN_vkSetHdrMetadataEXT>( _pSetHDRMetadata )( _device, 1, arrSwapChain, &hdrMetadata );
    }

    IRHISwapChain* VulkanRHIDevice::createSwapChainInternal( const RHISwapChainDesc& desc )
    {
        // 서피스 확장은 인스턴스를 만들 때 메인 창의 창 시스템으로 골랐다 — 다른 창 시스템의 핸들은 그 확장으로 읽지 못한다.
        const bool bSameWindowSystem = ( desc._surfaceKind == NativeSurfaceKind::Win32 ) == ( _wsiKind == VulkanWsiKind::Win32 ) &&
                                       ( desc._surfaceKind == NativeSurfaceKind::Wayland ) == ( _wsiKind == VulkanWsiKind::Wayland );
        if ( bSameWindowSystem == false || _device == nullptr || isDeviceLost() )
            return nullptr;
        // 다른 창은 주 창이 HDR 이어도 SDR 이다 — 그 창의 UI PSO 는 SDR 포맷 하나다(D3D12 와 같다).
        const RHIFormat                windowFormat = getUITargetFormat();
        unique_ptr<VulkanRHISwapChain> pSwapChain   = make_unique<VulkanRHISwapChain>();
        pSwapChain->setRequested( windowFormat, 0 );
        if ( pSwapChain->createSurface( _instance, desc._pWindowHandle, desc._pWindowDisplay, _wsiKind ) == false )
            return nullptr;
        VkBool32   bPresentSupported = VK_FALSE;
        const bool bQueried          = isVkSuccess( vkGetPhysicalDeviceSurfaceSupportKHR( _physicalDevice, _graphicsQueueFamilyIndex, pSwapChain->getSurface(), &bPresentSupported ),
                                                    "vkGetPhysicalDeviceSurfaceSupportKHR (window)" );
        // 창에 그리는 UI PSO 의 포맷과 같아야 한다 — 다르면 대신할 포맷을 고르지 않고 거절한다.
        const bool bCreated = bQueried && bPresentSupported != VK_FALSE && rebuildWindowSwapChain( *pSwapChain, desc._extent ) &&
                              pSwapChain->getActualBackBufferFormat() == windowFormat;
        if ( bCreated == false )
        {
            pSwapChain->destroy( _device );
            pSwapChain->destroyRenderPasses( _device );
            pSwapChain->destroySemaphores( _device );
            pSwapChain->destroySurface( _instance );
            return nullptr;
        }
        return _windowSwapChains.add( std::move( pSwapChain ) );
    }

    void VulkanRHIDevice::resizeSwapChainInternal( IRHISwapChain& swapChain, RHILogicalExtent extent )
    {
        (void)rebuildWindowSwapChain( static_cast<VulkanRHISwapChain&>( swapChain ), extent ); // 실패 알림은 안에서 남긴다. 다음 프레임의 획득이 다시 시도한다
    }

    void VulkanRHIDevice::destroySwapChainInternal( IRHISwapChain& swapChain )
    {
        VulkanRHISwapChain& window = static_cast<VulkanRHISwapChain&>( swapChain ); // 이 디바이스가 만든 것만 들어온다(`createSwapChain`)
        window.destroy( _device );
        window.destroyRenderPasses( _device );
        window.destroySemaphores( _device );
        window.destroySurface( _instance );
        _windowSwapChains.remove( window );
    }

    void VulkanRHIDevice::rebuildPendingWindowSwapChains()
    {
        if ( _windowSwapChains.getRebuildList().empty() )
            return;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       queueLock{ _queueMutex };
            (void)waitForQueuesIdle( "rebuildPendingWindowSwapChains: queue idle" ); // 실패는 장치 소실로 보고됐다 — 아래가 본다
        }
        if ( isDeviceLost() == false )
        {
            _frameFenceRing.markAllCompleted(); // GPU 가 쉰다
            for ( VulkanRHISwapChain* pWindow : _windowSwapChains.getRebuildList() )
            {
                (void)rebuildWindowSwapChain( *pWindow, pWindow->getLogicalExtent() ); // 실패 알림은 안에서 남긴다. 다음 획득이 다시 본다
            }
        }
        _windowSwapChains.clearRebuild();
    }

    bool VulkanRHIDevice::rebuildWindowSwapChain( VulkanRHISwapChain& swapChain, RHILogicalExtent requestedExtent )
    {
        swapChain.destroySemaphores( _device );
        swapChain.retireForRecreate( _device ); // 같은 서피스 — 옛 스왑체인을 oldSwapchain 으로 물려준다
        if ( swapChain.create( _physicalDevice, _device, requestedExtent, isVSyncEnabled() ) == false )
            return false; // 서피스 크기 0(최소화)은 오류가 아니다 — 다음 획득이 다시 시도한다
        const bool bBuilt = swapChain.createFramebuffers( _device ) && swapChain.createSemaphores( _device, constant::render::kMaxFrameCountInFlight );
        if ( bBuilt == false )
        {
            SW_LOG_ERROR_ONCE_ID( "Vulkan.WindowSwapChainBuildFailed", "Failed to build the framebuffers or semaphores of a window swap chain (%#x%#)", requestedExtent._width,
                                  requestedExtent._height );
        }
        return bBuilt;
    }

    void VulkanRHIDevice::prepareAcquiredImageForPresent( VkCommandBuffer cmd, VulkanRHISwapChain& swapChain )
    {
        if ( cmd == VK_NULL_HANDLE ) // 기록할 곳이 없으면 처음 쓰임 표시를 남긴다 — 그 창의 패스 열기나 endFrame 이 옮긴다
            return;
        if ( swapChain.takeCurrentImageFirstUse() )
            transitionImageLayout( cmd, swapChain.getCurrentImage(), VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_ASPECT_COLOR_BIT );
    }

    VulkanRHISwapChain* VulkanRHIDevice::useSwapChain( IRHISwapChain* pSwapChain, VkCommandBuffer cmd )
    {
        _renderThread.assumeHeldByJoinedTask(); // 렌더 패스를 여는 기록(렌더 스레드와 그 병렬 기록 태스크)이 부른다 — 다른 창은 프레임 스트림만 고른다
        if ( pSwapChain == nullptr || pSwapChain == &_swapChain )
            return &_swapChain;
        VulkanRHISwapChain& window = static_cast<VulkanRHISwapChain&>( *pSwapChain ); // 이 디바이스가 만든 것만 들어온다(`createSwapChain`)
        if ( _windowSwapChains.isUsedThisFrame( window ) )
        {
            prepareAcquiredImageForPresent( cmd, window ); // 획득(`acquireSwapChainImage`)이 기록 없이 잡은 이미지를 패스를 열기 전에 옮긴다
            return &window;
        }
        if ( _bFrameStarted == SW_FALSE || isDeviceLost() )
            return nullptr;

        VulkanSwapChainStatus status = window.isValid() ? acquireSwapChainImage( window, "useSwapChain: vkAcquireNextImageKHR" ) : VulkanSwapChainStatus::OutOfDate;
        if ( status == VulkanSwapChainStatus::OutOfDate || status == VulkanSwapChainStatus::SurfaceLost )
        {
            // 창 크기가 바뀌었거나 표면이 낡았다 — 프레임 중간에 GPU 를 비우지 않고 이번 프레임은 이 창을 건너뛴다.
            // 다음 beginFrame 이 메인 창 재생성과 같은 자리에서 다시 만든다(언리얼 FVulkanViewport 도 재생성을 프레임 경계의 플러시에서 한다 — 기억에 의존한 비교).
            _windowSwapChains.markRebuild( window );
            return nullptr;
        }
        if ( status == VulkanSwapChainStatus::DeviceLost )
            reportQueueResult( static_cast<int32>( VK_ERROR_DEVICE_LOST ), "useSwapChain: vkAcquireNextImageKHR" );
        if ( status != VulkanSwapChainStatus::Success && status != VulkanSwapChainStatus::Suboptimal )
            return nullptr;

        const VkSemaphore acquireWait = window.takeAcquireWait();
        if ( acquireWait != VK_NULL_HANDLE )
            _listPendingAcquireWait.push_back( acquireWait );
        const VkFence imageFence = window.exchangeImageFence( _listInFlightFence[getFrameSlot()] );
        if ( imageFence != VK_NULL_HANDLE )
            (void)waitForFence( imageFence, "useSwapChain: vkWaitForFences (image in flight)" ); // 실패면 장치 소실로 보고됐다 — 프레임 끝 제출이 잃은 장치를 거른다
        // 표시 목록에 오르면 이 이미지는 프레임 끝에 표시된다. 뒤의 패스가 열리지 않아도(NoBackBuffer) PRESENT_SRC 여야 한다.
        prepareAcquiredImageForPresent( cmd, window );
        (void)_windowSwapChains.markUsedThisFrame( window );
        return &window;
    }

    void VulkanRHIDevice::applyVSyncInternal()
    {
        // present 모드는 다음 `create` 가 `isVSyncEnabled` 로 고른다.
        if ( _requestedExtent.isEmpty() == false )
            _bSwapChainDirty = 1;
    }

    void VulkanRHIDevice::releaseSurfaceInternal()
    {
        if ( _device == nullptr )
            return;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       queueLock{ _queueMutex };
            (void)waitForQueuesIdle( "releaseSurface: queue idle" ); // 실패는 장치 소실로 보고됐다 — 아래가 본다
        }
        if ( isDeviceLost() == false )
            _frameFenceRing.markAllCompleted();
        // 네이티브 창(ANativeWindow)은 이 함수가 돌아온 뒤 사라진다 — 스왑체인 · 표면을 지금 놓는다. 장치 · 자원은 그대로다(돌아오면 표면만 다시 짓는다).
        destroyFrameFences();
        _swapChain.destroySemaphores( _device );
        _swapChain.destroy( _device );
        _swapChain.destroySurface( _instance );
    }

    bool VulkanRHIDevice::restoreSurfaceInternal()
    {
        if ( _device == nullptr || _pSurface == nullptr )
            return false;
        _pHWnd           = _pSurface->getSurfaceHandle(); // 새 ANativeWindow 다(같은 자리의 다른 창)
        _pDisplayHandle  = _pSurface->getSurfaceDisplay();
        _requestedExtent = _pSurface->getSurfaceExtent();
        if ( _swapChain.createSurface( _instance, _pHWnd, _pDisplayHandle, _wsiKind ) == false )
            return false;
        // 큐 패밀리는 그대로 쓴다 — 같은 장치의 새 창이라 표시 지원이 같다(Android 는 그래픽 큐가 늘 표시한다, 기억). 스왑체인은 다음 프레임이 다시 짓는다.
        _bSwapChainDirty = 1;
        return true;
    }

    bool VulkanRHIDevice::recreateSwapChain()
    {
        const bool bCannotRecreateSwapChain = _device == nullptr || _requestedExtent.isEmpty() || isDeviceLost();
        if ( bCannotRecreateSwapChain )
            return false;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       queueLock{ _queueMutex };
            (void)waitForQueuesIdle( "recreateSwapChain: queue idle" ); // 실패는 장치 소실로 보고됐다 — 아래가 본다
        }
        // 대기에서 잃었음을 봤으면 다시 만들지 않는다 — 잃은 장치의 스왑체인 생성은 같은 손실만 다시 듣는다.
        if ( isDeviceLost() )
            return false;
        _frameFenceRing.markAllCompleted(); // GPU 가 쉰다 — 새 펜스는 신호된 채 만든다

        // 세마포어와 이미지별 펜스 표는 스왑체인 이미지 개수로 크기가 정해지므로 함께 다시 만든다.
        destroyFrameFences();
        _swapChain.destroySemaphores( _device );
        // 옛 스왑체인은 새 생성의 oldSwapchain 으로 물려준다(같은 서피스 — 표시 엔진이 자원을 넘겨받는다, R-8).
        _swapChain.retireForRecreate( _device );

        // 실패하면 부르는 쪽이 다음 프레임에 다시 시도한다(최소화 · 복원 중에는 서피스 크기가 잠시 0 이라 실패한다). 알림은 연달아
        // 실패하는 동안 한 번이다.
        const utf8* pFailedStep{ nullptr };
        if ( _swapChain.create( _physicalDevice, _device, _requestedExtent, isVSyncEnabled() ) == false )
        {
            // 서피스 크기 0 은 최소화 중이라는 정상 상태다. 오류 없이 다음 프레임에 다시 본다.
            if ( _swapChain.isSurfaceEmpty() )
                return false;
            pFailedStep = "swapchain";
        }
        else if ( _swapChain.createFramebuffers( _device ) == false )
        {
            pFailedStep = "swapchain render pass or framebuffers";
        }
        else if ( _swapChain.createSemaphores( _device, constant::render::kMaxFrameCountInFlight ) == false )
        {
            pFailedStep = "swapchain semaphores";
        }
        else if ( createFrameFences() == false )
        {
            pFailedStep = "frame fences";
        }
        if ( pFailedStep != nullptr )
        {
            if ( _bSwapChainRecreateFailing == SW_FALSE )
                SW_LOG_ERROR_ID( "Vulkan.FailedRecreateXRetrying", "Failed to recreate the %# (%#x%#) — retrying every frame", pFailedStep, _requestedExtent._width, _requestedExtent._height );
            _bSwapChainRecreateFailing = SW_TRUE;
            return false;
        }

        _bSwapChainRecreateFailing = SW_FALSE;
        syncWindowSwapChainFormats();
        applyHDRMetadata(); // 새 스왑체인은 HDR10 메타데이터가 없다
        return true;
    }

    void VulkanRHIDevice::recordSurfaceLost( const utf8* pWhere )
    {
        ++_surfaceLostCount;
        SW_LOG_WARNING_ID( "Vulkan.VulkanSurfaceLostTime", "Vulkan surface lost at %# (%# time(s) on this device, frame %#) - recreating the surface and swapchain", pWhere, _surfaceLostCount,
                           _frameFenceRing.getLastSubmittedSerial() );
    }

    bool VulkanRHIDevice::recreateSurfaceAndSwapChain()
    {
        const bool bCannotRecreateSurface = _device == nullptr || _instance == nullptr || isDeviceLost();
        if ( bCannotRecreateSurface )
            return false;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       queueLock{ _queueMutex };
            (void)waitForQueuesIdle( "recreateSurfaceAndSwapChain: queue idle" ); // 실패는 장치 소실로 보고됐다 — 아래가 본다
        }
        if ( isDeviceLost() )
            return false;
        _frameFenceRing.markAllCompleted(); // GPU 가 쉰다 — 새 펜스는 신호된 채 만든다
        // 스왑체인이 서피스 위에 있으므로 스왑체인 → 서피스 순으로 버리고 서피스 → 스왑체인 순으로 만든다.
        destroyFrameFences();
        _swapChain.destroySemaphores( _device );
        _swapChain.destroy( _device );
        _swapChain.destroySurface( _instance );
        if ( _swapChain.createSurface( _instance, _pHWnd, _pDisplayHandle, _wsiKind ) == false )
            return false;
        // 새 서피스를 이 큐가 프레젠트할 수 있는지 — 고를 때(pickPhysicalDevice) 본 것은 옛 서피스다.
        VkBool32   bPresentSupported = VK_FALSE;
        const bool bQueried          = isVkSuccess( vkGetPhysicalDeviceSurfaceSupportKHR( _physicalDevice, _graphicsQueueFamilyIndex, _swapChain.getSurface(), &bPresentSupported ),
                                                    "vkGetPhysicalDeviceSurfaceSupportKHR (recreated surface)" );
        if ( bQueried == false || bPresentSupported == VK_FALSE )
        {
            SW_LOG_ERROR_ID( "Vulkan.RecreatedVulkanSurfaceCannot", "The recreated Vulkan surface cannot be presented by queue family %#", _graphicsQueueFamilyIndex );
            return false;
        }
        return recreateSwapChain();
    }

    bool VulkanRHIDevice::initializePipelineCache()
    {
        if ( _device == VK_NULL_HANDLE || _physicalDevice == VK_NULL_HANDLE )
            return false;

        vector<uint8> listCacheData;
        _pipelineCacheFile.open( getVulkanPipelineCachePath( _physicalDevice ), _pipelineCacheSaveIntervalSeconds,
                                 SW_DELEGATE_METHOD( RHIPipelineCacheSerializeDelegate, &VulkanRHIDevice::serializePipelineCache, this ), listCacheData );

        VkPipelineCacheCreateInfo createInfo{};
        createInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO;
        if ( listCacheData.empty() == false )
        {
            createInfo.initialDataSize = listCacheData.size();
            createInfo.pInitialData    = listCacheData.data();
        }

        const VkResult res = vkCreatePipelineCache( _device, &createInfo, nullptr, &_pipelineCache );
        if ( res != VK_SUCCESS )
        {
            SW_LOG_WARNING_ID( "Vulkan.FailedCreatePipelineCache", "Failed to create pipeline cache with saved data; falling back to empty cache." );
            createInfo.initialDataSize = 0;
            createInfo.pInitialData    = nullptr;
            if ( isVkSuccess( vkCreatePipelineCache( _device, &createInfo, nullptr, &_pipelineCache ), "vkCreatePipelineCache (empty)" ) == false )
                _pipelineCache = VK_NULL_HANDLE;
        }
        else if ( listCacheData.empty() == false )
        {
            SW_LOG_INFO_ID( "Vulkan.LoadedPipelineCacheBytes", "Loaded pipeline cache (%# bytes).", static_cast<uint32>( listCacheData.size() ) );
        }
        return _pipelineCache != VK_NULL_HANDLE;
    }

    void VulkanRHIDevice::savePipelineCache()
    {
        if ( _device == VK_NULL_HANDLE || _pipelineCache == VK_NULL_HANDLE )
            return;
        _pipelineCacheFile.saveAndClose();
        vkDestroyPipelineCache( _device, _pipelineCache, nullptr );
        _pipelineCache = VK_NULL_HANDLE;
    }

    void VulkanRHIDevice::savePipelineCacheIfDue()
    {
        if ( _device == VK_NULL_HANDLE || _pipelineCache == VK_NULL_HANDLE || _pipelineCacheFile.isIntervalPassed() == false )
            return;
        // 크기만 묻는다(버퍼 없이) — 새 파이프라인이 없으면 디스크를 건드리지 않는다. 캐시는 내부 동기화라 워커의 파이프라인 생성과 겹쳐도 된다(외부 동기화 깃발을 쓰지 않는다).
        size_t cacheBytes{ 0 };
        if ( isVkSuccess( vkGetPipelineCacheData( _device, _pipelineCache, &cacheBytes, nullptr ), "vkGetPipelineCacheData (size)" ) )
            _pipelineCacheFile.saveIfDue( static_cast<uint64>( cacheBytes ) );
    }

    bool VulkanRHIDevice::serializePipelineCache( vector<uint8>& outBytes )
    {
        size_t dataSize{ 0 };
        if ( isVkSuccess( vkGetPipelineCacheData( _device, _pipelineCache, &dataSize, nullptr ), "vkGetPipelineCacheData (size)" ) == false || dataSize == 0 )
            return false;
        outBytes.resize( dataSize );
        if ( isVkSuccess( vkGetPipelineCacheData( _device, _pipelineCache, &dataSize, outBytes.data() ), "vkGetPipelineCacheData (data)" ) == false )
            return false;
        outBytes.resize( dataSize );
        return true;
    }

    void VulkanRHIDevice::reportQueueResult( int32 result, const utf8* pWhere )
    {
        const VkResult vkResult = static_cast<VkResult>( result );
        if ( vkResult == VK_SUCCESS )
            return;
        // 장치 손실은 처음 본 쪽만 알린다. 그 뒤의 호출은 모두 같은 값을 돌려주므로 프레임마다 로그가 쌓인다.
        const bool bDeviceLost = vkResult == VK_ERROR_DEVICE_LOST;
        if ( bDeviceLost && isDeviceLost() )
            return;

        fixed_string<constant::buffer::kMax64> lastMarker;
        {
            ScopedLock<mutex> lock{ _submittedMarkerMutex };
            lastMarker = _lastSubmittedEventMarker;
        }
        SW_LOG_ERROR_ID( "Vulkan.VkResultLastPassPut", "%#: VkResult=%# (%#) — last pass put in the submission order: '%#'", pWhere != nullptr ? pWhere : "<queue>", result,
                         VulkanRHIDeviceInternal::getResultName( vkResult ), lastMarker.empty() ? "<none>" : lastMarker.c_str() );
        if ( bDeviceLost == false )
            return;
        // 표시 · 브레드크럼 · VK_EXT_device_fault 보고는 공통 입구 하나다(`IRHIDevice::reportDeviceLost` → `reportDeviceFaultInternal`).
        reportDeviceLost( pWhere != nullptr ? pWhere : "VK_ERROR_DEVICE_LOST" );
    }

    bool VulkanRHIDevice::waitForFence( VkFence fence, const utf8* pWhat )
    {
        // 사양: vkWaitForFences 는 시한이 지나면 VK_TIMEOUT, 장치를 잃으면 유한 시간 안에 VK_ERROR_DEVICE_LOST 를 돌려준다
        // (https://docs.vulkan.org/refpages/latest/refpages/source/vkWaitForFences.html). 그 밖의 실패(메모리 부족)도 대기를 이어 갈 수 없어 소실로 본다.
        return waitForGPU( pWhat, [this, fence, pWhat]( Duration slice )
        {
            const VkResult result = vkWaitForFences( _device, 1, &fence, VK_TRUE, static_cast<uint64>( slice.toNanoseconds() ) );
            if ( result == VK_SUCCESS )
                return RHIFenceWaitStep::Reached;
            if ( result == VK_TIMEOUT )
                return RHIFenceWaitStep::Pending;
            reportQueueResult( static_cast<int32>( result ), pWhat );
            return RHIFenceWaitStep::DeviceLost;
        } );
    }

    bool VulkanRHIDevice::waitForQueuesIdle( const utf8* pWhat )
    {
        // 사양: vkQueueSubmit 이 단 펜스 신호의 첫 동기화 범위는 그 큐의 제출 순서에서 앞선 모든 명령을 품는다 — 빈 제출(submitCount 0)의 펜스는 앞선 일이 다 끝나야 선다.
        // https://docs.vulkan.org/spec/latest/chapters/synchronization.html (Fences). vkDeviceWaitIdle 은 모든 큐의 vkQueueWaitIdle 과 같고 시한이 없다.
        if ( _device == VK_NULL_HANDLE || isDeviceLost() )
            return false;
        const VkQueue     arrQueue[] = { _graphicsQueue, _asyncComputeQueue, _copyQueue };
        VkFence           arrFence[SW_COUNT_OF( arrQueue )]{};
        VkFenceCreateInfo fenceInfo{};
        fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
        bool bIdle      = true;
        for ( uint32 index = 0; index < SW_COUNT_OF( arrQueue ) && bIdle; ++index )
        {
            if ( arrQueue[index] == VK_NULL_HANDLE )
                continue;
            VkResult result = vkCreateFence( _device, &fenceInfo, nullptr, &arrFence[index] );
            if ( result == VK_SUCCESS )
                result = vkQueueSubmit( arrQueue[index], 0, nullptr, arrFence[index] );
            reportQueueResult( static_cast<int32>( result ), pWhat );
            bIdle = result == VK_SUCCESS;
        }
        for ( VkFence fence : arrFence )
        {
            if ( fence == VK_NULL_HANDLE )
                continue;
            if ( bIdle )
                bIdle = waitForFence( fence, pWhat ); // 실패면 장치 소실로 보고됐다
            vkDestroyFence( _device, fence, nullptr );
        }
        return bIdle;
    }

    VulkanSwapChainStatus VulkanRHIDevice::acquireSwapChainImage( VulkanRHISwapChain& swapChain, const utf8* pWhat )
    {
        VulkanSwapChainStatus status = VulkanSwapChainStatus::Timeout;
        (void)waitForGPU( pWhat, [this, &swapChain, &status]( Duration slice )
        {
            status = swapChain.acquireNextImage( _device, getFrameSlot(), static_cast<uint64>( slice.toNanoseconds() ) );
            // 잃은 장치도 대기를 끝내고 부르는 쪽에 넘긴다 — 부르는 쪽이 마지막 패스 표지와 함께 보고한다(`reportQueueResult`).
            return status == VulkanSwapChainStatus::Timeout ? RHIFenceWaitStep::Pending : RHIFenceWaitStep::Reached;
        } );
        return status; // 시한을 넘겼으면 Timeout 이고 waitForGPU 가 장치 소실로 보고했다
    }

    bool VulkanRHIDevice::debugRemoveDevice()
    {
        if ( _device == VK_NULL_HANDLE )
            return false;
        SW_LOG_WARNING_ID( "Vulkan.MarkingVulkanDeviceLost", "Marking the Vulkan device lost on request (rhi.removeDevice) - Vulkan cannot remove a device, so this is the state after the first "
                                                             "VK_ERROR_DEVICE_LOST: no more submits, waits or presents" );
        reportDeviceLost( "rhi.removeDevice" ); // 이미 잃은 장치여도 같은 상태다
        return true;
    }

    uint32 VulkanRHIDevice::readLastBreadcrumbs( uint32* pOutID, uint32 capacity )
    {
        if ( pOutID == nullptr || capacity == 0 )
            return 0;
        if ( _breadcrumbMode == VulkanBreadcrumbMode::AMDBufferMarker )
        {
            // 큐마다 [시작 · 끝] — 그래픽스 다음 컴퓨트. 0 인 칸(아직 쓰지 않음)은 싣지 않는다(DX12 와 같은 모양, 푸는 일은 GPUBreadcrumbs::parse).
            uint32 filledMarker = 0;
            for ( uint32 slot = 0; slot < kBreadcrumbSlotCount && filledMarker < capacity && _pBreadcrumbMapped != nullptr; ++slot )
            {
                const uint32 marker = _pBreadcrumbMapped[slot];
                if ( marker != 0 )
                    pOutID[filledMarker++] = marker;
            }
            return filledMarker;
        }
        if ( _breadcrumbMode != VulkanBreadcrumbMode::NVCheckpoints || _graphicsQueue == VK_NULL_HANDLE )
            return 0;
        uint32                               dataCount            = 0;
        const PFN_vkGetQueueCheckpointDataNV pfnGetCheckpointData = reinterpret_cast<PFN_vkGetQueueCheckpointDataNV>( _pGetCheckpointData );
        pfnGetCheckpointData( _graphicsQueue, &dataCount, nullptr );
        if ( dataCount == 0 )
            return 0;
        vector<VkCheckpointDataNV> listData( dataCount );
        for ( VkCheckpointDataNV& data : listData )
        {
            data.sType = VK_STRUCTURE_TYPE_CHECKPOINT_DATA_NV;
        }
        pfnGetCheckpointData( _graphicsQueue, &dataCount, listData.data() );
        // 파이프라인 단계마다 그 단계가 마지막으로 지난 체크포인트가 온다 - 같은 id 는 한 번만 싣는다.
        uint32 filled = 0;
        for ( uint32 index = 0; index < dataCount && filled < capacity; ++index )
        {
            const uint32 markerID = static_cast<uint32>( reinterpret_cast<uintptr_t>( listData[index].pCheckpointMarker ) );
            bool         bKnown   = markerID == 0;
            for ( uint32 knownIndex = 0; knownIndex < filled; ++knownIndex )
            {
                if ( pOutID[knownIndex] == markerID )
                    bKnown = true;
            }
            if ( bKnown == false )
                pOutID[filled++] = markerID;
        }
        return filled;
    }

    void VulkanRHIDevice::recordSubmittedEventMarker( const utf8* pMarker )
    {
        if ( pMarker == nullptr || pMarker[0] == '\0' )
            return;
        ScopedLock<mutex> lock{ _submittedMarkerMutex };
        _lastSubmittedEventMarker = pMarker;
    }

    void VulkanRHIDevice::reportDeviceFaultInternal()
    {
        PFN_vkGetDeviceFaultInfoEXT pfnGetFaultInfo =
            ( _bDeviceFault != SW_FALSE && _device != VK_NULL_HANDLE )
                ? reinterpret_cast<PFN_vkGetDeviceFaultInfoEXT>( vkGetDeviceProcAddr( _device, "vkGetDeviceFaultInfoEXT" ) )
                : nullptr;
        if ( pfnGetFaultInfo == nullptr )
        {
            SW_LOG_ERROR_ID( "Vulkan.DeviceLostVKEXT", "Device lost: VK_EXT_device_fault is not enabled on this device — no fault address or vendor code to report" );
            return;
        }

        VkDeviceFaultCountsEXT counts{};
        counts.sType               = VK_STRUCTURE_TYPE_DEVICE_FAULT_COUNTS_EXT;
        const VkResult countResult = pfnGetFaultInfo( _device, &counts, nullptr );
        if ( countResult != VK_SUCCESS && countResult != VK_INCOMPLETE )
        {
            SW_LOG_ERROR_ID( "Vulkan.DeviceLostVkGetDeviceFaultInfoEXTFailed", "Device lost: vkGetDeviceFaultInfoEXT failed to count the fault records (VkResult=%#)", static_cast<int32>( countResult ) );
            return;
        }

        vector<VkDeviceFaultAddressInfoEXT> listAddressInfo( counts.addressInfoCount );
        vector<VkDeviceFaultVendorInfoEXT>  listVendorInfo( counts.vendorInfoCount );
        VkDeviceFaultInfoEXT                info{};
        info.sType                = VK_STRUCTURE_TYPE_DEVICE_FAULT_INFO_EXT;
        info.pAddressInfos        = listAddressInfo.empty() ? nullptr : listAddressInfo.data();
        info.pVendorInfos         = listVendorInfo.empty() ? nullptr : listVendorInfo.data();
        info.pVendorBinaryData    = nullptr;
        counts.vendorBinarySize   = 0; // 공급사 바이너리 덤프는 읽지 않는다(도구 없이는 읽을 수 없다)
        const VkResult infoResult = pfnGetFaultInfo( _device, &counts, &info );
        if ( infoResult != VK_SUCCESS && infoResult != VK_INCOMPLETE )
        {
            SW_LOG_ERROR_ID( "Vulkan.DeviceLostVkGetDeviceFaultInfoEXTFailed2", "Device lost: vkGetDeviceFaultInfoEXT failed (VkResult=%#)", static_cast<int32>( infoResult ) );
            return;
        }

        SW_LOG_ERROR_ID( "Vulkan.DeviceLostVKEXT2", "Device lost (VK_EXT_device_fault): '%#' — %# address record(s), %# vendor record(s)", info.description, counts.addressInfoCount,
                         counts.vendorInfoCount );
        for ( uint32 index = 0; index < counts.addressInfoCount && index < listAddressInfo.size(); ++index )
        {
            const VkDeviceFaultAddressInfoEXT& address = listAddressInfo[index];
            SW_LOG_ERROR_ID( "Vulkan.FaultAddressXPrecision", "  fault address %#: %# at 0x%# (precision %# bytes)", index,
                             VulkanRHIDeviceInternal::getFaultAddressTypeName( address.addressType ),
                             Fmt( static_cast<uint64>( address.reportedAddress ), Format( 16, Format::Padding::Zero ).hexUpper() ),
                             static_cast<uint64>( address.addressPrecision ) );
        }
        for ( uint32 index = 0; index < counts.vendorInfoCount && index < listVendorInfo.size(); ++index )
        {
            const VkDeviceFaultVendorInfoEXT& vendor = listVendorInfo[index];
            SW_LOG_ERROR_ID( "Vulkan.VendorRecordCodeData", "  vendor record %#: '%#' code %# data %#", index, vendor.description, static_cast<uint64>( vendor.vendorFaultCode ),
                             static_cast<uint64>( vendor.vendorFaultData ) );
        }
    }

    bool VulkanRHIDevice::waitIdleInternal()
    {
        // 다른 스레드가 렌더 스레드를 `waitIdle` 로 세운 채 부른다(`Engine::onMainWindowResize`) — 그동안 프레임 진행 상태는 이 스레드가 빌려 만진다.
        ScopedThreadRoleBorrow borrow{ _renderThread };
        // 잃은 장치는 기다리지 않는다 — 끝나지 않을 일을 기다리게 되거나(TDR 중의 드라이버) 같은 손실만 다시 듣는다.
        if ( _device && isDeviceLost() == false )
        {
            // 쌓인 업로드(워커 · 프레임 밖)와 복사 큐 업로드의 acquire 도 내고 함께 기다린다 — 프레임 없이 기다리는 쪽(도구 · 테스트 · 크기 바꾸기)도 그 내용을 본다.
            const UploadBatch uploadBatch = takeUploadBatch();
            {
                const ScopedDeferredLog deferredLog;
                ScopedLock<mutex>       queueLock{ _queueMutex };
                VkSubmitInfo            uploadInfo{};
                uploadInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
                uploadInfo.commandBufferCount = 1;
                uploadInfo.pCommandBuffers    = &uploadBatch._buffer;
                reportQueueResult( submitToGraphicsQueue( uploadBatch._buffer != VK_NULL_HANDLE ? &uploadInfo : nullptr, VK_NULL_HANDLE ), "waitIdle: upload vkQueueSubmit" );
                (void)waitForQueuesIdle( "waitIdle: queue idle" ); // 실패는 장치 소실로 보고됐다 — 아래가 본다
            }
            retireUploadBatch( uploadBatch );
            // 큐가 비었으니 낸 전송 · 프레임은 모두 끝났다. 잃었으면 워터마크를 올리지 않는다 — 끝나지 않은 티켓이 Complete 로 보이면 안 된다.
            if ( isDeviceLost() == false )
            {
                _frameFenceRing.markAllCompleted();
                _transferFenceQueue.retireAll( [this]( VulkanTransferJob& job )
                { recycleTransferJob( job ); } );
            }
        }
        return _device && isDeviceLost() == false; // 잃은 장치는 끝났는지 모른다
    }

    uint32 VulkanRHIDevice::getTimestampSlotCount() const
    {
        _renderThread.assumeHeldByJoinedTask(); // 패스 실행(병렬 기록 태스크 포함)이 부른다 — 렌더 스레드가 합류를 기다린다
        return ( _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _timestampPool != VK_NULL_HANDLE && _timestampPeriod > 0.0f )
                 ? constant::render::kMaxGPUTimestampSlot
                 : 0u;
    }

    bool VulkanRHIDevice::isComputeQueueTimestampComparable() const
    {
        _renderThread.assumeHeldByJoinedTask(); // 패스 실행(병렬 기록 태스크 포함)이 부른다 — 렌더 스레드가 합류를 기다린다
        return _asyncComputeQueue != VK_NULL_HANDLE && _timestampPool != VK_NULL_HANDLE;
    }

    bool VulkanRHIDevice::readTimestamps( RHITimestampFrame& outFrame )
    {
        outFrame = _timestampFrame;
        return outFrame._listMicro.empty() == false;
    }

    bool VulkanRHIDevice::readGPUClockNanos( int64& outGPUNanos )
    {
        outGPUNanos                            = 0;
        const bool bTimestampDeviceUnavailable = _device == VK_NULL_HANDLE || _physicalDevice == VK_NULL_HANDLE || _graphicsQueue == VK_NULL_HANDLE ||
                                                 _oneShotCommandPool == VK_NULL_HANDLE || isDeviceLost();
        if ( bTimestampDeviceUnavailable )
            return false;

        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties( _physicalDevice, &properties );
        if ( properties.limits.timestampPeriod <= 0.0f || properties.limits.timestampComputeAndGraphics == VK_FALSE )
            return false;
        if ( _clockQueryPool == VK_NULL_HANDLE )
        {
            VkQueryPoolCreateInfo poolInfo{};
            poolInfo.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
            poolInfo.queryType  = VK_QUERY_TYPE_TIMESTAMP;
            poolInfo.queryCount = 1;
            if ( vkCreateQueryPool( _device, &poolInfo, nullptr, &_clockQueryPool ) != VK_SUCCESS )
            {
                _clockQueryPool = VK_NULL_HANDLE;
                return false;
            }
        }

        // 보정 확장(VK_EXT_calibrated_timestamps) 없이 "지금 GPU 시계" 를 얻는 길: 타임스탬프 하나를 일회성 버퍼로 내고 큐가 빌 때까지
        // 기다린다. 돌아오는 순간의 값이 곧 지금이다(관찰 지연만큼 이르다). 큐를 비우므로 컨텍스트를 열 때 한 번만 부른다.
        {
            VulkanOneShotCommands oneShot{ _device, _oneShotCommandPool, _oneShotMutex };
            if ( oneShot.isValid() == false )
                return false;
            vkCmdResetQueryPool( oneShot.get(), _clockQueryPool, 0, 1 );
            vkCmdWriteTimestamp( oneShot.get(), VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, _clockQueryPool, 0 );
            const auto submit = [this]( const VkSubmitInfo& submitInfo, VkFence fence )
            {
                ScopedLock<mutex> queueLock{ _queueMutex };
                return static_cast<VkResult>( submitToGraphicsQueue( &submitInfo, fence ) );
            };
            if ( oneShot.endSubmitAndWait( submit, [this]( VkFence fence )
            { return waitForFence( fence, "readGPUClockNanos: one-shot submit" ); } ) == false )
            {
                reportQueueResult( static_cast<int32>( oneShot.getLastResult() ), "readGPUClockNanos: one-shot submit" );
                return false;
            }
        }
        uint64         tick{ 0 };
        const VkResult clockResult = vkGetQueryPoolResults( _device, _clockQueryPool, 0, 1, sizeof( tick ), &tick, sizeof( tick ), VK_QUERY_RESULT_64_BIT );
        if ( clockResult == VK_ERROR_DEVICE_LOST )
            reportQueueResult( static_cast<int32>( clockResult ), "readGPUClockNanos: vkGetQueryPoolResults" );
        if ( clockResult != VK_SUCCESS )
            return false;
        outGPUNanos = RHITimestampFrame::convertTickToNanos( tick, static_cast<float64>( properties.limits.timestampPeriod ) );
        return true;
    }

    void VulkanRHIDevice::ensureTimestampPool()
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        const bool bTimestampPoolNotNeeded = _bTimestampEnabled.load( std::memory_order_relaxed ) == SW_FALSE || _timestampPool != VK_NULL_HANDLE || _device == VK_NULL_HANDLE ||
                                             _physicalDevice == VK_NULL_HANDLE;
        if ( bTimestampPoolNotNeeded )
            return;

        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties( _physicalDevice, &properties );
        // 주기가 0 이면 이 디바이스는 타임스탬프를 세지 않는다. 큐가 유효 비트를 안 주는 경우도 같다.
        if ( properties.limits.timestampPeriod <= 0.0f || properties.limits.timestampComputeAndGraphics == VK_FALSE )
            return;
        // 쓰는 큐 가족(그래픽스 · 같은 가족의 비동기 컴퓨트 큐)의 유효 비트가 0 이면 그 큐에서 타임스탬프를 쓸 수 없다
        // (https://docs.vulkan.org/refpages/latest/refpages/source/VkQueueFamilyProperties.html — "a value of 0, indicating no support for timestamps",
        // vkCmdWriteTimestamp VUID-00829). 유효 범위 밖 비트는 0 이 보장되므로 값을 가릴 필요는 없다.
        uint32 familyCount{ 0 };
        vkGetPhysicalDeviceQueueFamilyProperties( _physicalDevice, &familyCount, nullptr );
        vector<VkQueueFamilyProperties> listFamily( familyCount );
        vkGetPhysicalDeviceQueueFamilyProperties( _physicalDevice, &familyCount, listFamily.data() );
        if ( _graphicsQueueFamilyIndex >= familyCount || listFamily[_graphicsQueueFamilyIndex].timestampValidBits == 0 )
        {
            SW_LOG_INFO_ID( "Vulkan.TimestampValidBitsZero", "GPU pass timings are off: queue family %# has no timestamp valid bits", _graphicsQueueFamilyIndex );
            return;
        }

        VkQueryPoolCreateInfo poolInfo{};
        poolInfo.sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO;
        poolInfo.queryType  = VK_QUERY_TYPE_TIMESTAMP;
        poolInfo.queryCount = constant::render::kMaxGPUTimestampSlot * constant::render::kMaxFrameCountInFlight;
        if ( vkCreateQueryPool( _device, &poolInfo, nullptr, &_timestampPool ) != VK_SUCCESS )
        {
            _timestampPool = VK_NULL_HANDLE;
            return;
        }
        _timestampPeriod = properties.limits.timestampPeriod;
    }

    void VulkanRHIDevice::collectTimestampsForSlot()
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        _timestampFrame._listMicro.clear();
        const bool bNoTimestampsToRead = _bTimestampEnabled.load( std::memory_order_relaxed ) == SW_FALSE || _timestampPool == VK_NULL_HANDLE || _timestampPeriod <= 0.0f ||
                                         _timestampRing.getSlotMask( getFrameSlot() ).any() == false;
        if ( bNoTimestampsToRead )
            return;

        // 칸마다 [값][가용 여부] 두 개가 온다. 가용 비트가 반드시 필요하다. 이번 프레임에 안 쓰인
        // 슬롯은 리셋된 채로 남아 영영 준비되지 않고, 그것 하나 때문에 범위 전체가 VK_NOT_READY 가 된다.
        uint64       arrResult[constant::render::kMaxGPUTimestampSlot * 2]{};
        const uint32 base = getTimestampBase();
        // 기다리지 않는다(WAIT 비트 없음). 측정하려던 파이프라인을 멈추면 숫자가 거짓이 된다.
        // 그래서 VK_NOT_READY 도 정상 응답으로 받는다(쓰인 칸의 값은 이미 채워져 있다).
        const VkResult result =
            vkGetQueryPoolResults( _device, _timestampPool, base, constant::render::kMaxGPUTimestampSlot, sizeof( arrResult ), arrResult,
                                   sizeof( uint64 ) * 2, VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WITH_AVAILABILITY_BIT );
        if ( result == VK_ERROR_DEVICE_LOST )
            reportQueueResult( static_cast<int32>( result ), "collectTimestampsForSlot: vkGetQueryPoolResults" );
        if ( result != VK_SUCCESS && result != VK_NOT_READY )
            return;

        // 가용 비트가 선 칸만 준비된 것이다. 값과 비트를 갈라 공통 규칙에 넘긴다.
        uint64               arrTick[constant::render::kMaxGPUTimestampSlot]{};
        GPUTimestampSlotMask readyMask{};
        for ( uint32 index = 0; index < constant::render::kMaxGPUTimestampSlot; ++index )
        {
            if ( arrResult[static_cast<size_t>( index ) * 2 + 1] == 0 )
                continue;
            arrTick[index] = arrResult[static_cast<size_t>( index ) * 2];
            readyMask.set( index );
        }
        RHITimestampFrame::resolve( arrTick, readyMask, _timestampRing.getComputeQueueMask( getFrameSlot() ), static_cast<float64>( _timestampPeriod ), _timestampFrame );
    }

#if !defined( SW_SHIPPING )
    void VulkanRHIDevice::collectBindlessOccupancy( RHIBindlessSpaceOccupancy& out ) const
    {
        ScopedSharedLock<RHIBindlessMutex> lock{ _bindlessMutex };
        out.addReadRegistry( _textureRegistry.getOccupancy() );
        out.addReadRegistry( _bufferRegistry.getOccupancy() );
        out.addUAVRegistry( _uavRegistry.getOccupancy() ); // UAV 번호 공간 하나를 버퍼 · 텍스처 표 둘이 나눈다
        out.addUAVRegistry( _textureUAVRegistry.getOccupancy() );
    }
#endif

    // 길이 유지(긴 함수 정리 기준): 펜스 대기 · 이미지 획득 · 기록 시작의 프레임 순서가 곧 의미라 나누지 않는다.
    void VulkanRHIDevice::beginFrameInternal()
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        _memoryAllocator.onFrameBegin( _frameFenceRing.getRecordingSerial() );
        SW_PROFILE_COUNT( "RT.Vulkan.allocationCount", _memoryAllocator.computeBlockCount() ); // 살아 있는 VkDeviceMemory(maxMemoryAllocationCount 의 분자 — 감사 R-4 측정)
        // 앞 프레임이 시작되지 못해 버려진 리스트가 있었으면 그 리스트가 앞서 바꾼 레이아웃 기록부터 되돌린다.
        restoreDroppedFrameLayouts();
        _bFrameStarted = SW_FALSE;
        // 장치를 잃었으면 프레임을 시작하지 않는다(펜스 · 이미지 대기도, 스왑체인 다시 만들기도 하지 않는다). endFrame 은 시작하지 않은 프레임을 건너뛴다.
        const bool bCannotStartFrame = _requestedExtent.isEmpty() || isDeviceLost();
        if ( bCannotStartFrame )
            return;
        savePipelineCacheIfDue(); // 실행 중에 죽어도 주기 앞까지의 컴파일이 남는다(R-13)

        // 재생성이 성공할 때만 표시를 내린다. 실패해도 내리면 복원 도중 한 번 실패한 뒤 스왑체인 없이 프레임을 영영 건너뛴다
        // (창이 검은 채로 멈춤).
        // 서피스를 잃은 채면(지난 present · 재생성 실패) 서피스부터 다시 만든다. 실패하면 이 프레임은 건너뛰고 다음 프레임에 다시 시도한다.
        if ( _bSurfaceLost == SW_TRUE )
        {
            if ( recreateSurfaceAndSwapChain() == false )
                return;
            _bSurfaceLost    = SW_FALSE;
            _bSwapChainDirty = 0;
        }
        if ( _bSwapChainDirty && recreateSwapChain() )
            _bSwapChainDirty = 0;
        rebuildPendingWindowSwapChains();

        // 재생성이 실패하면 스왑체인 · 동기화 객체가 없는 상태이므로 프레임을 건너뛰고 다음 프레임에 다시 시도한다.
        if ( _swapChain.isValid() == false || _listInFlightFence.empty() )
        {
            _bSwapChainDirty = 1;
            return;
        }

        // 앞서가기 상한: 이 칸을 앞 프레임이 아직 쓰면 그 펜스를 기다린다(`RHIFrameFenceRing`). 칸이 비었으면 펜스는 이미 신호돼 있다.
        (void)_frameFenceRing.waitForRecordingSlot( [this]( uint32 slot, uint64 busySerial )
        {
            (void)busySerial;
            assumeRenderThreadRole();                                                       // 람다 본문은 분석이 둘러싼 함수의 역할을 잇지 못한다 — 같은 렌더 스레드에서 바로 불린다
            return waitForFence( _listInFlightFence[slot], "beginFrame: vkWaitForFences" ); // 못 기다렸으면(잃은 장치 · 시한) 아래에서 프레임을 건너뛴다
        } );
        // 펜스 대기에서 잃었음을 봤으면 이 프레임을 바로 건너뛴다 — 획득 · 기록으로 이어가면 잃은 장치에 대기와 제출을 더 낸다.
        if ( isDeviceLost() )
            return;
        // 여기가 타임스탬프를 읽는 유일한 안전한 자리다. 이 슬롯의 펜스를 방금 통과했다.
        ensureTimestampPool();
        collectTimestampsForSlot();
        _timestampRing.beginFrame( getFrameSlot() );
        // 이 칸의 앞 프레임까지 GPU 가 끝냈다. 그 시리얼 이하로 태그된 리소스 해제를 지금 실행한다.
        releaseCompletedFrames();
        trimIdleStagingBlocks(); // 돌려받은 업로드 블록 가운데 오래 쉰 것을 놓는다
        // 끝난 텍스처 전송도 걷는다 — 아무도 폴링하지 않는 전송(구간 갱신)의 링 구간과, 전송을 기다리던 텍스처 해제가 프레임마다 진행한다.
        retireFinishedTransfers();
        // 이 칸의 GPU 사용이 끝났다. 값이 바뀔 때만 쓰는 상수버퍼 가운데 이 칸이 옛 값인 것을 채운다.
        fillConstantBufferSlot();
        flushBindlessRingSlot( getFrameSlot() % constant::render::kMaxFrameCountInFlight ); // 산 텍스처 번호 다시 쓰기(R-6) — 이 슬롯 세트는 이제 GPU 가 쓰지 않는다
        // 이 링 슬롯에서 프레임 스트림이 쓴 슬롯 세트들도 GPU 가 다 읽었다. 풀 묶음을 통째로 비워 이번 프레임에 다시 쓴다.
        // (리스트가 쓴 세트는 리스트 쌍의 풀 묶음에 있고, 쌍이 재사용 풀로 돌아온 뒤 beginCommandList 가 비운다.)
        resetDescriptorPoolSet( _arrFrameDescriptorPoolSet[getFrameSlot()] );

        // 앞 프레임이 present 하지 않았다면 그때 획득한 이미지를 스왑체인이 아직 쥐고 있고, acquireNextImage 는 그 이미지를 돌려준다(VulkanRHISwapChain 머리말).
        _listPendingAcquireWait.clear();
        {
            VulkanSwapChainStatus status = acquireSwapChainImage( _swapChain, "beginFrame: vkAcquireNextImageKHR" );
            if ( status == VulkanSwapChainStatus::SurfaceLost )
            {
                // 사양: 서피스를 잃으면 스왑체인만이 아니라 서피스부터 다시 만든다. 잃은 서피스로 다시 acquire 하면 계속 진다.
                recordSurfaceLost( "acquire" );
                if ( recreateSurfaceAndSwapChain() == false || _swapChain.isValid() == false )
                {
                    _bSurfaceLost = SW_TRUE;
                    return;
                }
                status = acquireSwapChainImage( _swapChain, "beginFrame: vkAcquireNextImageKHR (new surface)" );
            }
            if ( status == VulkanSwapChainStatus::DeviceLost )
            {
                reportQueueResult( static_cast<int32>( VK_ERROR_DEVICE_LOST ), "beginFrame: vkAcquireNextImageKHR" );
                return;
            }
            // Suboptimal 은 서피스가 정말 바뀌었을 때만 다시 만든다 — 회전한 Android 기기는 IDENTITY 스왑체인에 표시마다 Suboptimal 을 준다(`hasSurfaceChanged`).
            const bool bRecreate = status == VulkanSwapChainStatus::OutOfDate || ( status == VulkanSwapChainStatus::Suboptimal && _swapChain.hasSurfaceChanged( _physicalDevice ) );
            if ( bRecreate )
            {
                if ( recreateSwapChain() == false || _swapChain.isValid() == false )
                {
                    _bSwapChainDirty = 1;
                    return;
                }

                status = acquireSwapChainImage( _swapChain, "beginFrame: vkAcquireNextImageKHR (retry)" );
            }

            // Suboptimal 은 "창과 어긋났지만 이번 프레임은 그릴 수 있다" 는 뜻이다. 위에서 이미 한 번 다시
            // 만들어 봤으므로 그대로 진행한다.
            if ( status == VulkanSwapChainStatus::DeviceLost ) // 다시 획득한 쪽에서 잃었음을 본 경우(위의 검사는 첫 획득만 본다)
                reportQueueResult( static_cast<int32>( VK_ERROR_DEVICE_LOST ), "beginFrame: vkAcquireNextImageKHR (retry)" );
            if ( status != VulkanSwapChainStatus::Success && status != VulkanSwapChainStatus::Suboptimal )
                return;
        }
        // 방금 획득한 이미지의 가용 세마포어는 이 프레임의 첫 제출이 딱 한 번 기다린다(물려받은 이미지는 기다릴 신호가 없다).
        const VkSemaphore mainAcquireWait = _swapChain.takeAcquireWait();
        if ( mainAcquireWait != VK_NULL_HANDLE )
            _listPendingAcquireWait.push_back( mainAcquireWait );

        // 이 이미지를 마지막으로 쓴 프레임이 아직 GPU 에 있으면 그 펜스를 기다린 뒤에 덮어쓴다.
        const VkFence mainImageFence = _swapChain.exchangeImageFence( _listInFlightFence[getFrameSlot()] );
        if ( mainImageFence != VK_NULL_HANDLE )
            (void)waitForFence( mainImageFence, "beginFrame: vkWaitForFences (image in flight)" ); // 실패면 장치 소실로 보고됐다 — 제출이 잃은 장치를 거른다

        // 이 셋은 메모리 부족으로만 실패한다(장치 분실은 돌려주지 않는다). 실패한 버퍼에 기록하면 제출이 검증 오류 · 크래시라 멈춘다.
        requireVk( vkResetFences( _device, 1, &_listInFlightFence[getFrameSlot()] ), "beginFrame: vkResetFences" );
        // 이 슬롯의 지난 프레임이 끝났다 — 그 프레임이 빌린 비동기 컴퓨트 세마포어는 모두 신호되고 기다려졌다(endFrame 이 남은 것을 기다린다).
        _asyncSemaphoreCursor = 0;
        _listAsyncSignal.clear();
        _listAsyncSignalWaited.clear();
        _listPendingComputeWait.clear();
        requireVk( vkResetCommandBuffer( _listCommandBuffer[getFrameSlot()], 0 ), "beginFrame: vkResetCommandBuffer" );

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        requireVk( vkBeginCommandBuffer( _listCommandBuffer[getFrameSlot()], &beginInfo ), "beginFrame: vkBeginCommandBuffer" );
        // Vulkan 은 쓰기 전에 반드시 리셋해야 한다. 안 하면 결과가 정의되지 않는다.
        if ( _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _timestampPool != VK_NULL_HANDLE )
            vkCmdResetQueryPool( _listCommandBuffer[getFrameSlot()], _timestampPool, getTimestampBase(), constant::render::kMaxGPUTimestampSlot );
        // 새 스왑체인의 이미지는 UNDEFINED 다. 이 프레임이 백버퍼에 쓰지 않아도(resize 앞 프레임은 복사를 건너뛴다) present 가 PRESENT_SRC 를 보게 처음 쓰일 때 옮긴다.
        prepareAcquiredImageForPresent( _listCommandBuffer[getFrameSlot()], _swapChain );

        // 프레임 스트림의 첫 세그먼트. 리스트가 제출될 때마다 여기서 잘리고 새 세그먼트가 열린다.
        _activeFrameBuffer  = _listCommandBuffer[getFrameSlot()];
        _frameSegmentCursor = 0;
        _listPendingSubmit.clear();

        // 새 커맨드버퍼에는 아직 아무것도 안 걸렸다. 첫 드로우 · 디스패치가 파이프라인과 세트를 다시 건다.
        _recordingState = VulkanRecordingState{};
        _frameStreamContext->beginRecording();

        _bFrameStarted = SW_TRUE;

        constexpr float32 kDefaultViewportX        = 0.0f;
        constexpr float32 kDefaultViewportMinDepth = 0.0f;
        constexpr float32 kDefaultViewportMaxDepth = 1.0f;

        VkViewport viewport{};
        viewport.x = kDefaultViewportX;

        const RHIPhysicalExtent imageExtent = _swapChain.getImageExtent();
        viewport.y                          = static_cast<float32>( imageExtent._height );
        viewport.width                      = static_cast<float32>( imageExtent._width );
        viewport.height                     = -static_cast<float32>( imageExtent._height );
        viewport.minDepth                   = kDefaultViewportMinDepth;
        viewport.maxDepth                   = kDefaultViewportMaxDepth;
        vkCmdSetViewport( _activeFrameBuffer, 0, 1, &viewport );

        VkRect2D scissor{};
        scissor.offset = { 0, 0 };
        scissor.extent = { imageExtent._width, imageExtent._height };
        vkCmdSetScissor( _activeFrameBuffer, 0, 1, &scissor );

        // 백버퍼 렌더패스는 여기서 열지 않는다. beginFrame 은 프레임 수명주기 전용이고, 백버퍼
        // 타깃팅은 RenderThread 가 여는 beginRenderPass(`kRHIBackBufferTexture`) 가 명시적으로 한다.
        // 클리어도 그 렌더패스의 loadOp 이 맡는다.
    }

    void VulkanRHIDevice::endFrameInternal( bool vsync, bool bPresent )
    {
        _renderThread.assumeHeld(); // 렌더 스레드의 프레임 진행(그 병렬 기록 태스크 포함)에서, 또는 렌더 스레드를 세운 뒤(초기화 · 종료 · resize) 불린다
        (void)vsync;
        if ( _bFrameStarted == SW_FALSE )
        {
            // 건너뛴 프레임이다. 버려진 리스트가 앞서 바꾼 레이아웃 기록을 바로 되돌려야 이 프레임 뒤의 읽기(스크린샷)가 실제 레이아웃을 본다.
            restoreDroppedFrameLayouts();
            // 프레임이 나가지 않아도 업로드(그리지 않는 프레임의 인스턴스 · 텍스처 구간)와 지연 해제는 쌓인다 — 최소화한 동안 끝없이 자라지 않게 여기서 내고 기다려 거둔다.
            // 이 프레임에 잡은 그리기가 없어 기다려도 막는 것이 없다(최소화한 루프는 `FramePacer` 가 재운다).
            waitForGPUIdle();
            return;
        }

        // 열린 렌더 패스는 공용 `IRHIDevice::endFrame` 이 이미 닫았다. 잡았지만 패스를 열지 않은 창의 이미지는 여기서 표시 레이아웃으로 옮긴다.
        for ( VulkanRHISwapChain* pWindow : _windowSwapChains.getFrameList() )
        {
            prepareAcquiredImageForPresent( _activeFrameBuffer, *pWindow );
        }
        requireVk( vkEndCommandBuffer( _activeFrameBuffer ), "endFrame: vkEndCommandBuffer" );
        _listPendingSubmit.push_back( _activeFrameBuffer );

        VkSubmitInfo submitInfo{};
        submitInfo.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;

        // 기다리지 않은 비동기 컴퓨트 신호를 이 마지막 제출이 모두 기다린다 — 이진 세마포어는 신호마다 한 번 기다려야 하고, 프레임 펜스 하나가 두 큐의 끝을 덮는다.
        for ( size_t signalIndex = 0; signalIndex < _listAsyncSignal.size(); ++signalIndex )
        {
            if ( _listAsyncSignalWaited[signalIndex] == SW_FALSE )
                _listPendingComputeWait.push_back( _listAsyncSignal[signalIndex] );
            _listAsyncSignalWaited[signalIndex] = SW_TRUE;
        }
        // acquire 대기는 이미지마다 한 번뿐이다. 즉시 모드에서 앞선 제출이 이미 소비했으면 남은 것만 기다린다.
        gatherSubmitWaits();
        _listPendingComputeWait.clear();
        submitInfo.waitSemaphoreCount = static_cast<uint32>( _listSubmitWaitSemaphore.size() );
        submitInfo.pWaitSemaphores    = _listSubmitWaitSemaphore.data();
        submitInfo.pWaitDstStageMask  = _listSubmitWaitStage.data();

        // 프레임 세그먼트와 리스트 버퍼를 기록 순서 그대로 한 번에 제출한다. 같은 큐에 대한
        // 제출 순서가 곧 실행 순서라, 세그먼트 사이의 리소스 의존성이 그대로 지켜진다. 다른 스레드 업로드는 맨 앞이다(세그먼트의 어느 그리기보다 먼저).
        UploadBatch uploadBatch = takeUploadBatch();
        if ( uploadBatch._buffer != VK_NULL_HANDLE )
            _listPendingSubmit.insert( _listPendingSubmit.begin(), uploadBatch._buffer );
        deferUploadBatchRetire( std::move( uploadBatch ) ); // 이 제출의 프레임 펜스 뒤
        submitInfo.commandBufferCount = static_cast<uint32>( _listPendingSubmit.size() );
        submitInfo.pCommandBuffers    = _listPendingSubmit.data();

        // renderFinished 를 기다리는 건 present 뿐이다. present 하지 않는 프레임까지 시그널하면
        // 아무도 소비하지 않은 이진 세마포어를 거듭 시그널하게 되어 규약 위반이다.
        _listSubmitSignalSemaphore.clear();
        if ( bPresent )
        {
            _listSubmitSignalSemaphore.push_back( _swapChain.getRenderFinishedSemaphore() );
            for ( const VulkanRHISwapChain* pWindow : _windowSwapChains.getFrameList() )
            {
                _listSubmitSignalSemaphore.push_back( pWindow->getRenderFinishedSemaphore() );
            }
            submitInfo.signalSemaphoreCount = static_cast<uint32>( _listSubmitSignalSemaphore.size() );
            submitInfo.pSignalSemaphores    = _listSubmitSignalSemaphore.data();
        }

        // 이번 프레임 기록 중 등록된 지연 해제(enqueueGPURelease)는 기록 시리얼(`_frameFenceRing`)이 실제로 끝났다고 확인될 때까지(beginFrame) 보류된다.
        if ( _frameStreamContext != nullptr )
            recordSubmittedEventMarker( _frameStreamContext->getLastEventMarker() );
        const ScopedDeferredLog deferredLog;
        UniqueLock<mutex>       queueLock{ _queueMutex };
        // 기록하는 사이에 장치를 잃었으면(다른 스레드의 손실 · rhi.removeDevice) 내지 않는다. 버퍼는 위에서 닫았다.
        reportQueueResult( submitToGraphicsQueue( &submitInfo, _listInFlightFence[getFrameSlot()] ), "endFrame: vkQueueSubmit" );
        _listPendingAcquireWait.clear();
        // 이 링 슬롯의 쿼리 구간은 이제 "리셋 + 제출" 을 한 번은 거쳤다. 그 전에 읽으면 미정의다.
        if ( _bTimestampEnabled.load( std::memory_order_relaxed ) != SW_FALSE && _timestampPool != VK_NULL_HANDLE )
            (void)_timestampRing.closeFrame( getFrameSlot() );

        if ( bPresent && isDeviceLost() == false )
        {
            const VulkanSwapChainStatus presentStatus = _swapChain.present( _graphicsQueue ); // 큐 락 안(위의 queueLock)
            if ( presentStatus == VulkanSwapChainStatus::DeviceLost )
            {
                reportQueueResult( static_cast<int32>( VK_ERROR_DEVICE_LOST ), "endFrame: vkQueuePresentKHR" );
            }
            else if ( presentStatus == VulkanSwapChainStatus::OutOfDate || ( presentStatus == VulkanSwapChainStatus::Suboptimal && _swapChain.hasSurfaceChanged( _physicalDevice ) ) )
            {
                // 다음 beginFrame 에서 스왑체인을 다시 만든다.
                _bSwapChainDirty = 1;
            }
            else if ( presentStatus == VulkanSwapChainStatus::SurfaceLost )
            {
                // 다음 beginFrame 에서 서피스부터 다시 만든다(큐 락 안이라 여기서 만들지 않는다).
                recordSurfaceLost( "present" );
                _bSurfaceLost = SW_TRUE;
            }
            // 다른 창도 같은 제출 뒤에 표시한다(Godot 의 execute_and_present 자리). 낡았으면 다음에 그 창을 쓸 때(`useSwapChain`) 다시 만든다.
            for ( VulkanRHISwapChain* pWindow : _windowSwapChains.getFrameList() )
            {
                if ( pWindow->present( _graphicsQueue ) == VulkanSwapChainStatus::DeviceLost )
                    reportQueueResult( static_cast<int32>( VK_ERROR_DEVICE_LOST ), "endFrame: vkQueuePresentKHR (window)" );
            }
        }
        _windowSwapChains.clearFrame();
        queueLock.unlock();

        _listPendingSubmit.clear();
        _activeFrameBuffer = VK_NULL_HANDLE;
        (void)_frameFenceRing.markSubmitted(); // 칸 · 해제 키가 다음 프레임으로 넘어간다
        _bFrameStarted = SW_FALSE;
    }

    VkCommandBuffer VulkanRHIDevice::currentCommandBuffer() const
    {
        // 스트림은 하나지만 리스트가 제출될 때마다 세그먼트로 잘린다. 지금 열려 있는 세그먼트를
        // 반환한다. 오프스크린도 같은 스트림이다(별도 버퍼 · 자체 제출 · 펜스 블로킹 없음).
        if ( _bFrameStarted == SW_TRUE )
            return _activeFrameBuffer;
        return VK_NULL_HANDLE;
    }

    VulkanCommandListEntry VulkanRHIDevice::acquireCommandListEntry()
    {
        // 반환 대상은 이 하나다. 이름 있는 반환 객체가 여럿이면 NRVO 가 걸리지 않는다.
        VulkanCommandListEntry entry{};
        {
            ScopedLock<mutex> lock{ _commandListPoolMutex };
            if ( _listFreeCmdListEntry.empty() == false )
            {
                entry = _listFreeCmdListEntry.back();
                _listFreeCmdListEntry.pop_back();
                return entry;
            }
        }

        if ( _device == nullptr )
            return entry;

        // 풀은 리스트마다 전용이어야 한다. VkCommandPool 은 외부 동기화 대상이라 두 스레드가 같은
        // 풀에서 동시에 기록하면 정의되지 않은 동작이다. 슬롯 세트 풀 묶음도 같은 이유로 쌍마다 전용이다.
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = _graphicsQueueFamilyIndex;
        if ( vkCreateCommandPool( _device, &poolInfo, nullptr, &entry._pool ) != VK_SUCCESS )
        {
            entry = VulkanCommandListEntry{};
            return entry;
        }

        VkCommandBufferAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
        allocInfo.commandPool        = entry._pool;
        allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocInfo.commandBufferCount = 1;
        if ( vkAllocateCommandBuffers( _device, &allocInfo, &entry._buffer ) != VK_SUCCESS )
        {
            vkDestroyCommandPool( _device, entry._pool, nullptr );
            entry = VulkanCommandListEntry{};
            return entry;
        }

        {
            // 풀 묶음은 디바이스가 소유한다. 쌍은 값으로 복사돼 다니므로(지연 반환 람다 캡처) 빌려 쓰는 포인터만 든다.
            ScopedLock<mutex> lock{ _commandListPoolMutex };
            _listCmdListDescriptorPoolSet.push_back( make_unique<VulkanDescriptorPoolSet>() );
            entry._pDescriptorPoolSet = _listCmdListDescriptorPoolSet.back().get();
        }
        return entry;
    }

    void VulkanRHIDevice::destroyCommandListEntryImmediate( VulkanCommandListEntry& entry )
    {
        if ( _device != nullptr && entry._pool != VK_NULL_HANDLE )
            vkDestroyCommandPool( _device, entry._pool, nullptr ); // 풀을 부수면 버퍼도 같이 간다
        entry = VulkanCommandListEntry{};
    }

    void VulkanRHIDevice::registerCommandList( VulkanRHICommandContext* pCmdList )
    {
        _liveCommandLists.add( pCmdList );
    }

    void VulkanRHIDevice::unregisterCommandList( VulkanRHICommandContext* pCmdList )
    {
        _liveCommandLists.remove( pCmdList );
    }

    void VulkanRHIDevice::recycleCommandListEntryDeferred( VulkanCommandListEntry entry )
    {
        if ( entry._pool == VK_NULL_HANDLE || entry._buffer == VK_NULL_HANDLE )
            return;

        // 제출 직후 리스트 객체가 사라져도 GPU 는 아직 이 버퍼를 읽고 있다. 이번 프레임 세대가
        // 끝났다고 확인된 뒤에야 재사용 풀로 돌려보낸다(대기 없음).
        auto recycleCb = [this, entry]()
        {
            ScopedLock<mutex> lock{ _commandListPoolMutex };
            _listFreeCmdListEntry.push_back( entry );
        };
        enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, recycleCb ) );
    }

    VkCommandBuffer VulkanRHIDevice::beginNextFrameSegment()
    {
        if ( _device == nullptr || getFrameSlot() >= constant::render::kMaxFrameCountInFlight )
            return VK_NULL_HANDLE;

        vector<VkCommandBuffer>& listSegment = _arrFrameSegment[getFrameSlot()];
        if ( _frameSegmentCursor >= listSegment.size() )
        {
            VkCommandBufferAllocateInfo allocInfo{};
            allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocInfo.commandPool        = _commandPool;
            allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;
            VkCommandBuffer created{ VK_NULL_HANDLE };
            // 프레임 도중이라 버릴 수 없다(`IRHIDevice::requireFrameSegment`) — 슬롯 디스크립터 풀과 같이 멈춘다.
            requireVk( vkAllocateCommandBuffers( _device, &allocInfo, &created ), "frame segment: vkAllocateCommandBuffers" );
            listSegment.push_back( created );
        }

        VkCommandBuffer segment = listSegment[_frameSegmentCursor];
        ++_frameSegmentCursor;

        // 이 프레임 슬롯의 펜스를 beginFrame 에서 이미 기다렸으므로 곧바로 Reset 해도 안전하다.
        requireVk( vkResetCommandBuffer( segment, 0 ), "frame segment: vkResetCommandBuffer" );
        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        requireVk( vkBeginCommandBuffer( segment, &beginInfo ), "frame segment: vkBeginCommandBuffer" );
        return segment;
    }

    unique_ptr<IRHICommandList> VulkanRHIDevice::createCommandList()
    {
        return make_unique<VulkanRHICommandContext>( this, true );
    }

    void VulkanRHIDevice::executeCommandListImmediateInternal( IRHICommandList* pCmdList )
    {
        VulkanRHICommandContext* pList = static_cast<VulkanRHICommandContext*>( pCmdList );
        if ( pList == nullptr || _graphicsQueue == VK_NULL_HANDLE )
            return;

        const VkCommandBuffer listBuffer = pList->nativeCommandBuffer();
        if ( listBuffer == VK_NULL_HANDLE )
            return;

        // 프레임 밖 일회성 제출이라 프레임 펜스에 얹을 수 없다. 자체 제출 후 큐가 비기를 기다려
        // 부르는 쪽이 결과를 바로 쓸 수 있게 한다(업로드 · 스모크 용도라 빈도가 낮다).
        // 쌓인 업로드(워커 · 프레임 밖)가 이 리스트보다 앞이다 — 같은 제출 배열 맨 앞에 둔다. 큐가 비기를 기다리므로 바로 돌려받는다.
        const UploadBatch     uploadBatch        = takeUploadBatch();
        const VkCommandBuffer arrSubmitBuffer[2] = { uploadBatch._buffer, listBuffer };
        const bool            bHasUpload         = uploadBatch._buffer != VK_NULL_HANDLE;
        VkSubmitInfo          submitInfo{};
        submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.commandBufferCount = bHasUpload ? 2u : 1u;
        submitInfo.pCommandBuffers    = bHasUpload ? arrSubmitBuffer : &listBuffer;
        recordSubmittedEventMarker( pList->getLastEventMarker() );
        {
            // 큐 전체를 비우는 vkQueueWaitIdle 은 시한을 줄 수 없다. 이 제출에 단 펜스를 공통 GPU 대기로 기다린다 — 큐는 차례대로 실행하므로 앞서 낸 일도 함께 끝난다.
            const ScopedDeferredLog deferredLog;
            VkFenceCreateInfo       fenceInfo{};
            fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
            VkFence  fence{ VK_NULL_HANDLE };
            VkResult queueResult = vkCreateFence( _device, &fenceInfo, nullptr, &fence );
            if ( queueResult == VK_SUCCESS )
            {
                ScopedLock<mutex> queueLock{ _queueMutex };
                queueResult = static_cast<VkResult>( submitToGraphicsQueue( &submitInfo, fence ) );
            }
            reportQueueResult( static_cast<int32>( queueResult ), "executeCommandListImmediate" );
            if ( queueResult == VK_SUCCESS )
                (void)waitForFence( fence, "executeCommandListImmediate" ); // 실패면 장치 소실로 보고됐다
            if ( fence != VK_NULL_HANDLE )
                vkDestroyFence( _device, fence, nullptr );
        }
        retireUploadBatch( uploadBatch );

        // 제출한 리스트가 바꾼 레이아웃은 실제로 일어났으므로 되돌릴 기록에서 뺀다.
        ScopedLock<mutex> layoutLock{ _droppedLayoutMutex };
        for ( size_t index = _listDroppedFrameLayout.size(); index > 0; --index )
        {
            if ( _listDroppedFrameLayout[index - 1]._cmd == listBuffer )
                _listDroppedFrameLayout.erase( _listDroppedFrameLayout.begin() + static_cast<std::ptrdiff_t>( index - 1 ) );
        }
    }

    void VulkanRHIDevice::executeCommandListInternal( IRHICommandList* pCmdList )
    {
        VulkanRHICommandContext* pList                    = static_cast<VulkanRHICommandContext*>( pCmdList );
        const bool               bCannotSubmitCommandList = pList == nullptr || _bFrameStarted == SW_FALSE || _activeFrameBuffer == VK_NULL_HANDLE;
        if ( bCannotSubmitCommandList )
            return;

        const VkCommandBuffer listBuffer = pList->nativeCommandBuffer();
        if ( listBuffer == VK_NULL_HANDLE )
            return;

        // 지금까지의 프레임 세그먼트를 닫아 제출 순서에 넣고, 그 뒤에 이 리스트의 버퍼를 잇는다.
        _frameStreamContext->endRenderPass(); // 공용 패스 상태와 함께 닫는다(IRHICommandContext)
        requireVk( vkEndCommandBuffer( _activeFrameBuffer ), "executeCommandList: vkEndCommandBuffer" );
        _listPendingSubmit.push_back( _activeFrameBuffer );
        _listPendingSubmit.push_back( listBuffer );
        recordSubmittedEventMarker( pList->getLastEventMarker() );

        // 즉시 모드: 여기서 바로 내보낸다. acquire 세마포어 대기는 '이 프레임의 첫 제출'에만 걸고,
        // renderFinished 신호와 인플라이트 펜스는 endFrame 의 마지막 제출이 담당한다.
        if ( _bImmediateSubmit )
            submitPendingGraphics( VK_NULL_HANDLE );
        openNextFrameSegment();
    }

    void VulkanRHIDevice::gatherSubmitWaits()
    {
        // acquire 대기는 색 출력 단계에서(스왑체인 이미지의 첫 쓰임), 비동기 컴퓨트 대기는 모르는 쓰임의 단계에서 기다린다(컴퓨트 결과를 어느 단계가 먼저 읽을지 이 자리는 모른다).
        _listSubmitWaitSemaphore.assign( _listPendingAcquireWait.begin(), _listPendingAcquireWait.end() );
        _listSubmitWaitStage.assign( _listPendingAcquireWait.size(), VulkanRHIBarrier::kColorAttachment._stages );
        _listSubmitWaitSemaphore.insert( _listSubmitWaitSemaphore.end(), _listPendingComputeWait.begin(), _listPendingComputeWait.end() );
        _listSubmitWaitStage.insert( _listSubmitWaitStage.end(), _listPendingComputeWait.size(), VulkanRHIBarrier::kUnknownUse._stages );
    }

    void VulkanRHIDevice::submitPendingGraphics( VkSemaphore signal )
    {
        gatherSubmitWaits();
        UploadBatch uploadBatch = takeUploadBatch(); // 다른 스레드 업로드는 이 제출의 맨 앞이다
        if ( uploadBatch._buffer != VK_NULL_HANDLE )
            _listPendingSubmit.insert( _listPendingSubmit.begin(), uploadBatch._buffer );
        deferUploadBatchRetire( std::move( uploadBatch ) ); // 프레임 안 제출이다 — 이번 프레임 펜스 뒤
        VkSubmitInfo flushInfo{};
        flushInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        flushInfo.commandBufferCount   = static_cast<uint32>( _listPendingSubmit.size() );
        flushInfo.pCommandBuffers      = _listPendingSubmit.data();
        flushInfo.waitSemaphoreCount   = static_cast<uint32>( _listSubmitWaitSemaphore.size() );
        flushInfo.pWaitSemaphores      = _listSubmitWaitSemaphore.data();
        flushInfo.pWaitDstStageMask    = _listSubmitWaitStage.data();
        flushInfo.signalSemaphoreCount = signal != VK_NULL_HANDLE ? 1u : 0u;
        flushInfo.pSignalSemaphores    = &signal;
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       queueLock{ _queueMutex };
            reportQueueResult( submitToGraphicsQueue( &flushInfo, VK_NULL_HANDLE ), "vkQueueSubmit (pending graphics)" );
        }
        _listPendingAcquireWait.clear();
        _listPendingComputeWait.clear();
        _listPendingSubmit.clear();
    }

    bool VulkanRHIDevice::isRecordingFrameOnThisThread() const
    {
        return _bFrameStarted != SW_FALSE && _activeFrameBuffer != VK_NULL_HANDLE && isOtherThanRenderThread() == false;
    }

    bool VulkanRHIDevice::isOtherThanRenderThread() const
    {
        const std::thread::id renderThread = _renderThreadID.load( std::memory_order_relaxed );
        return renderThread != std::thread::id{} && renderThread != std::this_thread::get_id();
    }

    void VulkanRHIDevice::recordBufferUploadCopy( VkCommandBuffer cmd, VkBuffer source, uint64 sourceOffset, RHIBufferHandle destination, uint64 destinationOffset, uint64 sizeBytes )
    {
        VulkanBufferRecord* const pTarget = resolveAllocatedBuffer( destination );
        if ( cmd == VK_NULL_HANDLE || source == VK_NULL_HANDLE || pTarget == nullptr || pTarget->_buffer == VK_NULL_HANDLE )
            return; // 도착이 그사이 놓였다 — 올릴 곳이 없다
        // 앞 프레임의 읽기가 끝난 뒤 쓰고, 쓴 뒤에 읽는다. 상태를 추적하지 않는 복사라 앞 · 뒤 쓰임은 버퍼가 놓일 수 있는 모든 상태의 합이다(정점 입력 · 셰이더 · 간접 인자 · 풀 복사의 원본).
        constexpr VulkanRHIBarrier::Use        kAnyUse     = VulkanRHIBarrier::anyBufferUse();
        constexpr VulkanRHIBarrier::Transition kBeforeCopy = VulkanRHIBarrier::Transition::make( kAnyUse, VulkanRHIBarrier::kArrBufferUse[RHIBufferState::CopyDestination] );
        constexpr VulkanRHIBarrier::Transition kAfterCopy  = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kArrBufferUse[RHIBufferState::CopyDestination], kAnyUse );
        const VkBufferMemoryBarrier            beforeCopy  = VulkanRHIBarrier::makeBufferBarrier( pTarget->_buffer, kBeforeCopy );
        vkCmdPipelineBarrier( cmd, kBeforeCopy._sourceStages, kBeforeCopy._destinationStages, 0, 0, nullptr, 1, &beforeCopy, 0, nullptr );
        VkBufferCopy region{};
        region.srcOffset = sourceOffset;
        region.dstOffset = destinationOffset;
        region.size      = sizeBytes;
        vkCmdCopyBuffer( cmd, source, pTarget->_buffer, 1, &region );
        const VkBufferMemoryBarrier afterCopy = VulkanRHIBarrier::makeBufferBarrier( pTarget->_buffer, kAfterCopy );
        vkCmdPipelineBarrier( cmd, kAfterCopy._sourceStages, kAfterCopy._destinationStages, 0, 0, nullptr, 1, &afterCopy, 0, nullptr );
    }

    VulkanRHIDevice::UploadStagingBlock VulkanRHIDevice::createStagingBlock( uint64 capacity, bool bDedicated )
    {
        UploadStagingBlock block{};
        block._buffer     = createVulkanBuffer( capacity, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, 0, VulkanBufferMemory::HostWrite, "UploadStagingBlock" );
        block._capacity   = capacity;
        block._bDedicated = bDedicated ? SW_TRUE : SW_FALSE;
        if ( const VulkanBufferRecord* const pRecord = resolveAllocatedBuffer( block._buffer ) )
            getMemoryTracker().recordAllocation( RHIMemoryKey::makeBuffer( block._buffer ), RHIMemoryKind::Staging, pRecord->_memory._sizeBytes );
        return block;
    }

    bool VulkanRHIDevice::recordUploadCopy( const void* pData, uint64 sizeBytes, RHIBufferHandle destination, uint64 destinationOffset )
    {
        if ( pData == nullptr || sizeBytes == 0 || _uploadCommandPool == VK_NULL_HANDLE )
            return false;
        constexpr uint64        kCopyAlignment = 4;
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _uploadMutex };
        if ( _openUploadBuffer == VK_NULL_HANDLE )
        {
            VkCommandBufferAllocateInfo allocInfo{};
            allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocInfo.commandPool        = _uploadCommandPool;
            allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;
            if ( isVkSuccess( vkAllocateCommandBuffers( _device, &allocInfo, &_openUploadBuffer ), "vkAllocateCommandBuffers (upload)" ) == false )
            {
                _openUploadBuffer = VK_NULL_HANDLE;
                return false;
            }
            VkCommandBufferBeginInfo beginInfo{};
            beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
            beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
            if ( isVkSuccess( vkBeginCommandBuffer( _openUploadBuffer, &beginInfo ), "vkBeginCommandBuffer (upload)" ) == false )
            {
                vkFreeCommandBuffers( _device, _uploadCommandPool, 1, &_openUploadBuffer );
                _openUploadBuffer = VK_NULL_HANDLE;
                return false;
            }
        }
        // 블록보다 크면 그 업로드만 전용 스테이징이다. 열린 블록에 자리가 없으면 다 쓴 블록으로 넘기고 새(또는 돌려받은) 블록을 연다.
        const uint64        alignedSize = MathUtil::align( sizeBytes, kCopyAlignment );
        UploadStagingBlock* pBlock      = nullptr;
        if ( alignedSize > _uploadStagingBytes )
        {
            _listUsedStagingBlock.push_back( createStagingBlock( sizeBytes, true ) );
            pBlock = &_listUsedStagingBlock.back();
        }
        else
        {
            if ( _openStagingBlock._buffer != nullptr && _openStagingBlock._offset + alignedSize > _openStagingBlock._capacity )
            {
                _listUsedStagingBlock.push_back( _openStagingBlock );
                _openStagingBlock = UploadStagingBlock{};
            }
            if ( _openStagingBlock._buffer == nullptr )
            {
                if ( _listFreeStagingBlock.empty() == false )
                {
                    _openStagingBlock = _listFreeStagingBlock.back();
                    _listFreeStagingBlock.pop_back();
                }
                else
                {
                    _openStagingBlock = createStagingBlock( _uploadStagingBytes, false );
                }
            }
            pBlock = &_openStagingBlock;
        }
        const VulkanBufferRecord* const pStaging = resolveAllocatedBuffer( pBlock->_buffer );
        if ( pStaging == nullptr )
        {
            SW_LOG_ERROR_ID( "Vulkan.UploadStagingFailed", "Failed to get %# bytes of upload staging", sizeBytes );
            return false;
        }
        const uint64 stagingOffset = pBlock->_offset;
        Memory::copy( pStaging->_memory._pMapped + stagingOffset, pData, static_cast<size_t>( sizeBytes ) );
        _memoryAllocator.flush( pStaging->_memory, stagingOffset, sizeBytes );
        pBlock->_offset += alignedSize;
        recordBufferUploadCopy( _openUploadBuffer, pStaging->_buffer, stagingOffset, destination, destinationOffset, sizeBytes );
        return true;
    }

    VulkanRHIDevice::UploadBatch VulkanRHIDevice::takeUploadBatch()
    {
        UploadBatch             batch;
        const ScopedDeferredLog deferredLog;
        ScopedLock<mutex>       lock{ _uploadMutex };
        if ( _openUploadBuffer == VK_NULL_HANDLE )
            return batch;
        // 이 버퍼의 복사가 읽는 블록은 모두 GPU 가 끝날 때까지 산다 — 열린 블록도 함께 넘긴다(남은 자리는 버린다; 다음 버퍼는 새 블록을 연다).
        batch._listBlock.swap( _listUsedStagingBlock );
        if ( _openStagingBlock._buffer != nullptr )
            batch._listBlock.push_back( _openStagingBlock );
        _openStagingBlock      = UploadStagingBlock{};
        VkCommandBuffer buffer = _openUploadBuffer;
        _openUploadBuffer      = VK_NULL_HANDLE;
        if ( isVkSuccess( vkEndCommandBuffer( buffer ), "vkEndCommandBuffer (upload)" ) == false )
        {
            vkFreeCommandBuffers( _device, _uploadCommandPool, 1, &buffer );
            return batch; // 낸 적 없다 — 부르는 쪽의 retire 가 블록을 바로 돌려받는다
        }
        batch._buffer = buffer;
        return batch;
    }

    void VulkanRHIDevice::deferUploadBatchRetire( UploadBatch&& batch )
    {
        if ( batch._buffer == VK_NULL_HANDLE && batch._listBlock.empty() )
            return;
        auto retireCb = [this, retired = std::move( batch )]()
        { retireUploadBatch( retired ); };
        enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, retireCb ) );
    }

    void VulkanRHIDevice::retireUploadBatch( const UploadBatch& batch )
    {
        ScopedLock<mutex> lock{ _uploadMutex };
        if ( batch._buffer != VK_NULL_HANDLE && _uploadCommandPool != VK_NULL_HANDLE )
        {
            VkCommandBuffer buffer = batch._buffer;
            vkFreeCommandBuffers( _device, _uploadCommandPool, 1, &buffer );
        }
        for ( UploadStagingBlock block : batch._listBlock )
        {
            if ( block._buffer == nullptr )
                continue;
            if ( block._bDedicated != SW_FALSE )
            {
                destroyStagingBlock( block ); // GPU 가 끝났다 — 해제 큐를 다시 거치지 않고 바로 놓는다
                continue;
            }
            block._offset        = 0;
            block._retiredSerial = _frameFenceRing.getRecordingSerial();
            _listFreeStagingBlock.push_back( block );
        }
    }

    void VulkanRHIDevice::destroyStagingBlock( const UploadStagingBlock& block )
    {
        VulkanBufferRecord owned;
        if ( block._buffer == nullptr || _gpuBuffers.take( block._buffer, owned ) == false )
            return;
        _memoryAllocator.destroyBuffer( owned._buffer, owned._memory );
        getMemoryTracker().recordFree( RHIMemoryKey::makeBuffer( block._buffer ) );
    }

    void VulkanRHIDevice::trimIdleStagingBlocks()
    {
        const uint64      recordingSerial = _frameFenceRing.getRecordingSerial();
        ScopedLock<mutex> lock{ _uploadMutex };
        // 재사용은 뒤에서 꺼내므로 앞쪽이 가장 오래 쉰 블록이다. 하나는 남겨 다음 업로드가 새로 만들지 않게 한다.
        size_t trimCount = 0;
        while ( _listFreeStagingBlock.size() - trimCount > 1 && recordingSerial - _listFreeStagingBlock[trimCount]._retiredSerial > _uploadStagingIdleFrames )
        {
            destroyStagingBlock( _listFreeStagingBlock[trimCount] );
            ++trimCount;
        }
        if ( trimCount > 0 )
            _listFreeStagingBlock.erase( _listFreeStagingBlock.begin(), _listFreeStagingBlock.begin() + static_cast<std::ptrdiff_t>( trimCount ) );
    }

    void VulkanRHIDevice::shutdownUploads()
    {
        ScopedLock<mutex> lock{ _uploadMutex };
        // 풀을 놓으면 그 커맨드버퍼도 놓인다. GPU 는 쉬고 있으므로 열린 · 쓴 · 자유 블록 모두 지금 놓는다.
        if ( _uploadCommandPool != VK_NULL_HANDLE )
            vkDestroyCommandPool( _device, _uploadCommandPool, nullptr );
        _uploadCommandPool = VK_NULL_HANDLE;
        _openUploadBuffer  = VK_NULL_HANDLE;
        destroyStagingBlock( _openStagingBlock );
        _openStagingBlock = UploadStagingBlock{};
        for ( const UploadStagingBlock& block : _listUsedStagingBlock )
        {
            destroyStagingBlock( block );
        }
        for ( const UploadStagingBlock& block : _listFreeStagingBlock )
        {
            destroyStagingBlock( block );
        }
        _listUsedStagingBlock.clear();
        _listFreeStagingBlock.clear();
    }

    void VulkanRHIDevice::submitFrameJobNow( VkSemaphore signal )
    {
        if ( _bFrameStarted == SW_FALSE || _activeFrameBuffer == VK_NULL_HANDLE )
            return;
        // 세그먼트가 비어 있어도 닫아 넣는다(빈 버퍼 하나의 비용) — 신호는 그 앞의 모든 그래픽스 일을 덮어야 한다.
        _frameStreamContext->endRenderPass();
        requireVk( vkEndCommandBuffer( _activeFrameBuffer ), "submitFrameJobNow: vkEndCommandBuffer" );
        _listPendingSubmit.push_back( _activeFrameBuffer );
        submitPendingGraphics( signal );
        openNextFrameSegment();
    }

    VkSemaphore VulkanRHIDevice::acquireAsyncSemaphore()
    {
        vector<VkSemaphore>& listPool = _listAsyncSemaphorePool[getFrameSlot()];
        if ( _asyncSemaphoreCursor < listPool.size() )
            return listPool[_asyncSemaphoreCursor++];
        VkSemaphoreCreateInfo createInfo{};
        createInfo.sType      = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
        VkSemaphore semaphore = VK_NULL_HANDLE;
        requireVk( vkCreateSemaphore( _device, &createInfo, nullptr, &semaphore ), "vkCreateSemaphore (async compute)" );
        listPool.push_back( semaphore );
        ++_asyncSemaphoreCursor;
        return semaphore;
    }

    unique_ptr<IRHICommandList> VulkanRHIDevice::createAsyncComputeCommandList()
    {
        if ( _asyncComputeQueue == VK_NULL_HANDLE )
            return IRHIDevice::createAsyncComputeCommandList(); // 능력이 거짓인 길 — 오류를 남기고 nullptr
        // 같은 패밀리라 일반 리스트(같은 패밀리의 풀 · 같은 바인딩)를 그대로 두 번째 큐에 낸다. 브레드크럼만 제 칸에 쓴다(큐 사이 쓰기 경합이 없게).
        unique_ptr<VulkanRHICommandContext> list = make_unique<VulkanRHICommandContext>( this, true );
        list->setComputeQueueList( kComputeBreadcrumbSlotBase );
        return list;
    }

    RHIQueueSyncPoint VulkanRHIDevice::submitAsyncComputeInternal( IRHICommandList* pCmdList )
    {
        if ( _asyncComputeQueue == VK_NULL_HANDLE )
            return IRHIDevice::submitAsyncComputeInternal( pCmdList );
        VulkanRHICommandContext* pList = static_cast<VulkanRHICommandContext*>( pCmdList );
        if ( pList == nullptr || pList->nativeCommandBuffer() == VK_NULL_HANDLE ) // 프레임 시작 여부는 공용 입구(`submitAsyncCompute`)가 봤다
            return RHIQueueSyncPoint{};
        // 포크: 지금까지의 그래픽스 일을 내며 신호하고, 두 번째 큐가 그 신호를 기다린 뒤 이 리스트를 실행하고 다른 세마포어를 신호한다.
        // 이 신호는 프레임 첫 버퍼의 타임스탬프 리셋(`vkCmdResetQueryPool`, beginFrame)까지 덮는다 — 컴퓨트 리스트의 `vkCmdWriteTimestamp` 는 리셋된(미가용) 쿼리에만 쓴다
        // (VUID-vkCmdWriteTimestamp-None-00830). 제출 순서는 큐마다라 큐 사이 순서는 이 세마포어가 준다. 읽기는 프레임 펜스 뒤다 — 마지막 그래픽스 제출이 남은 컴퓨트 신호를 기다린다.
        const VkSemaphore graphicsDone = acquireAsyncSemaphore();
        const VkSemaphore computeDone  = acquireAsyncSemaphore();
        submitFrameJobNow( graphicsDone );
        const VkCommandBuffer      listBuffer = pList->nativeCommandBuffer();
        const VkPipelineStageFlags waitStage  = VulkanRHIBarrier::kUnknownUse._stages; // 컴퓨트 리스트의 첫 명령이 무엇일지 모른다
        VkSubmitInfo               submitInfo{};
        submitInfo.sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO;
        submitInfo.waitSemaphoreCount   = 1;
        submitInfo.pWaitSemaphores      = &graphicsDone;
        submitInfo.pWaitDstStageMask    = &waitStage;
        submitInfo.commandBufferCount   = 1;
        submitInfo.pCommandBuffers      = &listBuffer;
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores    = &computeDone;
        recordSubmittedEventMarker( pList->getLastEventMarker() );
        {
            const ScopedDeferredLog deferredLog;
            ScopedLock<mutex>       queueLock{ _queueMutex };
            const VkResult          submitResult = isDeviceLost() ? VK_ERROR_DEVICE_LOST : vkQueueSubmit( _asyncComputeQueue, 1, &submitInfo, VK_NULL_HANDLE );
            reportQueueResult( static_cast<int32>( submitResult ), "submitAsyncCompute: vkQueueSubmit" );
        }
        _listAsyncSignal.push_back( computeDone );
        _listAsyncSignalWaited.push_back( SW_FALSE );
        return RHIQueueSyncPoint{ static_cast<uint64>( _listAsyncSignal.size() ) };
    }

    void VulkanRHIDevice::waitForAsyncCompute( RHIQueueSyncPoint point )
    {
        if ( _asyncComputeQueue == VK_NULL_HANDLE )
        {
            IRHIDevice::waitForAsyncCompute( point );
            return;
        }
        const bool bKnown = point.isValid() && point._value <= _listAsyncSignal.size();
        if ( bKnown == false )
            return;
        const size_t signalIndex = static_cast<size_t>( point._value - 1 );
        if ( _listAsyncSignalWaited[signalIndex] != SW_FALSE )
            return;
        // 조인: 그 전 그래픽스 일은 기다리지 않게 먼저 큐에 낸다(포크와 조인 사이가 겹친다). 이 신호는 다음 그래픽스 제출이 기다린다.
        submitFrameJobNow( VK_NULL_HANDLE );
        _listPendingComputeWait.push_back( _listAsyncSignal[signalIndex] );
        _listAsyncSignalWaited[signalIndex] = SW_TRUE;
    }

    void VulkanRHIDevice::openNextFrameSegment()
    {
        // 이어서 기록할 새 세그먼트를 연다. 새 버퍼이므로 바인딩 캐시는 무효다.
        VkCommandBuffer nextSegment = beginNextFrameSegment();
        requireFrameSegment( nextSegment != VK_NULL_HANDLE, "Vulkan" );
        _activeFrameBuffer = nextSegment;
        _recordingState    = VulkanRecordingState{};
        _frameStreamContext->beginRecording();

        const RHIPhysicalExtent imageExtent = _swapChain.getImageExtent();
        VkViewport              viewport{};
        viewport.x        = 0.0f;
        viewport.y        = static_cast<float32>( imageExtent._height );
        viewport.width    = static_cast<float32>( imageExtent._width );
        viewport.height   = -static_cast<float32>( imageExtent._height );
        viewport.minDepth = 0.0f;
        viewport.maxDepth = 1.0f;
        vkCmdSetViewport( _activeFrameBuffer, 0, 1, &viewport );

        VkRect2D scissor{};
        scissor.offset = { 0, 0 };
        scissor.extent = { imageExtent._width, imageExtent._height };
        vkCmdSetScissor( _activeFrameBuffer, 0, 1, &scissor );
    }

    bool VulkanRHIDevice::initializeTransfers( const RHIDeviceDesc& desc )
    {
        if ( desc._stagingRingBytes == 0 || desc._readbackRingBytes == 0 )
        {
            SW_LOG_ERROR_ID( "Vulkan.VulkanBackendNeedsStaging", "The Vulkan backend needs staging ring capacities (_rhi._stagingRingMegabytes and _rhi._readbackRingMegabytes must be positive)" );
            return false;
        }

        // 작업을 다시 쓸 때 begin 이 버퍼를 리셋하므로 RESET_COMMAND_BUFFER 가 필요하다. 짧게 사는 기록이라 TRANSIENT 도 준다.
        VkCommandPoolCreateInfo poolInfo{};
        poolInfo.sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
        poolInfo.flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT | VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        poolInfo.queueFamilyIndex = _graphicsQueueFamilyIndex;
        if ( vkCreateCommandPool( _device, &poolInfo, nullptr, &_transferCommandPool ) != VK_SUCCESS )
        {
            _transferCommandPool = VK_NULL_HANDLE;
            SW_LOG_ERROR_ID( "Vulkan.FailedCreateVulkanTransfer", "Failed to create the Vulkan transfer command pool" );
            return false;
        }
        if ( _copyQueue != VK_NULL_HANDLE )
        {
            // 복사 큐의 풀과 두 타임라인 세마포어(복사 큐 신호 · acquire 배치 신호)다. https://docs.vulkan.org/spec/latest/chapters/synchronization.html#synchronization-semaphores
            poolInfo.queueFamilyIndex = _copyQueueFamilyIndex;
            VkSemaphoreTypeCreateInfo typeInfo{};
            typeInfo.sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO;
            typeInfo.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
            typeInfo.initialValue  = 0;
            VkSemaphoreCreateInfo semaphoreInfo{};
            semaphoreInfo.sType   = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
            semaphoreInfo.pNext   = &typeInfo;
            const bool bCopyReady = vkCreateCommandPool( _device, &poolInfo, nullptr, &_copyCommandPool ) == VK_SUCCESS &&
                                    vkCreateSemaphore( _device, &semaphoreInfo, nullptr, &_copyTimeline ) == VK_SUCCESS &&
                                    vkCreateSemaphore( _device, &semaphoreInfo, nullptr, &_acquireTimeline ) == VK_SUCCESS;
            ScopedLock<mutex> queueLock{ _queueMutex };
            _copyTimelineValue = 0;
            if ( bCopyReady == false )
            {
                destroyCopyQueueObjects();
                SW_LOG_WARNING_ID( "Vulkan.CopyQueueObjectsFailed", "Vulkan copy queue pool or timeline semaphores could not be created - texture uploads go to the graphics queue" );
            }
        }
        return createStagingRing( _uploadRing, desc._stagingRingBytes, desc._stagingSoloMaxBytes, VK_BUFFER_USAGE_TRANSFER_SRC_BIT, "upload" ) &&
               createStagingRing( _readbackRing, desc._readbackRingBytes, desc._stagingSoloMaxBytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT, "readback" );
    }

    void VulkanRHIDevice::destroyCopyQueueObjects()
    {
        if ( _copyCommandPool != VK_NULL_HANDLE )
            vkDestroyCommandPool( _device, _copyCommandPool, nullptr );
        if ( _copyTimeline != VK_NULL_HANDLE )
            vkDestroySemaphore( _device, _copyTimeline, nullptr );
        if ( _acquireTimeline != VK_NULL_HANDLE )
            vkDestroySemaphore( _device, _acquireTimeline, nullptr );
        _copyCommandPool = VK_NULL_HANDLE;
        _copyTimeline    = VK_NULL_HANDLE;
        _acquireTimeline = VK_NULL_HANDLE;
        _copyQueue       = VK_NULL_HANDLE; // 큐는 장치가 놓는다 — 능력 · 업로드 고르기가 복사 큐를 더 보지 않게 한다
    }

    void VulkanRHIDevice::shutdownTransfers()
    {
        // GPU 는 종료 2단계(waitIdle)에서 쉬었다. 잃은 장치면 끝나지 않은 작업이 남아 있을 수 있지만 더 기다리지 않는다(isDeviceLost 설명).
        _transferFenceQueue.retireAll( [this]( VulkanTransferJob& job )
        { recycleTransferJob( job ); } );
        abandonReleases();
        {
            ScopedLock<mutex> jobLock{ _transferJobMutex };
            for ( const VulkanTransferJob& job : _listFreeTransferJob )
            {
                if ( job._fence != VK_NULL_HANDLE )
                    vkDestroyFence( _device, job._fence, nullptr );
            }
            _listFreeTransferJob.clear();
            _listFreeCopyTransferJob.clear(); // 펜스가 없다
        }
        // 커맨드 버퍼는 풀과 함께 놓인다.
        if ( _transferCommandPool != VK_NULL_HANDLE )
        {
            vkDestroyCommandPool( _device, _transferCommandPool, nullptr );
            _transferCommandPool = VK_NULL_HANDLE;
        }
        {
            ScopedLock<mutex> queueLock{ _queueMutex };
            _listPendingAcquire.clear(); // acquire 버퍼는 위 풀과 함께 놓였다
        }
        destroyCopyQueueObjects();
        // 가져가지 않은 읽기는 링과 함께 사라진다. 그 뒤의 가져가기 · 버리기는 업로드 티켓처럼 아무 일도 하지 않는다.
        _readbackTable.clear();
        destroyStagingRing( _uploadRing );
        destroyStagingRing( _readbackRing );
    }

    bool VulkanRHIDevice::createStagingRing( VulkanStagingRing& ring, uint64 capacityBytes, uint64 soloMaxBytes, uint32 usageFlags, const utf8* pName )
    {
        // 구간 시작 정렬. 복사 오프셋 규칙(텍셀 블록 바이트와 4 의 배수)은 제출 함수가 구간 안에서 맞추고, 여기서는 캐시 줄 경계에서 시작하도록 넉넉히 둔다(GL 링과 같다).
        constexpr uint64 kSpanAlignmentBytes = 256;
        return ring.initialize( capacityBytes, kSpanAlignmentBytes, soloMaxBytes, [this, usageFlags, pName]( uint64 sizeBytes, VulkanStagingBuffer& outBuffer )
        { return createMappedStagingBuffer( sizeBytes, usageFlags, pName, outBuffer ); } );
    }

    void VulkanRHIDevice::destroyStagingRing( VulkanStagingRing& ring )
    {
        ring.shutdown( [this]( VulkanStagingBuffer& rBuffer )
        { destroyMappedStagingBuffer( rBuffer ); } );
    }

    bool VulkanRHIDevice::createMappedStagingBuffer( uint64 capacityBytes, uint32 usageFlags, const utf8* pName, VulkanStagingBuffer& outBuffer )
    {
        VkBufferCreateInfo bufferInfo{};
        bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
        bufferInfo.size        = capacityBytes;
        bufferInfo.usage       = usageFlags;
        bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        // 업로드 링 구간은 그래픽스 큐와 복사 큐가 번갈아 읽는다. EXCLUSIVE 면 다른 패밀리가 이전 없이 잡은 구간의 내용이 poison 이고(명세 "Resource Sharing Mode"),
        // 호스트 쓰기는 소유권을 넘기지 않는다. 그래서 복사 큐가 있으면 업로드 스테이징은 두 패밀리 CONCURRENT 다.
        const uint32 arrUploadFamily[2] = { _graphicsQueueFamilyIndex, _copyQueueFamilyIndex };
        if ( _copyQueue != VK_NULL_HANDLE && ( usageFlags & VK_BUFFER_USAGE_TRANSFER_SRC_BIT ) != 0 )
        {
            bufferInfo.sharingMode           = VK_SHARING_MODE_CONCURRENT;
            bufferInfo.queueFamilyIndexCount = 2;
            bufferInfo.pQueueFamilyIndices   = arrUploadFamily;
        }
        // 되읽기는 CPU 가 읽는 자리(캐시 메모리를 먼저 고른다), 업로드는 쓰기 자리다 — 쓴 뒤 flush, 읽기 전 invalidate 는 제출 · 가져가기가 부른다.
        const VulkanBufferMemory placement = ( usageFlags & VK_BUFFER_USAGE_TRANSFER_DST_BIT ) != 0 ? VulkanBufferMemory::HostRead : VulkanBufferMemory::HostWrite;
        if ( _memoryAllocator.createBuffer( bufferInfo, placement, pName, outBuffer._buffer, outBuffer._memory ) == false )
        {
            SW_LOG_ERROR_ID( "Vulkan.FailedCreateVulkanStaging", "Failed to create the Vulkan %# staging buffer (%# bytes, _rhi._stagingRingMegabytes · _rhi._readbackRingMegabytes · _rhi._stagingSingleMaxMegabytes)",
                             pName, capacityBytes );
            return false;
        }
        getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( outBuffer._memory._allocation ), RHIMemoryKind::Staging, outBuffer._memory._sizeBytes );
        return true;
    }

    void VulkanRHIDevice::destroyMappedStagingBuffer( VulkanStagingBuffer& rBuffer )
    {
        if ( rBuffer._memory.isValid() )
            getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( rBuffer._memory._allocation ) );
        _memoryAllocator.destroyBuffer( rBuffer._buffer, rBuffer._memory );
        rBuffer = VulkanStagingBuffer{};
    }

    RHISubmitResult VulkanRHIDevice::allocateStagingSpan( VulkanStagingRing& ring, uint64 sizeBytes, uint32 usageFlags, const utf8* pCaller, RHIStagingSpan& outSpan )
    {
        return ring.allocate(
            sizeBytes, _transferSerials, "Vulkan", pCaller, [this]()
        { retireFinishedTransfers(); },
            [this, usageFlags]( uint64 soloBytes, VulkanStagingBuffer& outBuffer )
        { return createMappedStagingBuffer( soloBytes, usageFlags, "single transfer", outBuffer ); },
            [this]( VulkanStagingBuffer& rBuffer )
        { destroyMappedStagingBuffer( rBuffer ); }, outSpan );
    }

    void VulkanRHIDevice::destroyIdleSoloBuffer( VulkanStagingRing& ring )
    {
        ring.destroyIdleSolo( _transferSerials, [this]( VulkanStagingBuffer& rBuffer )
        { destroyMappedStagingBuffer( rBuffer ); } );
    }

    bool VulkanRHIDevice::beginTransferJob( VulkanTransferJob& outJob, bool bCopyQueue )
    {
        outJob = VulkanTransferJob{};
        {
            ScopedLock<mutex>          jobLock{ _transferJobMutex };
            vector<VulkanTransferJob>& listFree = bCopyQueue ? _listFreeCopyTransferJob : _listFreeTransferJob;
            if ( listFree.empty() == false )
            {
                outJob = listFree.back();
                listFree.pop_back();
            }
        }

        VkResult result{ VK_SUCCESS };
        if ( outJob._commandBuffer == VK_NULL_HANDLE )
        {
            // 복사 큐 작업은 전송 패밀리 풀의 복사 버퍼와 그래픽스 패밀리 풀의 acquire 버퍼를 함께 든다. 끝은 acquire 타임라인으로 보므로 펜스가 없다.
            const VkCommandPool         copyPool = bCopyQueue ? _copyCommandPool : _transferCommandPool;
            VkCommandBufferAllocateInfo allocInfo{};
            allocInfo.sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
            allocInfo.commandPool        = copyPool;
            allocInfo.level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocInfo.commandBufferCount = 1;
            result                       = vkAllocateCommandBuffers( _device, &allocInfo, &outJob._commandBuffer );
            if ( result == VK_SUCCESS && bCopyQueue )
            {
                allocInfo.commandPool = _transferCommandPool;
                result                = vkAllocateCommandBuffers( _device, &allocInfo, &outJob._acquireCommandBuffer );
            }
            else if ( result == VK_SUCCESS )
            {
                VkFenceCreateInfo fenceInfo{};
                fenceInfo.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
                result          = vkCreateFence( _device, &fenceInfo, nullptr, &outJob._fence );
            }
            if ( result != VK_SUCCESS )
            {
                if ( outJob._commandBuffer != VK_NULL_HANDLE )
                    vkFreeCommandBuffers( _device, copyPool, 1, &outJob._commandBuffer );
                SW_LOG_ERROR_ID( "Vulkan.FailedAllocateVulkanTransfer", "Failed to allocate a Vulkan transfer command buffer or fence (VkResult=%#)", static_cast<int32>( result ) );
                return false;
            }
        }
        else if ( outJob._fence != VK_NULL_HANDLE )
        {
            // 다시 쓰는 작업의 펜스는 지난 제출에서 신호됐다(제출하지 못하고 돌아온 작업이면 신호되지 않은 채다 — 리셋은 둘 다 받는다).
            result = vkResetFences( _device, 1, &outJob._fence );
        }

        VkCommandBufferBeginInfo beginInfo{};
        beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if ( result == VK_SUCCESS )
            result = vkBeginCommandBuffer( outJob._commandBuffer, &beginInfo ); // 풀이 RESET_COMMAND_BUFFER 라 지난 기록을 함께 지운다
        if ( result == VK_SUCCESS && outJob.isCopyQueue() )
            result = vkBeginCommandBuffer( outJob._acquireCommandBuffer, &beginInfo );
        if ( result == VK_SUCCESS )
            return true;
        SW_LOG_ERROR_ID( "Vulkan.FailedBeginVulkanTransfer", "Failed to begin a Vulkan transfer command buffer (VkResult=%#)", static_cast<int32>( result ) );
        recycleTransferJob( outJob );
        return false;
    }

    uint64 VulkanRHIDevice::submitTransferJob( VulkanTransferJob& job, const utf8* pWhere )
    {
        VkResult result = vkEndCommandBuffer( job._commandBuffer );
        if ( result == VK_SUCCESS && job.isCopyQueue() )
            result = vkEndCommandBuffer( job._acquireCommandBuffer );
        uint64 serial{ 0 };
        if ( result == VK_SUCCESS )
        {
            VkSubmitInfo submitInfo{};
            submitInfo.sType              = VK_STRUCTURE_TYPE_SUBMIT_INFO;
            submitInfo.commandBufferCount = 1;
            submitInfo.pCommandBuffers    = &job._commandBuffer;
            ScopedLock<mutex> queueLock{ _queueMutex };
            // 기록하는 사이에 장치를 잃었으면(다른 스레드의 손실 · rhi.removeDevice) 내지 않는다.
            // 업로드 커맨드버퍼(`takeUploadBatch`)를 거치지 않아도 순서가 맞다 — 기록 즉시 큐에 내므로 이 텍스처를 읽는 어느 프레임 제출보다 앞이고,
            // 세그먼트 끝에 붙는 일이 없다. 텍스처 전송은 티켓마다 펜스로 끝을 알려야 해서(스트리밍 워터마크) 배치에 섞지 않는다.
            if ( job.isCopyQueue() == false )
            {
                result = static_cast<VkResult>( submitToGraphicsQueue( &submitInfo, job._fence ) );
            }
            else if ( isDeviceLost() )
            {
                result = VK_ERROR_DEVICE_LOST;
            }
            else
            {
                // 복사 타임라인에 다음 값을 신호하고 acquire 를 같은 락 안에서 쌓는다. 이 뒤의 그래픽스 큐 제출은 모두 그 acquire 를 앞에 끼운다(`submitToGraphicsQueue`).
                const uint64                  copyValue = _copyTimelineValue + 1;
                VkTimelineSemaphoreSubmitInfo timelineInfo{};
                timelineInfo.sType                     = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO;
                timelineInfo.signalSemaphoreValueCount = 1;
                timelineInfo.pSignalSemaphoreValues    = &copyValue;
                submitInfo.pNext                       = &timelineInfo;
                submitInfo.signalSemaphoreCount        = 1;
                submitInfo.pSignalSemaphores           = &_copyTimeline;
                result                                 = vkQueueSubmit( _copyQueue, 1, &submitInfo, VK_NULL_HANDLE );
                if ( result == VK_SUCCESS )
                {
                    _copyTimelineValue = copyValue;
                    job._copyValue     = copyValue;
                    _listPendingAcquire.push_back( job._acquireCommandBuffer );
                    recordCopyQueueSubmit();
                }
            }
            // 시리얼은 큐에 낸 직후 같은 락 안에서 매긴다 — 락 밖에서 매기면 시리얼 순서가 큐 순서와 어긋나 워터마크가 끝나지 않은 제출을 덮는다(계약 5).
            if ( result == VK_SUCCESS )
                serial = _transferFenceQueue.enqueue( job );
        }
        if ( serial != 0 )
            return serial;
        reportQueueResult( static_cast<int32>( result ), pWhere );
        recycleTransferJob( job );
        return 0;
    }

    int32 VulkanRHIDevice::submitToGraphicsQueue( const VkSubmitInfo* pSubmitInfo, VkFence fence )
    {
        if ( isDeviceLost() )
            return static_cast<int32>( VK_ERROR_DEVICE_LOST );
        const uint32 callerCount = pSubmitInfo != nullptr ? 1u : 0u;
        if ( _listPendingAcquire.empty() )
        {
            if ( callerCount == 0 && fence == VK_NULL_HANDLE )
                return static_cast<int32>( VK_SUCCESS );
            return static_cast<int32>( vkQueueSubmit( _graphicsQueue, callerCount, pSubmitInfo, fence ) );
        }
        // acquire 배치를 따로 앞에 둔다. 부르는 쪽의 배치(이진 세마포어 · 펜스)는 그대로 두고, 뒤 배치는 acquire 배리어의 뒤 범위로 복사 뒤에 선다.
        const VulkanRHIBarrier::QueueAcquireSubmit acquire{ _listPendingAcquire, _copyTimeline, _acquireTimeline, _copyTimelineValue };
        VkSubmitInfo                               arrSubmit[2] = { acquire._submit, callerCount != 0 ? *pSubmitInfo : VkSubmitInfo{} };
        const VkResult                             result       = vkQueueSubmit( _graphicsQueue, 1 + callerCount, arrSubmit, fence );
        if ( result == VK_SUCCESS )
            _listPendingAcquire.clear();
        return static_cast<int32>( result );
    }

    bool VulkanRHIDevice::isCopyQueueUpload( const VulkanTextureRecord& record ) const
    {
        if ( _copyQueue == VK_NULL_HANDLE || record._transferSerials._lastSerial.load( std::memory_order_acquire ) != 0 )
            return false;
        uint32 layout{ 0 };
        return record._layout.tryLoadWhole( layout ) && layout == static_cast<uint32>( VK_IMAGE_LAYOUT_UNDEFINED );
    }

    void VulkanRHIDevice::recycleTransferJob( const VulkanTransferJob& job )
    {
        VulkanTransferJob freeJob = job;
        freeJob._copyValue        = 0;
        ScopedLock<mutex> jobLock{ _transferJobMutex };
        ( freeJob.isCopyQueue() ? _listFreeCopyTransferJob : _listFreeTransferJob ).push_back( freeJob );
    }

    void VulkanRHIDevice::retireFinishedTransfers()
    {
        // 잃은 장치의 펜스는 묻지 않는다(isDeviceLost 설명). 워터마크가 멈추고 남은 티켓은 Failed 다.
        if ( _device != VK_NULL_HANDLE && isDeviceLost() == false )
        {
            // 복사 큐 작업은 acquire 까지 돌아야 끝이다. 프레임 없이 폴링하는 쪽도 끝에 이르도록(계약 7) 쌓인 acquire 를 여기서 낸다.
            uint64 acquiredValue{ 0 };
            if ( _copyQueue != VK_NULL_HANDLE )
            {
                {
                    const ScopedDeferredLog deferredLog;
                    ScopedLock<mutex>       queueLock{ _queueMutex };
                    if ( _listPendingAcquire.empty() == false )
                        reportQueueResult( submitToGraphicsQueue( nullptr, VK_NULL_HANDLE ), "retireFinishedTransfers: acquire vkQueueSubmit" );
                }
                const PFN_vkGetSemaphoreCounterValue pfnGetCounter = reinterpret_cast<PFN_vkGetSemaphoreCounterValue>( _pGetSemaphoreCounterValue );
                const VkResult                       counterResult = pfnGetCounter( _device, _acquireTimeline, &acquiredValue );
                if ( counterResult != VK_SUCCESS )
                {
                    reportQueueResult( static_cast<int32>( counterResult ), "retireFinishedTransfers: vkGetSemaphoreCounterValue" );
                    acquiredValue = 0;
                }
            }
            _transferFenceQueue.retireDone(
                [this, acquiredValue]( const VulkanTransferJob& job )
            {
                if ( job.isCopyQueue() )
                    return job._copyValue <= acquiredValue;
                const VkResult status = vkGetFenceStatus( _device, job._fence );
                if ( status == VK_ERROR_DEVICE_LOST )
                    reportQueueResult( static_cast<int32>( status ), "retireFinishedTransfers: vkGetFenceStatus" );
                return status == VK_SUCCESS;
            },
                [this]( VulkanTransferJob& job )
            { recycleTransferJob( job ); } );
        }
        // 워터마크가 지난 전송을 기다리던 텍스처 해제를 프레임 해제 큐로 넘긴다(그 다음 프레임 펜스 뒤에 놓인다).
        releaseCompletedTransfers();
        // 할당기가 단독 구간을 돌려받았으면 그 일회성 버퍼를 지운다(GL 과 같은 규칙, 호스트 가시 메모리를 링 하나 크기 넘게 쥐고 있지 않는다).
        destroyIdleSoloBuffer( _uploadRing );
        destroyIdleSoloBuffer( _readbackRing );
    }

    RHIBufferHandle VulkanRHIDevice::bindlessSourceBufferAt( RHIDescriptorIndex index ) const
    {
        // 락이 없다 — 표는 크기가 고정이고 등록 · 해제가 배타 락 아래에서 release 로 쓴다(`_arrBufferReadSlot`).
        return index < kBindlessBufferCapacity ? _arrBufferReadSlot.get()[index].load( std::memory_order_acquire ) : nullptr;
    }

    RHIBufferSlice VulkanRHIDevice::bindlessSourceSliceAt( RHIDescriptorIndex index ) const
    {
        if ( index >= kBindlessBufferCapacity )
            return RHIBufferSlice{};
        // 버퍼 칸을 acquire 로 본 뒤 구간을 읽는다 — 등록이 구간을 먼저 쓰고 버퍼를 release 로 공개한다.
        const RHIBufferHandle buffer = _arrBufferReadSlot.get()[index].load( std::memory_order_acquire );
        const uint64          slice  = _arrBufferReadSlice.get()[index].load( std::memory_order_relaxed );
        return RHIBufferSlice{ buffer, static_cast<uint32>( slice >> 32u ), static_cast<uint32>( slice & 0xFFFFFFFFull ) };
    }

    void VulkanRHIDevice::publishBufferReadSlot( RHIDescriptorIndex index, bool bUAV, RHIBufferHandle buffer, uint32 sliceOffset, uint32 sliceSize )
    {
        if ( index >= kBindlessBufferCapacity )
            reportFatalError( "Vulkan: bindless buffer index %# is outside the read table (%#)", index.getValue(), kBindlessBufferCapacity );
        if ( bUAV == false )
            _arrBufferReadSlice.get()[index].store( ( static_cast<uint64>( sliceOffset ) << 32u ) | sliceSize, std::memory_order_relaxed );
        ( bUAV ? _arrUAVBufferReadSlot : _arrBufferReadSlot ).get()[index].store( buffer, std::memory_order_release );
    }

    bool VulkanRHIDevice::isBindlessIndexLive( RHIBindlessIndexSpace space, RHIDescriptorIndex index ) const
    {
        ScopedSharedLock<RHIBindlessMutex> lock{ _bindlessMutex };
        if ( space == RHIBindlessIndexSpace::Buffer )
            return _bufferRegistry.isLive( index );
        // 해제 대기 칸은 살아 있지 않다 — 원소가 아직 옛 이미지를 가리키지만 그 이미지는 같은 펜스 뒤에 파괴된다.
        return _textureRegistry.isLive( index );
    }

    RHIBufferHandle VulkanRHIDevice::uavSourceBufferAt( RHIDescriptorIndex index ) const
    {
        return index < kBindlessBufferCapacity ? _arrUAVBufferReadSlot.get()[index].load( std::memory_order_acquire ) : nullptr;
    }

    uint32 VulkanRHIDevice::getAllShaderStages() const
    {
        return VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_COMPUTE_BIT | ( _bGeometryShader != 0 ? VK_SHADER_STAGE_GEOMETRY_BIT : 0u ) |
               ( _bTessellationShader != 0 ? VK_SHADER_STAGE_TESSELLATION_CONTROL_BIT | VK_SHADER_STAGE_TESSELLATION_EVALUATION_BIT : 0u );
    }

    // 길이 유지(긴 함수 정리 기준): 세트 레이아웃 · 파이프라인 레이아웃 · 풀 · 세트 생성의 순서가 곧 의미라 나누지 않는다.
    bool VulkanRHIDevice::createDescriptorResources()
    {
        if ( _device == VK_NULL_HANDLE )
            return false;

        namespace vk                       = shaderslot::vk;
        namespace bindless                 = shaderslot::bindless;
        const VkShaderStageFlags allStages = getAllShaderStages();

        // 1) 정적 샘플러 세트 s0..s7 (binding_slots.hlsli 4). set 1 binding SW_VK_SAMPLER_BINDING 의 immutable sampler 배열(0..6)
        //    + binding SW_VK_SHADOW_SAMPLER_BINDING 의 비교 샘플러(7). 서술은 RHIStaticSamplerDesc.h 의 표다.
        {
            constexpr auto kArrAddress = makeKeyedEnumTable<RHISamplerAddress, VkSamplerAddressMode>( {
                {  RHISamplerAddress::Wrap,          VK_SAMPLER_ADDRESS_MODE_REPEAT},
                { RHISamplerAddress::Clamp,   VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE},
                {RHISamplerAddress::Mirror, VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT},
                {RHISamplerAddress::Border, VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER},
            } );
            for ( uint32 samplerIndex = 0; samplerIndex < shaderslot::kStaticSamplerCount; ++samplerIndex )
            {
                const RHIStaticSamplerDesc& samplerDesc = RHIStaticSamplerDesc::get( samplerIndex );
                const bool                  bPoint      = samplerDesc._filter == RHISamplerFilter::Point;
                VkSamplerCreateInfo         samplerInfo{};
                samplerInfo.sType        = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
                samplerInfo.magFilter    = bPoint ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
                samplerInfo.minFilter    = samplerInfo.magFilter;
                samplerInfo.mipmapMode   = bPoint ? VK_SAMPLER_MIPMAP_MODE_NEAREST : VK_SAMPLER_MIPMAP_MODE_LINEAR;
                samplerInfo.addressModeU = kArrAddress[samplerDesc._address];
                samplerInfo.addressModeV = kArrAddress[samplerDesc._address];
                samplerInfo.addressModeW = kArrAddress[samplerDesc._address];
                // 기능이 꺼져 있으면(samplerAnisotropy 미지원) 이방성만 끈다. 세트 생성 자체가 실패하면 아무것도 못 그린다.
                const bool bAniso            = samplerDesc._filter == RHISamplerFilter::Anisotropic && _bSamplerAnisotropy != 0;
                samplerInfo.anisotropyEnable = bAniso ? VK_TRUE : VK_FALSE;
                samplerInfo.maxAnisotropy    = bAniso ? static_cast<float32>( samplerDesc._maxAnisotropy ) : 1.0f;
                samplerInfo.compareEnable    = samplerDesc._bCompare != 0 ? VK_TRUE : VK_FALSE;
                samplerInfo.compareOp        = VK_COMPARE_OP_LESS_OR_EQUAL;
                samplerInfo.borderColor      = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
                samplerInfo.maxLod           = 1000.0f;
                if ( vkCreateSampler( _device, &samplerInfo, nullptr, &_arrStaticSampler[samplerIndex] ) != VK_SUCCESS )
                    return false;
            }
        }

        // 2) set 0 = 슬롯 세트. binding 0..15 = b# (동적 UBO), 16..31 = t# (SSBO), 32..47 = u# (SSBO). b 가 동적이라 링 칸 · 페이지 구간이 바뀌어도
        //    세트를 새로 쓰지 않고 vkCmdBindDescriptorSets 의 동적 오프셋만 바꾼다(Vulkan 1.0 코어, 언리얼 Vulkan RHI 의 동적 UB 와 같은 자리). 모두 partially-bound 라
        //    드로우마다 실제로 쓰인 슬롯만 쓴다(셰이더가 정적으로 참조하는 슬롯은 반드시 걸려 있어야 한다: b0/b1 은 더미로 채운다).
        //    띠 안에서 슬롯 수(kConstantBufferSlotCount · kSRVSlotCount · kComputeUAVSlotCount)를 넘는 자리는 descriptorCount 0 으로 비운다. 단계당 저장 버퍼 한도는
        //    선언한 수로 재므로(VUID-VkPipelineLayoutCreateInfo-descriptorType-03018) 장치 고르기의 하한(`VulkanPhysicalDeviceProbe::kMinPerStageStorageBuffers`)과 같은 수만 선언한다.
        //    https://docs.vulkan.org/refpages/latest/refpages/source/VkDescriptorSetLayoutBinding.html ("If descriptorCount is zero this binding entry is reserved")
        {
            VkDescriptorSetLayoutBinding arrBinding[vk::kSlotBindingCount]{};
            VkDescriptorBindingFlags     arrFlags[vk::kSlotBindingCount]{};
            for ( uint32 bindingIndex = 0; bindingIndex < vk::kSlotBindingCount; ++bindingIndex )
            {
                const bool   bUniform                    = bindingIndex < vk::kTShift;
                const uint32 bandSlot                    = bindingIndex - ( bUniform ? vk::kBShift : ( bindingIndex < vk::kUShift ? vk::kTShift : vk::kUShift ) );
                const uint32 bandCount                   = bUniform ? shaderslot::kConstantBufferSlotCount : ( bindingIndex < vk::kUShift ? shaderslot::kSRVSlotCount : shaderslot::kComputeUAVSlotCount );
                arrBinding[bindingIndex].binding         = bindingIndex;
                arrBinding[bindingIndex].descriptorType  = bUniform ? VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC : VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                arrBinding[bindingIndex].descriptorCount = bandSlot < bandCount ? 1u : 0u;
                arrBinding[bindingIndex].stageFlags      = allStages;
                arrFlags[bindingIndex]                   = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT;
            }
            VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlagsInfo{};
            bindingFlagsInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
            bindingFlagsInfo.bindingCount  = vk::kSlotBindingCount;
            bindingFlagsInfo.pBindingFlags = arrFlags;

            VkDescriptorSetLayoutCreateInfo layoutInfo{};
            layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            layoutInfo.pNext        = &bindingFlagsInfo;
            layoutInfo.bindingCount = vk::kSlotBindingCount;
            layoutInfo.pBindings    = arrBinding;
            if ( vkCreateDescriptorSetLayout( _device, &layoutInfo, nullptr, &_slotSetLayout ) != VK_SUCCESS )
            {
                SW_LOG_ERROR_ID( "Vulkan.FailedCreateSlotSet", "Failed to create the slot set layout (descriptor indexing / partially-bound unsupported?)." );
                return false;
            }
        }

        // 3) set 1 = 텍스처 배열(binding 0, update-after-bind) + immutable sampler 배열(binding 1) + 비교 샘플러(binding 2)
        //    + RW 텍스처 배열(binding 3, STORAGE_IMAGE, update-after-bind).
        {
            constexpr uint32             kBindingCount = 4;
            VkDescriptorSetLayoutBinding arrBinding[kBindingCount]{};
            arrBinding[0].binding            = bindless::kVkTextureBinding;
            arrBinding[0].descriptorType     = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            arrBinding[0].descriptorCount    = kBindlessTextureCount;
            arrBinding[0].stageFlags         = allStages;
            arrBinding[1].binding            = bindless::kVkSamplerBinding;
            arrBinding[1].descriptorType     = VK_DESCRIPTOR_TYPE_SAMPLER;
            arrBinding[1].descriptorCount    = shaderslot::kStaticSamplerArrayCount;
            arrBinding[1].stageFlags         = allStages;
            arrBinding[1].pImmutableSamplers = _arrStaticSampler;
            arrBinding[2].binding            = bindless::kVkShadowSamplerBinding;
            arrBinding[2].descriptorType     = VK_DESCRIPTOR_TYPE_SAMPLER;
            arrBinding[2].descriptorCount    = 1;
            arrBinding[2].stageFlags         = allStages;
            arrBinding[2].pImmutableSamplers = &_arrStaticSampler[shaderslot::kSamplerShadowCmp];
            arrBinding[3].binding            = bindless::kVkRwTextureBinding;
            arrBinding[3].descriptorType     = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            arrBinding[3].descriptorCount    = kBindlessStorageImageCount;
            arrBinding[3].stageFlags         = VK_SHADER_STAGE_COMPUTE_BIT;

            // UPDATE_UNUSED_WHILE_PENDING: 새 번호 등록은 슬롯 세트 셋에 바로 쓴다 — 진행 중 커맨드가 쓰는 세트지만 그 원소는 쓰지 않는다(펜스 뒤에야 다시 나간 번호).
            // PARTIALLY_BOUND 와 함께면 "동적으로 쓰지 않는 원소" 만 바꿀 수 있다(Vulkan 1.2 VkDescriptorBindingFlagBits). 산 번호 다시 쓰기는 링 슬롯의 차례에만 쓴다(R-6).
            // 그 기능이 없는 장치는 깃발을 빼고 세트 쓰기를 링 슬롯의 차례로 미룬다(`_bWriteAllRingSetsNow`).
            const VkDescriptorBindingFlags kArrayFlags = VK_DESCRIPTOR_BINDING_PARTIALLY_BOUND_BIT | VK_DESCRIPTOR_BINDING_UPDATE_AFTER_BIND_BIT |
                                                         ( _bWriteAllRingSetsNow == SW_TRUE ? VK_DESCRIPTOR_BINDING_UPDATE_UNUSED_WHILE_PENDING_BIT : 0u );
            VkDescriptorBindingFlags                    arrFlags[kBindingCount] = { kArrayFlags, 0, 0, kArrayFlags };
            VkDescriptorSetLayoutBindingFlagsCreateInfo bindingFlagsInfo{};
            bindingFlagsInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_BINDING_FLAGS_CREATE_INFO;
            bindingFlagsInfo.bindingCount  = kBindingCount;
            bindingFlagsInfo.pBindingFlags = arrFlags;

            VkDescriptorSetLayoutCreateInfo layoutInfo{};
            layoutInfo.sType        = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
            layoutInfo.pNext        = &bindingFlagsInfo;
            layoutInfo.flags        = VK_DESCRIPTOR_SET_LAYOUT_CREATE_UPDATE_AFTER_BIND_POOL_BIT;
            layoutInfo.bindingCount = kBindingCount;
            layoutInfo.pBindings    = arrBinding;
            if ( vkCreateDescriptorSetLayout( _device, &layoutInfo, nullptr, &_textureSetLayout ) != VK_SUCCESS )
            {
                SW_LOG_ERROR_ID( "Vulkan.FailedCreateTextureArray", "Failed to create the texture array set layout (update-after-bind unsupported?)." );
                return false;
            }
        }

        // 4) 파이프라인 레이아웃: set 0 슬롯, set 1 텍스처 배열, 푸시 상수(setComputeRootConstants, 16 dword).
        {
            VkPushConstantRange pushRange{};
            pushRange.stageFlags = allStages;
            pushRange.offset     = 0;
            pushRange.size       = shaderslot::kRootConstantDwords * sizeof( uint32 );

            VkDescriptorSetLayout arrSetLayout[2] = { _slotSetLayout, _textureSetLayout };

            VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
            pipelineLayoutInfo.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
            pipelineLayoutInfo.setLayoutCount         = 2;
            pipelineLayoutInfo.pSetLayouts            = arrSetLayout;
            pipelineLayoutInfo.pushConstantRangeCount = 1;
            pipelineLayoutInfo.pPushConstantRanges    = &pushRange;
            if ( vkCreatePipelineLayout( _device, &pipelineLayoutInfo, nullptr, &_pipelineLayout ) != VK_SUCCESS )
                return false;
        }

        // 5) 풀: 텍스처 세트용 하나(update-after-bind), 슬롯 세트용은 프레임 링마다 하나(beginFrame 이 통째로 리셋).
        {
            VkDescriptorPoolSize arrPoolSize[] = {
                {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,           kBindlessTextureCount * constant::render::kMaxFrameCountInFlight},
                {               VK_DESCRIPTOR_TYPE_SAMPLER, shaderslot::kStaticSamplerCount * constant::render::kMaxFrameCountInFlight},
                {         VK_DESCRIPTOR_TYPE_STORAGE_IMAGE,      kBindlessStorageImageCount * constant::render::kMaxFrameCountInFlight},
            };
            VkDescriptorPoolCreateInfo poolInfo{};
            poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
            poolInfo.flags         = VK_DESCRIPTOR_POOL_CREATE_UPDATE_AFTER_BIND_BIT;
            poolInfo.maxSets       = constant::render::kMaxFrameCountInFlight; // 텍스처 세트를 링 슬롯마다 한 벌(R-6)
            poolInfo.poolSizeCount = static_cast<uint32>( sizeof( arrPoolSize ) / sizeof( arrPoolSize[0] ) );
            poolInfo.pPoolSizes    = arrPoolSize;
            if ( vkCreateDescriptorPool( _device, &poolInfo, nullptr, &_descriptorPool ) != VK_SUCCESS )
                return false;
            // 디스크립터 풀의 크기는 Vulkan 이 알려 주지 않는다. 0 으로 숨기지 않고 "크기 모름" 칸에서 센다.
            getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( _descriptorPool ), RHIMemoryKind::Descriptor, kRHIMemoryUnknownBytes );
        }
        for ( VulkanDescriptorPoolSet& poolSet : _arrFrameDescriptorPoolSet )
        {
            const VkDescriptorPool pool = createSlotPool();
            if ( pool == VK_NULL_HANDLE )
                return false;
            poolSet._listPool.push_back( pool );
            poolSet._cursor = 0;
        }

        // 6) 셰이더가 정적으로 참조하지만 엔진이 안 건 b# 슬롯(픽스처의 MaterialCB 등)이 가리킬 0 채운 더미 UBO.
        {
            VkBufferCreateInfo bufferInfo{};
            bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bufferInfo.size        = kDummyUboSize;
            bufferInfo.usage       = VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT;
            bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            // 빈 슬롯이 읽는 값이다 — 0 으로 채우지 못하면 쓰레기를 읽으므로 초기화를 실패시킨다.
            if ( _memoryAllocator.createBuffer( bufferInfo, VulkanBufferMemory::HostWrite, "DummyConstantBuffer", _dummyUBO, _dummyUBOMemory ) == false )
                return false;
            Memory::set( _dummyUBOMemory._pMapped, 0, static_cast<size_t>( kDummyUboSize ) );
            _memoryAllocator.flush( _dummyUBOMemory, 0, kDummyUboSize );
        }

        // 7) 걸지 않은 컴퓨트 쓰기 슬롯이 가리킬 버퍼. 풀을 비우고 다시 받은 세트에는 앞 프레임의 디스크립터가 남아 있다 — 걸지 않은 채 쓰면 놓은 버퍼의 메모리(다시 쓰인 다른 버퍼)를 덮는다.
        //    DX12 는 같은 자리에 널 UAV 를 채운다. 내용은 아무도 읽지 않는다.
        {
            VkBufferCreateInfo bufferInfo{};
            bufferInfo.sType       = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
            bufferInfo.size        = kDummyUboSize;
            bufferInfo.usage       = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
            bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if ( _memoryAllocator.createBuffer( bufferInfo, VulkanBufferMemory::DeviceLocal, "DummyStorageBuffer", _dummyStorage, _dummyStorageMemory ) == false )
                return false;
        }

        return true;
    }

    bool VulkanRHIDevice::ensureTextureSet()
    {
        if ( hasTextureSet() )
            return true;
        const bool bDescriptorObjectsMissing = _device == VK_NULL_HANDLE || _descriptorPool == VK_NULL_HANDLE || _defaultSampler == VK_NULL_HANDLE || _textureSetLayout == VK_NULL_HANDLE;
        if ( bDescriptorObjectsMissing )
            return false;

        // 1x1 더미 이미지. 안 쓰는 텍스처 원소가 유효하도록 한다.
        VkImageCreateInfo imageInfo{};
        imageInfo.sType         = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
        imageInfo.imageType     = VK_IMAGE_TYPE_2D;
        imageInfo.format        = VK_FORMAT_R8G8B8A8_UNORM;
        imageInfo.extent        = { 1, 1, 1 };
        imageInfo.mipLevels     = 1;
        imageInfo.arrayLayers   = 1;
        imageInfo.samples       = VK_SAMPLE_COUNT_1_BIT;
        imageInfo.tiling        = VK_IMAGE_TILING_OPTIMAL;
        imageInfo.usage         = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if ( _memoryAllocator.createImage( imageInfo, "BindlessDummyTexture", _bindlessDummyImage, _bindlessDummyMemory ) == false )
            return false;

        VkImageViewCreateInfo viewInfo{};
        viewInfo.sType                       = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        viewInfo.image                       = _bindlessDummyImage;
        viewInfo.viewType                    = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format                      = VK_FORMAT_R8G8B8A8_UNORM;
        viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        viewInfo.subresourceRange.levelCount = 1;
        viewInfo.subresourceRange.layerCount = 1;
        if ( vkCreateImageView( _device, &viewInfo, nullptr, &_bindlessDummyView ) != VK_SUCCESS )
            return false;

        VkDescriptorSetLayout arrLayout[constant::render::kMaxFrameCountInFlight]{};
        for ( VkDescriptorSetLayout& layout : arrLayout )
        {
            layout = _textureSetLayout;
        }
        VkDescriptorSetAllocateInfo allocInfo{};
        allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
        allocInfo.descriptorPool     = _descriptorPool;
        allocInfo.descriptorSetCount = constant::render::kMaxFrameCountInFlight;
        allocInfo.pSetLayouts        = arrLayout;
        if ( vkAllocateDescriptorSets( _device, &allocInfo, _arrTextureSet ) != VK_SUCCESS )
        {
            for ( VkDescriptorSet& textureSet : _arrTextureSet )
            {
                textureSet = VK_NULL_HANDLE;
            }
            SW_LOG_ERROR_ID( "Vulkan.FailedAllocateTextureArray", "Failed to allocate the texture array sets." );
            return false;
        }

        vector<VkDescriptorImageInfo> listImage( kBindlessTextureCount );
        for ( VkDescriptorImageInfo& info : listImage )
        {
            info.sampler     = _defaultSampler;
            info.imageView   = _bindlessDummyView;
            info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        }
        for ( const VkDescriptorSet textureSet : _arrTextureSet )
        {
            VkWriteDescriptorSet write{};
            write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet          = textureSet;
            write.dstBinding      = shaderslot::bindless::kVkTextureBinding;
            write.dstArrayElement = 0;
            write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            write.descriptorCount = kBindlessTextureCount;
            write.pImageInfo      = listImage.data();
            vkUpdateDescriptorSets( _device, 1, &write, 0, nullptr );
        }
        SW_LOG_INFO_ID( "Vulkan.BindlessTextureArrayReady", "Bindless texture array ready (%# slots).", kBindlessTextureCount );
        return true;
    }

    void VulkanRHIDevice::writeBindlessTextureSlot( RHIDescriptorIndex index, VkImageView view, uint32 imageLayout )
    {
        // 새 번호(등록) · 펜스 뒤 더미 되돌리기다. 기능이 있으면 모든 링 슬롯 세트에 바로 쓴다 — 진행 중 커맨드가 그 원소를 쓰지 않는다(UPDATE_UNUSED_WHILE_PENDING).
        // 없으면 지금 기록 슬롯 세트(아직 제출 전 — UPDATE_AFTER_BIND)만 쓰고 나머지 슬롯은 그 차례에 등록표 값으로 쓴다. 부르는 쪽이 `_bindlessMutex` 를 쥐었다.
        if ( _bWriteAllRingSetsNow == SW_TRUE )
        {
            for ( uint32 slot = 0; slot < constant::render::kMaxFrameCountInFlight; ++slot )
            {
                writeBindlessTextureSlotAt( slot, index, view, imageLayout );
            }
            return;
        }
        writeBindlessTextureSlotAt( getFrameSlot(), index, view, imageLayout );
        _bindlessRingMirror.recordRewrite( index );
    }

    void VulkanRHIDevice::writeBindlessTextureSlotAt( uint32 slot, RHIDescriptorIndex index, VkImageView view, uint32 imageLayout )
    {
        const VkDescriptorSet textureSet               = getTextureSet( slot );
        const bool            bInvalidTextureSlotWrite = textureSet == VK_NULL_HANDLE || view == VK_NULL_HANDLE || index >= kBindlessTextureCount;
        if ( bInvalidTextureSlotWrite )
            return;

        // 레이아웃은 샘플 시점에 이미지가 실제로 있을 레이아웃과 같아야 한다. 컬러는 SHADER_READ_ONLY,
        // 깊이는 prepareTextureForShaderRead 가 옮기는 DEPTH_STENCIL_READ_ONLY (부르는 쪽이 고른다).
        VkDescriptorImageInfo imageInfo{};
        imageInfo.sampler     = _defaultSampler;
        imageInfo.imageView   = view;
        imageInfo.imageLayout = static_cast<VkImageLayout>( imageLayout );

        VkWriteDescriptorSet write{};
        write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        write.dstSet          = textureSet;
        write.dstBinding      = shaderslot::bindless::kVkTextureBinding;
        write.dstArrayElement = index;
        write.descriptorType  = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
        write.descriptorCount = 1;
        write.pImageInfo      = &imageInfo;
        vkUpdateDescriptorSets( _device, 1, &write, 0, nullptr );
    }

    void VulkanRHIDevice::writeBindlessStorageImageSlot( RHIDescriptorIndex index, VkImageView view )
    {
        const bool bInvalidStorageImageSlotWrite = hasTextureSet() == false || view == VK_NULL_HANDLE || index >= kBindlessStorageImageCount;
        if ( bInvalidStorageImageSlotWrite )
            return;

        VkDescriptorImageInfo imageInfo{};
        imageInfo.imageView   = view;
        imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL; // 스토리지 이미지는 GENERAL. prepareTextureForUnorderedAccess 가 맞춘다

        // 새 번호만 온다 — 기능이 있으면 모든 링 슬롯 세트에 바로(UPDATE_UNUSED_WHILE_PENDING), 없으면 지금 슬롯 세트만 쓰고 나머지는 그 차례에(`flushBindlessRingSlot`).
        if ( _bWriteAllRingSetsNow == SW_FALSE )
            _storageRingMirror.recordRewrite( index );
        for ( uint32 slot = 0; slot < constant::render::kMaxFrameCountInFlight; ++slot )
        {
            const bool bWriteThisSlot = _bWriteAllRingSetsNow == SW_TRUE || slot == getFrameSlot() % constant::render::kMaxFrameCountInFlight;
            if ( bWriteThisSlot == false )
                continue;
            const VkDescriptorSet textureSet = _arrTextureSet[slot];
            VkWriteDescriptorSet  write{};
            write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet          = textureSet;
            write.dstBinding      = shaderslot::bindless::kVkRwTextureBinding;
            write.dstArrayElement = index;
            write.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.descriptorCount = 1;
            write.pImageInfo      = &imageInfo;
            vkUpdateDescriptorSets( _device, 1, &write, 0, nullptr );
        }
    }

    bool VulkanRHIDevice::findBindlessSampleView( RHITextureHandle texture, VkImageView& outView, uint32& outLayout )
    {
        VulkanTextureRecord* const pResolved = texture != nullptr ? resolveTexture( texture ) : nullptr;
        if ( pResolved == nullptr || pResolved->_imageView == VK_NULL_HANDLE || pResolved->_dimension != RHITextureDimension::Texture2D )
            return false;
        const bool bDepth = pResolved->_bDepthStencil != SW_FALSE;
        outView           = bDepth ? pResolved->_sampleView : pResolved->_imageView;
        outLayout         = static_cast<uint32>( bDepth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL );
        return outView != VK_NULL_HANDLE;
    }

    void VulkanRHIDevice::flushBindlessRingSlot( uint32 slot )
    {
        const ScopedDeferredLog      deferredLog;
        UniqueLock<RHIBindlessMutex> registryLock{ _bindlessMutex };
        _bindlessRingMirror.flushSlot( slot, [this, slot]( RHIDescriptorIndex index )
        {
            // 산 번호는 등록표의 지금 값으로, 그 사이 놓인 번호는 더미로 쓴다(지금 슬롯만 바로 쓰는 장치는 놓인 번호의 다른 세트가 옛 뷰를 든다).
            VkImageView view{ _bindlessDummyView };
            uint32      layout{ static_cast<uint32>( VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL ) };
            if ( _textureRegistry.isLive( index ) && findBindlessSampleView( _textureRegistry.get( index ), view, layout ) == false )
                return;
            writeBindlessTextureSlotAt( slot, index, view, layout );
            SW_PROFILE_COUNT( "RT.Bindless.mirrorWrites", 1 );
        } );
        _storageRingMirror.flushSlot( slot, [this, slot]( RHIDescriptorIndex index )
        {
            const UAVEntry* const            pEntry     = _textureUAVRegistry.find( index ); // RW 텍스처 배열 원소만 온다
            const VulkanTextureRecord* const pTexture   = pEntry != nullptr && pEntry->_texture != nullptr ? resolveTexture( pEntry->_texture ) : nullptr;
            const VkDescriptorSet            textureSet = getTextureSet( slot );
            if ( pTexture == nullptr || pTexture->_imageView == VK_NULL_HANDLE || textureSet == VK_NULL_HANDLE )
                return; // 놓인 RW 원소는 쓰지 않는다 — PARTIALLY_BOUND 라 동적으로 쓰지 않는 원소는 무효여도 된다
            VkDescriptorImageInfo imageInfo{};
            imageInfo.imageView   = pTexture->_imageView;
            imageInfo.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
            VkWriteDescriptorSet write{};
            write.sType           = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
            write.dstSet          = textureSet;
            write.dstBinding      = shaderslot::bindless::kVkRwTextureBinding;
            write.dstArrayElement = index;
            write.descriptorType  = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
            write.descriptorCount = 1;
            write.pImageInfo      = &imageInfo;
            vkUpdateDescriptorSets( _device, 1, &write, 0, nullptr );
        } );
    }

    VkDescriptorPool VulkanRHIDevice::createSlotPool()
    {
        // 세트 하나가 b/t/u 슬롯을 모두 걸 수 있게 잡는다. 종류별로 덜 잡으면 컴퓨트 패스가 많을 때 maxSets 전에 바닥난다.
        VkDescriptorPoolSize arrPoolSize[] = {
            {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,                             kSlotSetsPerPool * shaderslot::kConstantBufferSlotCount},
            {        VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, kSlotSetsPerPool * ( shaderslot::kSRVSlotCount + shaderslot::kComputeUAVSlotCount )},
        };
        VkDescriptorPoolCreateInfo poolInfo{};
        poolInfo.sType         = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
        poolInfo.maxSets       = kSlotSetsPerPool;
        poolInfo.poolSizeCount = static_cast<uint32>( sizeof( arrPoolSize ) / sizeof( arrPoolSize[0] ) );
        poolInfo.pPoolSizes    = arrPoolSize;
        VkDescriptorPool pool{ VK_NULL_HANDLE };
        if ( vkCreateDescriptorPool( _device, &poolInfo, nullptr, &pool ) != VK_SUCCESS )
            return VK_NULL_HANDLE;
        // 디스크립터 풀의 크기는 Vulkan 이 알려 주지 않는다. 0 으로 숨기지 않고 "크기 모름" 칸에서 센다. 내리는 자리는 destroyDescriptorPoolSet 하나다.
        getMemoryTracker().recordAllocation( RHIMemoryKey::makeDeviceObject( pool ), RHIMemoryKind::Descriptor, kRHIMemoryUnknownBytes );
        return pool;
    }

    VkDescriptorSet VulkanRHIDevice::allocateSlotSet( VulkanDescriptorPoolSet& poolSet )
    {
        // 락이 없다. 풀 묶음은 커맨드 버퍼 하나의 것이고, 그 버퍼는 한 스레드만 기록한다(VkDescriptorPool 은 외부 동기화 대상).
        if ( _slotSetLayout == VK_NULL_HANDLE )
            return VK_NULL_HANDLE;

        vector<VkDescriptorPool>& listPool = poolSet._listPool;
        uint32&                   cursor   = poolSet._cursor;
        while ( true )
        {
            if ( cursor >= listPool.size() )
            {
                // 언리얼처럼 풀이 차면 하나 더 만든다 — 상한을 두지 않는다. 묶음은 커맨드 버퍼 하나가 한 번 기록하는 동안 쓴 세트 수만큼 자라고
                // (바인딩이 바뀌는 드로우 · 디스패치마다 하나), 만든 풀은 묶음이 사는 동안 유지된다(리셋만 한다). 상한을 두면 넘친 드로우가
                // 앞 세트로 조용히 그려진다. 풀을 더 만들지 못하는 것은 장치 메모리 부족이라 그릴 길이 없어 멈춘다.
                const VkDescriptorPool pool = createSlotPool();
                if ( pool == VK_NULL_HANDLE )
                    reportFatalError( "Could not create another slot set descriptor pool (%# pools x %# sets in use) - out of device memory", static_cast<uint32>( listPool.size() ), kSlotSetsPerPool );
                listPool.push_back( pool );
            }

            VkDescriptorSetAllocateInfo allocInfo{};
            allocInfo.sType              = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
            allocInfo.descriptorPool     = listPool[cursor];
            allocInfo.descriptorSetCount = 1;
            allocInfo.pSetLayouts        = &_slotSetLayout;
            VkDescriptorSet set{ VK_NULL_HANDLE };
            const VkResult  result = vkAllocateDescriptorSets( _device, &allocInfo, &set );
            if ( result == VK_SUCCESS )
                return set;
            // 풀이 찬 것(다음 풀로)만 정상 응답이다. 그 밖의 실패(장치 메모리 부족)는 세트 없이 그리면 앞 세트로 그려지므로 멈춘다.
            if ( result != VK_ERROR_OUT_OF_POOL_MEMORY && result != VK_ERROR_FRAGMENTED_POOL )
                requireVk( result, "vkAllocateDescriptorSets (slot set)" );
            ++cursor; // 이 풀은 찼다. 다음 풀로
        }
    }

    void VulkanRHIDevice::resetDescriptorPoolSet( VulkanDescriptorPoolSet& poolSet )
    {
        if ( _device == VK_NULL_HANDLE )
            return;
        for ( VkDescriptorPool pool : poolSet._listPool )
        {
            if ( pool != VK_NULL_HANDLE )
                requireVk( vkResetDescriptorPool( _device, pool, 0 ), "vkResetDescriptorPool" ); // 사양상 늘 VK_SUCCESS — 어기면 드라이버 결함이라 멈춘다
        }
        poolSet._cursor = 0;
    }

    void VulkanRHIDevice::destroyDescriptorPoolSet( VulkanDescriptorPoolSet& poolSet )
    {
        if ( _device != VK_NULL_HANDLE )
        {
            for ( VkDescriptorPool pool : poolSet._listPool )
            {
                if ( pool == VK_NULL_HANDLE )
                    continue;
                getMemoryTracker().recordFree( RHIMemoryKey::makeDeviceObject( pool ) );
                vkDestroyDescriptorPool( _device, pool, nullptr );
            }
        }
        poolSet._listPool.clear();
        poolSet._cursor = 0;
    }

    void VulkanRHIDevice::transitionTextureLayout( VkCommandBuffer cmd, VulkanTextureRecord& record, uint32 targetLayout, uint32 aspect, const RHISubresourceRange& range )
    {
        const VulkanLayoutRequest request{ &record, targetLayout, aspect, range };
        transitionTextureLayouts( cmd, &request, 1 );
    }

    void VulkanRHIDevice::transitionTextureLayouts( VkCommandBuffer cmd, const VulkanLayoutRequest* pRequest, uint32 count )
    {
        if ( cmd == VK_NULL_HANDLE || pRequest == nullptr )
            return;

        bool bReported{ false };
        auto batch = VulkanRHIBarrier::makeBatch<VkImageMemoryBarrier>( [cmd]( VkPipelineStageFlags sourceStage, VkPipelineStageFlags destinationStage, const VkImageMemoryBarrier* pBarrier, uint32 barrierCount )
        {
            vkCmdPipelineBarrier( cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, barrierCount, pBarrier );
            SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );
            SW_PROFILE_COUNT( "RT.Barrier.transitions", barrierCount );
        } );
        for ( uint32 index = 0; index < count; ++index )
        {
            const VulkanLayoutRequest& request = pRequest[index];
            VulkanTextureRecord* const pRecord = request._pRecord;
            if ( pRecord == nullptr || pRecord->_image == VK_NULL_HANDLE )
                continue;
            // 프레임 밖 기록이면 바꾸기 전 레이아웃 전체를 떠 둔다(버린 리스트를 다음 프레임이 되돌린다).
            const bool                         bOutsideFrame = _bFrameStarted == SW_FALSE;
            RHITrackedSubresourceState<uint32> layoutSnapshot;
            if ( bOutsideFrame )
                layoutSnapshot = pRecord->_layout;
            // 확인과 기록이 한 번이다 — 같은 레벨의 두 워커가 같은 이미지를 옮기면 한쪽만 배리어를 쏜다(`RHITrackedSubresourceState`). 일부 밉 · 면이면 서브리소스마다 쏜다(R-10).
            const uint32 mipLevels = pRecord->_mipLevels > 0 ? pRecord->_mipLevels : 1u;
            const uint32 emitted   = pRecord->_layout.transitionTo( request._range, request._targetLayout, [&]( uint32 subresource, uint32 layoutBefore )
              {
                VulkanRHIBarrier::Transition transition{};
                VkImageMemoryBarrier         barrier{};
                fillImageLayoutBarrier( pRecord->_image, layoutBefore, request._targetLayout, request._aspect, barrier, transition._sourceStages, transition._destinationStages );
                VulkanRHIBarrier::narrowToSubresource( barrier, subresource, mipLevels );
                batch.add( pRecord->_image, subresource, transition, barrier );
            } );
            if ( emitted == 0 )
                continue;
            if ( bReported == false )
            {
                reportBarrierDuringRecording( "transitionTextureLayouts" );
                bReported = true;
            }
            if ( bOutsideFrame )
                rememberDroppedFrameLayout( cmd, pRecord->_image, layoutSnapshot );
        }
    }

    void VulkanRHIDevice::rememberDroppedFrameLayout( VkCommandBuffer cmd, VkImage image, const RHITrackedSubresourceState<uint32>& layoutBefore )
    {
        // 프레임 밖에서 기록한 리스트는 제출되지 않을 수 있다(시작되지 못한 프레임). 리스트마다 처음 바꾸는 이미지의 옛 레이아웃을 적어 두어 다음 프레임이 되돌린다.
        if ( _bFrameStarted != SW_FALSE )
            return;
        ScopedLock<mutex> lock{ _droppedLayoutMutex };
        bool              bKnown{ false };
        for ( const VulkanPendingLayout& entry : _listDroppedFrameLayout )
        {
            bKnown = bKnown || ( entry._cmd == cmd && entry._image == image );
        }
        if ( bKnown == false )
        {
            VulkanPendingLayout& pending = _listDroppedFrameLayout.emplace_back();
            pending._cmd                 = cmd;
            pending._image               = image;
            pending._oldLayout           = layoutBefore;
        }
    }

    void VulkanRHIDevice::beginImageAlias( VkCommandBuffer cmd, VulkanTextureRecord& record, uint32 aspect )
    {
        if ( cmd == VK_NULL_HANDLE || record._image == VK_NULL_HANDLE )
            return;
        // 같은 바이트를 쓴 앞 앨리어스가 어느 단계에서 썼는지 추적 상태가 말하지 못한다(다른 자원이다) — 모르는 쓰임에서 출발한다(첨부를 바꾸는 패스 경계에서 프레임에 몇 번뿐이다).
        // 뒤 쪽도 모르는 쓰임이다. UNDEFINED 로 남는 서브리소스의 다음 전이는 TOP_OF_PIPE(빈 첫 범위)에서 출발하므로 이 배리어가 모든 단계를 막아야 의존이 이어진다.
        constexpr VulkanRHIBarrier::Transition kAliasMemory = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kUnknownUse, VulkanRHIBarrier::kUnknownUse );
        VkMemoryBarrier                        memoryBarrier{};
        memoryBarrier.sType         = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        memoryBarrier.srcAccessMask = kAliasMemory._sourceAccess;
        memoryBarrier.dstAccessMask = kAliasMemory._destinationAccess;
        vkCmdPipelineBarrier( cmd, kAliasMemory._sourceStages, kAliasMemory._destinationStages, 0, 1, &memoryBarrier, 0, nullptr, 0, nullptr );
        SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );

        // 추적 레이아웃(서브리소스마다일 수 있다)으로 UNDEFINED 에서 옮겨 내용을 버린다. UNDEFINED 인 서브리소스는 다음 전이가 이미 거기서 출발한다.
        auto         batch     = VulkanRHIBarrier::makeBatch<VkImageMemoryBarrier>( [cmd]( VkPipelineStageFlags sourceStage, VkPipelineStageFlags destinationStage, const VkImageMemoryBarrier* pBarrier, uint32 barrierCount )
        {
            vkCmdPipelineBarrier( cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, barrierCount, pBarrier );
            SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );
            SW_PROFILE_COUNT( "RT.Barrier.transitions", barrierCount );
        } );
        const uint32 mipLevels = record._mipLevels > 0 ? record._mipLevels : 1u;
        record._layout.forEachState( [&]( uint32 subresource, uint32 layout )
        {
            if ( layout == static_cast<uint32>( VK_IMAGE_LAYOUT_UNDEFINED ) )
                return;
            // 앞 쪽은 레이아웃 표의 UNDEFINED(빈 첫 범위)가 아니라 앞 앨리어스다 — 위 메모리 배리어와 같은 모르는 쓰임이다.
            const VulkanRHIBarrier::Transition transition = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kUnknownUse, VulkanRHIBarrier::requireImageUse( layout ) );
            VkImageMemoryBarrier               barrier    = VulkanRHIBarrier::makeImageBarrier( record._image, VK_IMAGE_LAYOUT_UNDEFINED, layout, aspect, transition );
            VulkanRHIBarrier::narrowToSubresource( barrier, subresource, mipLevels );
            batch.add( record._image, subresource, transition, barrier );
        } );
    }

    RHIBindlessRegistry<VulkanRHIDevice::UAVEntry>& VulkanRHIDevice::findUAVRegistry( RHIDescriptorIndex index )
    {
        return index < kBindlessStorageImageCount ? _textureUAVRegistry : _uavRegistry;
    }

    void VulkanRHIDevice::recordHostReadBarrier( VkCommandBuffer cmd, VkBuffer readback, uint64 offset, uint64 size )
    {
        // 복사가 쓴 바이트를 호스트가 읽게 한다(`VulkanRHIBarrier::kHostRead`). 받는 구간만 건다.
        constexpr VulkanRHIBarrier::Transition kCopyToHost = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::kArrBufferUse[RHIBufferState::CopyDestination], VulkanRHIBarrier::kHostRead );
        VkBufferMemoryBarrier                  hostBarrier = VulkanRHIBarrier::makeBufferBarrier( readback, kCopyToHost );
        hostBarrier.offset                                 = offset;
        hostBarrier.size                                   = size;
        vkCmdPipelineBarrier( cmd, kCopyToHost._sourceStages, kCopyToHost._destinationStages, 0, 0, nullptr, 1, &hostBarrier, 0, nullptr );
    }

    void VulkanRHIDevice::recordLayoutDetour( VkCommandBuffer cmd, const VulkanTextureRecord& record, uint32 aspect, uint32 detourLayout, bool bLeave )
    {
        // 앞 · 뒤 쓰임은 서브리소스마다 추적 레이아웃의 쓰임과 들른 레이아웃의 쓰임이다(`VulkanRHIBarrier::kArrImageUse`). 전송 리스트는 큐에서 앞 프레임 뒤 · 다음 프레임 앞이라,
        // 추적 레이아웃이 그 앞 · 뒤 일이 그 이미지를 만지는 단계다(레이아웃 자체를 추적 값에서 출발시키는 것과 같은 가정).
        auto         batch     = VulkanRHIBarrier::makeBatch<VkImageMemoryBarrier>( [cmd]( VkPipelineStageFlags sourceStage, VkPipelineStageFlags destinationStage, const VkImageMemoryBarrier* pBarrier, uint32 barrierCount )
        {
            vkCmdPipelineBarrier( cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, barrierCount, pBarrier );
        } );
        const uint32 mipLevels = record._mipLevels > 0 ? record._mipLevels : 1u;
        record._layout.forEachState( [&]( uint32 subresource, uint32 tracked )
        {
            // UNDEFINED 로 "돌아가는" 배리어는 쓸 수 없다(명세상 newLayout 은 UNDEFINED 가 될 수 없다). 그 서브리소스는 복사로 정의된 레이아웃에 남고, 추적은 부르는 쪽이 고친다.
            const uint32 oldLayout = bLeave ? tracked : detourLayout;
            const uint32 newLayout = bLeave ? detourLayout : tracked;
            if ( newLayout == static_cast<uint32>( VK_IMAGE_LAYOUT_UNDEFINED ) )
                return;
            VulkanRHIBarrier::Transition transition{};
            VkImageMemoryBarrier         barrier{};
            fillImageLayoutBarrier( record._image, oldLayout, newLayout, aspect, barrier, transition._sourceStages, transition._destinationStages );
            VulkanRHIBarrier::narrowToSubresource( barrier, subresource, mipLevels );
            batch.add( record._image, subresource, transition, barrier );
        } );
    }

    void VulkanRHIDevice::restoreDroppedFrameLayouts()
    {
        ScopedLock<mutex> lock{ _droppedLayoutMutex };
        if ( _listDroppedFrameLayout.empty() )
            return;
        // 그 사이 지워진 텍스처는 찾지 못하고 넘어간다.
        _gpuTextures.forEach( [this]( VulkanTextureRecord& record )
        {
            // 같은 이미지를 여러 리스트가 바꿨으면 가장 먼저 기록된 옛 값이 원래 값이다.
            for ( const VulkanPendingLayout& entry : _listDroppedFrameLayout )
            {
                if ( entry._image == record._image )
                {
                    record._layout = entry._oldLayout;
                    break;
                }
            }
        } );
        _listDroppedFrameLayout.clear();
    }

    bool VulkanRHIDevice::transitionImageLayout( VkCommandBuffer cmd, VkImage image, uint32 oldLayoutU32, uint32 newLayoutU32, uint32 aspectU32 )
    {
        const bool bNoLayoutTransition = cmd == VK_NULL_HANDLE || image == VK_NULL_HANDLE || oldLayoutU32 == newLayoutU32;
        if ( bNoLayoutTransition )
            return true;
        VkImageMemoryBarrier barrier{};
        VkPipelineStageFlags sourceStage{ 0 };
        VkPipelineStageFlags destinationStage{ 0 };
        fillImageLayoutBarrier( image, oldLayoutU32, newLayoutU32, aspectU32, barrier, sourceStage, destinationStage );
        // 이 길은 스왑체인 이미지만 지난다. UNDEFINED 에서 옮기는 이미지는 프레젠테이션 엔진이 놓은 것이라, 획득 세마포어가 기다리는 단계(COLOR_ATTACHMENT_OUTPUT —
        // `_listSubmitWaitStage`)를 첫 범위에 넣어야 그 대기와 의존이 이어진다(TOP_OF_PIPE 만이면 첫 범위가 비어 블릿이 표시 읽기와 겹친다).
        if ( oldLayoutU32 == static_cast<uint32>( VK_IMAGE_LAYOUT_UNDEFINED ) )
            sourceStage |= VulkanRHIBarrier::kColorAttachment._stages;
        vkCmdPipelineBarrier( cmd, sourceStage, destinationStage, 0, 0, nullptr, 0, nullptr, 1, &barrier );
        SW_PROFILE_COUNT( "RT.Barrier.vkCalls", 1 );
        SW_PROFILE_COUNT( "RT.Barrier.transitions", 1 );
        return true;
    }

    void VulkanRHIDevice::fillImageLayoutBarrier( VkImage image, uint32 oldLayoutU32, uint32 newLayoutU32, uint32 aspectU32, VkImageMemoryBarrier& barrier, VkPipelineStageFlags& sourceStage,
                                                  VkPipelineStageFlags& destinationStage )
    {
        // 레이아웃마다 쓰임이 하나다(`VulkanRHIBarrier::kArrImageUse`, 표에 없으면 멈춘다). 서브리소스 하나만 옮길 때는 부르는 쪽이 범위를 좁힌다.
        const VulkanRHIBarrier::Transition transition = VulkanRHIBarrier::Transition::make( VulkanRHIBarrier::requireImageUse( oldLayoutU32 ), VulkanRHIBarrier::requireImageUse( newLayoutU32 ) );
        barrier                                       = VulkanRHIBarrier::makeImageBarrier( image, oldLayoutU32, newLayoutU32, aspectU32, transition );
        sourceStage                                   = transition._sourceStages;
        destinationStage                              = transition._destinationStages;
    }

    VkRenderPass VulkanRHIDevice::createRenderPassFromKey( const VulkanRHIRenderPassCache::VulkanRenderPassKey& passKey ) const
    {
        return VulkanRHIRenderPassCache::createFromKey( _device, passKey );
    }

    bool VulkanRHIDevice::ensureOffscreenRenderPass( uint32 vkFormat )
    {
        if ( _offscreenRenderPass != VK_NULL_HANDLE )
            return true;
        if ( _device == nullptr )
            return false;

        // 공용 오프스크린 렌더패스는 계약 포맷일 때만 재사용한다. 다른 포맷은 전용 RP 를 만든다.
        const uint32 sharedFormat = static_cast<uint32>( VulkanRHIUtil::toVulkanTextureFormat( constant::render::kOffscreenColorFormat ) );
        if ( vkFormat != 0 && vkFormat != sharedFormat )
            return false;

        VulkanRHIRenderPassCache::VulkanRenderPassKey passKey{};
        passKey.addColor( sharedFormat, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
        _offscreenRenderPass = createRenderPassFromKey( passKey );
        return _offscreenRenderPass != VK_NULL_HANDLE;
    }

    bool VulkanRHIDevice::createOffscreenFramebuffer( VulkanTextureRecord& record )
    {
        if ( record._imageView == VK_NULL_HANDLE || record._bRenderTarget == SW_FALSE )
            return false;

        const bool bUseSharedPass = ( record._format == static_cast<uint32>( VK_FORMAT_R8G8B8A8_UNORM ) );
        if ( bUseSharedPass )
        {
            if ( ensureOffscreenRenderPass( record._format ) == false )
                return false;
            record._renderPass = _offscreenRenderPass;
        }
        else
        {
            // 포맷별 전용 RP. beginRenderPass 가 전이를 먼저 걸어 두므로 COLOR_ATTACHMENT_OPTIMAL 에서 시작한다.
            VulkanRHIRenderPassCache::VulkanRenderPassKey passKey{};
            passKey.addColor( record._format, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
            record._renderPass = createRenderPassFromKey( passKey );
            if ( record._renderPass == VK_NULL_HANDLE )
                return false;
        }

        // (밉, 면) 마다 프레임버퍼 하나(그 뷰가 첨부, 크기는 그 밉의 크기). 하나뿐이면 `_framebuffer` 하나다.
        const uint32 layerCount = record._arrayLayers > 0 ? record._arrayLayers : 1u;
        const uint32 viewCount  = record._listSliceView.empty() ? 1u : static_cast<uint32>( record._listSliceView.size() );
        for ( uint32 viewIndex = 0; viewIndex < viewCount; ++viewIndex )
        {
            const uint32            mip        = viewIndex / layerCount;
            const VkImageView       attachment = record.findAttachmentView( viewIndex % layerCount, mip );
            VkFramebufferCreateInfo fbInfo{};
            fbInfo.sType           = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbInfo.renderPass      = record._renderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments    = &attachment;
            fbInfo.width           = MathUtil::max( record._width >> mip, 1u );
            fbInfo.height          = MathUtil::max( record._height >> mip, 1u );
            fbInfo.layers          = 1;
            VkFramebuffer framebuffer{ VK_NULL_HANDLE };
            if ( vkCreateFramebuffer( _device, &fbInfo, nullptr, &framebuffer ) != VK_SUCCESS )
            {
                destroyOffscreenFramebuffer( record );
                return false;
            }
            if ( viewIndex == 0 )
                record._framebuffer = framebuffer;
            if ( record._listSliceView.empty() == false )
                record._listSliceFramebuffer.push_back( framebuffer );
        }
        return true;
    }

    void VulkanRHIDevice::destroyOffscreenFramebuffer( VulkanTextureRecord& record )
    {
        // 즉시 파괴하면 안 된다. 아직 실행 중인 프레임의 커맨드버퍼가 이 프레임버퍼를 참조할 수
        // 있다(게임뷰 리사이즈가 대표적인 경로다). 즉시 파괴하면 검증 레이어가 in-use 위반을 낸다.
        // 면별 프레임버퍼의 0 번은 `_framebuffer` 와 같다 — 한 번만 놓는다.
        for ( size_t slice = 1; slice < record._listSliceFramebuffer.size(); ++slice )
        {
            enqueueFramebufferRelease( record._listSliceFramebuffer[slice], VK_NULL_HANDLE );
        }
        record._listSliceFramebuffer.clear();
        enqueueFramebufferRelease( record._framebuffer,
                                   ( record._renderPass != _offscreenRenderPass ) ? record._renderPass : VK_NULL_HANDLE );
        record._framebuffer = VK_NULL_HANDLE;
        record._renderPass  = VK_NULL_HANDLE;
    }

    void VulkanRHIDevice::enqueueFramebufferRelease( VkFramebuffer framebuffer, VkRenderPass ownedRenderPass )
    {
        if ( _device == nullptr || ( framebuffer == VK_NULL_HANDLE && ownedRenderPass == VK_NULL_HANDLE ) )
            return;

        VkDevice dev = _device;
        enqueueGPURelease( SW_DELEGATE_LAMBDA( RHIResourceReleaseDelegate, [dev, framebuffer, ownedRenderPass]()
        {
            if ( framebuffer != VK_NULL_HANDLE )
                vkDestroyFramebuffer( dev, framebuffer, nullptr );
            if ( ownedRenderPass != VK_NULL_HANDLE )
                vkDestroyRenderPass( dev, ownedRenderPass, nullptr );
        } ) );
    }

    VkRenderPass VulkanRHIDevice::ensurePipelineRenderPass( const RHIPipelineStateDesc& desc )
    {
        VulkanRHIRenderPassCache::PipelineKey key{};
        const bool                            bDepthOnly = ( desc._numRenderTargets == 0 && desc._renderState._bEnableDepthTest != 0 );
        key._colorCount                                  = bDepthOnly ? 0u : ( desc._numRenderTargets > 0 ? desc._numRenderTargets : 1u );
        if ( key._colorCount > kMaxColorAttachments )
            key._colorCount = kMaxColorAttachments;
        for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
        {
            VkFormat colorFormat = VulkanRHIUtil::toVulkanTextureFormat( desc._arrRTVFormat[colorIndex] );
            if ( colorFormat == VK_FORMAT_UNDEFINED )
                colorFormat = VK_FORMAT_R8G8B8A8_UNORM;
            key._arrColorFormat[colorIndex] = static_cast<uint32>( colorFormat );
        }
        if ( desc._renderState._bEnableDepthTest != 0 )
        {
            // FrameRenderer 는 RHI D24 를 요청하지만 GPU 가 지원하지 않을 수 있다 → 디바이스가 고른 포맷을 쓴다.
            VkFormat   depthFormat           = VulkanRHIUtil::toVulkanTextureFormat( desc._depthStencilFormat );
            const bool bUseDeviceDepthFormat = desc._depthStencilFormat == sw::RHIFormat::D24_UNORM_S8_UINT ||
                                               depthFormat == VK_FORMAT_D24_UNORM_S8_UINT || depthFormat == VK_FORMAT_UNDEFINED;
            if ( bUseDeviceDepthFormat )
                depthFormat = static_cast<VkFormat>( _depthFormat );
            key._depthFormat = static_cast<uint32>( depthFormat );
        }

        // PSO 호환용. 파이프라인은 이 RP 와 "호환되는" RP 어디에서든 쓰인다(포맷 · 개수 · 샘플 수만 같으면 된다).
        VulkanRHIRenderPassCache::VulkanRenderPassKey passKey{};
        for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
        {
            passKey.addColor( key._arrColorFormat[colorIndex], VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
        }
        if ( key._depthFormat != 0 )
            passKey.setDepth( key._depthFormat, VK_ATTACHMENT_LOAD_OP_CLEAR, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );

        return _renderPassCache.ensurePipelineRenderPass( _device, key, passKey );
    }

    bool VulkanRHIDevice::ensureCompositeFramebuffer( const VulkanRHIRenderPassCache::CompositeKey& key,
                                                      VulkanRHIRenderPassCache::CompositeRecord&    outRecord )
    {
        // 첨부 뷰와 서술은 여기서 풀고, 조회 · 생성은 캐시가 한 임계구역에서 한다.
        VkImageView arrFbAttachment[kMaxColorAttachments + 1]{};
        uint32      width{ 0 };
        uint32      height{ 0 };
        // beginRenderPass 가 첨부를 미리 COLOR_ATTACHMENT / DEPTH_STENCIL_ATTACHMENT 로 전이해 두므로 그 레이아웃에서 시작·종료한다.
        VulkanRHIRenderPassCache::VulkanRenderPassKey passKey{};
        for ( uint32 colorIndex = 0; colorIndex < key._colorCount; ++colorIndex )
        {
            VulkanTextureRecord* pTextureRecord          = resolveTexture( key._arrColor[colorIndex] );
            const uint32         mip                     = key._arrColorMip[colorIndex];
            const bool           bInvalidColorAttachment = pTextureRecord == nullptr || pTextureRecord->findAttachmentView( key._arrColorSlice[colorIndex], mip ) == VK_NULL_HANDLE || pTextureRecord->_bDepthStencil != SW_FALSE;
            if ( bInvalidColorAttachment )
                return false;
            arrFbAttachment[colorIndex] = pTextureRecord->findAttachmentView( key._arrColorSlice[colorIndex], mip );
            width                       = MathUtil::max( pTextureRecord->_width >> mip, 1u );
            height                      = MathUtil::max( pTextureRecord->_height >> mip, 1u );
            passKey.addColor( pTextureRecord->_format, VulkanRHIUtil::toVulkanLoadOp( static_cast<RHIRenderPassLoadOp>( key._arrColorLoadOp[colorIndex] ) ),
                              VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL );
            passKey._arrColorStoreOp[colorIndex] = VulkanRHIUtil::toVulkanStoreOp( static_cast<RHIRenderPassStoreOp>( key._arrColorStoreOp[colorIndex] ) );
        }

        uint32 attachCount = key._colorCount;
        if ( key._depth != nullptr )
        {
            VulkanTextureRecord* pTextureRecord          = resolveTexture( key._depth );
            const bool           bInvalidDepthAttachment = pTextureRecord == nullptr || pTextureRecord->findAttachmentView( key._depthSlice, key._depthMip ) == VK_NULL_HANDLE || pTextureRecord->_bDepthStencil == SW_FALSE;
            if ( bInvalidDepthAttachment )
                return false;
            arrFbAttachment[attachCount] = pTextureRecord->findAttachmentView( key._depthSlice, key._depthMip );
            ++attachCount;
            if ( width == 0 )
            {
                width  = MathUtil::max( pTextureRecord->_width >> key._depthMip, 1u );
                height = MathUtil::max( pTextureRecord->_height >> key._depthMip, 1u );
            }
            passKey.setDepth( pTextureRecord->_format, VulkanRHIUtil::toVulkanLoadOp( static_cast<RHIRenderPassLoadOp>( key._depthLoadOp ) ),
                              VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL );
            passKey._depthStoreOp = VulkanRHIUtil::toVulkanStoreOp( static_cast<RHIRenderPassStoreOp>( key._depthStoreOp ) );
        }
        if ( attachCount == 0 )
            return false;

        return _renderPassCache.ensureComposite( _device, key, passKey, arrFbAttachment, attachCount, width, height, outRecord );
    }

    void VulkanRHIDevice::destroyCompositeFramebuffersUsing( RHITextureHandle texture )
    {
        if ( texture == nullptr || _device == nullptr )
            return;
        vector<VulkanRHIRenderPassCache::CompositeRecord> listDetached;
        _renderPassCache.detachCompositesUsing( texture, listDetached );
        for ( const VulkanRHIRenderPassCache::CompositeRecord& record : listDetached )
        {
            // 실행 중인 커맨드버퍼가 아직 참조할 수 있으므로 펜스 통과 후에 파괴한다.
            enqueueFramebufferRelease( record._framebuffer, record._renderPass );
        }
    }
} // namespace sw
