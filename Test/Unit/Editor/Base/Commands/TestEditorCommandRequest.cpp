/**
 * @file TestEditorCommandRequest.cpp
 * @brief UI 쪽 명령 실행 입구(`EditorCommandSubsystem::request`) 계약을 봅니다 — 씬을 바꾸지 않는 명령은 지금 실행하고, 씬 편집 명령은 게임 단계(`runRequestedSceneCommands`)까지 미룬다.
 * @details 등록부는 지역 객체로 만든다(에디터 범위 없음). 씬 편집 명령의 실행(거래 구간)은 이 테스트가 부르지 않는다 — 미뤄졌는지만 본다.
 */
#include "pch.h"

#include "Core/Subsystem/SubsystemCollection.h"

#include "Editor/Base/Commands/EditorCommandSubsystem.h"
#include "Editor/Base/Commands/EditorCommandTarget.h"
#include "Editor/Base/Workspace/Selection/EditorDragPayload.h"
#include "Editor/Base/Workspace/Undo/EditorTransaction.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Editor/Base/Workspace/ScopedEditorScope.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw::editor
{
    /** @struct EditorCommandTargetTestAccess @brief `EditorCommandTarget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorCommandTargetTestAccess
    {
        static bool hasSingleSelection( const EditorCommandTarget& self ) { return self._listSelectedID.size() == 1; }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorCommandRequest )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorCommandSubsystemTestAccess @brief `EditorCommandSubsystem` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorCommandSubsystemTestAccess
    {
        static constexpr const utf8* kRegisterCommands = "registerCommands";

        static void registerCommands( EditorCommandSubsystem& self, vector<EditorCommandDesc> listDesc ) { test::ReflectedMethod<void( vector<EditorCommandDesc> )>::call( self, kRegisterCommands, std::move( listDesc ) ); }
    };
} // namespace

/**
 * @brief [EditorCommandRequestTest] 씬을 바꾸지 않는 명령은 요청한 자리에서 실행되고, 씬 편집 명령은 요청만 남는다(UI 프레임이 씬을 바꾸지 않는다)
 */
SW_TEST_CASE( EditorCommandRequestTest, SceneEditsWaitForGameStep )
{
    EditorCommandSubsystem registry;
    uint32                 uiRunCount{ 0 };
    uint32                 sceneRunCount{ 0 };

    EditorCommandDesc uiCommand;
    uiCommand._id     = "test.window";
    uiCommand._edit   = EditorCommandEdit::NoScene;
    uiCommand._action = [&uiRunCount]( const EditorCommandTarget& /*target*/ )
    { ++uiRunCount; };
    EditorCommandSubsystemTestAccess::registerCommands( registry, { uiCommand } );

    EditorCommandDesc sceneCommand;
    sceneCommand._id          = "test.sceneEdit";
    sceneCommand._edit        = EditorCommandEdit::Scene;
    sceneCommand._sceneAction = [&sceneRunCount]( const EditorCommandTarget& /*target*/, EditorTransaction& /*transaction*/ )
    { ++sceneRunCount; };
    EditorCommandSubsystemTestAccess::registerCommands( registry, { sceneCommand } );

    SW_EXPECT_TRUE( registry.request( "test.window", EditorCommandTarget::none() ) );
    SW_EXPECT_EQUAL( 1u, uiRunCount );

    SW_EXPECT_TRUE( registry.request( "test.sceneEdit", EditorCommandTarget::none() ) );
    SW_EXPECT_EQUAL( 0u, sceneRunCount ); // 게임 단계가 실행한다

    SW_EXPECT_FALSE( registry.request( "test.missing", EditorCommandTarget::none() ) );
}

/**
 * @brief [EditorCommandRequestTest] 메뉴 · 단추(View)는 게임 단계가 낸 켜짐 값 묶음만 읽는다 — 내기 전 · 등록부가 바뀐 뒤에는 꺼져 있고, 조건이 바뀌어도 다시 낼 때까지 앞 값이다
 */
SW_TEST_CASE( EditorCommandRequestTest, MenusReadThePublishedEnabledState )
{
    EditorCommandSubsystem registry;
    bool                   bCanRun{ true };

    EditorCommandDesc command;
    command._id               = "test.toggled";
    command._edit             = EditorCommandEdit::NoScene;
    command._action           = []( const EditorCommandTarget& /*target*/ ) {};
    command._enabledPredicate = [&bCanRun]( const EditorCommandTarget& /*target*/ )
    { return bCanRun; };
    EditorCommandSubsystemTestAccess::registerCommands( registry, { command } );

    SW_EXPECT_FALSE( registry.isEnabledInSnapshot( 0 ) ); // 아직 내지 않았다

    registry.publishEnabledState();
    SW_EXPECT_TRUE( registry.isEnabledInSnapshot( 0 ) );
    SW_EXPECT_FALSE( registry.isEnabledInSnapshot( 1 ) ); // 없는 인덱스

    bCanRun = false;
    SW_EXPECT_TRUE( registry.isEnabledInSnapshot( 0 ) ); // UI 는 낸 값을 읽는다 — 판정을 다시 돌리지 않는다
    registry.publishEnabledState();
    SW_EXPECT_FALSE( registry.isEnabledInSnapshot( 0 ) );

    bCanRun = true;
    registry.publishEnabledState();
    EditorCommandDesc other;
    other._id     = "test.other";
    other._edit   = EditorCommandEdit::NoScene;
    other._action = []( const EditorCommandTarget& /*target*/ ) {};
    EditorCommandSubsystemTestAccess::registerCommands( registry, { other } );
    SW_EXPECT_FALSE( registry.isEnabledInSnapshot( 0 ) ); // 등록부가 바뀌면 낡은 값을 읽지 않는다
    registry.publishEnabledState();
    SW_EXPECT_TRUE( registry.isEnabledInSnapshot( 0 ) );
    SW_EXPECT_TRUE( registry.isEnabledInSnapshot( 1 ) );
}

/**
 * @brief [EditorCommandRequestTest] 맥락 메뉴는 그 종류의 항목만 순서대로 모으고, 켜짐은 그 대상으로 판정한 값이다(View 는 이 값만 읽는다)
 */
SW_TEST_CASE( EditorCommandRequestTest, ContextMenuStateIsGatheredForTheTarget )
{
    EditorCommandSubsystem registry;

    EditorCommandDesc single;
    single._id               = "test.renameOne";
    single._edit             = EditorCommandEdit::NoScene;
    single._contextMenu      = EditorCommandTargetType::GameObject;
    single._contextMenuOrder = 20;
    single._action           = []( const EditorCommandTarget& /*target*/ ) {};
    single._enabledPredicate = []( const EditorCommandTarget& target )
    { return EditorCommandTargetTestAccess::hasSingleSelection( target ); };
    EditorCommandSubsystemTestAccess::registerCommands( registry, { single } );

    EditorCommandDesc always;
    always._id               = "test.copy";
    always._edit             = EditorCommandEdit::NoScene;
    always._contextMenu      = EditorCommandTargetType::GameObject;
    always._contextMenuOrder = 10;
    always._action           = []( const EditorCommandTarget& /*target*/ ) {};
    EditorCommandSubsystemTestAccess::registerCommands( registry, { always } );

    EditorCommandDesc otherType;
    otherType._id          = "test.assetOnly";
    otherType._edit        = EditorCommandEdit::NoScene;
    otherType._contextMenu = EditorCommandTargetType::Asset;
    otherType._action      = []( const EditorCommandTarget& /*target*/ ) {};
    EditorCommandSubsystemTestAccess::registerCommands( registry, { otherType } );

    EditorCommandTarget target{};
    target._type           = EditorCommandTargetType::GameObject;
    target._listSelectedID = { 7, 8 };

    EditorCommandSubsystem::ContextMenuState state;
    registry.gatherContextMenu( target, state );
    SW_REQUIRE_EQUAL( size_t{ 2 }, state._listItem.size() );
    SW_REQUIRE_EQUAL( size_t{ 2 }, state._listEnabled.size() );
    SW_EXPECT_TRUE( registry.getCommands()[state._listItem[0]._commandIndex]._id == "test.copy" ); // 순서는 _contextMenuOrder
    SW_EXPECT_EQUAL( uint8{ 1 }, state._listEnabled[0] );
    SW_EXPECT_EQUAL( uint8{ 0 }, state._listEnabled[1] ); // 둘을 골랐다 — 하나에만 뜻이 있는 명령은 꺼진다
    SW_EXPECT_TRUE( state.hasEnabledItem() );

    target._listSelectedID = { 7 };
    registry.gatherContextMenu( target, state );
    SW_EXPECT_EQUAL( uint8{ 1 }, state._listEnabled[1] );
}

/**
 * @brief [EditorCommandRequestTest] 에셋 칸의 대상은 정규화한 에셋 id 의 페이로드 id 이고, 디스크 경로 · 빈 글이면 id 를 비운다(페이로드 표에 디스크 경로를 올리면 멈춘다)
 */
SW_TEST_CASE( EditorCommandRequestTest, AssetTargetHoldsOnlyAssetIDs )
{
    SubsystemCollection        scope;
    EditorDragPayloadSubsystem names;
    SW_REQUIRE_TRUE( scope.registerBorrowed( &names ) );
    const ScopedEditorScope scopedEditor( scope );

    const EditorCommandTarget asset = EditorCommandSubsystem::makeAssetTarget( "Game/Test/Crate.png" );
    SW_EXPECT_TRUE( asset._type == EditorCommandTargetType::Asset );
    SW_EXPECT_EQUAL( EditorDragPayload::registerAssetID( "game/test/crate.png" ), asset._hoveredID );
    SW_REQUIRE_EQUAL( size_t{ 1 }, asset._listSelectedID.size() );
    SW_EXPECT_EQUAL( asset._hoveredID, asset._listSelectedID[0] );

    const EditorCommandTarget disk = EditorCommandSubsystem::makeAssetTarget( test::TestRunner::makeScratchPath( "crate.png" ).str() );
    SW_EXPECT_TRUE( disk._type == EditorCommandTargetType::Asset );
    SW_EXPECT_EQUAL( uint64{ 0 }, disk._hoveredID );
    SW_EXPECT_TRUE( disk._listSelectedID.empty() );

    SW_EXPECT_EQUAL( uint64{ 0 }, EditorCommandSubsystem::makeAssetTarget( "" )._hoveredID );
}

SW_TEST_FILE_END()
