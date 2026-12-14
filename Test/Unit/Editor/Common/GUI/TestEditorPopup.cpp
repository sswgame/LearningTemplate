// EditorPopup — 창이 닫기를 요청해도(X 버튼 · Esc) `onClose` 가 짝으로 도는지 본다.
#include "pch.h"

#include "Editor/Common/GUI/EditorPopup.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestEditorPopup )

namespace
{
    /** @brief 그릴 때 ImGui 처럼 `p_open` 을 false 로 쓰는 팝업입니다. 훅이 몇 번 돌았는지 셉니다. */
    class ClosingPopup final : public sw::editor::EditorPopup
    {
    public:
        uint32 _openCount{ 0 };
        uint32 _closeCount{ 0 };

        const utf8* getPopupID() const override { return "TestClosingPopup"; }

    protected:
        void drawContent( bool& inoutKeepOpen ) override
        {
            bool* pOpen = &inoutKeepOpen; // ImGui::Begin( name, p_open ) 의 X 버튼과 같은 쓰기
            *pOpen      = false;
        }
        void onOpen() override { ++_openCount; }
        void onClose() override { ++_closeCount; }
    };
} // namespace

/** @brief [EditorPopupTest] 창이 `p_open` 으로 닫으면 `close()` 를 지나 `onClose` 가 한 번 돈다 */
SW_TEST_CASE( EditorPopupTest, WindowCloseRequestRunsOnClose )
{
    ClosingPopup popup;
    popup.open();
    SW_REQUIRE_TRUE( popup.isOpen() );

    popup.draw();
    SW_EXPECT_FALSE( popup.isOpen() );
    SW_EXPECT_EQUAL( 1u, popup._openCount );
    SW_EXPECT_EQUAL( 1u, popup._closeCount );

    popup.draw(); // 닫힌 팝업은 그리지 않고 훅도 다시 돌지 않는다
    SW_EXPECT_EQUAL( 1u, popup._closeCount );
}

SW_TEST_FILE_END()
