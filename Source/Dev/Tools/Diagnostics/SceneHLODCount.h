/**
 * @file SceneHLODCount.h
 * @brief 스트리밍 격자의 HLOD 대리 수입니다. 감시 값(`Scene.HLODCount` · `Scene.HLODShownCount`)과 개발 명령 `world.streamqueue` 가 같은 셈을 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    /** @brief 격자 하나의 HLOD 대리 수입니다. */
    struct SceneHLODCount
    {
        uint32 _total{ 0 }; ///< 대리가 있는 조각 수
        uint32 _shown{ 0 }; ///< 지금 켜진(조각이 올라 있지 않아 대신 그리는) 대리 수. 레이어가 꺼져 대리가 없는 조각은 세지 않는다

        [[nodiscard]] static SceneHLODCount count( const SceneStreamingSubsystem::Grid& grid );
    };
} // namespace sw
