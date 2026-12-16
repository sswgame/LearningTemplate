// EditorFileDropTest — 놓은 파일은 받는 창이 곧 꺼내거나 사라진다(ImGui 없음).
#include "pch.h"

#include "Editor/Common/Input/EditorFileDrop.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorFileDrop )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @brief 앞 케이스가 남긴 놓기를 비웁니다. */
    void clearPendingDrop()
    {
        vector<string> listPath;
        float2         position{};
        (void)EditorFileDrop::takeDrop( listPath, position );
    }
} // namespace

/**
 * @brief [EditorFileDropTest] 아무 창도 꺼내지 않은 놓기는 두 번째 프레임 끝에 버려진다 — 들고 있으면 나중에 콘텐츠 브라우저를 열 때 기억에 없는 파일을 임포트했다
 */
SW_TEST_CASE( EditorFileDropTest, AnUntakenDropExpires )
{
    clearPendingDrop();
    EditorFileDrop::postAtScreenPosition( WindowFileDropPhase::Drop, { "C:/dropped/a.png" }, float2{ 10.0f, 10.0f } );
    float2 position{};
    EditorFileDrop::endFrame();
    SW_EXPECT_TRUE( EditorFileDrop::peekDrop( position ) ); // 놓은 프레임 끝에는 아직 받을 수 있다
    SW_EXPECT_LOG( "EditorFileDrop.DropNotTaken" );
    EditorFileDrop::endFrame();
    SW_EXPECT_FALSE( EditorFileDrop::peekDrop( position ) );
    vector<string> listPath;
    SW_EXPECT_FALSE( EditorFileDrop::takeDrop( listPath, position ) );
    SW_EXPECT_TRUE( listPath.empty() );
}

/**
 * @brief [EditorFileDropTest] 다음 프레임에 받는 창이 꺼낸 놓기는 그 파일 그대로다
 */
SW_TEST_CASE( EditorFileDropTest, ADropIsTakenOnTheNextFrame )
{
    clearPendingDrop();
    EditorFileDrop::postAtScreenPosition( WindowFileDropPhase::Drop, { "C:/dropped/a.png" }, float2{ 10.0f, 10.0f } );
    EditorFileDrop::endFrame();
    vector<string> listPath;
    float2         position{};
    SW_REQUIRE_TRUE( EditorFileDrop::takeDrop( listPath, position ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPath.size() );
    SW_EXPECT_EQUAL( string( "C:/dropped/a.png" ), listPath[0] );
    EditorFileDrop::endFrame(); // 꺼낸 뒤에는 버릴 것도 경고도 없다
}

SW_TEST_FILE_END()
