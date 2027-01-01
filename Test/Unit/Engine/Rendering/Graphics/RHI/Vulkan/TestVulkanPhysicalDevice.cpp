/**
 * @file TestVulkanPhysicalDevice.cpp
 * @brief GPU 없이 보는 Vulkan 물리 디바이스 선택 — 요구 판 · 선호 순위 · 하한 능력 · 전송 전용 큐 패밀리입니다.
 * @details Vulkan 백엔드를 짓는 구성에서만 짓는다(폴더 규칙, `Source/Engine/CMakeLists.txt`). 꺼진 백엔드의 형식은 리플렉션 정보가 없어 비공개 함수를 부를 수 없다.
 */
#include "pch.h"

#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanPhysicalDeviceCapabilities.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanPhysicalDeviceRank.h"
#include "Engine/Rendering/Graphics/RHI/Vulkan/VulkanRHIRequiredVersion.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestVulkanPhysicalDevice )

using namespace sw;

namespace
{
    /** @struct VulkanPhysicalDeviceCapabilitiesTestAccess @brief `VulkanPhysicalDeviceCapabilities` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct VulkanPhysicalDeviceCapabilitiesTestAccess
    {
        static constexpr const utf8* kIsConstantBufferAlignmentAccepted = "isConstantBufferAlignmentAccepted";

        static bool isConstantBufferAlignmentAccepted( const VulkanPhysicalDeviceCapabilities& self ) { return test::ReflectedMethod<bool()>::call( self, kIsConstantBufferAlignmentAccepted ); }
    };

    /** @brief 하한을 딱 넘는 가짜 물리 장치 값입니다(데스크톱 GPU 처럼 ARM 드라이버가 아니고 지연 할당 메모리가 없다). */
    VulkanPhysicalDeviceCapabilities makeFloorCapabilities()
    {
        using Capabilities = VulkanPhysicalDeviceCapabilities;
        Capabilities capabilities;
        capabilities._maxComputeWorkGroupInvocations             = RHICapabilities::kMinComputeWorkGroupInvocations;
        capabilities._maxComputeWorkGroupSizeX                   = RHICapabilities::kMinComputeWorkGroupInvocations;
        capabilities._maxPerStageDescriptorStorageBuffers        = Capabilities::kMinPerStageStorageBuffers;
        capabilities._maxSetUniformBuffersDynamic                = Capabilities::kMinSetUniformBuffersDynamic;
        capabilities._maxSetUpdateAfterBindUniformBuffersDynamic = Capabilities::kMinSetUniformBuffersDynamic;
        capabilities._minUniformBufferOffsetAlignment            = constant::render::kConstantBufferAlignment; // 명세 상한 256
        capabilities._maxPushConstantsSize                       = Capabilities::kPushConstantBytes;
        capabilities._maxColorAttachments                        = kMaxColorAttachments;
        capabilities._maxPerStageUpdateAfterBindSampledImages    = shaderslot::bindless::kVkTextureCount;
        capabilities._maxSetUpdateAfterBindSampledImages         = shaderslot::bindless::kVkTextureCount;
        capabilities._maxPerStageUpdateAfterBindStorageImages    = shaderslot::bindless::kVkStorageImageCount;
        capabilities._maxSetUpdateAfterBindStorageImages         = shaderslot::bindless::kVkStorageImageCount;
        capabilities._limits                                     = RHIDeviceLimits{}; // 기본값이 하한이다
        capabilities._subgroupSupportedStages                    = Capabilities::kShaderStageCompute;
        capabilities._subgroupSupportedOperations                = Capabilities::kSubgroupBasic | Capabilities::kSubgroupBallot;
        capabilities._driverID                                   = 1; // VK_DRIVER_ID_AMD_PROPRIETARY
        capabilities._bMultiDrawIndirect                         = SW_TRUE;
        return capabilities;
    }
} // namespace

/**
 * @brief [VulkanAPIVersionTest] 물리 디바이스 선택이 요구 판(셰이더 쿠킹 타깃) 미만의 디바이스를 거른다
 * @details 셰이더는 vulkan1.2 타깃(SPIR-V 1.5)으로 쿠킹한다. 1.1 디바이스는 SPIR-V 1.3 까지만 받으므로 그 디바이스를 고르면 셰이더 모듈 전부가 무효다.
 *          맨 위 변형 비트는 판 비교에 넣지 않는다. 요구 판이 1.2 인 것도 본다 — Android 기기 다수와 dzn 이 1.2 라 올리면 그 기기를 잃는다
 *          (올리려면 이 줄과 RHIConstants.h 의 까닭을 함께 고친다).
 */
SW_TEST_CASE( VulkanAPIVersionTest, DeviceBelowTheShaderTargetIsRejected )
{
    using constant::render::kVulkanRequiredMajor;
    using constant::render::kVulkanRequiredMinor;
    SW_REQUIRE_TRUE( kVulkanRequiredMinor > 0u );

    const uint32 belowWithPatch = VulkanRHIRequiredVersion::makeAPIVersion( kVulkanRequiredMajor, kVulkanRequiredMinor - 1u ) | 0xFFFu;
    SW_EXPECT_FALSE( VulkanRHIRequiredVersion::isAPIVersionSupported( belowWithPatch ) );
    SW_EXPECT_FALSE( VulkanRHIRequiredVersion::isAPIVersionSupported( belowWithPatch | ( 1u << 29u ) ) );
    SW_EXPECT_TRUE( VulkanRHIRequiredVersion::isAPIVersionSupported( VulkanRHIRequiredVersion::makeAPIVersion( kVulkanRequiredMajor, kVulkanRequiredMinor ) ) );
    SW_EXPECT_TRUE( VulkanRHIRequiredVersion::isAPIVersionSupported( VulkanRHIRequiredVersion::makeAPIVersion( kVulkanRequiredMajor, kVulkanRequiredMinor + 1u ) ) );
    SW_EXPECT_EQUAL( 2u, kVulkanRequiredMinor );
}

/**
 * @brief [VulkanPhysicalDeviceRankTest] 선호 종류가 먼저이고 CPU 구현은 늘 마지막이다 — 외장 GPU 가 없어도 내장 GPU 가 lavapipe 보다 앞선다
 * @details 예전에는 선호 종류만 앞으로 옮기고 나머지는 열거 순서라, lavapipe 가 먼저 열거되는 내장 GPU 머신이 소프트웨어로 그렸다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceRankTest, CPUIsAlwaysLast )
{
    using Rank = VulkanPhysicalDeviceRank;
    for ( const bool bPreferMinimumPower : { false, true } )
    {
        for ( const uint32 type : { Rank::kOther, Rank::kIntegratedGPU, Rank::kDiscreteGPU, Rank::kVirtualGPU } )
        {
            SW_EXPECT_TRUE( Rank::compute( type, bPreferMinimumPower ) < Rank::compute( Rank::kCPU, bPreferMinimumPower ) );
        }
    }
    SW_EXPECT_TRUE( Rank::compute( Rank::kDiscreteGPU, false ) < Rank::compute( Rank::kIntegratedGPU, false ) );
    SW_EXPECT_TRUE( Rank::compute( Rank::kIntegratedGPU, true ) < Rank::compute( Rank::kDiscreteGPU, true ) );
    SW_EXPECT_TRUE( Rank::compute( Rank::kIntegratedGPU, false ) < Rank::compute( Rank::kVirtualGPU, false ) );
}

/**
 * @brief [VulkanPhysicalDeviceCapabilitiesTest] 하한을 딱 넘는 장치는 받고, 항목 하나라도 모자라면 그 항목 이름으로 거절한다
 * @details 변이: 그룹 크기 · 저장 버퍼 · groupshared 중 하나를 판정에서 빼면 그 줄이 진다. 서브그룹이 모자란 장치는 받고 웨이브 능력만 끈다
 *          (컬링이 `SW_NO_WAVE_OPS` 변형을 쓴다) — BALLOT · 컴퓨트 단계 비트를 판정에서 빼면 아래 hasWaveOperations 줄이 진다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceCapabilitiesTest, RejectsDeviceBelowFloor )
{
    using Capabilities = VulkanPhysicalDeviceCapabilities;
    SW_EXPECT_TRUE( makeFloorCapabilities().findMissingRequirement() == nullptr );

    Capabilities capabilities                    = makeFloorCapabilities();
    capabilities._maxComputeWorkGroupInvocations = 128; // 명세 최솟값
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    capabilities                           = makeFloorCapabilities();
    capabilities._maxComputeWorkGroupSizeX = 128;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    capabilities                                      = makeFloorCapabilities();
    capabilities._maxPerStageDescriptorStorageBuffers = Capabilities::kMinPerStageStorageBuffers - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    // 상수 칸은 동적 UBO 다. 세트당 동적 UBO 수가 b 칸 수보다 적거나, 엔진 정렬(256)이 장치 정렬의 배수가 아니면 동적 오프셋을 걸 수 없다.
    capabilities                              = makeFloorCapabilities();
    capabilities._maxSetUniformBuffersDynamic = Capabilities::kMinSetUniformBuffersDynamic - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                             = makeFloorCapabilities();
    capabilities._maxSetUpdateAfterBindUniformBuffersDynamic = Capabilities::kMinSetUniformBuffersDynamic - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    capabilities                                  = makeFloorCapabilities();
    capabilities._minUniformBufferOffsetAlignment = 16; // 데스크톱 GPU 흔한 값 — 256 을 나눈다
    SW_EXPECT_TRUE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() == nullptr );
    capabilities._minUniformBufferOffsetAlignment = 512;
    SW_EXPECT_FALSE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities._minUniformBufferOffsetAlignment = 96; // 256 을 나누지 않는다
    SW_EXPECT_FALSE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );
    capabilities._minUniformBufferOffsetAlignment = 0; // 질의하지 않은 값
    SW_EXPECT_FALSE( VulkanPhysicalDeviceCapabilitiesTestAccess::isConstantBufferAlignmentAccepted( capabilities ) );

    capabilities                                      = makeFloorCapabilities();
    capabilities._limits._maxComputeSharedMemoryBytes = RHIDeviceLimits::kMinComputeSharedMemoryBytes - 4; // 쿠커가 허락한 groupshared 를 다 받지 못한다
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    // 한도 표로 모은 항목들(푸시 상수 · MRT · 텍스처 세트 · 상수 · 구조 버퍼 · 텍스처 크기)도 하나씩 모자라면 거절한다.
    capabilities                       = makeFloorCapabilities();
    capabilities._maxPushConstantsSize = Capabilities::kPushConstantBytes - 4;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                      = makeFloorCapabilities();
    capabilities._maxColorAttachments = 4; // 명세 최솟값
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                     = makeFloorCapabilities();
    capabilities._maxSetUpdateAfterBindStorageImages = shaderslot::bindless::kVkStorageImageCount - 1;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                 = makeFloorCapabilities();
    capabilities._limits._maxConstantBufferBytes = RHIDeviceLimits::kMinConstantBufferBytes - 256;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                = makeFloorCapabilities();
    capabilities._limits._maxStorageBufferBytes = RHIDeviceLimits::kMinStorageBufferBytes - 4;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );
    capabilities                                = makeFloorCapabilities();
    capabilities._limits._maxTextureDimension2D = RHIDeviceLimits::kMinTextureDimension2D / 2;
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() != nullptr );

    SW_EXPECT_TRUE( makeFloorCapabilities().hasWaveOperations() );

    capabilities                              = makeFloorCapabilities();
    capabilities._subgroupSupportedOperations = Capabilities::kSubgroupBasic; // 명세가 보장하는 것만
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() == nullptr );
    SW_EXPECT_FALSE( capabilities.hasWaveOperations() );

    capabilities                          = makeFloorCapabilities();
    capabilities._subgroupSupportedStages = 0x00000010; // VK_SHADER_STAGE_FRAGMENT_BIT 만
    SW_EXPECT_TRUE( capabilities.findMissingRequirement() == nullptr );
    SW_EXPECT_FALSE( capabilities.hasWaveOperations() );
}

/**
 * @brief [VulkanPhysicalDeviceCapabilitiesTest] Mali Job Manager(ARM 드라이버 · multiDrawIndirect 없음)만 간접 그리기가 느리고, 타일러는 모바일이거나 지연 할당 메모리가 있을 때다
 * @details 변이: ARM 드라이버를 모두 느리게 보면 CSF 세대(멀티 드로우 있음) 줄이, 지연 할당을 보지 않으면 데스크톱 타일러 줄이 진다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceCapabilitiesTest, ClassifiesMobileGPUTraits )
{
    using Capabilities        = VulkanPhysicalDeviceCapabilities;
    Capabilities capabilities = makeFloorCapabilities();
    SW_EXPECT_TRUE( capabilities.isFastIndirectDraw() );
    SW_EXPECT_FALSE( capabilities.isTileBasedRenderer( false ) );
    SW_EXPECT_TRUE( capabilities.isTileBasedRenderer( true ) );

    capabilities._driverID = Capabilities::kARMProprietaryDriverID;
    SW_EXPECT_TRUE( capabilities.isFastIndirectDraw() ); // CSF 세대
    capabilities._bMultiDrawIndirect = SW_FALSE;
    SW_EXPECT_FALSE( capabilities.isFastIndirectDraw() ); // Job Manager 세대

    capabilities._driverID = 1;
    SW_EXPECT_TRUE( capabilities.isFastIndirectDraw() ); // 다른 드라이버는 멀티 드로우가 없어도 간접 그리기가 느리지 않다

    capabilities._bLazilyAllocatedMemory = SW_TRUE;
    SW_EXPECT_TRUE( capabilities.isTileBasedRenderer( false ) );
}

/**
 * @brief [VulkanPhysicalDeviceCapabilitiesTest] 복사 큐는 TRANSFER 만 있는 패밀리에서 고른다. 그래픽스 · 컴퓨트를 함께 내는 패밀리는 고르지 않고, 없으면 `kNoQueueFamily` 다
 * @details 데스크톱 NVIDIA · AMD 는 전송 전용 패밀리가 있고, 대부분의 모바일 GPU 는 없다. 변이: TRANSFER 비트만 보면 그래픽스 패밀리(0)를 고른다.
 */
SW_TEST_CASE( VulkanPhysicalDeviceCapabilitiesTest, PicksTransferOnlyQueueFamily )
{
    using Capabilities         = VulkanPhysicalDeviceCapabilities;
    constexpr uint32 kGraphics = Capabilities::kQueueGraphics | Capabilities::kQueueCompute | Capabilities::kQueueTransfer;
    constexpr uint32 kCompute  = Capabilities::kQueueCompute | Capabilities::kQueueTransfer;
    constexpr uint32 kSparse   = 0x00000008; // VK_QUEUE_SPARSE_BINDING_BIT — 전송 전용 패밀리가 함께 낼 수 있다

    const uint32 arrDesktop[] = { kGraphics, kCompute, Capabilities::kQueueTransfer | kSparse };
    SW_EXPECT_EQUAL( 2u, Capabilities::findTransferOnlyQueueFamily( arrDesktop, static_cast<uint32>( SW_COUNT_OF( arrDesktop ) ) ) );

    const uint32 arrMobile[] = { kGraphics, kCompute };
    SW_EXPECT_EQUAL( Capabilities::kNoQueueFamily, Capabilities::findTransferOnlyQueueFamily( arrMobile, static_cast<uint32>( SW_COUNT_OF( arrMobile ) ) ) );
    SW_EXPECT_EQUAL( Capabilities::kNoQueueFamily, Capabilities::findTransferOnlyQueueFamily( nullptr, 0 ) );
}

SW_TEST_FILE_END()
