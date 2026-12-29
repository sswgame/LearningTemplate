// 씬 뷰 마우스 소유 — 소유자는 하나이고 새로 가져가면 앞 소유자는 잃으며, 소유자만 풀 수 있고, 한 프레임 동안 다시 잡지 않으면 다음 프레임이 거둔다(nogpu).
#include "pch.h"

#include "Editor/Viewport/Model/EditorViewportMouseCapture.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestEditorViewportMouseCapture )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct EditorViewportMouseCaptureTestAccess @brief `EditorViewportMouseCapture` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct EditorViewportMouseCaptureTestAccess
    {
        static constexpr const utf8* kMouseOwnerField = "_pMouseOwner";

        static bool isCapturedBy( const EditorViewportMouseCapture& self, const void* pOwner ) { return pOwner != nullptr && test::ReflectedFieldRead::readReference<const void*>( self, kMouseOwnerField ) == pOwner; }
    };
} // namespace

/**
 * @brief [EditorViewportMouseCaptureTest] isCapturedBy 는 지금 소유자에게만 참이다 — 가져간 쪽이 바뀌거나 프레임 회수로 잃으면 거짓이 되고, nullptr 는 소유자가 아니다
 */
SW_TEST_CASE( EditorViewportMouseCaptureTest, IsCapturedByFollowsTheCurrentOwner )
{
    EditorViewportMouseCapture mouseCapture;
    int32 ownerA = 0;
    int32 ownerB = 0;
    mouseCapture.beginFrame( 1 );
    SW_EXPECT_FALSE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerA ) );
    SW_EXPECT_FALSE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, nullptr ) );

    mouseCapture.acquire( &ownerA );
    SW_EXPECT_TRUE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerA ) );
    SW_EXPECT_FALSE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerB ) );

    mouseCapture.acquire( &ownerB ); // 새 소유자가 가져가면 앞 소유자는 잃는다
    SW_EXPECT_FALSE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerA ) );
    mouseCapture.release( &ownerA ); // 소유자가 아닌 쪽의 풀기는 무시한다
    SW_EXPECT_TRUE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerB ) );

    mouseCapture.beginFrame( 2 ); // 프레임 1 에 잡았다 — 남는다
    SW_EXPECT_TRUE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerB ) );
    mouseCapture.beginFrame( 3 ); // 프레임 2 에 다시 잡지 않았다 — 거둔다
    SW_EXPECT_FALSE( EditorViewportMouseCaptureTestAccess::isCapturedBy( mouseCapture, &ownerB ) );
    SW_EXPECT_FALSE( mouseCapture.isCaptured() );
}

SW_TEST_FILE_END()
