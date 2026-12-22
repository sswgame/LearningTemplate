#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/Rendering/Renderer/Scene/GPUSceneSnapshot.h"

namespace sw::test
{
    /** @brief 테스트가 손으로 짓는 메시 배치입니다. */
    struct GPUTestBatch
    {
        /** @brief 차례 구간 [@p base, @p base + @p count) 의 배치입니다(가시 구간도 같다). */
        static GPUMeshBatch make( uint32 base, uint32 count, uint32 lodLevelCount = 0u )
        {
            GPUMeshBatch batch{};
            batch._instanceBase    = base;
            batch._instanceCount   = count;
            batch._visibleBase     = base;
            batch._visibleCapacity = count;
            batch._lodLevelCount   = lodLevelCount;
            return batch;
        }
    };
} // namespace sw::test
