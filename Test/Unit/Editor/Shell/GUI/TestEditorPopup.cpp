// EditorPopup — 창이 닫기를 요청하면(X 버튼 · Esc) `close()` 로 닫히는지 본다.
#include "pch.h"

#include "Editor/Shell/GUI/EditorPopup.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestEditorPopup )
using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorPopupTestAccess @brief `EditorPopup` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorPopupTestAccess
    {
        static constexpr const utf8* kOpen = "open";

        static void open( EditorPopup& self ) { test::ReflectedMethod<void()>::call( self, kOpen ); }
    };

    /** @brief 그릴 때 ImGui 처럼 `p_open` 을 false 로 쓰는 팝업입니다. 열림 훅이 몇 번 돌았는지 셉니다. */
    class ClosingPopup final : public sw::editor::EditorPopup
    {
    public:
        uint32 _openCount{ 0 };

        const utf8* getPopupID() const override { return "TestClosingPopup"; }

    protected:
        void drawContent( bool& inoutbKeepOpen ) override
        {
            bool* pOpen = &inoutbKeepOpen; // ImGui::Begin( name, p_open ) 의 X 버튼과 같은 쓰기
            *pOpen      = false;
        }
        void onOpen() override { ++_openCount; }
    };
} // namespace

/** @brief [EditorPopupTest] 창이 `p_open` 으로 닫으면 팝업이 닫힌다 */
SW_TEST_CASE( EditorPopupTest, WindowCloseRequestClosesPopup )
{
    ClosingPopup popup;
    EditorPopupTestAccess::open( popup );
    SW_REQUIRE_TRUE( popup.isOpen() );

    popup.draw();
    SW_EXPECT_FALSE( popup.isOpen() );
    SW_EXPECT_EQUAL( 1u, popup._openCount );

    popup.draw(); // 닫힌 팝업은 그리지 않는다
    SW_EXPECT_FALSE( popup.isOpen() );
}

SW_TEST_FILE_END()
