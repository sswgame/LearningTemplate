#include "pch.h"

#include "Core/String/StringUtil.h"

#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorDocumentModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 경로 글이 곧 문서인 모델입니다. "bad" 로 시작하면 읽지 못하고 "new" 면 없는 파일입니다. */
    class TextDocumentModel final : public EditorDocumentModel<string>
    {
    public:
        const string& getText() const { return _text; }
        int32         getSelected() const { return _selected; }
        void          select( int32 index ) { _selected = index; }

    private:
        ToolAssetLoadResult readDocument( string_view path, string& outStaged, string& outStatus ) const override
        {
            if ( StringUtil::startsWith( path, "bad" ) )
            {
                outStatus = "Failed";
                return ToolAssetLoadResult::Malformed;
            }
            outStatus = "Loaded";
            if ( path == "new" )
                return ToolAssetLoadResult::Missing; // 새 문서는 빈 글이다
            outStaged = string{ path };
            return ToolAssetLoadResult::Loaded;
        }

        void applyDocument( string_view /*path*/, string&& staged, ToolAssetLoadResult /*result*/ ) noexcept override
        {
            _text     = std::move( staged );
            _selected = -1;
        }

    private:
        string _text{};
        int32  _selected{ -1 };
    };
} // namespace

/** @brief [EditorDocumentModelTest] 읽지 못한 문서는 열린 문서 · 고름을 그대로 두고 상태 줄만 바꾼다. 읽거나 새 문서면 넘겨받는다 */
SW_TEST_CASE( EditorDocumentModelTest, FailedReadKeepsOpenDocument )
{
    TextDocumentModel model;
    SW_REQUIRE_TRUE( model.loadDocument( "first" ) == ToolAssetLoadResult::Loaded );
    model.select( 2 );

    SW_EXPECT_TRUE( model.loadDocument( "bad.xml" ) == ToolAssetLoadResult::Malformed );
    SW_EXPECT_EQUAL( string( "first" ), model.getText() );
    SW_EXPECT_EQUAL( 2, model.getSelected() );
    SW_EXPECT_EQUAL( string( "Failed" ), model.getStatus() );

    SW_EXPECT_TRUE( model.loadDocument( "new" ) == ToolAssetLoadResult::Missing );
    SW_EXPECT_TRUE( model.getText().empty() );
    SW_EXPECT_EQUAL( -1, model.getSelected() );
}

SW_TEST_FILE_END()
