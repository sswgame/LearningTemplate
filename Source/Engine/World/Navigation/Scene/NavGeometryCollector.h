/**
 * @file NavGeometryCollector.h
 * @brief 씬에서 내비메시 베이크 입력(삼각형 · 충돌 모양)을 모으고 베이크 경계를 정합니다.
 * @details 런타임 베이크(`SceneNavigationSubsystem`)와 쿠킹(`SceneNavigationCooker`)이 같은 함수를 지나므로 두 길의 입력 해시가 같습니다.
 *          어떤 오브젝트를 넣고 뺄지(수정자 · 제외 태그 · 움직이는 계층)와 메시 · 강체를 읽는 법이 바뀔 때만 이 파일이 바뀝니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/AABB.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct NavMeshSettings;
    struct WorldOrigin;
    class SceneIterationKey;

    class GameObjectManager;
    class NavMeshGeometry;
    class NavMeshSurfaceComponent;

    /** @brief 기하 모으기가 아직 읽는 중인 메시를 어떻게 하는가입니다(`NavGeometryCollector::collectGeometry`). */
    ENUM()
    enum class NavPendingMeshPolicy : uint8
    {
        Wait = 0, ///< 그 자리에서 읽는다 — 결과를 곧바로 쓰는 쿠킹 · 도구(`SceneNavigationSubsystem::ensureNavMesh` · `flushTileBakes`)
        Defer,    ///< 기다리지 않고 센다 — 부르는 쪽이 다음 갱신에 다시 모은다(런타임 갱신, 게임 스레드가 디스크를 기다리지 않는다)
    };

    /** @class NavGeometryCollector @brief 파일 머리말 참고. 상태가 없는 정적 함수 묶음입니다. */
    REFLECT( DevReflect )
    class SW_API NavGeometryCollector
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @brief 씬의 베이크 기하를 모읍니다 — 표면의 규칙(파일 `NavMeshSurfaceComponent.h` 머리말). 표면이 없으면 기본 규칙(메시 + Static 강체)입니다.
         * @details 오브젝트의 컴포넌트가 기하를 대신 내면(`INavGeometrySource`) 그것만 씁니다. 여럿이면 컴포넌트 차례의 첫 소스입니다.
         *          메시 컴포넌트의 메시를 아직 읽는 중이면 @p arrival 이 정한다 — `Wait` 는 그 자리에서 읽고, `Defer` 는 넣지 않고 센다(기하가 덜 모였다).
         *          읽지 못한 메시(로드 실패)는 두 방식 모두 넣지 않는다 — 그리지 않는 메시는 걷는 면도 아니다.
         *          정점을 옮기는 일은 여기서 하지 않고 줄에 세운다 — 부르는 쪽이 기하를 쓰기 전에 `NavMeshGeometry::resolveQueuedInputs` 를 부르거나(워커에서 불러도 된다) `NavMeshState::TileBaker::setGeometry` 에 넘긴다.
         * @return `Defer` 에서 아직 읽는 중이라 넣지 못한 메시 수입니다. 0 이 아니면 기하가 덜 모였으므로 부르는 쪽이 쓰지 않고 다음 갱신에 다시 모은다. `Wait` 는 늘 0 입니다.
         */
        [[nodiscard]] static uint32 collectGeometry( const SceneIterationKey& key, GameObjectManager& manager, const NavMeshSurfaceComponent* pSurface, const NavMeshSettings& settings,
                                                     NavPendingMeshPolicy arrival, NavMeshGeometry& outGeometry );
        /** @brief 표면의 경계 상자(절대 자리)입니다. 표면이 없거나 상자를 정하지 않았으면 빈 값입니다. 표면을 읽으므로 게임 스레드에서만 부릅니다. */
        static optional<AABB> findSurfaceBounds( const NavMeshSurfaceComponent* pSurface, const WorldOrigin& origin );
        /** @brief 베이크 경계 — 표면의 상자 @p surfaceBounds(`findSurfaceBounds`, 있으면)와 기하 경계의 겹침입니다. 아무 스레드에서 불러도 됩니다. */
        static AABB computeBakeBounds( const optional<AABB>& surfaceBounds, const NavMeshGeometry& geometry );

    private:
        /** @brief 기하 경계를 표면 상자로 자릅니다. 둘이 겹치지 않으면 표면 상자입니다. */
        FUNCTION( TestCallable )
        static AABB clipToSurfaceBox( const AABB& geometryBounds, const AABB& surfaceBox );
    };
} // namespace sw
