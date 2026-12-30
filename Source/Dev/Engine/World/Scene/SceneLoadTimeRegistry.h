/**
 * @file SceneLoadTimeRegistry.h
 * @brief 비동기 씬 로드와 하위 레벨 읽기에 걸린 시간입니다. 디버그 HUD 의 `levels` 섹션이 읽습니다.
 * @details 재는 것은 `EngineDevTable::_sceneLoad` 에 건 구현이다(.cpp). 검사가 꺼진 구성(`SW_DO_CHECKS` 없음)에서는 걸지 않아 늘 비어 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Time/Duration.h"

namespace sw
{
    class Scene;
    class SceneSubLevelSubsystem;

    /**
     * @struct SceneLoadTimeRegistry
     * @brief 끝난 로드의 걸린 시간을 찾습니다. 비동기 로드로 서지 않았거나 아직 끝나지 않았으면 비어 있습니다.
     */
    struct SW_DEV_ENGINE_API SceneLoadTimeRegistry
    {
        /** @brief 로드 요청부터 @p scene 이 활성 씬이 될 때까지입니다. */
        [[nodiscard]] static optional<Duration> findSceneLoadDuration( const Scene& scene );
        /** @brief @p subLevels 의 하위 레벨 @p name 을 읽기 시작해서 다 지을 때까지입니다. */
        [[nodiscard]] static optional<Duration> findSubLevelLoadDuration( const SceneSubLevelSubsystem& subLevels, string_view name );
    };
} // namespace sw
