#include "pch.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/FormatString.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Shell/Widget/Model/EditorTextFieldDraft.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsJSONDocument.h"
#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsPage.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestProjectSettingsJSONDocument )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct ProjectSettingsJSONDocumentTestAccess @brief `ProjectSettingsJSONDocument` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ProjectSettingsJSONDocumentTestAccess
    {
        static constexpr const utf8* kOpenText = "openText";

        static expected<void> openText( ProjectSettingsJSONDocument& self, const DiskPath& absolutePath, string_view text ) { return test::ReflectedMethod<expected<void>( const DiskPath&, string_view )>::call( self, kOpenText, absolutePath, text ); }
    };

    /** @brief 테스트마다 새로 만드는 창 스택의 한도입니다. */
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 };
} // namespace

/**
 * @brief [ProjectSettingsJSONDocumentTest] 저장소의 `Config/` JSON 은 모두 고칠 수 있게 열리고 다시 쓰면 바이트까지 같다 — 손으로 맞춘 한 줄 객체도 원문 범위로 쓴다
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, EveryConfigFileRoundTrips )
{
    const AbsolutePath   configFolder = ProcessRoots::get()._project.join( ProjectSettingsEntry::kTableFolder );
    vector<AbsolutePath> listPath;
    SW_REQUIRE_TRUE( FileUtil::collectFiles( configFolder, ".json", listPath, ScanDepth::Recursive ) );
    SW_REQUIRE_TRUE( listPath.size() > 30u );
    for ( const AbsolutePath& path : listPath )
    {
        string text;
        SW_REQUIRE_TRUE( FileUtil::readTextFile( path, text ).has_value() );
        CommandStack                documentStack{ kTestLimit };
        ProjectSettingsJSONDocument document{ documentStack };
        SW_EXPECT_TRUE_MSG( ProjectSettingsJSONDocumentTestAccess::openText( document, path, text ).has_value(), path.c_str() );
        fixed_string<constant::buffer::kMax512> message;
        formatstring( message, "%# does not round-trip", path.str() );
        SW_EXPECT_TRUE_MSG( document.getReadOnlyReason() != ProjectSettingsReadOnlyReason::LayoutNotPreserved, message.c_str() );
        SW_EXPECT_TRUE_MSG( document.makeText() == text, message.c_str() );
        SW_EXPECT_FALSE( document.isUnsaved() );
    }
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 글 · 수 · 불 바꾸기, 배열 원소 더하기 · 빼기, 객체 키 더하기가 파일 모양(들여쓰기 2 · 끝 줄바꿈 · 키 순서)을 지킨다. JSON 수가 아닌 글 · 겹친 키는 거절한다
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, EditsKeepTheFileShape )
{
    const string                text = "{\n  \"_comment\": \"표\",\n  \"limit\": 0.5,\n  \"on\": true,\n  \"names\": [\n    \"a\"\n  ]\n}\n";
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Dev/Sample.json" ), text ).has_value() );
    SW_EXPECT_EQUAL( document.makeText(), text );
    SW_EXPECT_EQUAL( document.countLeaves(), 4u );

    const ProjectSettingsJSONDocument::Node& root = document.getNode( ProjectSettingsJSONDocument::kRootNode );
    SW_REQUIRE_EQUAL( root._listChild.size(), size_t{ 4 } );
    const uint32 limit = root._listChild[1];
    const uint32 bOn   = root._listChild[2];
    const uint32 names = root._listChild[3];
    SW_EXPECT_FALSE( document.setLeafText( limit, "0." ) ); // 치는 도중의 글은 수가 아니다
    SW_EXPECT_FALSE( document.setLeafText( bOn, "yes" ) );
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_EXPECT_TRUE( document.setLeafText( limit, "0.25" ) );
    SW_EXPECT_TRUE( document.setLeafText( bOn, "false" ) );
    SW_EXPECT_TRUE( document.addArrayItem( names ).has_value() );
    SW_EXPECT_TRUE( document.setLeafText( document.getNode( names )._listChild.back(), "b" ) );
    SW_EXPECT_TRUE( document.addObjectMember( ProjectSettingsJSONDocument::kRootNode, "added" ) );
    SW_EXPECT_FALSE( document.addObjectMember( ProjectSettingsJSONDocument::kRootNode, "limit" ) );
    SW_EXPECT_TRUE( document.removeChild( ProjectSettingsJSONDocument::kRootNode, 0 ) );
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_EXPECT_EQUAL( document.makeText(), string( "{\n  \"limit\": 0.25,\n  \"on\": false,\n  \"names\": [\n    \"a\",\n    \"b\"\n  ],\n  \"added\": \"\"\n}\n" ) );
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 객체 원소 배열에 더한 원소는 같은 키에 빈 값을 든다(격리 표의 `{ name, reason, expires }` 줄을 손으로 다시 치지 않는다)
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, AddedObjectItemCopiesTheKeys )
{
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Verify/Q.json" ), "{\"list\":[{\"name\":\"t\",\"days\":3}]}" ).has_value() );
    const uint32 list = document.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[0];
    SW_REQUIRE_TRUE( document.addArrayItem( list ).has_value() );
    SW_EXPECT_EQUAL( document.makeText(), string( "{\"list\":[{\"name\":\"t\",\"days\":3},{\"name\":\"\",\"days\":0}]}" ) );
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 도구가 만든 파일(루트에 `_generated` 칸)은 읽기 전용이다 — 고쳐도 다음 생성이 덮는다. 파일 이름은 보지 않는다
 * @details 결함: 파일 이름 꼬리(`.generated.json`)로 갈라, 표지 없이 그 이름을 단 손 파일은 고칠 수 없고 다른 이름의 생성물은 고칠 수 있었다.
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, GeneratedFileIsReadOnly )
{
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Dev/Table.json" ), "{\"_generated\":\"tool\",\"a\":1}" ).has_value() );
    SW_EXPECT_TRUE( document.isReadOnly() );
    const uint32 value = document.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[1];
    SW_EXPECT_FALSE( document.setLeafText( value, "2" ) );
    SW_EXPECT_FALSE( document.removeChild( ProjectSettingsJSONDocument::kRootNode, 0 ) );
    SW_EXPECT_LOG( "ProjectSettingsJSON.SaveRefused" );
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_FALSE( document.saveDocument( writer ) );

    CommandStack                handStack{ kTestLimit };
    ProjectSettingsJSONDocument handWritten{ handStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( handWritten, ProcessRoots::get()._project.join( "Config/Dev/Hand.generated.json" ), "{\"a\":1}" ).has_value() );
    SW_EXPECT_FALSE( handWritten.isReadOnly() ); // 이름만 그런 파일은 고칠 수 있다
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 손 모양(들여쓴 파일 안의 한 줄 객체)을 고치면 바뀐 값 · 더한 원소 밖은 원문 그대로다 — 한 줄 객체는 한 줄로 남고, 새 객체 원소만 파일 들여쓰기로 쓴다
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, HandLayoutIsKeptOnEdit )
{
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Dev/Rules.json" ), "{\n    \"_listRule\": [\n        { \"_folder\": \"Logs\", \"_keepCount\": 30 }\n    ]\n}\n" ).has_value() );
    SW_EXPECT_FALSE( document.isReadOnly() );
    const uint32 listRule = document.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[0];
    const uint32 rule     = document.getNode( listRule )._listChild[0];
    SW_EXPECT_TRUE( document.setLeafText( document.getNode( rule )._listChild[1], "40" ) );
    SW_EXPECT_TRUE( document.addObjectMember( rule, "_note" ) );
    SW_EXPECT_EQUAL( document.makeText(), string( "{\n    \"_listRule\": [\n        { \"_folder\": \"Logs\", \"_keepCount\": 40, \"_note\": \"\" }\n    ]\n}\n" ) );
    SW_EXPECT_TRUE( document.removeChild( rule, 2 ) );
    SW_REQUIRE_TRUE( document.addArrayItem( listRule ).has_value() );
    SW_EXPECT_EQUAL( document.makeText(), string( "{\n    \"_listRule\": [\n        { \"_folder\": \"Logs\", \"_keepCount\": 40 },\n        {\n            \"_folder\": \"\",\n"
                                                  "            \"_keepCount\": 0\n        }\n    ]\n}\n" ) );
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 되돌리기는 편집 한 단계씩 트리를 되돌리고 글도 원문 범위로 되살아난다. 글 칸을 치는 동안(위젯 활성)은 한 단계이고 칸을 떠난 뒤 `flushEdit` 가 올린다. 같은 값은 단계를 만들지 않는다
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, UndoRestoresEachEdit )
{
    const string                text        = "{ \"name\": \"a\", \"on\": true, \"list\": [ 1 ] }\n";
    EditInteraction             interaction = EditInteraction::Commit; // 창의 `EditorWidgets::getEditInteraction` 자리
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack, SW_DELEGATE_LAMBDA( ProjectSettingsJSONDocument::InteractionDelegate, [&interaction]()
    { return interaction; } ) };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Dev/Undo.json" ), text ).has_value() );
    const ProjectSettingsJSONDocument::Node& root         = document.getNode( ProjectSettingsJSONDocument::kRootNode );
    const uint32                   name         = root._listChild[0];
    const uint32                   bOn          = root._listChild[1];
    const uint32                   list         = root._listChild[2];
    uint32                         appliedCount = 0;
    document.setUndoAppliedDelegate( SW_DELEGATE_LAMBDA( Delegate<void()>, [&appliedCount]()
    { ++appliedCount; } ) );

    SW_EXPECT_TRUE( document.setLeafText( bOn, "true" ) ); // 같은 값
    SW_EXPECT_EQUAL( documentStack.getCommandCount(), size_t{ 0 } );
    interaction = EditInteraction::Continuous; // 글 칸을 치는 중
    SW_EXPECT_TRUE( document.setLeafText( name, "ab" ) );
    SW_EXPECT_TRUE( document.setLeafText( name, "abc" ) );
    SW_EXPECT_EQUAL( documentStack.getCommandCount(), size_t{ 0 } ); // 구간을 쥐었다
    SW_EXPECT_FALSE( documentStack.undo() );                         // 쥔 동안은 되돌리기를 거절한다
    document.flushEdit();
    SW_EXPECT_EQUAL( documentStack.getCommandCount(), size_t{ 0 } ); // 아직 치는 중
    interaction = EditInteraction::Commit;                           // 칸을 떠났다
    document.flushEdit();
    SW_EXPECT_EQUAL( documentStack.getCommandCount(), size_t{ 1 } );
    SW_EXPECT_TRUE( document.setLeafText( bOn, "false" ) );
    SW_EXPECT_TRUE( document.addArrayItem( list ).has_value() );
    SW_EXPECT_EQUAL( documentStack.getCommandCount(), size_t{ 3 } );
    SW_EXPECT_EQUAL( document.makeText(), string( "{ \"name\": \"abc\", \"on\": false, \"list\": [ 1, 0 ] }\n" ) );

    SW_EXPECT_TRUE( documentStack.undo() );
    SW_EXPECT_EQUAL( document.makeText(), string( "{ \"name\": \"abc\", \"on\": false, \"list\": [ 1 ] }\n" ) );
    SW_EXPECT_TRUE( documentStack.undo() );
    SW_EXPECT_TRUE( documentStack.undo() );
    SW_EXPECT_EQUAL( document.makeText(), text );
    SW_EXPECT_FALSE( document.isUnsaved() );
    SW_EXPECT_FALSE( documentStack.undo() );
    SW_EXPECT_TRUE( documentStack.redo() );
    SW_EXPECT_EQUAL( document.makeText(), string( "{ \"name\": \"abc\", \"on\": true, \"list\": [ 1 ] }\n" ) );
    SW_EXPECT_EQUAL( appliedCount, 4u ); // 넣을 때마다 창의 뒤처리가 돈다
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 창의 표 페이지 둘은 스택 하나를 쓰되 미저장은 페이지마다 편집 단계 번호로 본다 — 한쪽을 되돌려도 다른 쪽의 미저장은 그대로다
 * @details 언리얼 패키지마다 dirty · Godot history 마다 저장한 판과 같은 자리다.
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, SharedWindowStackKeepsUnsavedPerPage )
{
    CommandStack                windowStack{ kTestLimit };
    ProjectSettingsJSONDocument devTable{ windowStack };
    ProjectSettingsJSONDocument verifyTable{ windowStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( devTable, ProcessRoots::get()._project.join( "Config/Dev/A.json" ), "{\"a\":1}" ).has_value() );
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( verifyTable, ProcessRoots::get()._project.join( "Config/Verify/B.json" ), "{\"b\":1}" ).has_value() );
    SW_REQUIRE_TRUE( devTable.setLeafText( devTable.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[0], "2" ) );
    SW_REQUIRE_TRUE( verifyTable.setLeafText( verifyTable.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[0], "2" ) );
    SW_REQUIRE_EQUAL( windowStack.getCommandCount(), size_t{ 2 } );

    SW_REQUIRE_TRUE( windowStack.undo() ); // 맨 위(검증 표)부터 되돌린다
    SW_EXPECT_FALSE( verifyTable.isUnsaved() );
    SW_EXPECT_TRUE( devTable.isUnsaved() );

    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( verifyTable, ProcessRoots::get()._project.join( "Config/Verify/B.json" ), "{\"b\":1}" ).has_value() ); // 다시 읽기
    SW_EXPECT_EQUAL( windowStack.getCommandCount(), size_t{ 1 } );                                                                                                           // 그 페이지 단계만 빠진다
    SW_EXPECT_TRUE( devTable.isUnsaved() );
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 틀린 JSON 은 열지 않는다(닫힌 문서 — 저장으로 파일을 덮지 않는다)
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, InvalidJSONDoesNotOpen )
{
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_EXPECT_LOG( "JSON.ParseError" );
    SW_EXPECT_FALSE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Broken.json" ), "{ \"a\": }" ).has_value() );
    SW_EXPECT_FALSE( document.isOpen() );
    SW_EXPECT_LOG( "ProjectSettingsJSON.SaveRefused" );
    AssetWriter writer{ AssetWriteBaseline::Captured };
    SW_EXPECT_FALSE( document.saveDocument( writer ) );
}

/**
 * @brief [ProjectSettingsEntryTest] 표 목록은 `Config/` 의 모든 JSON 이되 반사 형식 페이지가 든 파일은 뺀다(한 파일을 두 페이지가 들지 않는다). 이름은 `Config/` 아래 경로다
 */
SW_TEST_CASE( ProjectSettingsEntryTest, TablesSkipTypedFiles )
{
    const AbsolutePath           projectRoot = ProcessRoots::get()._project;
    vector<ProjectSettingsEntry> listTyped( 1 );
    listTyped[0]._absolutePath = projectRoot.join( "Config/Engine/EngineConfig.json" );
    listTyped[0]._typeName     = "EngineConfig";
    vector<ProjectSettingsEntry> listTable;
    SW_REQUIRE_TRUE( ProjectSettingsEntry::collectTables( projectRoot, listTyped, listTable ) );
    bool bScenarioChains = false;
    for ( const ProjectSettingsEntry& table : listTable )
    {
        SW_EXPECT_TRUE( table.isTable() );
        SW_EXPECT_NOT_EQUAL( table._page, string( "Engine/EngineConfig" ) );
        bScenarioChains = bScenarioChains || table._page == "Verify/ScenarioChains";
    }
    SW_EXPECT_TRUE( bScenarioChains );
}

/**
 * @brief [ProjectSettingsEntryTest] 형식 페이지로 읽힌 게임 프리셋(Hub — 게임은 하나다, 구성 검사 BuildOptions.cmake)은 표 페이지로 나오지 않는다
 */
SW_TEST_CASE( ProjectSettingsEntryTest, GamePresetIsTypedNotTable )
{
    const AbsolutePath           projectRoot = ProcessRoots::get()._project;
    vector<ProjectSettingsEntry> listTyped( 1 );
    listTyped[0]._page         = "GameConfig";
    listTyped[0]._typeName     = "GameConfig";
    listTyped[0]._relativePath = "Config/Game/Hub.json";
    listTyped[0]._absolutePath = projectRoot.join( listTyped[0]._relativePath );

    vector<ProjectSettingsEntry> listTable;
    SW_REQUIRE_TRUE( ProjectSettingsEntry::collectTables( projectRoot, listTyped, listTable ) );
    for ( const ProjectSettingsEntry& table : listTable )
    {
        SW_EXPECT_FALSE( StringUtil::startsWith( table._relativePath, "Config/Game/" ) );
    }
}

/** @brief [ProjectSettingsJSONDocumentTest] 자동 저장 사본 글을 입히면 값은 사본이고 저장 기준은 디스크 글이라 바뀐 상태다. 틀린 글은 문서를 건드리지 않는다 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, RestoredCopyIsAnUnsavedEdit )
{
    const string                text     = "{\n  \"limit\": 0.5,\n  \"names\": [\n    \"a\"\n  ]\n}\n";
    const string                copyText = "{\n  \"limit\": 0.25,\n  \"names\": [\n    \"a\"\n  ]\n}\n";
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Dev/Sample.json" ), text ).has_value() );
    SW_REQUIRE_TRUE( document.restoreText( copyText ) );
    SW_EXPECT_EQUAL( document.makeText(), copyText );
    SW_EXPECT_TRUE( document.isUnsaved() );
    SW_EXPECT_FALSE( documentStack.undo() );

    SW_REQUIRE_TRUE( document.restoreText( text ) );
    SW_EXPECT_FALSE( document.isUnsaved() ); // 디스크와 같은 글이면 바뀐 것이 없다
}

/**
 * @brief [ProjectSettingsJSONDocumentTest] 수 칸 B 의 활성이 앞 칸 A 의 비활성보다 먼저 와도(위에 그린 칸을 누름 · Shift+Tab) A 에 친 값이 들어간다(공용 초안 `EditorTextFieldDraft` + `commitNumberText`). 수가 아닌 글은 값을 두고 까닭을 돌려준다
 */
SW_TEST_CASE( ProjectSettingsJSONDocumentTest, NumberDraftIsCommittedWhenAnotherFieldStarts )
{
    CommandStack                documentStack{ kTestLimit };
    ProjectSettingsJSONDocument document{ documentStack };
    SW_REQUIRE_TRUE( ProjectSettingsJSONDocumentTestAccess::openText( document, ProcessRoots::get()._project.join( "Config/Dev/Sample.json" ), "{\"upper\":1,\"lower\":2}" ).has_value() );
    const uint32 upper = document.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[0];
    const uint32 lower = document.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[1];

    // 표 View 와 같은 차례로 부른다: 칸 id 는 ImGui id 자리이고 0 이 아니다.
    constexpr uint32     kUpperField = 1;
    constexpr uint32     kLowerField = 2;
    EditorTextFieldDraft draft;
    draft.onActivated( kLowerField, draft.prepare( kLowerField, document.getNode( lower )._text ) );
    draft.prepare( kLowerField, document.getNode( lower )._text ) = "7";
    SW_EXPECT_EQUAL( draft.prepare( kUpperField, document.getNode( upper )._text ), string( "1" ) );
    // 위 칸이 먼저 활성화되고 아래 칸의 비활성은 그 뒤에 온다.
    draft.onActivated( kUpperField, draft.prepare( kUpperField, document.getNode( upper )._text ) );
    const expected<bool> lateFinish = document.commitNumberText( lower, draft.prepare( kLowerField, document.getNode( lower )._text ), "lower" );
    draft.onDeactivated( kLowerField );
    SW_REQUIRE_TRUE( lateFinish.has_value() );
    SW_EXPECT_TRUE( *lateFinish );
    SW_EXPECT_EQUAL( document.getNode( lower )._text, string( "7" ) );

    draft.prepare( kUpperField, document.getNode( upper )._text ) = "0.";
    const expected<bool> refused = document.commitNumberText( upper, draft.prepare( kUpperField, document.getNode( upper )._text ), "upper" );
    draft.onDeactivated( kUpperField );
    SW_EXPECT_FALSE( refused.has_value() );
    SW_EXPECT_EQUAL( document.getNode( upper )._text, string( "1" ) );
    SW_EXPECT_EQUAL( document.makeText(), string( "{\"upper\":1,\"lower\":7}" ) );
}

SW_TEST_FILE_END()
