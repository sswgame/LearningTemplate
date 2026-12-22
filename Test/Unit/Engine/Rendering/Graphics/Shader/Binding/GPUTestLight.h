/**
 * @file GPUTestLight.h
 * @brief 라이트 버퍼 원소(`GPULight`)를 만드는 테스트 도우미입니다(Tests 폴더라 배포에 없다).
 * @details 색은 흰색이다. 케이스는 필요한 칸만 더 고친다.
 */
#pragma once
#include "Engine/Rendering/Graphics/Shader/Binding/GPULight.h"

namespace sw::test
{
    struct GPUTestLight
    {
        /** @brief 점광 원소입니다(위치 · 반경 · 세기 · 종류). */
        static GPULight makePoint( const float3& position, float32 radius, float32 intensity = 1.0f )
        {
            GPULight light{};
            light._positionRadius = float4{ position._x, position._y, position._z, radius };
            light._colorIntensity = float4{ 1.0f, 1.0f, 1.0f, intensity };
            light._directionType  = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( shaderslot::kLightTypePoint ) };
            return light;
        }

        /** @brief 방향광 원소입니다(빛이 나아가는 방향 · 세기 · 종류). */
        static GPULight makeDirectional( const float3& direction, float32 intensity = 1.0f )
        {
            GPULight light{};
            light._colorIntensity = float4{ 1.0f, 1.0f, 1.0f, intensity };
            light._directionType  = float4{ direction._x, direction._y, direction._z, static_cast<float32>( shaderslot::kLightTypeDirectional ) };
            return light;
        }
    };
} // namespace sw::test
