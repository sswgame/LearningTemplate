// EditorPreviewPrefabSlotTest: 미리보기 창이 프리팹 몸 하나를 놓는 칸. 다시 놓을 때를 정하는 규칙과, 다시 놓으면 옛 몸이 지워지는지 본다.
#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Common/GUI/Panel/Model/EditorPreviewPrefabSlot.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Framework/TestCaseRegistration.h"

#define SW_TEST_INTERNAL // 임시 콘텐츠 도메인 픽스처(`ScopedScratchDomain`)가 엔진 서비스를 직접 쓴다
#include "Unit/Engine/Data/Content/ScopedScratchDomain.h"

SW_TEST_FILE_BEGIN( TestEditorPreviewPrefabSlot )

using namespace sw;
using namespace sw::editor;

/** @brief [EditorPreviewPrefabSlotTest] 다시 놓기는 확정 · 요청 · 새 씬에서만 걸리고, 한 번 놓으면(실패해도) 풀린다. 그래서 실패한 경로를 프레임마다 다시 놓지 않는다 */
SW_TEST_CASE( EditorPreviewPrefabSlotTest, RespawnIsPendingOnlyUntilTried )
{
    GameObjectManager       manager;
    EditorPreviewPrefabSlot slot;
    SW_EXPECT_FALSE( slot.isRespawnPending() );
    slot.resetForNewScene();
    SW_EXPECT_FALSE( slot.isRespawnPending() ); // 놓을 경로가 없다

    slot.commitInputPath();
    SW_EXPECT_TRUE( slot.isRespawnPending() );
    const expected<GameObject*> cleared = slot.respawn( manager );
    SW_REQUIRE_TRUE( cleared.has_value() );
    SW_EXPECT_TRUE( *cleared == nullptr );
    SW_EXPECT_FALSE( slot.isRespawnPending() );
    SW_EXPECT_FALSE( slot.getObject().isValid() );

    slot.requestRespawn();
    SW_EXPECT_TRUE( slot.isRespawnPending() );
}

/** @brief [EditorPreviewPrefabSlotTest] 경로를 바꿔 다시 놓으면 옛 몸을 지운다. 새 씬으로 옮기면 핸들을 버리고 같은 경로를 다시 놓게 한다 */
SW_TEST_CASE( EditorPreviewPrefabSlotTest, RespawnReplacesTheOldBody )
{
    const test::ScopedScratchDomain domain;
    SW_REQUIRE_TRUE( FileUtil::writeFile( domain.makeDiskPath( "body.prefab.xml" ),
                                          "<Prefab formatVersion=\"0\" name=\"Body\"><GameObject _schemaVersion=\"0\" _name=\"Body\" _bActive=\"true\"><_listComponent>"
                                          "</_listComponent></GameObject></Prefab>" )
                         .has_value() );
    const string prefabPath = test::ScopedScratchDomain::makeID( "body.prefab.xml" ).str();

    GameObjectManager       manager;
    EditorPreviewPrefabSlot slot;
    slot.editInputPath() = prefabPath;
    SW_EXPECT_TRUE( slot.getActivePath().empty() ); // 입력만으로는 확정하지 않는다
    slot.commitInputPath();
    const expected<GameObject*> spawned = slot.respawn( manager );
    SW_REQUIRE_TRUE( spawned.has_value() );
    SW_REQUIRE_NOT_NULL( *spawned );
    const GameObjectHandle first = slot.getObject();
    SW_EXPECT_TRUE( manager.resolveGameObject( first ) == *spawned );

    slot.resetForNewScene();
    SW_EXPECT_FALSE( slot.getObject().isValid() );
    SW_EXPECT_TRUE( slot.isRespawnPending() ); // 새 씬에는 같은 경로를 다시 놓는다

    slot.editInputPath().clear();
    slot.commitInputPath();
    SW_EXPECT_TRUE( slot.respawn( manager ).has_value() );
    SW_EXPECT_TRUE( manager.resolveGameObject( first ) != nullptr ); // 잊은 핸들은 지우지 않는다(옛 씬의 몸은 그 씬이 지운다)

    slot.editInputPath() = prefabPath;
    slot.commitInputPath();
    SW_REQUIRE_TRUE( slot.respawn( manager ).has_value() );
    const GameObjectHandle second = slot.getObject();
    SW_EXPECT_TRUE( second.isValid() );
    slot.editInputPath().clear();
    slot.commitInputPath();
    SW_EXPECT_TRUE( slot.respawn( manager ).has_value() );
    SW_EXPECT_TRUE( manager.resolveGameObject( second ) == nullptr ); // 경로를 비우고 다시 놓으면 옛 몸이 지워진다
    manager.destroyGameObject( first );
}

SW_TEST_FILE_END()
