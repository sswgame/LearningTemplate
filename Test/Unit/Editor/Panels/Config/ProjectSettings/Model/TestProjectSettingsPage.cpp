#include "pch.h"

#include "Core/File/FileUtil.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Config/ProjectSettings/Model/ProjectSettingsPage.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestProjectSettingsPage )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 테스트마다 새로 만드는 창 스택의 한도입니다. */
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 };

    /** @brief 위젯을 끌지 않는 창입니다(창의 `EditorWidgets::getEditInteraction` 자리). */
    ProjectSettingsDocument::InteractionDelegate readCommit()
    {
        return SW_DELEGATE_LAMBDA( ProjectSettingsDocument::InteractionDelegate, []()
        { return EditInteraction::Commit; } );
    }
} // namespace

/** @brief [ProjectSettingsPageTest] 미저장은 페이지마다 편집 단계로 본다 — 창 스택을 같이 써도 고친 페이지만 미저장이고, 되돌리면 풀린다 */
SW_TEST_CASE( ProjectSettingsPageTest, HasUnsavedLooksAtEveryPage )
{
    const AbsolutePath file = test::TestRunner::makeScratchPath( "ProjectSettingsPageUnsaved" ).join( "probe.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "{\n  \"value\": 1\n}\n" ).has_value() );
    AssetWriter                             writer{ AssetWriteBaseline::Captured };
    CommandStack                            stack{ kTestLimit };
    vector<unique_ptr<ProjectSettingsPage>> listPage;
    SW_EXPECT_FALSE( ProjectSettingsPage::hasUnsaved( listPage ) );
    for ( uint32 index = 0; index < 2; ++index )
    {
        unique_ptr<ProjectSettingsPage> pPage = make_unique<ProjectSettingsPage>( stack, readCommit() );
        pPage->_entry._page                   = "Probe/probe.json"; // 형식 이름이 없으면 표 페이지다
        pPage->_entry._absolutePath           = file;
        pPage->open( writer );
        SW_REQUIRE_TRUE( pPage->_bTypeFound );
        listPage.push_back( std::move( pPage ) );
    }
    SW_EXPECT_FALSE( ProjectSettingsPage::hasUnsaved( listPage ) );
    ProjectSettingsJSONDocument& table = listPage[1]->_tableDocument;
    SW_REQUIRE_TRUE( table.setLeafText( table.getNode( ProjectSettingsJSONDocument::kRootNode )._listChild[0], "2" ) );
    SW_EXPECT_FALSE( listPage[0]->isUnsaved() );
    SW_EXPECT_TRUE( listPage[1]->isUnsaved() );
    SW_EXPECT_TRUE( ProjectSettingsPage::hasUnsaved( listPage ) );
    SW_REQUIRE_TRUE( stack.undo() );
    SW_EXPECT_FALSE( ProjectSettingsPage::hasUnsaved( listPage ) );
}

// 형식을 찾지 못하면 열었다고 표시하되 형식 없음으로 남고, 표시를 켜지 않는다.
SW_TEST_CASE( ProjectSettingsPageTest, OpeningAnUnknownTypeClearsTypeFound )
{
    AssetWriter         writer{ AssetWriteBaseline::Captured };
    CommandStack        stack{ kTestLimit };
    ProjectSettingsPage page{ stack, readCommit() };
    page._entry._typeName = "NoSuchSettingsType";
    page._bTypeFound      = true;
    page.open( writer );
    SW_EXPECT_TRUE( page._bOpened );
    SW_EXPECT_FALSE( page._bTypeFound );
    SW_EXPECT_FALSE( page.isUnsaved() );
}

/** @brief [ProjectSettingsPageTest] 연 뒤 밖에서 바뀐 설정 파일은 첫 저장이 덮지 않고, 다시 저장하면 덮는다 — 페이지별 Save 단추도 같은 길이다 */
SW_TEST_CASE( ProjectSettingsPageTest, FirstSaveRefusesAFileChangedOnDisk )
{
    const AbsolutePath file = test::TestRunner::makeScratchPath( "ProjectSettingsPage" ).join( "probe.json" );
    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "{\n  \"value\": 1\n}\n" ).has_value() );
    AssetWriter         writer{ AssetWriteBaseline::Captured };
    CommandStack        stack{ kTestLimit };
    ProjectSettingsPage page{ stack, readCommit() };
    page._entry._page  = "Probe/probe.json"; // 형식 이름이 없으면 표 페이지다
    page._entry._absolutePath = file;
    page.open( writer );
    SW_REQUIRE_TRUE( page._bTypeFound );

    SW_REQUIRE_TRUE( FileUtil::writeFile( file, "{\n  \"value\": 2\n}\n" ).has_value() ); // 다른 도구가 고쳤다
    bool   bApplied = false;
    string text;
    SW_EXPECT_LOG( "AssetWriter.ChangedOnDisk" );
    SW_EXPECT_FALSE( page.saveDocument( writer, bApplied ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( file, text ).has_value() );
    SW_EXPECT_TRUE( text.find( "2" ) != string::npos );
    SW_EXPECT_TRUE( page.saveDocument( writer, bApplied ) );
    SW_REQUIRE_TRUE( FileUtil::readTextFile( file, text ).has_value() );
    SW_EXPECT_TRUE( text.find( "1" ) != string::npos );
}

SW_TEST_FILE_END()
