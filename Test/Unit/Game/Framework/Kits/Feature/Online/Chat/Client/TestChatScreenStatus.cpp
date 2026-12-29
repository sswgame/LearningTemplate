// ChatScreenStatusTest — 보내기 결과의 상태 글: 성공은 빈 글, 업무 결과마다 다른 글, 기다릴 시간은 글에 든다, 공통 오류가 업무 결과보다 앞선다(화면 없음).
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Container/EnumArray.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Client/ChatScreen.h"
#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatTypes.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestChatScreenStatus )

using namespace sw;

namespace
{
    /** @struct ChatScreenTestAccess @brief `ChatScreen` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ChatScreenTestAccess
    {
        static constexpr const utf8* kMakeStatusText = "makeStatusText";

        static string makeStatusText( const ChatServiceResult& result, Duration retryAfter ) { return test::ReflectedMethod<string( const ChatServiceResult&, Duration )>::callStatic<ChatScreen>( kMakeStatusText, result, retryAfter ); }
    };
} // namespace

/** @brief [ChatScreenStatusTest] 성공만 빈 글이고 나머지 업무 결과는 서로 다른 글이다 */
SW_TEST_CASE( ChatScreenStatusTest, EveryResultHasItsOwnText )
{
    SW_EXPECT_TRUE( ChatScreenTestAccess::makeStatusText( ChatServiceResult{ ChatResult::Ok }, Duration::zero() ).empty() );
    vector<string> listText;
    for ( uint32 index = static_cast<uint32>( ChatResult::NotMember ); index < kEnumCount<ChatResult>; ++index )
    {
        const string text = ChatScreenTestAccess::makeStatusText( ChatServiceResult{ static_cast<ChatResult>( index ) }, Duration::fromMilliseconds( 1500 ) );
        SW_EXPECT_FALSE( text.empty() );
        for ( const string& other : listText )
        {
            SW_EXPECT_FALSE( other == text );
        }
        listText.push_back( text );
    }
    SW_EXPECT_TRUE( StringUtil::contains( ChatScreenTestAccess::makeStatusText( ChatServiceResult{ ChatResult::Muted }, Duration::fromMilliseconds( 12000 ) ), "12" ) );
    SW_EXPECT_TRUE( StringUtil::contains( ChatScreenTestAccess::makeStatusText( ChatServiceResult{ ChatResult::RateLimited }, Duration::fromMilliseconds( 250 ) ), "250" ) );
    // 와이어에서 온 모르는 값은 모든 열거형이 함께 쓰는 키로 간다. 음성 대조: 범위 밖 값이 열거자 이름을 지어내면 이 키가 없어 진다.
    SW_EXPECT_TRUE( StringUtil::contains( ChatScreenTestAccess::makeStatusText( ChatServiceResult{ static_cast<ChatResult>( 200 ) }, Duration::zero() ), "Enum.Unknown" ) );
}

/** @brief [ChatScreenStatusTest] 공통 오류는 업무 결과와 무관한 글이고, 판이 다르면 갱신하라고, 모르는 오류는 쓸 수 없다고 한다 */
SW_TEST_CASE( ChatScreenStatusTest, TransportErrorsComeFirst )
{
    ChatServiceResult failed = ChatServiceResult::fail( OnlineError::kUnauthenticated );
    failed._result           = ChatResult::Muted;
    const string signIn      = ChatScreenTestAccess::makeStatusText( failed, Duration::fromMilliseconds( 5000 ) );
    SW_EXPECT_EQUAL( ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kUnauthenticated ), Duration::zero() ), signIn );
    SW_EXPECT_EQUAL( ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kVersionMismatch ), Duration::zero() ),
                     ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kUpdateRequired ), Duration::zero() ) );
    SW_EXPECT_EQUAL( ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kUnavailable ), Duration::zero() ), ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kInternal ), Duration::zero() ) );
    // 대상이 없음(kNotFound)은 신고한 메시지가 없다는 제 글이 있다 — 쓸 수 없음과 다르다.
    SW_EXPECT_FALSE( ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kNotFound ), Duration::zero() ) ==
                     ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kUnavailable ), Duration::zero() ) );
    SW_EXPECT_FALSE( signIn == ChatScreenTestAccess::makeStatusText( ChatServiceResult::fail( OnlineError::kInvalidRequest ), Duration::zero() ) );
}

SW_TEST_FILE_END()
