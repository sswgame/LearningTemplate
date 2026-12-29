// EditorSceneUnparentTest — Unparent 명령은 플레이 중에 거절하고 계층을 건드리지 않는다. 단추를 누르는 쪽(월드 자리 · 되돌리기)은 InspectorSelfTests 가 본다(nogpu).
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/Scene/EditorSceneCommands.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/Scene.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/Play/EditorPlaySessionSubsystemTestAccess.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"

SW_TEST_FILE_BEGIN( TestEditorSceneUnparent )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorSceneUnparentTest] 플레이 중의 Unparent 는 거절 로그를 남기고 자식을 부모 아래에 둔다 — 플레이 사본을 고치면 Stop 이 버려 편집이 조용히 사라진다 */
SW_TEST_CASE( EditorSceneUnparentTest, IsRefusedDuringPlay )
{
    SubsystemCollection        scope;
    SceneSubsystem             sceneManager;
    EditorPlaySessionSubsystem session;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &sceneManager ) );
    SW_REQUIRE_TRUE( scope.registerBorrowed( &session ) );
    const ScopedEditorScope  scopedEditor( scope );
    GameObjectManager* const pObjects = Scene::findObjectManager( sceneManager.createEmptyActiveScene( "Play" ) );
    SW_REQUIRE_NOT_NULL( pObjects );
    GameObject* const pParent = pObjects->createGameObject( hashed_string( "Parent" ) );
    GameObject* const pChild  = pObjects->createGameObject( hashed_string( "Child" ) );
    SW_REQUIRE_NOT_NULL( pParent );
    SW_REQUIRE_NOT_NULL( pChild );
    SceneComponent* const pParentComp = pParent->addComponent<SceneComponent>();
    SceneComponent* const pChildComp  = pChild->addComponent<SceneComponent>();
    SW_REQUIRE_NOT_NULL( pParentComp );
    SW_REQUIRE_NOT_NULL( pChildComp );
    SW_REQUIRE_TRUE( pChildComp->attachToComponent( pParentComp ) );

    // 모듈 리로드 너머로 플레이를 이어받는 길로 세션을 "플레이 중" 으로 만든다(쓰기 열쇠 없이 되는 공개 길).
    PlaySessionData playing;
    playing._state = PlaySessionState::Playing;
    sceneManager.stashPlaySnapshot( EditorPlaySessionSubsystemTestAccess::saveSessionState( playing ) );
    SW_REQUIRE_TRUE( session.initializeSubsystem() == SubsystemInitResult::Succeeded );
    SW_REQUIRE_FALSE( EditorPlaySessionSubsystem::allowsSceneEdits() );

    SW_EXPECT_LOG( "Editor.SceneEditRefused" );
    EditorTransaction transaction;
    SW_EXPECT_FALSE( EditorSceneCommands::unparent( transaction, pChild, "Unparent" ) );
    SW_EXPECT_TRUE( pChild->getParent() == pParent );
}

SW_TEST_FILE_END()
