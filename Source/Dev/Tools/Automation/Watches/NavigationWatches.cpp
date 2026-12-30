/**
 * @file NavigationWatches.cpp
 * @brief 내비게이션의 자동화 감시 값(경로 · 에이전트 · 스트리밍 타일)입니다.
 * @details 개발 도구(DevTools)가 짓는 파일이라 배포 엔진에는 없다. 본문은 기능 형식의 공개 조회만 읽는다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Engine/Data/Reflection/PrivateField.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationComponentWatch.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistry.h"
#include "Dev/Engine/World/Navigation/NavDebugViewSubsystem.h"

#include "Engine/Base/Subsystem/DeterministicRunSubsystem.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Navigation/Component/NavMeshLinkComponent.h"
#include "Engine/World/Navigation/Component/NavMeshObstacleComponent.h"
#include "Engine/World/Navigation/Component/NavMeshSurfaceComponent.h"
#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshGeometry.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"
#include "Engine/World/Physics/IPhysicsDebugRenderer.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Scene/Streaming/SceneStreamingSubsystem.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kNavigationWatchField{};
        template <>
        constexpr PrivateField<&SceneNavigationSubsystem::_pathQueue> kNavigationWatchField<struct PathQueue>{};

        struct NavigationWatchesInternal
        {
            /**
             * @brief 질의 대상(시작)에서 `key` 이름의 오브젝트(끝)까지 첫 베이크된 에이전트 종류의 경로를 찾습니다. 못 찾으면 까닭을 적고 false 입니다.
             * @details 시나리오가 "이 장애물이 길을 막아 돌아가는지 · 이 링크로 건너는지" 를 값으로 본다(언리얼 Navigation Test Actor 의 자리).
             */
            static bool tryGetQueryPath( const AutomationWatchQuery& query, AutomationWatchValue& outValue, NavPath& outPath )
            {
                const GameObject* pStart = query.findTargetObject( outValue );
                if ( pStart == nullptr )
                    return false;
                const expected<const GameObject*> end = AutomationTarget::find( query._pManager, query._key );
                if ( end.has_value() == false )
                {
                    outValue.setText( StringUtil::toString( end.error() ) );
                    return false;
                }
                const SceneComponent* pFrom   = pStart->getPrimarySceneComponent();
                const SceneComponent* pTo     = ( *end )->getPrimarySceneComponent();
                const bool            bNoEnds = pFrom == nullptr || pTo == nullptr;
                if ( bNoEnds )
                {
                    outValue.setText( "the target or the key object has no scene component" );
                    return false;
                }
                const SceneNavigationSubsystem& navigation = query._pManager->getSubsystem<SceneNavigationSubsystem>();
                vector<hashed_string>           listAgentType;
                navigation.collectBakedAgentTypes( listAgentType );
                if ( listAgentType.empty() )
                {
                    outValue.setText( "no navmesh baked yet" );
                    return false;
                }
                // 대상이 내비 에이전트면 그 종류의 경로다(행위자 종류마다 영역 비용이 다르다 — 화염 정령은 용암을 지난다). 아니면 첫 베이크된 종류다.
                const NavMeshAgentComponent* pAgent    = pStart->getComponent<NavMeshAgentComponent>();
                const hashed_string          agentType = pAgent != nullptr ? pAgent->getAgentType() : listAgentType.front();
                if ( pAgent != nullptr && navigation.findNavMesh( agentType ) == nullptr )
                {
                    outValue.setText( "the target's agent type has no navmesh baked yet" );
                    return false;
                }
                // 동기 질의를 남긴다 — 감시 값은 읽는 자리에서 값을 내야 하고 단계 하나에 질의 하나다(대상 수에 비례하지 않는다).
                // 비동기 요청과 같은 계층 경로다 — 스트리밍 씬에서 오르지 않은 타일 너머 끝도 대략 그래프가 이으면 끝까지 가는 길이다.
                (void)navigation.findStreamingPath( agentType, pFrom->getWorldPosition(), pTo->getWorldPosition(), outPath );
                if ( outPath.isEndReachable() == false )
                {
                    outValue.setText( "no complete path" );
                    return false;
                }
                return true;
            }

            /** @brief 감시 값 `Nav.PathLength` 입니다. 대상에서 `key` 오브젝트까지 다듬은 경로의 길이(m)이고, 끝까지 가는 경로가 없으면 값이 없습니다. */
            [[nodiscard]] static bool tryGetPathLength( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                NavPath path;
                if ( tryGetQueryPath( query, outValue, path ) == false )
                    return false;
                outValue.setNumber( path.computeRouteLength() );
                return true;
            }

            /** @brief 감시 값 `Nav.AreaCost` 입니다. key `<에이전트 종류>:<영역>` 의 비용 배율이고, 통행 금지면 -1 입니다(지역 프로필의 내비 비용 모듈이 정한 값). */
            [[nodiscard]] static bool tryGetAreaCost( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                const size_t colon = query._key.find( ':' );
                if ( colon == string_view::npos )
                {
                    outValue.setText( "key must be <agent type>:<area>" );
                    return false;
                }
                const SceneNavigationSubsystem* const pNavigation = query.findSceneSubsystem<SceneNavigationSubsystem>();
                if ( pNavigation == nullptr )
                    return false;
                float32             cost     = 0.0f;
                bool                bAllowed = false;
                const hashed_string agentType{ query._key.substr( 0, colon ) };
                const hashed_string area{ query._key.substr( colon + 1 ) };
                if ( pNavigation->tryGetAgentAreaCost( agentType, area, cost, bAllowed ) == false )
                {
                    outValue.setText( "navigation settings not read yet, or unknown agent type or area" );
                    return false;
                }
                outValue.setNumber( bAllowed ? static_cast<float64>( cost ) : -1.0 );
                return true;
            }

            /** @brief 마련한 종류 모두의 스트리밍 길찾기 상태에서 @p member 를 더합니다. */
            template <typename TValue>
            [[nodiscard]] static bool sumStreamStats( const GameObjectManager* pManager, TValue NavStreamStats::* member, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                vector<NavStreamStats> listStats;
                pManager->getSubsystem<NavDebugViewSubsystem>().collectStreamStats( listStats );
                float64 sum = 0.0;
                for ( const NavStreamStats& stats : listStats )
                {
                    sum += static_cast<float64>( stats.*member );
                }
                outValue = sum;
                return true;
            }

            /** @brief 감시 값 `Nav.CompletedPathRequests` — 수확한 비동기 경로 요청 수(누적)입니다. */
            [[nodiscard]] static bool tryGetCompletedPathRequests( const GameObjectManager* pManager, float64& outValue )
            {
                const SceneNavigationSubsystem* const pNavigation = ISceneSubsystem::findSceneSubsystem<SceneNavigationSubsystem>( pManager );
                if ( pNavigation == nullptr )
                    return false;
                outValue = static_cast<float64>( kNavigationWatchField<PathQueue>.read( *pNavigation ).getCompletedCount() );
                return true;
            }
            /** @brief 감시 값 `Nav.AgentCount` — 등록된 에이전트 수입니다. */
            [[nodiscard]] static bool tryGetAgentCount( const GameObjectManager* pManager, float64& outValue )
            {
                if ( pManager == nullptr )
                    return false;
                outValue = static_cast<float64>( pManager->getComponentRegistry().getAll<NavMeshAgentComponent>().size() );
                return true;
            }
            /** @brief 감시 값 `Nav.RouteReplanCount` — 먼 경로(중간 목표 · 가상 이동)를 새로 정한 수(누적, 모든 종류)입니다. */
            [[nodiscard]] static bool tryGetRouteReplanCount( const GameObjectManager* pManager, float64& outValue ) { return sumStreamStats( pManager, &NavStreamStats::_replanCount, outValue ); }
            /** @brief 감시 값 `Nav.StreamLoadedTiles` — 끼운 스트리밍 타일(내비 데이터 청크) 수입니다. */
            [[nodiscard]] static bool tryGetStreamLoadedTiles( const GameObjectManager* pManager, float64& outValue ) { return sumStreamStats( pManager, &NavStreamStats::_loadedTileCount, outValue ); }
            /** @brief 감시 값 `Nav.VirtualAgents` — 내려간 타일 위를 가상 이동하는 에이전트 수입니다. */
            [[nodiscard]] static bool tryGetVirtualAgents( const GameObjectManager* pManager, float64& outValue ) { return sumStreamStats( pManager, &NavStreamStats::_virtualAgentCount, outValue ); }

            /** @brief 감시 값 `Nav.PathLinkCount` 입니다. 그 경로가 건너는 오프 메시 링크 수입니다. */
            [[nodiscard]] static bool tryGetPathLinkCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                NavPath path;
                if ( tryGetQueryPath( query, outValue, path ) == false )
                    return false;
                outValue.setNumber( path._listLinkCrossing.size() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( navCompletedPathRequests, "Nav.CompletedPathRequests", "Async navmesh path requests harvested so far (cancelled ones are not counted)",
                         &NavigationWatchesInternal::tryGetCompletedPathRequests, Simulation );
    SW_AUTOMATION_WATCH( navAgentCount, "Nav.AgentCount", "NavMesh agents registered in the scene", &NavigationWatchesInternal::tryGetAgentCount, Simulation );
    SW_AUTOMATION_QUERY_WATCH( navAreaCost, "Nav.AreaCost", "Path cost multiplier of a navigation area for an agent type (key = <agent type>:<area>; empty agent = default); -1 when the area is closed to it",
                               &NavigationWatchesInternal::tryGetAreaCost, false, true, Simulation );
    SW_AUTOMATION_QUERY_WATCH( navPathLength, "Nav.PathLength", "Length (m) of the navmesh path from the target to the object named by key (coarse points past streamed-out tiles included); absent without one reaching it",
                               &NavigationWatchesInternal::tryGetPathLength, true, true, Simulation );
    SW_AUTOMATION_WATCH( navRouteReplanCount, "Nav.RouteReplanCount", "Long routes over streamed-out tiles planned so far (intermediate targets and virtual moves, all agent types)",
                         &NavigationWatchesInternal::tryGetRouteReplanCount, Simulation );
    SW_AUTOMATION_WATCH( navStreamLoadedTiles, "Nav.StreamLoadedTiles", "Cooked navmesh tiles (navigation data chunks) streamed in around the streaming sources", &NavigationWatchesInternal::tryGetStreamLoadedTiles, Simulation );
    SW_AUTOMATION_WATCH( navVirtualAgents, "Nav.VirtualAgents", "Navmesh agents moving virtually over streamed-out tiles along the coarse cluster graph", &NavigationWatchesInternal::tryGetVirtualAgents, Simulation );
    SW_AUTOMATION_QUERY_WATCH( navPathLinkCount, "Nav.PathLinkCount", "Off-mesh links the fine part of the navmesh path from the target to the object named by key crosses (links past streamed-out tiles are not counted)",
                               &NavigationWatchesInternal::tryGetPathLinkCount, true, true, Simulation );
} // namespace sw
