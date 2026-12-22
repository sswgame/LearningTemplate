/**
 * @file VulkanRHIRequiredVersion.h
 * @brief Vulkan 백엔드가 요구하는 API 버전의 인코딩과 비교입니다. 버전 값은 RHIConstants.h 의 `constant::render::kVulkanRequiredMajor` 와 `kVulkanRequiredMinor` 입니다.
 * @details Vulkan 헤더 없이 읽히도록 버전 번호를 `VK_MAKE_API_VERSION( 0, major, minor, 0 )` 과 같은 비트 배치로 직접 만듭니다
 *          (디바이스 선택과 테스트가 이 헤더를 씁니다). 셰이더 컴파일러는 버전 값만 읽으므로 RHIConstants.h 만 봅니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Graphics/RHI/RHIConstants.h"

namespace sw
{
    /**
     * @struct VulkanRHIRequiredVersion
     * @brief 디바이스가 넘어야 하는 최소 API 버전(`constant::render::kVulkanRequiredMajor`.`kVulkanRequiredMinor`)을 API 버전 번호로 다룹니다.
     * @details 쿠킹된 SPIR-V 버전은 같은 값의 쿠킹 타깃이 정합니다(vulkan1.2 → SPIR-V 1.5). 그보다 낮은 디바이스는 그 버전의 모듈을 받지 못하므로 셰이더 전부가
     *          무효입니다. 그래서 물리 디바이스 선택이 이 버전에 못 미치는 디바이스를 건너뜁니다. 이 타깃의 HLSL `discard` 는 OpKill 이라
     *          확장 기능을 요구하지 않습니다(셰이더가 미분 읽기 뒤에 버린다 — binding.hlsli 8-1 절).
     */
    struct VulkanRHIRequiredVersion
    {
        /** @brief `VK_MAKE_API_VERSION( 0, major, minor, 0 )` 과 같은 값입니다. */
        static constexpr uint32 makeAPIVersion( uint32 major, uint32 minor ) { return ( major << 22u ) | ( minor << 12u ); }

        /** @brief 요구 버전을 API 버전 번호로 나타낸 값입니다(`VkApplicationInfo::apiVersion`). */
        static constexpr uint32 getRequiredAPIVersion() { return makeAPIVersion( constant::render::kVulkanRequiredMajor, constant::render::kVulkanRequiredMinor ); }

        /** @brief API 버전 번호에서 맨 위 변형(variant) 3비트를 뺀 나머지 비트입니다. */
        static constexpr uint32 kVersionBitsMask = 0x1FFFFFFFu;

        /** @brief 디바이스가 보고한 API 버전(`VkPhysicalDeviceProperties::apiVersion`)이 요구 버전 이상이면 true 입니다. 맨 위 변형(variant) 3비트는 보지 않습니다. */
        static constexpr bool isAPIVersionSupported( uint32 apiVersion ) { return ( apiVersion & kVersionBitsMask ) >= getRequiredAPIVersion(); }
    };
} // namespace sw
