/**
 * @file EditorNavigationBakeCommands.cpp
 * @brief 에디터 커맨드 "Bake Navigation"(`navigation.bake`) — Build 메뉴와 커맨드 팔레트에서 활성 씬의 내비메시를 베이크합니다.
 */
#include "pch.h"

#include "Core/String/StringBuilder.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/Scene/EditorBakeSubsystem.h"
#include "Editor/Base/Config/EditorIconGlyphTable.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"

#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

namespace sw::editor
{
    /** @class EditorNavigationBakeSubsystem @brief 이 에디터 세션에서 `navigation.bake` 가 끝난 횟수(감시 값 `Editor.NavigationBakeCount`)의 주인입니다. */
    class EditorNavigationBakeSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorNavigationBakeSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override { _runCount = 0; }

        void   recordRun() { ++_runCount; }
        uint32 getRunCount() const { return _runCount; }

    private:
        uint32 _runCount{ 0 };
    };

    SW_EDITOR_SUBSYSTEM( EditorNavigationBakeSubsystem );

    namespace
    {
        struct EditorNavigationBakeCommandsInternal
        {
            /** @brief 지금 베이크해 둔 에이전트 종류 수입니다(감시 값 `Editor.NavMeshCount`). */
            static uint32 countBakedMeshes( GameObjectManager& manager )
            {
                const SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
                vector<hashed_string>           listAgentType;
                navigation.collectBakedAgentTypes( listAgentType );
                uint32 count{ 0 };
                for ( const hashed_string& agentType : listAgentType )
                {
                    const INavMesh* pNavMesh = navigation.findNavMesh( agentType );
                    if ( pNavMesh != nullptr && pNavMesh->getPolygonCount() > 0 ) // 기하가 없는 씬도 ±1 상자로 초기화돼 빈 메시가 서지만 그것은 베이크가 아니다
                        ++count;
                }
                return count;
            }

            /**
             * @brief 마련한 내비메시를 버리고 다시 베이크합니다(`SceneNavigationSubsystem::rebakeAllNavMeshes` — 언리얼 Build Paths · 유니티 Navigation > Bake).
             * @details 플레이 중에는 부르지 않는다 — 군중이 내비메시를 잃는다. 커맨드는 편집 상태에서만 켜진다. 베이크 자체는 엔진 함수라 헤드리스 단위 테스트가 본다
             *          (`SceneNavigationBakeTest`).
             * @return 폴리곤이 선 에이전트 종류 수입니다. 씬에 기하가 없으면 0 입니다.
             */
            static uint32 bakeAll( GameObjectManager& manager )
            {
                SceneNavigationSubsystem& navigation = manager.getSubsystem<SceneNavigationSubsystem>();
                (void)navigation.rebakeAllNavMeshes();
                navigation.flushTileBakes();
                const uint32 bakedCount = countBakedMeshes( manager );
                SW_LOG_INFO_ID( "EditorNavigationCommands.NavigationBakedAgentType", "Navigation baked: %# of %# agent type(s) have a navmesh", bakedCount,
                                static_cast<uint32>( navigation.getSettings()._listAgentType.size() ) );
                return bakedCount;
            }

            static void runBake()
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                const uint32 bakedCount = bakeAll( *pManager );
                editor::EditorSubsystem::getSubsystem<EditorNavigationBakeSubsystem>().recordRun();
                if ( bakedCount == 0 )
                {
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { "Bake Navigation", "Nothing to bake - add a NavMeshSurface and geometry", NotificationType::Warning } );
                }
                else
                {
                    StringBuilder<constant::buffer::kMax256> textBuilder;
                    textBuilder.appendFormat( "Baked %# agent type(s) - show them with the Nav toggle", bakedCount );
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { "Bake Navigation", textBuilder.toString(), NotificationType::Success } );
                }
            }

            [[nodiscard]] static bool tryGetBakeRunCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorNavigationBakeSubsystem* const pBake = editor::EditorSubsystem::findSubsystem<EditorNavigationBakeSubsystem>(); // 첫 에디터 프레임 앞에는 없다
                if ( pBake == nullptr )
                    return false;
                outValue = static_cast<float64>( pBake->getRunCount() );
                return true;
            }

            [[nodiscard]] static bool tryGetNavMeshCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                GameObjectManager* pManager = editor::EditorSceneUtil::getActiveObjectManager();
                outValue                    = pManager != nullptr ? static_cast<float64>( countBakedMeshes( *pManager ) ) : 0.0;
                return true;
            }
        };
    } // namespace

    // 켜짐 조건은 프로브 베이크와 같다. 편집 상태에서만 켜지는 것(플레이 중 다시 구우면 군중이 내비메시를 잃는다)은 레지스트리가 묻는 편집 허용 답이다(`SceneUnrecorded`).
    SW_EDITOR_COMMAND( NavigationBake, "navigation.bake", "Bake Navigation", "Rebakes the navmesh of the active scene for every agent type (the Nav visualizer shows polygon edges)",
                       EditorCommandInfo( "Navigation", SW_EDITOR_ICON_NAME( "Navigation" ) ).inMenu( EditorMenuType::Build, 3300 ),
                       &EditorNavigationBakeCommandsInternal::runBake, &EditorBakeSubsystem::isCommandEnabled, SceneUnrecorded, nullptr ); // 굽기 작업을 시작한다 — 씬 기록이 아니다

    SW_AUTOMATION_WATCH( editorNavigationBakeCount, "Editor.NavigationBakeCount", "Times the navigation.bake command ran in this editor session",
                         &EditorNavigationBakeCommandsInternal::tryGetBakeRunCount, Simulation );
    SW_AUTOMATION_WATCH( editorNavMeshCount, "Editor.NavMeshCount", "Agent types that have a baked navmesh in the active scene",
                         &EditorNavigationBakeCommandsInternal::tryGetNavMeshCount, Simulation );
} // namespace sw::editor
