// EditorDocumentPanel — 문서 패널의 열기 막대가 보일 문서: "Open..." 후보와 최근 목록. 포커스 교체와 취소는 `EditorDocumentTest` 가 본다.
#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Editor/Base/Commands/Asset/EditorAssetClassifier.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanel.h"
#include "Editor/Shell/GUI/Panel/Model/EditorDocumentPanelViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

namespace sw::editor
{
    /** @struct EditorDocumentPanelTestAccess @brief `EditorDocumentPanel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorDocumentPanelTestAccess
    {
        static constexpr const utf8* kRememberRecent = "rememberRecent";

        static void rememberRecent( vector<string>& inoutListPath, string_view assetPath, size_t maxCount ) { test::ReflectedMethod<void( vector<string>&, string_view, size_t )>::callStatic<EditorDocumentPanel>( kRememberRecent, inoutListPath, assetPath, maxCount ); }
    };
} // namespace sw::editor

SW_TEST_FILE_BEGIN( TestEditorDocumentPanel )

using namespace sw;
using namespace sw::editor;

namespace
{
    struct EditorDocumentOpenTestUtil
    {
        static EditorAssetIndexEntry makeEntry( const EditorAssetType& type, const utf8* pPath )
        {
            EditorAssetIndexEntry entry{};
            entry._type = type;
            entry._path = pPath;
            return entry;
        }

        static bool acceptAll( string_view ) { return true; }
    };
} // namespace

SW_TEST_CASE( EditorDocumentPanelTest, CandidatesKeepOnlyTheTypeThePanelAccepts )
{
    const EditorAssetType               data{ EditorAssetTypeIDs::kData };
    const EditorAssetType               shader{ EditorAssetTypeIDs::kShader };
    const vector<EditorAssetIndexEntry> listEntry{
        EditorDocumentOpenTestUtil::makeEntry( data, "fx/smoke.vfx.xml" ),
        EditorDocumentOpenTestUtil::makeEntry( data, "items/sword.xml" ),
        EditorDocumentOpenTestUtil::makeEntry( shader, "fx/smoke.vfx.xml.hlsl" ),
    };

    vector<string> listPath;
    EditorDocumentPanelViewModel::filterCandidates( listEntry, data, []( string_view path )
    { return StringUtil::endsWith( path, ".vfx.xml" ); }, listPath );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "fx/smoke.vfx.xml" ), listPath[0] );

    EditorDocumentPanelViewModel::filterCandidates( listEntry, EditorAssetType{}, &EditorDocumentOpenTestUtil::acceptAll, listPath );
    SW_EXPECT_TRUE( listPath.empty() ); // 앞 후보가 남지 않는다
}

// 경로는 후보 줄의 ImGui ID 다 — 같은 경로가 둘이면 한 줄만 눌린다.
SW_TEST_CASE( EditorDocumentPanelTest, CandidatesAreSortedWithoutDuplicates )
{
    const EditorAssetType               data{ EditorAssetTypeIDs::kData };
    const vector<EditorAssetIndexEntry> listEntry{
        EditorDocumentOpenTestUtil::makeEntry( data, "b.xml" ),
        EditorDocumentOpenTestUtil::makeEntry( data, "a.xml" ),
        EditorDocumentOpenTestUtil::makeEntry( data, "b.xml" ),
    };

    vector<string> listPath;
    EditorDocumentPanelViewModel::filterCandidates( listEntry, data, &EditorDocumentOpenTestUtil::acceptAll, listPath );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "a.xml" ), listPath[0] );
    SW_EXPECT_EQUAL( string( "b.xml" ), listPath[1] );
}

SW_TEST_CASE( EditorDocumentPanelTest, RecentMovesToTheFrontAndIsBounded )
{
    vector<string> listPath;
    EditorDocumentPanelTestAccess::rememberRecent( listPath, "a", 2 );
    EditorDocumentPanelTestAccess::rememberRecent( listPath, "b", 2 );
    EditorDocumentPanelTestAccess::rememberRecent( listPath, "a", 2 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "a" ), listPath[0] );
    SW_EXPECT_EQUAL( string( "b" ), listPath[1] );

    EditorDocumentPanelTestAccess::rememberRecent( listPath, "c", 2 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "c" ), listPath[0] );
    SW_EXPECT_EQUAL( string( "a" ), listPath[1] );

    EditorDocumentPanelTestAccess::rememberRecent( listPath, "", 2 );
    SW_EXPECT_EQUAL( string( "c" ), listPath[0] );
}

// 목록 안의 글을 넘겨도 지운 글을 읽지 않는다.
SW_TEST_CASE( EditorDocumentPanelTest, RecentAcceptsAPathFromItsOwnList )
{
    vector<string> listPath{ "first", "a path long enough not to fit the small string buffer" };
    EditorDocumentPanelTestAccess::rememberRecent( listPath, listPath[1], 8 );
    SW_REQUIRE_EQUAL( size_t{ 2 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "a path long enough not to fit the small string buffer" ), listPath[0] );
    SW_EXPECT_EQUAL( string( "first" ), listPath[1] );
}

SW_TEST_FILE_END()
