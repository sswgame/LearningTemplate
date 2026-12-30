// ObjectHandleTest — 오브젝트 핸들 · 컴포넌트 핸들은 값 하나로 싣는 형식(`REFLECT( Value )`)이다. 이진 바이트와 글이 옛 파일과 같은지 본다(nogpu).
#include "pch.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/PinnedValueTestUtil.h"

SW_TEST_FILE_BEGIN( TestObjectHandle )

using namespace sw;

/**
 * @brief [ObjectHandleTest] 핸들 둘의 이진 바이트 · 저장 글 · 사람용 글은 적어 둔 기대값 그대로다 — 핸들을 싣는 길을 바꿔도 이미 쓴 파일이 읽힌다
 * @details 왕복만 보면 쓰기와 읽기가 함께 바뀐 것을 못 잡는다. 처리기를 직접 부르지 않고 값 경로(`ValueSerializer`)로 본다.
 *          상태 해시의 기대값은 `StateHashTest.ObjectHandleFoldIsPinned` 에 있다.
 */
SW_TEST_CASE( ObjectHandleTest, WireIsPinned )
{
    // 세대(위 16 비트)는 이진 · 저장 글에 실리고 사람용 글에는 없다.
    const GameObjectHandle objectHandle = GameObjectHandle::make( 0x0102030405u, 3 );
    test::PinnedValueTestUtil::expectValue( objectHandle, { 0x05, 0x04, 0x03, 0x02, 0x01, 0x00, 0x03, 0x00 }, "844429258851333", "4328719365" );
    test::PinnedValueTestUtil::expectValue( GameObjectHandle{}, vector<uint8>( 8, 0 ), "0", "0" );
    test::PinnedValueTestUtil::expectReject( objectHandle, { "", "abc", "-1", "1:2", "12abc" } );

    const ComponentHandle componentHandle = ComponentHandle::makeOwned( 0x0102, 0x0304 );
    test::PinnedValueTestUtil::expectValue( componentHandle, { 0x02, 0x01, 0, 0, 0, 0, 0, 0, 0x04, 0x03, 0, 0, 0, 0, 0, 0 }, "258:772", "258/772" );
    test::PinnedValueTestUtil::expectValue( ComponentHandle{}, vector<uint8>( 16, 0 ), "0:0", "0/0" );
    test::PinnedValueTestUtil::expectReject( componentHandle, { "", "258", "258/772", "258:x", ":772", "1:2:3" } );
}

SW_TEST_FILE_END()
