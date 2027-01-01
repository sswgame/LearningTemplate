/**
 * @file RHICapabilities.h
 * @brief RHI 백엔드 능력 플래그입니다. 백엔드마다의 값과 가용성 조회는 `RHIBackendInfo.h` 의 기술자 테이블에 있습니다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Core/RHIFormat.h"
#include "Engine/Rendering/Graphics/RHI/RHIDeviceFeatureTable.h"

namespace sw
{
    /**
     * @brief 장치 한도 표입니다. 팩터리 입구(`IRHIDevice`)가 버퍼 · 텍스처 생성과 PSO 의 groupshared 를 이 값과 견주고, 넘으면 만들지 않는다(폴백 없음).
     * @details 언리얼 `GMaxTextureDimensions` · `GMaxComputeSharedMemory` 류 RHI 전역과 Godot `RenderingDevice::limit_get` 자리다. 정적 표(`RHIStaticCapabilities`)가 백엔드의
     *          보장 값을 두고 Vulkan · GL · WebGPU 는 장치 질의로 덮는다. `kMin*` 은 엔진이 받는 장치의 하한이고 기본값도 하한이다. 하한에 못 미치는 장치는 기동에서 거른다(`findBelowFloor`).
     *          하한은 Vulkan 1.2 명세 최솟값이자 Android Baseline 2022 프로필(VP_ANDROID_baseline_2022) 값이다. 이보다 올리려면 docs/agents/Platform.md 의 근거 규칙을 따른다.
     *          https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-minmax · https://www.w3.org/TR/webgpu/#limits
     */
    struct RHIDeviceLimits
    {
        /// @brief 컴퓨트 groupshared 하한입니다. 쿠커가 이보다 큰 셰이더를 거절한다. Vulkan `maxComputeSharedMemorySize` 명세 최솟값 · WebGPU `maxComputeWorkgroupStorageSize` 기본 · GLES 3.1 최솟값이 모두 16384 다.
        static constexpr uint32 kMinComputeSharedMemoryBytes = 16384;
        /// @brief 상수 버퍼 하나(묶는 구간)의 하한입니다. Vulkan `maxUniformBufferRange` · GL `GL_MAX_UNIFORM_BLOCK_SIZE` 최솟값이 16384 다(D3D · WebGPU 기본은 65536).
        static constexpr uint32 kMinConstantBufferBytes = 16384;
        /// @brief 구조 버퍼 하나의 하한입니다. Vulkan `maxStorageBufferRange` · WebGPU `maxStorageBufferBindingSize` · GL `GL_MAX_SHADER_STORAGE_BLOCK_SIZE` 최솟값 2^27 이다.
        static constexpr uint32 kMinStorageBufferBytes = 1u << 27;
        /// @brief 2D · 큐브 텍스처 한 변의 하한입니다. Vulkan `maxImageDimension2D` · `maxImageDimensionCube` 최솟값이 4096 이다(WebGPU 기본은 8192).
        static constexpr uint32 kMinTextureDimension2D = 4096;
        /// @brief 텍스처 배열 층 수의 하한입니다. Vulkan `maxImageArrayLayers` · WebGPU `maxTextureArrayLayers` 기본 · GLES 3.0 `GL_MAX_ARRAY_TEXTURE_LAYERS` 최솟값이 256 이다.
        static constexpr uint32 kMinTextureArrayLayers = 256;

        /// @brief 컴퓨트 셰이더 하나의 groupshared 바이트입니다(PSO 입구가 `RHICompiledShaderStage::_groupSharedBytes` 와 견준다). D3D 는 32 KB 고정, GL 은 4.3 코어 최솟값 32 KB 다.
        uint32 _maxComputeSharedMemoryBytes{ kMinComputeSharedMemoryBytes };
        /// @brief 상수 버퍼를 한 번에 묶는 바이트입니다(`createBuffer(Constant)` 크기 · 페이지 구간 크기). Vulkan `maxUniformBufferRange` · GL `GL_MAX_UNIFORM_BLOCK_SIZE` · WebGPU `maxUniformBufferBindingSize`.
        uint32 _maxConstantBufferBytes{ kMinConstantBufferBytes };
        /// @brief 구조 버퍼 하나의 바이트입니다(통째로 묶는다). Vulkan `maxStorageBufferRange` · GL `GL_MAX_SHADER_STORAGE_BLOCK_SIZE` · WebGPU `maxStorageBufferBindingSize` · D3D 자원 크기 상한.
        uint32 _maxStorageBufferBytes{ kMinStorageBufferBytes };
        /// @brief 2D · 큐브 텍스처 한 변입니다(두 한도 가운데 작은 값). Vulkan `maxImageDimension2D` · `maxImageDimensionCube`, GL `GL_MAX_TEXTURE_SIZE` · `GL_MAX_CUBE_MAP_TEXTURE_SIZE`, WebGPU `maxTextureDimension2D`.
        uint32 _maxTextureDimension2D{ kMinTextureDimension2D };
        /// @brief 텍스처 배열 층 수입니다. Vulkan `maxImageArrayLayers` · GL `GL_MAX_ARRAY_TEXTURE_LAYERS` · WebGPU `maxTextureArrayLayers`.
        uint32 _maxTextureArrayLayers{ kMinTextureArrayLayers };

        /** @brief 하한에 못 미친 첫 항목의 이름입니다(장치를 건너뛴 이유로 로그에 싣는다). 모두 넘으면 nullptr 입니다. */
        [[nodiscard]] constexpr const utf8* findBelowFloor() const
        {
            if ( _maxComputeSharedMemoryBytes < kMinComputeSharedMemoryBytes )
                return "max compute shared memory";
            if ( _maxConstantBufferBytes < kMinConstantBufferBytes )
                return "max constant buffer bytes";
            if ( _maxStorageBufferBytes < kMinStorageBufferBytes )
                return "max storage buffer bytes";
            if ( _maxTextureDimension2D < kMinTextureDimension2D )
                return "max texture dimension 2D";
            if ( _maxTextureArrayLayers < kMinTextureArrayLayers )
                return "max texture array layers";
            return nullptr;
        }
    };

    /**
     * @note 비트필드 대신 uint8 입니다. DLL 과 컴파일러 사이의 패킹, true 대입 문제를 피합니다. 0/1 만 씁니다.
     * @note 여기에 에디터 능력을 넣지 말 것. "이 백엔드로 에디터가 도는가" 는
     *       디바이스가 아니라 에디터가 아는 사실입니다. 에디터 UI 는 RHI 로 그리므로(`ImGuiRenderer`) 그 답은 에디터 렌더러의 초기화(PSO 생성)가 정합니다.
     */
    struct SW_API RHICapabilities
    {
        /**
         * @brief 엔진이 받는 장치의 컴퓨트 그룹 스레드 수 하한입니다(Vulkan `maxComputeWorkGroupInvocations` · `maxComputeWorkGroupSize[0]`, 명세 최솟값 128).
         * @details 쿠커가 그룹 크기(리플렉션 numthreads)의 곱이 이를 넘는 셰이더를 `ShaderCooker.GroupSizeOverFloor` 로 막고, 장치 고르기는 이 값만 본다.
         *          D3D11 · D3D12 는 1024, WebGPU 기본 한도는 256 이다.
         */
        static constexpr uint32 kMinComputeWorkGroupInvocations = 256;

        uint8 _bBindless{ SW_FALSE };       ///< 디스크립터 인덱스 테이블 (드로우 시 바인드로 에뮬 가능)
        uint8 _bNativeBindless{ SW_FALSE }; ///< 하드웨어 디스크립터 인덱싱 / bindless 샘플링
        uint8 _bCompute{ SW_FALSE };        ///< 컴퓨트 셰이더
        uint8 _bGPUCulling{ SW_FALSE };     ///< 컴퓨트 컬 + 인디렉트 인자 경로
        /**
         * @brief GPU 메시 모프입니다. 컴퓨트가 정점을 변형하고 정점 셰이더가 그 결과를 풀링합니다.
         * @details 끄면 모프를 요청한 메시도 레스트 포즈로 그려집니다(셰이더의 폴백 경로 그대로).
         *          언리얼도 스킨 캐시를 못 쓰면 일반 정점 팩토리로 되돌립니다. 그리기가 멈추지는 않습니다.
         */
        uint8 _bGPUMeshMorph{ SW_FALSE };
        /**
         * @brief 간접 그리기 한 번에 인자 여러 개(drawCount > 1)를 받아 이웃 배치를 묶어도 되는지입니다. 묶기(`FrameGraphExecutor` 의 `_bMerge`)와 2 단계 가림이 본다.
         * @details DX12 · GL 은 참, Vulkan 은 장치 기능 `multiDrawIndirect` 다. DX11 은 백엔드가 인자마다 한 번씩 부르는 루프지만 참으로 둔다(호출 수가 묶지 않을 때와 같다).
         *          WebGPU 는 거짓이다. 개수 버퍼는 `_bDrawIndirectCount` 가 따로 말한다.
         */
        uint8 _bMultiDrawIndirect{ SW_FALSE };
        /**
         * @brief GPU 가 적은 개수 버퍼로 간접 그리기 수를 정할 수 있는지입니다(`drawIndexedIndirect` 의 `countBuffer`). 압축 구간(`GPUScene::uploadBatchTable`)이 본다.
         * @details DX12 는 ExecuteIndirect 의 개수 인자로 참, Vulkan 은 1.2 기능 `drawIndirectCount` 에 함수까지 얻었을 때, GL 은 `glMultiDraw*IndirectCount`(4.6 · ARB_indirect_parameters)가 있을 때 참이다.
         *          DX11 · WebGPU 는 거짓이다. 거짓이면 백엔드가 drawCount 를 상한으로 모두 그리므로 압축해도 줄어드는 호출이 없다(언리얼 `GRHISupportsDrawIndirectCount` 자리).
         */
        uint8 _bDrawIndirectCount{ SW_FALSE };
        /**
         * @brief 간접 그리기가 직접 그리기와 비슷한 값인지입니다. Mali Job Manager 세대(G57 ~ G78)는 거짓이다(`VulkanPhysicalDeviceCapabilities::isFastIndirectDraw`).
         * @details 거짓인 장치는 GPU 컬링 결과를 직접 그리기로 내는 길이 쓸 값이다. 데스크톱 백엔드는 참이다.
         */
        uint8 _bFastIndirectDraw{ SW_FALSE };
        /**
         * @brief 타일 기반 렌더러인지입니다. Vulkan 은 Android 이거나 지연 할당 메모리 형식이 있으면 참이고, 데스크톱 백엔드는 거짓이다.
         * @details 참이면 렌더 패스를 쪼개는 일(2 단계 가림의 늦은 단계 · `FrameGPUCulling::isTwoPhaseOcclusionEnabled`)이 타일 메모리를 다시 읽고 쓰게 한다(언리얼 `IsMobilePlatform` · 유니티 `SystemInfo.hasTiledGPU` 자리).
         */
        uint8 _bTileBasedRenderer{ SW_FALSE };
        /** @brief 지연 할당 메모리(VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT)가 있어 일시 첨부를 타일 메모리에만 둘 수 있는지입니다. Vulkan 만 참일 수 있다. */
        uint8 _bLazilyAllocatedMemory{ SW_FALSE };
        /** @brief 그리기 · 첨부마다 픽셀 셰이딩 비율을 낮출 수 있는지입니다(VK_KHR_fragment_shading_rate 의 `pipelineFragmentShadingRate` — 켠 장치만). 다른 백엔드는 질의하지 않아 거짓이다. */
        uint8 _bFragmentShadingRate{ SW_FALSE };
        /**
         * @brief 같은 픽셀의 색 첨부 읽기가 그리기 순서대로 보이는지입니다(VK_EXT · VK_ARM_rasterization_order_attachment_access 의 `rasterizationOrderColorAttachmentAccess` — 켠 장치만).
         * @details 타일러에서 서브패스 입력을 배리어 없이 읽게 한다. 다른 백엔드는 질의하지 않아 거짓이다.
         */
        uint8 _bRasterOrderAttachmentAccess{ SW_FALSE };
        uint8 _bParallelCommandRecording{ SW_FALSE }; ///< 멀티스레드 커맨드 리스트 병렬 기록 및 제출 지원 (DX12/VK)
        /**
         * @brief 장치를 만든 스레드 밖의 전용 렌더 스레드가 이 장치로 기록 · 제출해도 되는지입니다(`RenderThread::start` 가 보고 거절한다).
         * @details DX11 · GL 처럼 컨텍스트가 스레드에 묶이는 장치도 렌더 스레드로 옮겨 붙이면 되므로 참이다. WebGPU 는 브라우저 JS 객체가 워커를 넘지 못해 거짓이다
         *          (언리얼 `GRHISupportsRHIThread` 자리).
         */
        uint8 _bDedicatedRenderThread{ SW_FALSE };
        uint8 _bRequiresWindowRecreate{ SW_FALSE }; ///< OS 윈도우 픽셀 포맷 1회 제한(Windows WGL 등)으로 핫스왑 시 윈도우 재생성 필요
        /**
         * @brief 상수 버퍼 페이지의 구간 쓰기(`writeConstantBufferSlice` · `updateConstantBufferSlice`)가 프레임 칸 없이 버퍼 그 자리에 가는지입니다(DX11 — `UpdateSubresource1(NO_OVERWRITE)`).
         * @details 참이면 앞 프레임의 GPU 가 아직 읽는 구간을 다시 쓰면 안 된다(NO_OVERWRITE 는 "있던 내용을 덮지 않는다" 는 약속이다 —
         *          https://learn.microsoft.com/en-us/windows/win32/api/d3d11_1/ne-d3d11_1-d3d11_copy_flags). 프레임마다 되감는 링(`EngineConstantRing`)은 그래서 비행 중 프레임 수만큼 덩어리 묶음을 돌린다.
         *          거짓인 백엔드(DX12 · Vulkan · GL)는 페이지가 프레임 칸을 갖고, WebGPU 는 큐 쓰기가 앞서 낸 일 뒤에 실행돼 같은 구간을 프레임마다 다시 써도 된다.
         */
        uint8 _bConstantPageWritesInPlace{ SW_FALSE };
        /**
         * @brief 워커 스레드에서 GPU 리소스(텍스처 · PSO · 버퍼)를 만들어도 되는지입니다(그리기가 아니라 생성만).
         * @details DX12 · Vulkan 은 디바이스 레벨 생성이 스펙상 스레드 안전하고, DX11 도 ID3D11Device 는
         *          (컨텍스트와 달리) 안전합니다. OpenGL 은 `glGen*` · 셰이더 링크가 현재 컨텍스트를 필요로 해 안 됩니다.
         */
        uint8 _bThreadSafeResourceCreation{ SW_FALSE };
        /**
         * @brief 워커 스레드에서 버퍼를 만들어도 되는지입니다. `_bThreadSafeResourceCreation` 이면 참이고, OpenGL 은 그것이 거짓이어도 참이다.
         * @details OpenGL 은 컨텍스트가 없는 스레드에 핸들만 내주고 실제 생성을 컨텍스트를 쥔 스레드로 미룬다(`OpenGLRHIDevice::createGlBuffer`, 언리얼 OpenGLDrv 의 RHI 스레드 생성 자리).
         *          WebGPU 는 장치를 만든 스레드에서만 쓴다. `GPUUploadQueue` 가 이 값으로 워커 병렬과 "받지 않음(렌더 스레드가 만든다)" 을 가릅니다.
         */
        uint8 _bThreadSafeBufferCreation{ SW_FALSE };
        /**
         * @brief 다른 창의 스왑체인을 렌더 스레드가 도는 동안 다른 스레드에서 지어도 되는지입니다(`IRHIDevice::buildSwapChain`).
         * @details DX12 · Vulkan 만 참이다. DX11 은 즉시 컨텍스트를 쓰는 동안 DXGI 를 함께 부를 수 없고
         *          (https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-render-multi-thread-intro "It is invalid to use an immediate context concurrently with most of the
         *          DXGI interface functions"), OpenGL 은 표면이 컨텍스트에, WebGPU 는 장치를 만든 스레드에 묶인다. 거짓이면 렌더 스레드가 프레임 사이에 만든다(`createSwapChain`).
         */
        uint8 _bThreadSafeSwapChainCreation{ SW_FALSE };
        /**
         * @brief 삼각형을 선으로 채우는 래스터(`FillMode::Wireframe`)를 쓸 수 있는지입니다.
         * @details Vulkan 은 디바이스 기능 `fillModeNonSolid` 가 있어야 한다. 없는 디바이스에서 와이어프레임 PSO 를 만들면 백엔드가 거절하고(솔리드로 바꾸지 않는다),
         *          렌더러는 와이어프레임 보기 모드를 받지 않는다(`FrameRenderer::setViewMode`).
         */
        uint8 _bWireframeFill{ SW_FALSE };
        /**
         * @brief GPU 브레드크럼을 쓸 수 있는지입니다 — 패스마다 GPU 가 닿은 자리를 표지로 남겨 디바이스 소실 뒤에 읽는다(`IRHICommandList::writeBreadcrumb` · `IRHIDevice::readLastBreadcrumbs`).
         * @details DX12 는 기록 가능한 읽기 힙 버퍼가 만들어졌을 때, Vulkan 은 `VK_NV_device_diagnostic_checkpoints` 나 `VK_AMD_buffer_marker` 가 켜졌을 때만 참이다(`-rhi-breadcrumbs=0` · `_rhi._gpuBreadcrumbs` 로 끄면 둘 다 거짓).
         *          DX11 · OpenGL 은 GPU 쪽 표지 수단이 없어 늘 거짓이고, 소실 보고는 CPU 가 마지막으로 기록한 패스만 싣는다(`GPUBreadcrumbs::reportDeviceLost`).
         */
        uint8 _bGPUBreadcrumbs{ SW_FALSE };
        /**
         * @brief 머티리얼 셰이더에 헐 · 도메인 스테이지를 붙인 변형(변위 머티리얼 `MATERIAL_DISPLACEMENT`)을 그릴 수 있는지입니다.
         * @details 패스 XML 의 선택 스테이지(`_hullEntryPoint`)와 달리 헐 · 도메인이 머티리얼 버퍼 · 머티리얼 텍스처 · 엔진 상수를 읽는다.
         *          DX11 · DX12 는 참, Vulkan 은 장치 기능 `tessellationShader` 가 있을 때 참이다. OpenGL 은 거짓이다 — 구조 버퍼를 두 스테이지가 함께 읽으면
         *          ARB_gl_spirv 드라이버가 링크를 거절한다(binding.hlsli 9 절). WebGPU 는 테셀레이션이 없다. 거짓이면 변형을 만들지 않고 오류를 남긴다
         *          (`FramePSOManager.DisplacementUnsupported`) — 평면으로 대신 그리지 않는다(언리얼도 테셀레이션 없는 플랫폼에서 변위를 빼지만 여기서는 빠진 그림을 숨기지 않는다).
         */
        uint8 _bMaterialTessellation{ SW_FALSE };
        /**
         * @brief 그래픽스 큐와 나란히 도는 비동기 컴퓨트 큐가 있는지입니다(`IRHIDevice::createAsyncComputeCommandList` · `submitAsyncCompute` · `waitForAsyncCompute`).
         * @details DX12 는 COMPUTE 큐와 펜스 둘, Vulkan 은 그래픽스 큐 패밀리의 두 번째 큐(패밀리가 같아 소유권 이전이 없다)와 이진 세마포어로 잇는다 — 그 패밀리에 큐가 하나뿐인
         *          장치는 거짓이다. DX11 · GL · WebGPU 는 API 에 큐가 하나라 늘 거짓이다. 거짓이면 `_queue="AsyncCompute"` 패스는 그래픽스 큐에서 같은 순서로 돈다 —
         *          능력 표가 정한 길이지 실패를 덮는 대체가 아니다(언리얼 `GSupportsEfficientAsyncCompute` 가 거짓이면 RDG 가 AsyncCompute 패스를 그래픽스로 돌리는 것과 같다).
         */
        uint8 _bAsyncCompute{ SW_FALSE };
        /**
         * @brief 처음 올리는 텍스처의 업로드를 그래픽스 큐 밖의 전용 복사 큐로 내는지입니다(감시 값 `RHI.CopyQueue` · `RHI.CopyQueueSubmits`).
         * @details DX12 는 COPY 큐와 그 펜스를 만들었을 때 참이고, 그래픽스 큐가 일을 내기 전에 복사 펜스를 기다린다. Vulkan 은 전송 전용 큐 패밀리(TRANSFER 만, GRAPHICS · COMPUTE 없음)가
         *          있을 때 참이고 큐 패밀리 소유권 이전(release · acquire 배리어)으로 넘긴다. 그런 패밀리가 없는 장치(Android 대부분)와 DX11 · GL · WebGPU(API 에 큐가 하나)는 거짓이고
         *          업로드는 그래픽스 큐로 간다. 기기 질의 결과이지 실패를 덮는 대체가 아니다(언리얼 D3D12 RHI 의 Copy 큐 · Vulkan RHI 의 전송 큐 자리).
         */
        uint8 _bCopyQueue{ SW_FALSE };
        /**
         * @brief 픽셀 셰이더가 쓰기 버퍼(UAV · 스토리지 버퍼)에 쓸 수 있는지입니다. 셰이더 메시지 채널(`GPUMessageChannel`)이 쓴다.
         * @details DX11(기능 수준 11) · DX12 · OpenGL 4.3+ · WebGPU 는 늘 참이고, Vulkan 은 디바이스 기능 `fragmentStoresAndAtomics` 가 있어야 참이다. 거짓이면 메시지 채널을 요구한 실행이 초기화에서 멈춘다
         *          (메시지 변형 PSO 를 버퍼 없이 돌리지 않는다).
         */
        uint8 _bGraphicsShaderWrites{ SW_FALSE };
        /**
         * @brief 정점 · 헐 · 도메인 · 지오메트리 셰이더가 쓰기 버퍼에 쓸 수 있는지입니다. 거짓이면 그 단계만 메시지 없는 변형으로 컴파일하고(`RHIShaderRequest::resolveGraphics`) 메시지 채널이 경고로 알린다.
         * @details DX11 · DX12 는 기능 수준 11_1 부터(https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-devices-downlevel-intro "UAVs at every stage"),
         *          Vulkan 은 장치 기능 `vertexPipelineStoresAndAtomics`(https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceFeatures.html), OpenGL 은 네 단계의 SSBO 한도다.
         *          WebGPU 는 명세가 막는다 — 정점 단계에 보이는 버퍼는 uniform 이나 read-only-storage 뿐이고(https://gpuweb.github.io/gpuweb/#dom-gpudevice-createbindgrouplayout) 나머지 단계는 없다.
         */
        uint8 _bVertexPipelineShaderWrites{ SW_FALSE };
        /**
         * @brief 패스 XML 의 선택 지오메트리 스테이지(`_geometryEntryPoint`)를 PSO 에 붙일 수 있는지입니다.
         * @details DX11 · DX12 · OpenGL 은 참, Vulkan 은 장치 기능 `geometryShader` 가 있을 때 참이다. WebGPU 는 스테이지가 없다. 거짓이면 그 PSO 를 만들지 않는다(백엔드가 거절한다) —
         *          자동화 시나리오는 감시 값 `RHI.GeometryStage` 로 요구를 선언하고 건너뛴다(언리얼 `RHISupportsGeometryShaders` · 유니티 `SystemInfo.supportsGeometryShaders` 와 같은 자리).
         */
        uint8 _bGeometryStage{ SW_FALSE };
        /**
         * @brief 패스 XML 의 선택 헐 · 도메인 스테이지(`_hullEntryPoint`)를 PSO 에 붙일 수 있는지입니다. 머티리얼 변위(`_bMaterialTessellation`)와 달리 머티리얼 자원을 읽지 않는다.
         * @details DX11 · DX12 · OpenGL 은 참, Vulkan 은 장치 기능 `tessellationShader` 가 있을 때 참이다(dzn 은 없다). WebGPU 는 스테이지가 없다. 감시 값은 `RHI.TessellationStages` 다
         *          (언리얼 `RHISupportsTessellation` · 유니티 `SystemInfo.supportsTessellationShaders` 와 같은 자리).
         */
        uint8 _bTessellationStages{ SW_FALSE };
        /**
         * @brief 컴퓨트 셰이더가 웨이브(서브그룹) 연산 WaveIsFirstLane · WaveReadLaneFirst · WaveActiveCountBits · WavePrefixCountBits 를 쓸 수 있는지입니다.
         * @details DX12 는 `D3D12_FEATURE_DATA_D3D12_OPTIONS1::WaveOps`, Vulkan 은 컴퓨트 단계의 서브그룹 BASIC + BALLOT, GL 은 GL_KHR_shader_subgroup 의 같은 두 비트다.
         *          DX11(SM5.0) · WebGPU(subgroups 는 선택 기능)는 거짓이다. 거짓이면 그 연산을 쓰는 패스(`RenderPassTraitFlag::UsesWaveOperations`)가 `SW_NO_WAVE_OPS` 변형으로
         *          만들어진다(스레드마다 원자 연산 — 결과는 같고 경합만 늘어난다). 언리얼 `GRHISupportsWaveOperations` 와 웨이브 없는 퍼뮤테이션 자리다.
         */
        uint8 _bWaveOperations{ SW_FALSE };
        /**
         * @brief 서술이 다른 렌더 타깃 텍스처를 힙 하나에 겹쳐 놓을 수 있는지입니다(`IRHIDevice::createTransientHeap` · `RHITextureDesc::_placement`, 첫 쓰기 앞 `IRHICommandList::beginTextureAlias`).
         * @details DX12 는 placed resource(D3D12_HEAP_FLAG_ALLOW_ONLY_RT_DS_TEXTURES 힙. 모든 리소스 힙 등급이 받는다)와 앨리어싱 배리어로 참이다. Vulkan 도 참이다. 메모리 하나에 이미지를
         *          겹쳐 묶고(`vkBindImageMemory` 오프셋), 해제 큐의 대리자가 힙 메모리 참조를 펜스까지 들어 마지막 이미지가 사라진 뒤에 메모리를 놓는다. DX11 · GL · WebGPU 는 API 에 없어 거짓이다.
         *          거짓이면 트랜지언트 풀은 같은 서술끼리만 텍스처를 나눈다(`RenderGraphAliasPlan`) — 능력 표가 정한 길이다(언리얼 `GRHISupportsPlacedResources` 와 같은 자리).
         */
        uint8 _bPlacedTextures{ SW_FALSE };
        /**
         * @brief 주 스왑체인이 낼 수 있는 색 공간의 비트입니다(`makeColorSpaceBit( RHIColorSpace )` 들의 합). SDR 비트(bit 0)는 늘 있다.
         * @details 백엔드와 창이 놓인 모니터가 함께 정한다 — DX12 · DX11 은 `IDXGIOutput6::GetDesc1`(OS 의 HDR 켬) + `IDXGISwapChain3::CheckColorSpaceSupport`,
         *          Vulkan 은 `VK_EXT_swapchain_colorspace` 의 표면 포맷 목록이다. GL · WebGPU · Android 는 SDR 만이다(능력 표가 정한 길 — 실패의 대체가 아니다).
         *          언리얼 `GRHISupportsHDROutput` · 유니티 `HDROutputSettings.available` 자리다. 렌더러는 `DisplayOutputDesc::resolve` 로 요청을 이 비트에 맞춘다.
         */
        uint8 _displayOutputSupport{ makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) };
        /**
         * @brief 블릿이 RGBA8 ↔ BGRA8 UNORM 을 채널 순서를 바꿔 옮길 수 있는지입니다(`RHICheckedTextureBlit`).
         * @details Vulkan 은 두 형식의 최적 타일링에 BLIT_SRC · BLIT_DST 기능이 있을 때(`vkCmdBlitImage` 의 형식 변환), GL 은 늘 참이다(`glBlitFramebuffer` 는 정규화 형식끼리 바꿔 쓴다).
         *          D3D11 · D3D12 의 `CopyResource` 류와 WebGPU `copyTextureToTexture` 는 같은 형식군만 받아 거짓이다 — 그 장치의 Present 캡처는 백버퍼 형식으로 만든다.
         *          https://learn.microsoft.com/en-us/windows/win32/api/d3d12/nf-d3d12-id3d12graphicscommandlist-copytextureregion · https://www.w3.org/TR/webgpu/#dom-gpucommandencoder-copytexturetotexture
         */
        uint8 _bBlitChannelSwizzle{ SW_FALSE };
        /**
         * @brief `R11G11B10_FLOAT` 를 블렌드까지 되는 색 첨부로 쓸 수 있는지입니다. 거짓이면 좁은 색 버퍼 설정(`graphics.compactColorBuffers`)을 켜도 넓은 형식으로 그립니다.
         * @details D3D11 · D3D12 · OpenGL 은 코어라 참이다. Vulkan 은 필수 기능이 아니라 형식 기능을 묻고(VP_ANDROID_baseline_2022 도 COLOR_ATTACHMENT 를 요구하지 않는다), WebGPU 는 선택 기능
         *          `rg11b10ufloat-renderable` 이 있을 때 참이다. https://docs.vulkan.org/spec/latest/chapters/formats.html · https://www.w3.org/TR/webgpu/#rg11b10ufloat-renderable
         */
        uint8 _bR11G11B10Attachment{ SW_FALSE };
        /**
         * @brief 장치가 켠 기능의 비트입니다(`RHIDeviceFeatureTable`, `RHIDeviceFeatureTable::makeBit` 의 합). PSO 공용 입구가 셰이더가 요구하는 기능(`RHICompiledShaderStage::_requiredFeatures`)과 대조한다.
         * @details Vulkan 은 표로 켠 것이다. 셰이더 요구를 SPIR-V(Vulkan 대상)에서만 읽으므로 다른 백엔드의 능력 표는 모두 켠다(D3D · GL 은 이 기능들이 코어이고, WebGPU 셰이더 꾸러미는 읽지 않는다).
         */
        RHIDeviceFeatureMask _deviceFeatures{ 0 };
        /** @brief 장치 한도 표입니다. 팩터리 입구가 생성 요청 · PSO 를 이 값과 견준다. */
        RHIDeviceLimits _limits{};
        /** @brief 모니터가 알린 최대 휘도(nits)입니다. 모르면(SDR 만 내는 백엔드 · 표면 정보 없음) 0 입니다. 옵션 메뉴의 최대 휘도 기본을 고를 때 본다. */
        float32 _displayMaxLuminanceNits{ 0.0f };

        /** @brief SDR 밖 출력(HDR10 · scRGB) 가운데 하나라도 받으면 true 입니다 — HDR 화면 출력의 PSO · RT 를 지을지 가른다. */
        [[nodiscard]] bool hasHDRDisplayOutput() const { return ( _displayOutputSupport & ~static_cast<uint32>( makeColorSpaceBit( RHIColorSpace::SRGBNonLinear ) ) ) != 0; }

        /**
         * @brief 아무 능력도 없는 값으로 만듭니다. 백엔드 표(`RHIStaticCapabilities`)가 받는 칸을 하나씩 켠다.
         * @details 기본을 거짓으로 두어 새 백엔드가 칸을 빠뜨리면 그 기능을 "없다" 로 읽는다. 빠뜨린 능력을 있다고 읽으면 장치가 못 하는 PSO · 스레드를 만든다.
         */
        RHICapabilities() noexcept = default;

        /** @brief 색 공간 @p colorSpace 의 능력 비트입니다(`RHICapabilities::_displayOutputSupport`). */
        static constexpr uint8 makeColorSpaceBit( RHIColorSpace colorSpace )
        {
            return EnumUtil::bit<uint8>( colorSpace );
        }
    };
} // namespace sw
