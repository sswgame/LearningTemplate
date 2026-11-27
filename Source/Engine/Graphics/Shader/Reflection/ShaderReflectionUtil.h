/**
 * @file ShaderReflectionUtil.h
 * @brief ShaderReflectionData 포맷별 TU 가 함께 쓰는 선언입니다.
 */
#pragma once
#include "Engine/Graphics/RHI/RHIDeviceFeatureTable.h"
#include "Engine/Graphics/Shader/Reflection/ShaderReflectionData.h"

namespace sw
{
    enum class ShaderTargetFormat : uint8;

    /** @brief 백엔드별 셰이더 리플렉션입니다. */
    struct ShaderReflectionUtil
    {
        [[nodiscard]] static expected<ShaderReflectionData> reflectSPIRV( const vector<uint8>& bytecode );
        /**
         * @brief SPIR-V 모듈이 요구하는 장치 기능 비트입니다(`RHIDeviceFeature`). 모듈이 아니면(크기 · 매직) 0 입니다.
         * @details 두 가지를 본다. (1) OpCapability 를 Vulkan 명세 부록 "SPIR-V Capabilities" 표의 기능으로 옮긴다. 장치 기능이 없는 capability(Shader · ImageQuery …)는 비트가 없다.
         *          (2) 저장 자원 쓰기 · 원자 연산(StorageBuffer · BufferBlock 버퍼로 가는 OpStore · OpAtomic*, 스토리지 이미지의 OpImageWrite · OpImageTexelPointer 원자)이 있으면
         *          진입점의 실행 모델로 `VertexPipelineStores`(정점 · 테셀레이션 · 지오메트리) · `FragmentStores` 를 요구한다. 명령 형식(낱말 수 << 16 | 연산)만으로 훑어 새 의존이 없다.
         *          한계: 함수 인자로 넘긴 포인터(OpFunctionParameter)는 따라가지 않는다 — DXC 는 모두 인라인한다. 명세는 쓰지 않아도 NonWritable 장식이 없는 저장 변수를 쓰는
         *          단계까지 그 기능을 요구한다(VkPhysicalDeviceFeatures). 여기서는 실제 쓰기만 본다.
         */
        [[nodiscard]] static RHIDeviceFeatureMask findSPIRVDeviceFeatures( const vector<uint8>& bytecode );

#if defined( SW_PLATFORM_WINDOWS )
        [[nodiscard]] static expected<ShaderReflectionData> reflectDx( const vector<uint8>& bytecode, ShaderTargetFormat targetFormat );
#endif
    };
} // namespace sw
