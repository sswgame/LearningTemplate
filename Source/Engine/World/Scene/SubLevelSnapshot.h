/**
 * @file SubLevelSnapshot.h
 * @brief 런타임 하위 레벨(`SceneSubLevelSubsystem`)의 값 형식입니다. 씬의 조립 기록(`Scene::AssemblySnapshot`)이 값으로 들어 따로 둔다 — 서비스 헤더는 `Scene.h` 를 포함한다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 하위 레벨 하나의 단계입니다. 개발 명령 `scene.sublevel` 은 열거자 이름으로 알린다. */
    ENUM()
    enum class SubLevelState : uint8
    {
        Loading,  ///< 더하기를 받았다 — 워커가 씬 문서를 읽는 중이다
        Queued,   ///< 지을 씬 오브젝트가 있다 — 다음 갱신이 앵커를 세우고 짓기 시작한다
        Building, ///< 씬 오브젝트 단위로 짓는 중이다(지은 오브젝트는 아직 드러나지 않았다)
        Loaded,   ///< 다 지어 드러났다
        Failed,   ///< 짓지 못했다(오류를 남겼다) — 지은 것을 내렸고 다시 시도하지 않는다
        Removing, ///< 빼기를 받았다 — 다음 갱신이 내리고 목록에서 지운다
    };

    /** @brief 읽은 하위 레벨을 언제 짓기 시작하는지입니다. */
    ENUM()
    enum class SubLevelBuildStart : uint8
    {
        WhenRead,  ///< 다 읽은 갱신
        OnRelease, ///< `SceneSubLevelSubsystem::releaseBuild` 뒤 — 다른 프로세스가 다 읽기를 기다렸다가 함께 짓는다(그동안 `Queued`)
    };

    /** @brief 하위 레벨을 놓을 자리입니다(앵커의 절대 위치는 월드 원점과 무관, `Scene::getWorldOrigin` · 오일러 회전은 `SceneComponent::setLocalRotation` 과 같은 규칙, 라디안). */
    REFLECT()
    struct SubLevelPlacement
    {
        REFLECT_BODY();
        PROPERTY()
        float3 _position{};
        PROPERTY( Units = rad )
        float3 _rotation{};

        /** @brief 자리 · 회전이 모두 유한하면 true 입니다. 하위 레벨을 받는 길(`SceneSubLevelSubsystem::addSubLevel` · 세이브 읽기)이 이것으로 거른다. */
        [[nodiscard]] bool isFinite() const { return _position.isFinite() && _rotation.isFinite(); }
    };

    /** @brief 플레이 종료 복원이 들고 있는 하위 레벨 목록입니다(`SceneSubLevelSubsystem::captureState`). */
    struct SubLevelSnapshot
    {
        /** @brief 플레이 종료 복원이 들고 있는 하위 레벨 하나입니다(다 지은 것만 — 오브젝트는 같은 id 로 돌아온다). */
        struct Entry
        {
            string            _name;
            string            _scenePath;
            SubLevelPlacement _placement{};
            uint64            _anchorObjectID{ 0 };
            vector<uint64>    _listObjectID;
        };

        vector<Entry> _listSubLevel;
    };
} // namespace sw
