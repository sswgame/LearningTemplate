// 에디터 창의 키 넘기기 — 누름을 넣고 아직 뗌을 넣지 않은 키를 기억했다가, 큐가 뗌을 거절하거나 넘기기를 멈추면(포커스를 잃음 · 주 창으로 되돌림) 짝 뗌을 넣는다(nogpu, ImGui · 입력 매니저 없음).
#include "pch.h"

#include "Editor/Shell/Input/Model/EditorShortcutMap.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestHeldKeyForwarder )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct HeldKeyForwarderTestAccess @brief `HeldKeyForwarder` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct HeldKeyForwarderTestAccess
    {
        static constexpr const utf8* kListHeldKeyField = "_listHeldKey";

        static const vector<Key>& getHeldKeys( const HeldKeyForwarder& self ) { return test::ReflectedFieldRead::readReference<vector<Key>>( self, kListHeldKeyField ); }
    };
} // namespace

/**
 * @brief [DetachedKeyForwarderTest] 자동 반복 누름이 여럿 와도 누른 키는 한 번만 들고, 뗌을 넣으면 빠지며, 넘기기를 멈추면 새 사건은 버리고 남은 키를 뗀다
 */
SW_TEST_CASE( DetachedKeyForwarderTest, HeldKeysAreReleasedWhenForwardingStops )
{
    HeldKeyForwarder      forwarder;
    vector<RawInputEvent> listPosted;
    const auto            post = [&listPosted]( const RawInputEvent& event )
    {
        listPosted.push_back( event );
        return true;
    };

    forwarder.forward( true, { RawInputEvent::makeKeyDown( Key::A ), RawInputEvent::makeKeyDown( Key::A ), RawInputEvent::makeKeyDown( Key::B ) }, post );
    SW_EXPECT_EQUAL( size_t{ 2 }, HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).size() );
    forwarder.forward( true, { RawInputEvent::makeKeyUp( Key::A ) }, post );
    SW_REQUIRE_EQUAL( size_t{ 1 }, HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).size() );
    SW_EXPECT_TRUE( HeldKeyForwarderTestAccess::getHeldKeys( forwarder )[0] == Key::B );

    listPosted.clear();
    forwarder.forward( false, { RawInputEvent::makeKeyDown( Key::C ) }, post );
    SW_EXPECT_TRUE( HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).empty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPosted.size() );
    SW_EXPECT_TRUE( listPosted[0]._type == RawInputEventType::KeyUp );
    SW_EXPECT_TRUE( listPosted[0]._payload._keyData._key == Key::B );
}

/**
 * @brief [DetachedKeyForwarderTest] 큐가 차서 못 넣은 누름은 기억하지 않고, 못 넣은 뗌은 남겨 다음 프레임에 다시 넣는다
 */
SW_TEST_CASE( DetachedKeyForwarderTest, EventsTheQueueRefusedAreNotLost )
{
    HeldKeyForwarder            forwarder;
    const vector<RawInputEvent> listNoEvent;
    const auto                  reject = []( const RawInputEvent& )
    { return false; };
    const auto accept = []( const RawInputEvent& )
    { return true; };

    forwarder.forward( true, { RawInputEvent::makeKeyDown( Key::A ) }, reject );
    SW_EXPECT_TRUE( HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).empty() );

    forwarder.forward( true, { RawInputEvent::makeKeyDown( Key::B ) }, accept );
    forwarder.forward( false, listNoEvent, reject );
    SW_REQUIRE_EQUAL( size_t{ 1 }, HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).size() );
    forwarder.forward( false, listNoEvent, accept );
    SW_EXPECT_TRUE( HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).empty() );
}

/**
 * @brief [DetachedKeyForwarderTest] 넘기는 중 큐가 거절한 뗌은 버리지 않고 다음 프레임 첫머리에 다시 넣는다(ImGui 는 뗌을 다시 알리지 않는다)
 */
SW_TEST_CASE( DetachedKeyForwarderTest, RefusedKeyUpIsRetriedWhileForwarding )
{
    HeldKeyForwarder            forwarder;
    const vector<RawInputEvent> listNoEvent;
    vector<RawInputEvent>       listPosted;
    const auto                  reject = []( const RawInputEvent& )
    { return false; };
    const auto accept = [&listPosted]( const RawInputEvent& event )
    {
        listPosted.push_back( event );
        return true;
    };

    forwarder.forward( true, { RawInputEvent::makeKeyDown( Key::A ) }, accept );
    forwarder.forward( true, { RawInputEvent::makeKeyUp( Key::A ) }, reject );
    SW_REQUIRE_EQUAL( size_t{ 1 }, HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).size() );

    listPosted.clear();
    forwarder.forward( true, listNoEvent, accept );
    SW_EXPECT_TRUE( HeldKeyForwarderTestAccess::getHeldKeys( forwarder ).empty() );
    SW_REQUIRE_EQUAL( size_t{ 1 }, listPosted.size() );
    SW_EXPECT_TRUE( listPosted[0]._type == RawInputEventType::KeyUp );
    SW_EXPECT_TRUE( listPosted[0]._payload._keyData._key == Key::A );
}

SW_TEST_FILE_END()
