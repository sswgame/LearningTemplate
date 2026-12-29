/**
 * @file VulkanPhysicalDeviceCapabilities.h
 * @brief 장치 고르기와 능력 깃발이 읽는 물리 장치 속성의 값 묶음입니다. Vulkan 헤더 없이 읽혀 테스트가 가짜 값으로 판정을 본다.
 * @details 필수 항목은 docs/agents/Platform.md 의 필수 기능 표와 같다. 비트 값은 vulkan_core.h 와 같아야 한다(VulkanRHIDevice.cpp 가 static_assert 로 본다).
 *          장치 한도의 필수 값은 모두 `findMissingRequirement` 한 곳이 본다(백엔드 공통 하한은 `RHIDeviceLimits::findBelowFloor`).
 *          한도의 명세 최솟값: https://docs.vulkan.org/spec/latest/chapters/limits.html#limits-minmax
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/Core/RenderState.h"
#include "Engine/Rendering/Graphics/RHI/RHICapabilities.h"
#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @struct VulkanPhysicalDeviceCapabilities
     * @brief 물리 장치 하나의 한도 · 서브그룹 · 드라이버 값입니다(`VulkanRHIDevice::pickPhysicalDevice` · `createLogicalDevice` 가 채운다).
     */
    REFLECT( DevReflect )
    struct VulkanPhysicalDeviceCapabilities
    {
        REFLECT_BODY( DevReflect );
        static constexpr uint32 kShaderStageCompute     = 0x00000020;  ///< VK_SHADER_STAGE_COMPUTE_BIT
        static constexpr uint32 kSubgroupBasic          = 0x00000001;  ///< VK_SUBGROUP_FEATURE_BASIC_BIT
        static constexpr uint32 kSubgroupBallot         = 0x00000008;  ///< VK_SUBGROUP_FEATURE_BALLOT_BIT
        static constexpr uint32 kARMProprietaryDriverID = 9;           ///< VK_DRIVER_ID_ARM_PROPRIETARY
        static constexpr uint32 kQueueGraphics          = 0x00000001;  ///< VK_QUEUE_GRAPHICS_BIT
        static constexpr uint32 kQueueCompute           = 0x00000002;  ///< VK_QUEUE_COMPUTE_BIT
        static constexpr uint32 kQueueTransfer          = 0x00000004;  ///< VK_QUEUE_TRANSFER_BIT
        static constexpr uint32 kNoQueueFamily          = 0xFFFFFFFFu; ///< 찾는 패밀리가 없다(VK_QUEUE_FAMILY_IGNORED 와 같은 값)

        /// @brief 슬롯 세트(set 0)가 모든 단계에 보이게 선언한 저장 버퍼 수입니다(t 띠 + u 띠, `VulkanRHIDevice::createDescriptorResources`). 명세 최솟값은 4 다.
        static constexpr uint32 kMinPerStageStorageBuffers = shaderslot::kSRVSlotCount + shaderslot::kComputeBufferUAVSlotCount;
        /// @brief 파이프라인 레이아웃이 선언하는 푸시 상수 바이트입니다. 명세 최솟값 이하임을 ShaderBindingSlots.h 가 static_assert 로 본다.
        static constexpr uint32 kPushConstantBytes = shaderslot::kRootConstantBytes;
        /// @brief 슬롯 세트(set 0)의 동적 UBO 수입니다(b 띠, `VulkanRHIDevice::createDescriptorResources`).
        static constexpr uint32 kMinSetUniformBuffersDynamic = shaderslot::kConstantBufferSlotCount;
        static_assert( kMinSetUniformBuffersDynamic <= 8, "maxDescriptorSetUniformBuffersDynamic 의 명세 최솟값(8)을 넘으면 장치 고르기가 장치를 건너뛰기 시작한다" );

        uint32 _maxComputeWorkGroupInvocations{ 0 };
        uint32 _maxComputeWorkGroupSizeX{ 0 };
        uint32 _maxPerStageDescriptorStorageBuffers{ 0 };
        /// @name 슬롯 세트의 동적 UBO 한도입니다. 파이프라인 레이아웃에 update-after-bind 세트(텍스처 세트)가 함께 있어 두 한도를 모두 본다
        ///       (VUID-VkPipelineLayoutCreateInfo-descriptorType-03030 · VUID-VkPipelineLayoutCreateInfo-pSetLayouts-03038).
        /// @{
        uint32 _maxSetUniformBuffersDynamic{ 0 };                ///< VkPhysicalDeviceLimits::maxDescriptorSetUniformBuffersDynamic
        uint32 _maxSetUpdateAfterBindUniformBuffersDynamic{ 0 }; ///< VkPhysicalDeviceVulkan12Properties::maxDescriptorSetUpdateAfterBindUniformBuffersDynamic
        /// @}
        uint32 _minUniformBufferOffsetAlignment{ 0 }; ///< VkPhysicalDeviceLimits::minUniformBufferOffsetAlignment(동적 오프셋은 이 배수여야 한다)
        uint32 _maxPushConstantsSize{ 0 };
        uint32 _maxColorAttachments{ 0 };
        /// @name 텍스처 세트(set 1)의 update-after-bind 한도입니다(VkPhysicalDeviceVulkan12Properties). 두 배열이 `shaderslot::bindless` 의 칸 수만큼 선언된다.
        /// @{
        uint32 _maxPerStageUpdateAfterBindSampledImages{ 0 };
        uint32 _maxSetUpdateAfterBindSampledImages{ 0 };
        uint32 _maxPerStageUpdateAfterBindStorageImages{ 0 };
        uint32 _maxSetUpdateAfterBindStorageImages{ 0 };
        /// @}
        RHIDeviceLimits        _limits{};                         ///< 팩터리 입구가 견주는 한도(`RHICapabilities::_limits`). 큐브 한 변은 2D 한 변과 작은 쪽으로 합친다
        uint32                 _subgroupSupportedStages{ 0 };     ///< VkPhysicalDeviceVulkan11Properties::subgroupSupportedStages
        uint32                 _subgroupSupportedOperations{ 0 }; ///< VkPhysicalDeviceVulkan11Properties::subgroupSupportedOperations
        uint32                 _driverID{ 0 };                    ///< VkPhysicalDeviceVulkan12Properties::driverID
        uint8                  _bMultiDrawIndirect     : 1;       ///< VkPhysicalDeviceFeatures::multiDrawIndirect
        uint8                  _bLazilyAllocatedMemory : 1;       ///< 메모리 형식 가운데 VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT 가 있다
        [[maybe_unused]] uint8 _reserved               : 6;

        VulkanPhysicalDeviceCapabilities()
            : _bMultiDrawIndirect{ SW_FALSE }
            , _bLazilyAllocatedMemory{ SW_FALSE }
            , _reserved{ 0 }
        {
        }

        /**
         * @brief gpu_cull.hlsl 의 웨이브 갈래가 쓰는 WaveIsFirstLane(BASIC) · WaveReadLaneFirst · WaveActiveCountBits · WavePrefixCountBits(BALLOT)를 컴퓨트에서 쓸 수 있는지입니다.
         * @details 명세는 컴퓨트 큐가 있으면 COMPUTE 단계와 BASIC 만 보장하고 BALLOT 은 보장하지 않는다
         *          (https://docs.vulkan.org/refpages/latest/refpages/source/VkPhysicalDeviceSubgroupProperties.html). 없는 장치는 거절하지 않고
         *          웨이브 없는 변형(`SW_NO_WAVE_OPS`)을 쓴다(`RHICapabilities::_bWaveOperations`).
         */
        [[nodiscard]] bool hasWaveOperations() const
        {
            constexpr uint32 kWaveOperations = kSubgroupBasic | kSubgroupBallot;
            return ( _subgroupSupportedStages & kShaderStageCompute ) != 0 && ( _subgroupSupportedOperations & kWaveOperations ) == kWaveOperations;
        }

        /** @brief 필수에 못 미친 첫 항목의 이름입니다(건너뛴 이유로 로그에 싣는다). 모두 넘으면 nullptr 입니다. */
        [[nodiscard]] const utf8* findMissingRequirement() const
        {
            // 쿠커가 모든 셰이더의 그룹을 하한 이하로 막으므로, 하한을 주는 장치는 모든 셰이더를 받는다(셰이더 최댓값을 기동 때 모으지 않는다).
            constexpr uint32 kMinInvocations = RHICapabilities::kMinComputeWorkGroupInvocations;
            if ( _maxComputeWorkGroupInvocations < kMinInvocations || _maxComputeWorkGroupSizeX < kMinInvocations )
                return "maxComputeWorkGroupInvocations / maxComputeWorkGroupSize[0]";
            if ( _maxPerStageDescriptorStorageBuffers < kMinPerStageStorageBuffers )
                return "maxPerStageDescriptorStorageBuffers";
            if ( _maxSetUniformBuffersDynamic < kMinSetUniformBuffersDynamic || _maxSetUpdateAfterBindUniformBuffersDynamic < kMinSetUniformBuffersDynamic )
                return "maxDescriptorSetUniformBuffersDynamic / maxDescriptorSetUpdateAfterBindUniformBuffersDynamic";
            if ( isConstantBufferAlignmentAccepted() == false )
                return "minUniformBufferOffsetAlignment";
            if ( _maxPushConstantsSize < kPushConstantBytes )
                return "maxPushConstantsSize";
            // G버퍼(판 3)가 여섯 장을 함께 쓴다. Vulkan 의 최소 보장은 4 라 장치마다 본다(DX · GL · WebGPU 는 8 을 보장한다).
            if ( _maxColorAttachments < kMaxColorAttachments )
                return "maxColorAttachments";
            if ( _maxPerStageUpdateAfterBindSampledImages < shaderslot::bindless::kVkTextureCount || _maxSetUpdateAfterBindSampledImages < shaderslot::bindless::kVkTextureCount )
                return "maxPerStageDescriptorUpdateAfterBindSampledImages / maxDescriptorSetUpdateAfterBindSampledImages";
            if ( _maxPerStageUpdateAfterBindStorageImages < shaderslot::bindless::kVkStorageImageCount || _maxSetUpdateAfterBindStorageImages < shaderslot::bindless::kVkStorageImageCount )
                return "maxPerStageDescriptorUpdateAfterBindStorageImages / maxDescriptorSetUpdateAfterBindStorageImages";
            // groupshared 는 쿠커가 하한 이하로 막으므로(`ShaderBatchCooker`) 하한을 주는 장치는 모든 컴퓨트 셰이더를 받는다. 상수 · 구조 버퍼 · 텍스처 하한은 엔진 콘텐츠가 기대는 값이다.
            return _limits.findBelowFloor();
        }

        /**
         * @brief 간접 그리기가 직접 그리기와 비슷한 값인지입니다. Mali Job Manager 세대(G57 ~ G78)는 간접 인자를 드라이버가 CPU 쪽에서 풀어 느리다.
         * @details 세대를 알리는 값이 없어 "ARM 드라이버이고 multiDrawIndirect 가 없다" 로 대신 가른다(CSF 세대 G710 부터 multiDrawIndirect 가 있다).
         */
        [[nodiscard]] bool isFastIndirectDraw() const { return ( _driverID == kARMProprietaryDriverID && _bMultiDrawIndirect == SW_FALSE ) == false; }

        /** @brief 타일 기반 렌더러로 볼지입니다. 모바일 플랫폼(@p bMobilePlatform)이거나 지연 할당 메모리를 주는 장치(타일러만 준다)면 참입니다. */
        [[nodiscard]] bool isTileBasedRenderer( bool bMobilePlatform ) const { return bMobilePlatform || _bLazilyAllocatedMemory != SW_FALSE; }

        /**
         * @brief 복사 큐로 쓸 전송 전용 큐 패밀리(TRANSFER 만 있고 GRAPHICS · COMPUTE 가 없다)의 번호입니다. 없으면 `kNoQueueFamily` 입니다.
         * @details @p pFamilyFlags 는 패밀리마다의 VkQueueFlags 다(`vkGetPhysicalDeviceQueueFamilyProperties` 차례). 그래픽스 · 컴퓨트를 함께 내는 패밀리는 복사 엔진(DMA)이 아니라서 고르지 않는다.
         *          밉 전체 복사만 내므로 `minImageTransferGranularity` 는 보지 않는다. 오프셋 0 이고 범위가 서브리소스 전체인 복사는 어느 입도에서나 맞다(vkCmdCopyBufferToImage 명세).
         */
        [[nodiscard]] static uint32 findTransferOnlyQueueFamily( const uint32* pFamilyFlags, uint32 familyCount )
        {
            for ( uint32 family = 0; family < familyCount; ++family )
            {
                if ( ( pFamilyFlags[family] & ( kQueueGraphics | kQueueCompute | kQueueTransfer ) ) == kQueueTransfer )
                    return family;
            }
            return kNoQueueFamily;
        }

    private:
        /**
         * @brief 상수 버퍼 오프셋(링 칸 · 페이지 구간, 모두 `constant::render::kConstantBufferAlignment` 배수)을 동적 오프셋으로 받는 장치인지입니다.
         * @details 동적 오프셋은 minUniformBufferOffsetAlignment 의 배수여야 한다(VUID-vkCmdBindDescriptorSets-pDynamicOffsets-01971). 명세가 그 값을 256 이하의 2 의 거듭제곱으로 묶지만
         *          엔진 정렬이 그것을 나누는지는 장치 값으로 본다(GL 의 GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 검사와 같은 자리).
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool isConstantBufferAlignmentAccepted() const
        {
            return _minUniformBufferOffsetAlignment != 0 && constant::render::kConstantBufferAlignment % _minUniformBufferOffsetAlignment == 0;
        }
    };
} // namespace sw
