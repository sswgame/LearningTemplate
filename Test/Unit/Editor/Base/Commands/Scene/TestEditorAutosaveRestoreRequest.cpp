/**
 * @file TestEditorAutosaveRestoreRequest.cpp
 * @brief 복원 요청(`EditorAutosaveSubsystem::requestRestore`)이 붙잡는 사본 id 로 게임 단계가 후보를 다시 찾는 규칙(`tryGetRecoverableIndex`)을 봅니다.
 * @details 요청과 실행 사이에 다른 줄을 지우면 번호가 당겨진다 — id 로 찾아야 요청한 줄을 연다. 에디터 상태 없이 후보 목록만 쓴다.
 */
#include "pch.h"

#include "Editor/Base/Commands/Scene/EditorAutosaveSubsystem.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorAutosaveRestoreRequest )

/**
 * @brief [EditorAutosaveRestoreRequestTest] 앞 줄을 지워 번호가 당겨져도 사본 id 로 같은 후보를 찾고, 지운 후보는 찾지 않는다
 */
SW_TEST_CASE( EditorAutosaveRestoreRequestTest, FindsTheRequestedCopyAfterRowsShift )
{
    using sw::editor::EditorAutosaveSubsystem;

    sw::vector<EditorAutosaveSubsystem::Entry> listEntry( 3 );
    listEntry[0]._snapshotID = "autosave/maps_a.scene.xml/1.scene.xml";
    listEntry[1]._snapshotID = "autosave/maps_b.scene.xml/2.scene.xml";
    listEntry[2]._snapshotID = "./autosave/maps_c.scene.xml/1.scene.xml"; // 견줄 때 정규화한다

    uint32 index = 0;
    SW_REQUIRE_TRUE( EditorAutosaveSubsystem::tryGetRecoverableIndex( listEntry, "autosave/maps_c.scene.xml/1.scene.xml", index ) );
    SW_EXPECT_EQUAL( uint32{ 2 }, index );

    listEntry.erase( listEntry.begin() ); // 요청 뒤 실행 전에 앞 줄을 지웠다
    SW_REQUIRE_TRUE( EditorAutosaveSubsystem::tryGetRecoverableIndex( listEntry, "autosave/maps_c.scene.xml/1.scene.xml", index ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, index );

    SW_EXPECT_FALSE( EditorAutosaveSubsystem::tryGetRecoverableIndex( listEntry, "autosave/maps_a.scene.xml/1.scene.xml", index ) );
}

/**
 * @brief [EditorAutosaveRestoreRequestTest] 문서 복원 청은 부른 인스턴스에만 남고, 그 문서가 꺼내면 한 번만 나온다. 새 단계로 되돌리면 청과 센 수가 함께 비워진다
 */
SW_TEST_CASE( EditorAutosaveRestoreRequestTest, ADocumentRequestBelongsToItsInstance )
{
    sw::editor::EditorAutosaveSubsystem autosave;
    sw::editor::EditorAutosaveSubsystem other;
    sw::string_view                     path;
    sw::string_view                     text;
    autosave.requestDocumentRestore( "raw/probe.png", "copy" );
    SW_EXPECT_FALSE( other.peekPendingDocumentRestore( path, text ) );
    SW_REQUIRE_TRUE( autosave.peekPendingDocumentRestore( path, text ) );
    SW_EXPECT_TRUE( path == "raw/probe.png" && text == "copy" );

    sw::string taken;
    SW_EXPECT_FALSE( autosave.takePendingDocumentRestore( "raw/other.png", taken ) );
    SW_EXPECT_TRUE( autosave.takePendingDocumentRestore( "raw/probe.png", taken ) );
    SW_EXPECT_TRUE( taken == "copy" );
    SW_EXPECT_FALSE( autosave.takePendingDocumentRestore( "raw/probe.png", taken ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, autosave.getRestoredDocumentCount() );

    autosave.requestDocumentRestore( "raw/probe.png", "copy" );
    autosave.resetToFreshEditor();
    SW_EXPECT_FALSE( autosave.peekPendingDocumentRestore( path, text ) );
    SW_EXPECT_EQUAL( uint32{ 0 }, autosave.getRestoredDocumentCount() );
}

SW_TEST_FILE_END()
