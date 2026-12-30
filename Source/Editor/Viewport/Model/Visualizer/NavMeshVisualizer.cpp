/**
 * @file NavMeshVisualizer.cpp
 * @brief 베이크한 내비메시의 폴리곤 테두리를 뷰포트 도형 값으로 모읍니다(`NavDebugViewSubsystem::drawLines` 의 `NavDebugDrawFlag::Mesh`). 베이크는 `navigation.bake` 커맨드입니다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Hash/Hash.h"
#include "Core/String/Name/hashed_string.h"

#include "Dev/Engine/World/Navigation/NavDebugViewSubsystem.h"

#include "Editor/Viewport/EditorViewportVisualizer.h"
#include "Editor/Viewport/Model/Visualizer/EditorVisualizerDrawList.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    namespace
    {
        /**
         * @brief 테두리 선을 정하는 입력의 요약입니다 — 씬(매니저)과, 마련한 내비메시마다 에이전트 종류 · 개체 · 판(`INavMesh::getRevision`).
         * @details 판은 타일 끼우기 · 링크 막기마다 오른다. 다시 베이크(`rebakeAllNavMeshes`)는 내비메시를 새로 만들어 판이 처음부터 다시 오르므로 개체 주소를 함께 넣는다.
         *          새 내비메시가 같은 주소 · 같은 판으로 서면 요약이 같다 — 그때도 창 예산이 다시 차면 새로 모으므로 늦음은 창 하나가 상한이다.
         *          폴리곤 수(`getPolygonCount`)는 넣지 않는다 — 부를 때마다 타일을 모두 훑어 프레임마다 읽을 값이 아니다.
         */
        uint64 computeInputDigest( const GameObjectManager& manager, const SceneNavigationSubsystem& navigation )
        {
            vector<hashed_string> listAgentType; // 마련한 종류는 한두 개다
            navigation.collectBakedAgentTypes( listAgentType );
            Hasher digest;
            digest.add( static_cast<uint64>( reinterpret_cast<uintptr_t>( &manager ) ) );
            for ( const hashed_string& agentType : listAgentType )
            {
                const INavMesh* const pNavMesh = navigation.findNavMesh( agentType ); // 방금 모은 종류라 있다
                digest.add( agentType ).add( static_cast<uint64>( reinterpret_cast<uintptr_t>( pNavMesh ) ) ).add( pNavMesh->getRevision() );
            }
            return digest.finish();
        }

        /**
         * @brief 마련한 내비메시마다 폴리곤 테두리를 모읍니다. 그린 수는 그리는 쪽이 `Editor.NavMeshSegments` 로 센다.
         * @details 베이크하지 않은 씬은 그릴 메시가 없어 아무 선도 나오지 않는다 — 이 시각화는 베이크를 일으키지 않는다(`ensureNavMesh` 를 부르지 않는다).
         */
        void gatherNavMesh( const EditorViewportVisualizerArgs& args, EditorVisualizerDrawList& outDrawList )
        {
            if ( args._pObjectManager == nullptr )
                return;
            const GameObjectManager&        manager    = *args._pObjectManager;
            const SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
            // 큰 메시는 테두리가 수만 개다 — 프레임마다 다시 내지 않고 창 예산이 찬 동안 지난 선을 다시 쓴다. 씬 · 베이크 · 타일 · 링크가 바뀌면 요약이 달라져 그 프레임에 다시 모은다.
            // 그린 선 수(`Editor.NavMeshSegments`)는 다시 쓴 선도 그리는 쪽이 그대로 센다.
            if ( outDrawList.tryReuseGathered( computeInputDigest( manager, navigation ) ) )
                return;
            EditorVisualizerLineSink sink{ outDrawList, EditorVisualizerStatSlot::NavMesh };
            manager.getSubsystem<NavDebugViewSubsystem>().drawLines( sink, NavDebugDrawFlag::Mesh );
        }
    } // namespace

    SW_EDITOR_REGISTER( EditorVisualizerRegistration, NavMesh, { "navmesh", 120 }, SW_EDITOR_ICON_NAME( "Navigation" ), false, SW_LOCKEYREF( "EdVisualizer", "NavMeshLabel" ),
                        SW_LOCKEYREF( "EdVisualizer", "NavMeshTip" ), &gatherNavMesh );
} // namespace sw::editor
