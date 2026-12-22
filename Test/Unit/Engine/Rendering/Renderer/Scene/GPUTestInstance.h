/**
 * @file GPUTestInstance.h
 * @brief GPU 장면 테스트가 함께 쓰는 인스턴스입니다(Tests 폴더라 배포에 없다).
 */
#pragma once
#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw::test
{
    struct GPUTestInstance
    {
        /** @brief 단위 행렬을 x 축 @p x 로 옮긴 인스턴스입니다. 나머지 칸은 기본값이라 케이스가 필요한 칸만 더 채운다. */
        static GPUInstance makeAt( float32 x )
        {
            GPUInstance instance{};
            instance._world     = float4x4::Identity;
            instance._world._41 = x;
            return instance;
        }
    };
} // namespace sw::test
