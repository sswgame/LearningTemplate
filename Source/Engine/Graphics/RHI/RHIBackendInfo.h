/**
 * @file RHIBackendInfo.h
 * @brief RHI 백엔드마다 한 줄인 기술자 테이블(이름, 모듈, 플랫폼, 프로파일러 API, 능력)과 그 테이블을 읽는 가용성 조회입니다.
 * @details 줄은 쿠킹 테이블(`Config/Engine/CookContract.json`)의 생성 X-macro(`SW_RHI_BACKEND_TABLE`)가 만든다(이름 · 모듈).
 *          손으로 정하는 것은 백엔드마다의 능력과 프로파일러 API(`RHIStaticCapabilities`)뿐이다. 백엔드를 더하면 거기에 `make<백엔드>Capabilities` 와 `findProfilerAPI` 의 갈래를 더한다.
 *          장치 모듈(`RHI_*`)도 이 헤더를 읽으므로 테이블은 `inline constexpr` 다(엔진 DLL 함수를 부르지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/span.h"

#include "Engine/Config/RHIBackend.h"
#include "Engine/Graphics/RHI/RHICapabilities.h"
#include "Engine/Graphics/Shader/Compile/ShaderCompiler.h"
#include "Engine/Profiling/IProfilerGPUTimeline.h"

#include "sw/config/CookContract.gen.h"

namespace sw
{
    /** @brief 백엔드 하나의 기술자입니다. 테이블(`RHIBackendInfoTable`)의 항목 하나입니다. */
    struct RHIBackendInfo
    {
        RHIBackend          _backend;
        const utf8*         _pName{};            ///< 로그와 설정에 쓰는 이름(RHIBackend 열거자와 같다)
        const utf8*         _pModuleName{};      ///< 개발 빌드가 로드하는 장치 모듈 이름(`Bin/Modules/<이름>`)
        const utf8*         _pCommandLineName{}; ///< 명령줄 플래그 철자(`dx12` · `vk` · `wgpu`, 앞의 `-` 없이). 기동 · 쿠커 인자, 골든 꼬리 · 재현 명령이 모두 이것을 읽는다
        const utf8*         _pShaderFolder{};    ///< 쿠킹한 셰이더 바이너리의 하위 폴더 이름
        ProfilerGraphicsAPI _profilerAPI;        ///< 외부 프로파일러에 알리는 GPU API 종류
        RHICapabilities     _capabilities;       ///< 정적 능력 테이블. 디바이스가 있으면 `IRHIDevice::getCapabilities` 가 런타임 값으로 덮을 수 있다
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 백엔드마다의 정적 능력 테이블을 만듭니다. 기술자 테이블(`RHIBackendInfoTable`)의 능력 항목입니다.
     * @details 테이블과 다른 구조체에 두는 이유는, 클래스 안 정적 상수의 초기화에서는 같은 클래스의 constexpr 함수를 아직 부를 수 없기 때문입니다(클래스가 덜 정의됐습니다).
     */
    struct RHIStaticCapabilities
    {
        /// @name D3D11 · D3D12(기능 수준 11) 한도입니다. 하드웨어마다 다르지 않아 질의하지 않는다. d3d1x.h 없이 읽혀 숫자로 적고, D3D11RHIDevice.cpp · D3D12RHIDevice.cpp 가 SDK 상수와 static_assert 로 견준다.
        ///       https://learn.microsoft.com/en-us/windows/win32/direct3d11/overviews-direct3d-11-resources-limits
        /// @{
        static constexpr uint32          kD3DGroupSharedRegisterCount   = 8192; ///< D3D11_CS_TGSM_REGISTER_COUNT(groupshared 32 비트 레지스터 수)
        static constexpr uint32          kD3DRegisterBytes              = 4;    ///< 레지스터 하나(32 비트)
        static constexpr uint32          kD3DConstantBufferElementCount = 4096; ///< D3D11_REQ_CONSTANT_BUFFER_ELEMENT_COUNT
        static constexpr uint32          kD3DConstantBytes              = 16;   ///< 상수 하나(float4)
        static constexpr uint32          kD3DResourceSizeMegabytes      = 2048; ///< D3D11_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM(자원 크기 상한)
        static constexpr uint32          kBytesPerMegabyte              = 1u << 20;
        static constexpr uint32          kD3DTexture2DDimension         = 16384; ///< D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION · D3D11_REQ_TEXTURECUBE_DIMENSION
        static constexpr uint32          kD3DTexture2DArraySlices       = 2048;  ///< D3D11_REQ_TEXTURE2D_ARRAY_AXIS_DIMENSION
        static constexpr RHIDeviceLimits kD3DLimits{ ( kD3DGroupSharedRegisterCount * kD3DRegisterBytes ), ( kD3DConstantBufferElementCount * kD3DConstantBytes ),
                                                     ( kD3DResourceSizeMegabytes * kBytesPerMegabyte ), kD3DTexture2DDimension, kD3DTexture2DArraySlices };
        /// @}

        /// @brief GL 4.3 코어의 GL_MAX_COMPUTE_SHARED_MEMORY_SIZE 최솟값입니다. 백엔드는 4.5 이상 컨텍스트만 연다. 나머지 한도는 `OpenGLRHIDevice` 가 기동 때 glGet 으로 덮는다.
        static constexpr uint32 kGLComputeSharedMemoryBytes = 32768;

        static constexpr RHIDeviceLimits makeOpenGLLimits()
        {
            RHIDeviceLimits limits{};
            limits._maxComputeSharedMemoryBytes = kGLComputeSharedMemoryBytes;
            return limits;
        }

        static constexpr RHICapabilities makeDirectX11Capabilities()
        {
            RHICapabilities caps{};
            caps._bBindless       = SW_TRUE;
            caps._bNativeBindless = SW_FALSE;
            caps._bCompute        = SW_TRUE;
            // D3D11 은 한 버퍼에 `BUFFER_STRUCTURED` 와 `DRAWINDIRECT_ARGS` 를 같이 줄 수 없지만 `ALLOW_RAW_VIEWS` 와는 준다(learn.microsoft.com "Raw Views of Buffers").
            // 간접 인자 버퍼는 모든 백엔드에서 원시 버퍼이고(`IRHIDevice::isValidBufferDesc`) 컬링이 RWByteAddressBuffer 로 쓴다(gpu_cull.hlsl).
            // 개수 버퍼가 없어 인자를 상한만큼 하나씩 그린다(`D3D11RHICommandContext::drawIndexedIndirectNative`). 그래서 압축 구간을 만들지 않는다(`_bDrawIndirectCount` 거짓).
            caps._bGPUCulling        = SW_TRUE;
            caps._bGPUMeshMorph      = SW_TRUE; // 구조버퍼 SRV/UAV 만 쓴다. 간접 인자 제약과 무관하다
            caps._bMultiDrawIndirect = SW_TRUE;
            caps._bDrawIndirectCount = SW_FALSE;
            caps._bFastIndirectDraw  = SW_TRUE;
            // 디바이스가 있으면 이 값을 믿지 말 것. `D3D11RHIDevice::getCapabilities` 가
            // `D3D11_FEATURE_THREADING` 조회 결과로 이 항목을 덮어 참이 될 수 있다. 여기 FALSE 는
            // "드라이버를 모를 때의 보수적 기본값" 이지 "DX11 은 병렬로 기록하지 않는다" 가 아니다.
            // 둘을 혼동하면 병렬 테스트가 DX11 병렬 경로를 건너뛴다.
            caps._bParallelCommandRecording   = SW_FALSE;
            caps._bDedicatedRenderThread      = SW_TRUE; // 즉시 컨텍스트를 렌더 스레드로 옮겨 쓴다
            caps._bConstantPageWritesInPlace  = SW_TRUE; // 페이지 구간 쓰기가 즉시 컨텍스트의 UpdateSubresource1(NO_OVERWRITE)다(프레임 칸이 없다)
            caps._bThreadSafeResourceCreation = SW_TRUE;
            caps._bThreadSafeBufferCreation   = SW_TRUE;
            caps._bWireframeFill              = SW_TRUE;
            caps._bMaterialTessellation       = SW_TRUE; // 헐 · 도메인이 정점 · 픽셀과 같은 상수 · 텍스처 · 구조 버퍼를 받는다(D3D11RHICommandContext 가 HS · DS 에도 건다)
            caps._bGraphicsShaderWrites       = SW_TRUE; // 픽셀 셰이더 UAV 는 렌더 타깃 칸 뒤(UAVStartSlot >= 렌더 타깃 수)
            caps._bGeometryStage              = SW_TRUE;
            caps._bTessellationStages         = SW_TRUE;
            caps._deviceFeatures              = ~RHIDeviceFeatureMask{ 0 }; // 셰이더 기능 대조는 SPIR-V 만 받는다(`RHICapabilities::_deviceFeatures`)
            caps._limits                      = kD3DLimits;
            return caps;
        }

        static constexpr RHICapabilities makeDirectX12Capabilities()
        {
            RHICapabilities caps{};
            caps._bBindless                   = SW_TRUE;
            caps._bNativeBindless             = SW_TRUE; // 후보. 런타임은 Device::getCapabilities()
            caps._bCompute                    = SW_TRUE;
            caps._bGPUCulling                 = SW_TRUE;
            caps._bGPUMeshMorph               = SW_TRUE;
            caps._bMultiDrawIndirect          = SW_TRUE;
            caps._bDrawIndirectCount          = SW_TRUE; // ExecuteIndirect 의 개수 버퍼(pCountBuffer)는 코어다
            caps._bFastIndirectDraw           = SW_TRUE;
            caps._bParallelCommandRecording   = SW_TRUE;
            caps._bDedicatedRenderThread      = SW_TRUE;
            caps._bThreadSafeResourceCreation = SW_TRUE;
            caps._bThreadSafeBufferCreation   = SW_TRUE;
            caps._bWireframeFill              = SW_TRUE;
            caps._bMaterialTessellation       = SW_TRUE; // 루트 시그니처가 모든 스테이지에 보인다(D3D12_SHADER_VISIBILITY_ALL)
            caps._bGraphicsShaderWrites       = SW_TRUE;
            caps._bGeometryStage              = SW_TRUE;
            caps._bTessellationStages         = SW_TRUE;
            caps._bWaveOperations             = SW_TRUE; // 후보. 런타임은 D3D12RHIDevice::getCapabilities 가 OPTIONS1::WaveOps 로 덮는다
            caps._deviceFeatures              = ~RHIDeviceFeatureMask{ 0 };
            caps._limits                      = kD3DLimits;
            return caps;
        }

        static constexpr RHICapabilities makeVulkanCapabilities()
        {
            RHICapabilities caps{};
            caps._bBindless       = SW_TRUE;
            caps._bNativeBindless = SW_TRUE; // 후보. 런타임은 supportsNativeBindlessSampling()
            caps._bCompute        = SW_TRUE;
            caps._bGPUCulling     = SW_TRUE;
            // 주의: 백엔드 하나가 다른 이미지를 내면 쿠킹된 셰이더 산출물이 낡았는지부터 의심할 것
            // (`App.exe --cook-shaders -cooked-dir=<폴더> -unattended` 로 다시 쿠킹하고 비교한다). Vulkan 의 모프는 DX12, DX11 과 픽셀 수가 같다.
            caps._bGPUMeshMorph = SW_TRUE;
            // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 장치 기능 · 드라이버 · 메모리 형식으로 덮는다(타일러 · 지연 할당 · 셰이딩 비율 · 래스터 순서 읽기는 기본 거짓).
            caps._bMultiDrawIndirect = SW_TRUE;
            caps._bDrawIndirectCount = SW_TRUE;
            caps._bFastIndirectDraw  = SW_TRUE;
            // 리스트가 자기 VkCommandPool + VkCommandBuffer + 기록 상태를 소유한다.
            // 풀이 리스트마다 따로여야 하는 이유는 VkCommandPool 이 외부 동기화 대상이기
            // 때문이다. DX12 의 커맨드 얼로케이터와 같은 제약이다.
            caps._bParallelCommandRecording   = SW_TRUE;
            caps._bDedicatedRenderThread      = SW_TRUE;
            caps._bThreadSafeResourceCreation = SW_TRUE;
            caps._bThreadSafeBufferCreation   = SW_TRUE;
            caps._bWireframeFill              = SW_TRUE;                    // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 fillModeNonSolid 로 덮는다
            caps._bMaterialTessellation       = SW_TRUE;                    // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 tessellationShader 로 덮는다
            caps._bGraphicsShaderWrites       = SW_TRUE;                    // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 fragmentStoresAndAtomics 로 덮는다
            caps._bGeometryStage              = SW_TRUE;                    // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 장치 기능으로 덮는다
            caps._bTessellationStages         = SW_TRUE;                    // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 장치 기능으로 덮는다
            caps._bWaveOperations             = SW_TRUE;                    // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 서브그룹 속성으로 덮는다
            caps._deviceFeatures              = ~RHIDeviceFeatureMask{ 0 }; // 후보. 런타임은 VulkanRHIDevice::getCapabilities 가 표로 켠 기능으로 덮는다
            return caps;
        }

        /**
         * @brief WebGPU 의 능력입니다. bindless 는 DX11 · GL 과 같은 고정 슬롯 에뮬이고, 멀티 드로우 · 와이어프레임 · 병렬 기록이 없다(docs/agents/Platform.md 의 표).
         * @details 장치는 만든 스레드에서만 쓴다 — 브라우저의 JS 객체는 워커를 넘지 못한다. GPU 컬링은 컴퓨트가 간접 인자를 저장 버퍼로 쓰고 같은 버퍼를 간접 드로우로 읽는다
         *          (WebGPU 는 한 버퍼에 Storage | Indirect 를 같이 준다). 웨이브 연산은 쿠킹이 뺀다(`SW_NO_WAVE_OPS`).
         */
        static constexpr RHICapabilities makeWebGPUCapabilities()
        {
            RHICapabilities caps{};
            caps._bBindless                   = SW_TRUE;
            caps._bNativeBindless             = SW_FALSE;
            caps._bCompute                    = SW_TRUE;
            caps._bGPUCulling                 = SW_TRUE;
            caps._bGPUMeshMorph               = SW_TRUE;
            caps._bMultiDrawIndirect          = SW_FALSE;
            caps._bDrawIndirectCount          = SW_FALSE;
            caps._bFastIndirectDraw           = SW_TRUE; // 간접 그리기가 API 에 있다. 브라우저 밑 GPU 는 알 수 없어 타일러도 거짓으로 둔다
            caps._bParallelCommandRecording   = SW_FALSE;
            caps._bDedicatedRenderThread      = SW_FALSE; // 엔진 설정 웹 층이 `_render._bRenderThread` 를 끈다. 명령줄로 켜면 기동 오류다
            caps._bThreadSafeResourceCreation = SW_FALSE;
            caps._bWireframeFill              = SW_FALSE;
            caps._bGraphicsShaderWrites       = SW_FALSE; // 그래픽스 단계 u 바인딩을 구현하지 않았다 — 셰이더 메시지 채널은 이 백엔드에서 켜지 않는다
            caps._deviceFeatures              = ~RHIDeviceFeatureMask{ 0 };
            return caps;
        }

        static constexpr RHICapabilities makeOpenGLCapabilities()
        {
            RHICapabilities caps{};
            caps._bBindless       = SW_TRUE;
            caps._bNativeBindless = SW_FALSE;
            caps._bCompute        = SW_TRUE;
            caps._bGPUCulling     = SW_TRUE;
            // 주의: GL 드라이버는 early-return 형태의 `MorphPool::computeElement`(DXC 가 OpSwitch(0) 구조로 내는 코드)를
            // 잘못 컴파일해 풀에서 한 슬롯 앞 원소를 읽는다. 셰이더 쪽은 분기 없는 한 식이어야 한다(binding.hlsli 주석).
            // 회귀는 RenderPassGPUTest.MorphPoolIdentityMatchesRest 가 잡는다.
            caps._bGPUMeshMorph             = SW_TRUE;
            caps._bMultiDrawIndirect        = SW_TRUE;
            caps._bDrawIndirectCount        = SW_TRUE; // 후보. 런타임은 OpenGLRHIDevice::getCapabilities 가 glMultiDrawElementsIndirectCount 를 얻었는지로 덮는다
            caps._bFastIndirectDraw         = SW_TRUE;
            caps._bParallelCommandRecording = SW_FALSE;
            caps._bDedicatedRenderThread    = SW_TRUE; // 컨텍스트를 렌더 스레드로 옮겨 붙인다
#if defined( SW_PLATFORM_WINDOWS )
            caps._bRequiresWindowRecreate = SW_TRUE;
#endif
            caps._bThreadSafeResourceCreation = SW_FALSE;
            caps._bThreadSafeBufferCreation   = SW_TRUE; // 핸들을 먼저 내주고 생성은 컨텍스트를 쥔 스레드가 한다(`OpenGLRHIDevice::createGlBuffer`)
            caps._bWireframeFill              = SW_TRUE;
            caps._bGraphicsShaderWrites       = SW_TRUE; // GL 4.3 SSBO 는 단계를 가리지 않는다
            caps._bGeometryStage              = SW_TRUE;
            caps._bTessellationStages         = SW_TRUE;
            caps._bWaveOperations             = SW_TRUE; // 후보. 런타임은 OpenGLRHIDevice::getCapabilities 가 GL_KHR_shader_subgroup 질의로 덮는다
            caps._deviceFeatures              = ~RHIDeviceFeatureMask{ 0 };
            caps._limits                      = makeOpenGLLimits();
            return caps;
        }

        /** @brief 외부 프로파일러에 알리는 GPU API 종류입니다. `default` 를 두지 않아 새 백엔드가 갈래를 빠뜨리면 컴파일러가 경고한다. */
        static constexpr ProfilerGraphicsAPI findProfilerAPI( RHIBackend backend )
        {
            switch ( backend )
            {
                case RHIBackend::DirectX11:
                    return ProfilerGraphicsAPI::Direct3D11;
                case RHIBackend::DirectX12:
                    return ProfilerGraphicsAPI::Direct3D12;
                case RHIBackend::Vulkan:
                    return ProfilerGraphicsAPI::Vulkan;
                case RHIBackend::OpenGL:
                    return ProfilerGraphicsAPI::OpenGl;
                case RHIBackend::WebGPU:
                    return ProfilerGraphicsAPI::WebGPU;
                case RHIBackend::Count:
                    break;
            }
            return ProfilerGraphicsAPI::Vulkan;
        }
    };
    // 하한(쿠커가 허락한 groupshared 등)을 지킨 요청은 어느 백엔드의 팩터리 입구도 거절하지 않아야 한다.
    static_assert( RHIStaticCapabilities::makeDirectX11Capabilities()._limits.findBelowFloor() == nullptr && RHIStaticCapabilities::makeDirectX12Capabilities()._limits.findBelowFloor() == nullptr &&
                       RHIStaticCapabilities::makeVulkanCapabilities()._limits.findBelowFloor() == nullptr && RHIStaticCapabilities::makeWebGPUCapabilities()._limits.findBelowFloor() == nullptr &&
                       RHIStaticCapabilities::makeOpenGLCapabilities()._limits.findBelowFloor() == nullptr,
                   "a static capability table is below the device limit floor (RHIDeviceLimits::kMin*)" );
} // namespace sw

namespace sw
{
    /**
     * @brief 백엔드 기술자 테이블입니다. 항목 순서는 RHIBackend 열거값과 같습니다.
     * @details 쿠킹 표의 열을 쓰는 C++ 쪽은 `SW_RHI_BACKEND_TABLE` 을 저마다 펼치지 않고 이 표를 돈다. 쓰는 곳마다 손으로 적은 목록이 WebGPU 를 빠뜨렸다.
     */
    struct RHIBackendInfoTable
    {
        static constexpr RHIBackendInfo kArrInfo[] = {
#define SW_RHI_BACKEND_INFO_ROW( Backend, ShaderFolder, Argument, CommandLineName, Module )                                                \
    { RHIBackend::Backend, #Backend, Module, CommandLineName, ShaderFolder, RHIStaticCapabilities::findProfilerAPI( RHIBackend::Backend ), \
      RHIStaticCapabilities::make##Backend##Capabilities() },
            SW_RHI_BACKEND_TABLE( SW_RHI_BACKEND_INFO_ROW )
#undef SW_RHI_BACKEND_INFO_ROW
        };

        /** @brief 그 백엔드의 항목입니다. 열거 범위 밖 값이면 nullptr 입니다. */
        static constexpr const RHIBackendInfo* find( RHIBackend backend )
        {
            const size_t index = static_cast<size_t>( backend );
            return index < SW_COUNT_OF( kArrInfo ) ? &kArrInfo[index] : nullptr;
        }

        /** @brief 백엔드의 명령줄 이름(`RHIBackendInfo::_pCommandLineName`)입니다. 열거 범위 밖이면 nullptr 입니다. */
        static constexpr const utf8* findCommandLineName( RHIBackend backend )
        {
            const RHIBackendInfo* const pInfo = find( backend );
            return pInfo != nullptr ? pInfo->_pCommandLineName : nullptr;
        }

        /** @brief 명령줄 이름이 @p name 인 항목입니다. 별칭 · 대소문자 무시는 두지 않는다(`-vk` 와 같은 철자 하나). 없으면 nullptr 입니다. */
        static constexpr const RHIBackendInfo* findByCommandLineName( string_view name )
        {
            for ( const RHIBackendInfo& info : kArrInfo )
            {
                if ( name == info._pCommandLineName )
                    return &info;
            }
            return nullptr;
        }

        /**
         * @brief 백엔드 @p backend 가 스테이지 @p stages 의 PSO 를 만들 수 있는지입니다(정적 능력 — 장치가 기동 때 더 좁힐 수는 있다).
         * @details 쿠커가 이것으로 그 백엔드에 굽지 않을 바이너리를 고른다. 런타임이 PSO 를 거절하는 칸(`RHIShaderRequest::buildGraphicsStages` 의 `_bGeometryStage` · `_bTessellationStages`,
         *          `MaterialPSOVariantManager` 의 `_bMaterialTessellation`)과 같은 칸을 읽어 셰이더 쪽에 따로 적지 않는다. 열거 범위 밖 값이면 false 입니다.
         */
        static constexpr bool canCreatePipeline( RHIBackend backend, ShaderStageFlag stages, bool bMaterialTessellation )
        {
            const RHIBackendInfo* const pInfo = find( backend );
            if ( pInfo == nullptr )
                return false;
            const RHICapabilities& caps = pInfo->_capabilities;
            if ( EnumUtil::hasAnyFlag( stages, ShaderStageFlag::Geometry ) && caps._bGeometryStage == SW_FALSE )
                return false;
            const bool bTessellation = EnumUtil::hasAnyFlag( stages, ShaderStageFlag::Hull ) || EnumUtil::hasAnyFlag( stages, ShaderStageFlag::Domain );
            if ( bTessellation && caps._bTessellationStages == SW_FALSE )
                return false;
            return bMaterialTessellation == false || caps._bMaterialTessellation != SW_FALSE;
        }

        /** @brief 항목이 열거자마다 하나씩 열거값 순서로 있는지 확인합니다(`find` 가 열거값을 인덱스로 쓴다). */
        static constexpr bool isOrderedByBackend()
        {
            if ( SW_COUNT_OF( kArrInfo ) != kEnumCount<RHIBackend> )
                return false;
            for ( size_t index = 0; index < SW_COUNT_OF( kArrInfo ); ++index )
            {
                if ( static_cast<size_t>( kArrInfo[index]._backend ) != index )
                    return false;
            }
            return true;
        }
    };
    static_assert( RHIBackendInfoTable::isOrderedByBackend(), "Config/Engine/CookContract.json rhi_backends needs one row per RHIBackend, in enumerator order" );
} // namespace sw

namespace sw
{
    /** @brief 이 OS와 빌드의 백엔드 가용성과 정적 능력 테이블 조회입니다. 둘 다 `RHIBackendInfoTable` 을 읽습니다. */
    struct SW_API RHIAvailability
    {
        /**
         * @brief 이 플랫폼의 기본 백엔드입니다(쿠킹 표 `platform_rhi_backends` 의 `default` 필수 칸 — 표를 읽을 때 backends 안의 이름인지 본다).
         * @details 목록 차례로 기본을 정하지 않는다. 유니티 Graphics APIs 목록은 첫 줄이 기본이지만 표에 역할이 보이지 않는다.
         */
        static constexpr RHIBackend getPlatformDefaultBackend() noexcept
        {
#if defined( SW_PLATFORM_WINDOWS )
            return RHIBackend::SW_RHI_PLATFORM_DEFAULT_BACKEND_Windows;
#elif defined( SW_PLATFORM_LINUX )
            return RHIBackend::SW_RHI_PLATFORM_DEFAULT_BACKEND_Linux;
#elif defined( SW_PLATFORM_ANDROID )
            return RHIBackend::SW_RHI_PLATFORM_DEFAULT_BACKEND_Android;
#elif defined( SW_PLATFORM_WEB )
            return RHIBackend::SW_RHI_PLATFORM_DEFAULT_BACKEND_Web;
#else
    #error "Unsupported platform"
#endif
        }

// 플랫폼 백엔드 목록 X 매크로(`X( Backend )`) 둘을 열거자 배열로 펼친다. 두 함수 뒤에서 #undef 한다.
#define SW_RHI_BACKEND_ENUMERATOR_ROW( Backend ) RHIBackend::Backend,

        /** @brief 이 플랫폼에서 만들 수 있는 백엔드입니다(건너갈 순서). 원본은 `Config/Engine/CookContract.json` 의 `platform_rhi_backends` 입니다. */
        static span<const RHIBackend> getPlatformBackendOrder() noexcept
        {
#if defined( SW_PLATFORM_WINDOWS )
            static constexpr RHIBackend kArrOrder[] = { SW_RHI_BACKEND_ORDER_Windows( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#elif defined( SW_PLATFORM_LINUX )
            static constexpr RHIBackend kArrOrder[] = { SW_RHI_BACKEND_ORDER_Linux( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#elif defined( SW_PLATFORM_ANDROID )
            static constexpr RHIBackend kArrOrder[] = { SW_RHI_BACKEND_ORDER_Android( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#elif defined( SW_PLATFORM_WEB )
            static constexpr RHIBackend kArrOrder[] = { SW_RHI_BACKEND_ORDER_Web( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#else
    #error "Unsupported platform"
#endif
            return kArrOrder;
        }

        /**
         * @brief 검증 체인(`-scenario-backends=all`)이 이 플랫폼에서 묶음마다 도는 백엔드입니다(쿠킹 표 `scenario_backends` — 만들 수 있는 것의 부분집합).
         * @details 만들 수 있다고 모두 검증 체인에 드는 것은 아니다 — 골든을 갖춘 백엔드만 든다(언리얼 자동화도 플랫폼 기본 RHI 로 돌고 다른 RHI 는 따로 지정한다).
         */
        static span<const RHIBackend> getScenarioBackends() noexcept
        {
#if defined( SW_PLATFORM_WINDOWS )
            static constexpr RHIBackend kArrScenario[] = { SW_RHI_SCENARIO_BACKENDS_Windows( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#elif defined( SW_PLATFORM_LINUX )
            static constexpr RHIBackend kArrScenario[] = { SW_RHI_SCENARIO_BACKENDS_Linux( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#elif defined( SW_PLATFORM_ANDROID )
            static constexpr RHIBackend kArrScenario[] = { SW_RHI_SCENARIO_BACKENDS_Android( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#elif defined( SW_PLATFORM_WEB )
            static constexpr RHIBackend kArrScenario[] = { SW_RHI_SCENARIO_BACKENDS_Web( SW_RHI_BACKEND_ENUMERATOR_ROW ) };
#else
    #error "Unsupported platform"
#endif
            return kArrScenario;
        }
#undef SW_RHI_BACKEND_ENUMERATOR_ROW

        /** @brief 이 OS/빌드에서 해당 백엔드를 만들 수 있으면 true 입니다. */
        static bool isAvailable( RHIBackend backend ) noexcept
        {
            for ( const RHIBackend candidate : getPlatformBackendOrder() )
            {
                if ( candidate == backend )
                    return true;
            }
            return false;
        }

        /** @brief 이 OS/빌드에서 @p current 말고 건너갈 백엔드입니다(플랫폼 순서에서 처음 되는 것). 없으면 false 입니다. */
        [[nodiscard]] static bool findOtherBackend( RHIBackend current, RHIBackend& outBackend ) noexcept
        {
            for ( const RHIBackend candidate : getPlatformBackendOrder() )
            {
                if ( candidate == current )
                    continue;
                outBackend = candidate;
                return true;
            }
            return false;
        }

        /** @brief 백엔드의 정적 capability 테이블을 반환합니다. 범위 밖 값이면 기본값(컴퓨트만)입니다. */
        static RHICapabilities query( RHIBackend backend ) noexcept
        {
            const RHIBackendInfo* pInfo = RHIBackendInfoTable::find( backend );
            return pInfo != nullptr ? pInfo->_capabilities : RHICapabilities{};
        }
    };
} // namespace sw
