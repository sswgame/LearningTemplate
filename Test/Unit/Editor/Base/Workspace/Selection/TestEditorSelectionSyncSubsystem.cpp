/**
 * @file TestEditorSelectionSyncSubsystem.cpp
 * @brief 선택 동기화 채널(`EditorSelectionSyncSubsystem`)이 문맥마다 칸을 따로 두고, 같은 값은 번호를 올리지 않는지 봅니다.
 */
#include "pch.h"

#include "Editor/Base/Workspace/Selection/EditorSelectionSyncSubsystem.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorSelectionSyncSubsystem )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorSelectionSyncSubsystemTestAccess @brief `EditorSelectionSyncSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorSelectionSyncSubsystemTestAccess
    {
        static constexpr const utf8* kPublish = "publish";

        static void publish( EditorSelectionSyncSubsystem& self, EditorSelectionContext context, string_view assetPath, uint64 objectID ) { test::ReflectedMethod<void( EditorSelectionContext, string_view, uint64 )>::call( self, kPublish, context, assetPath, objectID ); }
    };
} // namespace

/** @brief [EditorSelectionSyncSubsystemTest] 미리보기 칸이 바뀌어도 메인 씬 칸은 그대로이고, 메인 씬 칸을 읽는 쪽은 미리보기 애셋을 보지 않는다 */
SW_TEST_CASE( EditorSelectionSyncSubsystemTest, PreviewNeverOverwritesTheMainScene )
{
    EditorSelectionSyncSubsystem sync;
    SW_EXPECT_EQUAL( uint64{ 0 }, sync.getEntry( EditorSelectionContext::MainScene )._sequence );

    EditorSelectionSyncSubsystemTestAccess::publish( sync, EditorSelectionContext::MainScene, "game/models/hub/crate_medium.mesh", 7 );
    const uint64 mainSequence = sync.getEntry( EditorSelectionContext::MainScene )._sequence;
    SW_EXPECT_TRUE( mainSequence != 0 );

    EditorSelectionSyncSubsystemTestAccess::publish( sync, EditorSelectionContext::PreviewScene, "dev/engine/prefabs/gameplay/test_prop.prefab.xml", 3 );
    SW_EXPECT_EQUAL( mainSequence, sync.getEntry( EditorSelectionContext::MainScene )._sequence );
    SW_EXPECT_TRUE( sync.getEntry( EditorSelectionContext::MainScene )._assetPath == "game/models/hub/crate_medium.mesh" );
    SW_EXPECT_TRUE( sync.getEntry( EditorSelectionContext::PreviewScene )._sequence > mainSequence );
}

/** @brief [EditorSelectionSyncSubsystemTest] 같은 값을 다시 알리면 번호가 그대로다. 애셋이 없는 선택(빈 선택 · 애셋 없는 오브젝트)은 번호를 올리고 경로를 비운다 */
SW_TEST_CASE( EditorSelectionSyncSubsystemTest, SameValueKeepsTheSequenceAndEmptyClearsThePath )
{
    EditorSelectionSyncSubsystem sync;
    EditorSelectionSyncSubsystemTestAccess::publish( sync, EditorSelectionContext::PreviewScene, "engine/vfx/sparks/default.vfx.xml", 0 );
    const uint64 first = sync.getEntry( EditorSelectionContext::PreviewScene )._sequence;
    EditorSelectionSyncSubsystemTestAccess::publish( sync, EditorSelectionContext::PreviewScene, "engine/vfx/sparks/default.vfx.xml", 0 );
    SW_EXPECT_EQUAL( first, sync.getEntry( EditorSelectionContext::PreviewScene )._sequence );

    EditorSelectionSyncSubsystemTestAccess::publish( sync, EditorSelectionContext::MainScene, "game/models/hub/crate_medium.mesh", 7 );
    EditorSelectionSyncSubsystemTestAccess::publish( sync, EditorSelectionContext::MainScene, "", 0 ); // 선택을 비웠다
    SW_EXPECT_TRUE( sync.getEntry( EditorSelectionContext::MainScene )._sequence > first );
    SW_EXPECT_TRUE( sync.getEntry( EditorSelectionContext::MainScene )._assetPath.empty() );
}

SW_TEST_FILE_END()
