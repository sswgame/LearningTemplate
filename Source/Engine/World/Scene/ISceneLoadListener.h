/**
 * @file ISceneLoadListener.h
 * @brief 비동기 씬 로드와 하위 레벨 읽기의 시작 · 끝을 받는 개발 구현의 인터페이스입니다. 런타임은 때를 알리기만 하고 시간을 재지 않습니다.
 * @details 거는 대상은 `EngineDevTable::_sceneLoad` 이고 구현은 `Dev/Engine/World/Scene/SceneLoadTimeRegistry.cpp` 다.
 */
#pragma once
#include "Core/Container/string.h"

namespace sw
{
    class Scene;
    class SceneLoadQueue;
    class SceneSubLevelSubsystem;

    /**
     * @class ISceneLoadListener
     * @brief 씬 로드 하나는 시작(대기열) → 지음(대기열에서 씬으로) → 활성 → 소멸 차례로 옵니다. 버린 로드는 시작에서 끊깁니다.
     */
    class ISceneLoadListener
    {
    public:
        virtual ~ISceneLoadListener() = default;

        /** @brief @p queue 가 로드 잡을 띄웁니다. 대기열은 한 번에 하나만 돌리므로 앞에 알린 시작을 덮습니다. */
        virtual void onSceneLoadStarted( const SceneLoadQueue& queue ) = 0;
        /** @brief @p queue 의 로드가 @p scene 을 다 지었습니다. 활성으로 바꾸는 동안 같은 대기열이 다음 로드를 띄울 수 있어 여기서 시작을 씬에 옮깁니다. */
        virtual void onSceneBuilt( const SceneLoadQueue& queue, const Scene& scene ) = 0;
        /** @brief `onSceneBuilt` 로 받은 @p scene 이 활성 씬이 됐습니다. */
        virtual void onSceneActivated( const Scene& scene ) = 0;
        /** @brief @p scene 이 사라집니다. 버린 로드의 씬은 워커에서 사라질 수 있습니다. */
        virtual void onSceneDestroyed( const Scene& scene ) = 0;

        /** @brief 이름 @p name 의 하위 레벨을 읽기 시작합니다. 같은 이름을 빼고 다시 더했으면 앞의 것을 덮습니다. */
        virtual void onSubLevelLoadStarted( const SceneSubLevelSubsystem& subLevels, string_view name ) = 0;
        /** @brief 이름 @p name 의 하위 레벨을 다 지었습니다. 읽지 않고 되살린 것은 시작 없이 옵니다. */
        virtual void onSubLevelLoaded( const SceneSubLevelSubsystem& subLevels, string_view name ) = 0;
        /** @brief @p subLevels 의 하위 레벨을 모두 버립니다(씬 내리기 · 복원 앞). */
        virtual void onSubLevelsCleared( const SceneSubLevelSubsystem& subLevels ) = 0;
    };
} // namespace sw
