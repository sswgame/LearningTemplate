/**
 * @file NavMeshVisualizer.cpp
 * @brief 베이크한 내비메시의 폴리곤 테두리를 뷰포트 도형 값으로 모읍니다(`SceneNavigationSubsystem::drawDebug` 의 `NavDebugDrawFlag::kMesh`). 베이크는 `navigation.bake` 커맨드입니다.
 */
#include "pch.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizers/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 마련한 내비메시마다 폴리곤 테두리를 모읍니다. 그린 수는 그리는 쪽이 `Editor.NavMeshSegments` 로 센다.
         * @details 베이크하지 않은 씬은 그릴 메시가 없어 아무 선도 나오지 않는다 — 이 시각화는 베이크를 일으키지 않는다(`ensureNavMesh` 를 부르지 않는다).
         *          shortcut: 다시 모을지를 창 예산으로 정한다(내비메시의 판 `INavMesh::getRevision` 을 씬 서브시스템이 밖에 내지 않는다). 판을 내게 되면 그것을 입력 요약에 넣어 늦음을 없앤다.
         */
        void gatherNavMesh( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
        {
            if ( args._pObjectManager == nullptr )
                return;
            // 내비메시는 베이크할 때만 바뀌고 큰 메시는 테두리가 수만 개다 — 프레임마다 다시 내지 않고 창 예산이 찬 동안 지난 선을 다시 쓴다(베이크 결과가 한 창 늦게 보일 수 있다).
            // 씬(매니저)이 바뀌면 바로 다시 모은다. 그린 선 수(`Editor.NavMeshSegments`)는 다시 쓴 선도 그리는 쪽이 그대로 센다.
            if ( outDrawList.tryReuseGathered( static_cast<uint64>( reinterpret_cast<uintptr_t>( args._pObjectManager ) ) ) )
                return;
            const SceneNavigationSubsystem& navigation = static_cast<const GameObjectManager*>( args._pObjectManager )->getSubsystem<SceneNavigationSubsystem>();
            EditorVisualizerLineSink        sink{ outDrawList, EditorVisualizerStatSlot::NavMesh };
            navigation.drawDebug( sink, NavDebugDrawFlag::kMesh );
        }
    } // namespace

    SW_EDITOR_VISUALIZER_GATHER( NavMesh, "navmesh", 120, SW_EDITOR_ICON_NAME( "Navigation" ), SW_LOCKEYREF( "EdVisualizer", "NavMeshLabel" ), SW_LOCKEYREF( "EdVisualizer", "NavMeshTip" ),
                                 false, &gatherNavMesh );
} // namespace sw::editor
