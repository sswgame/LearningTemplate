/**
 * @file OnlineCompletionTestUtil.h
 * @brief 온라인 서버 로직 테스트가 서비스의 완료 · 알림을 꺼내는 도우미입니다(Tests 폴더라 배포에 없다). 저장소 · 캐시를 돌리는 `poll` 은 서비스마다 달라 부르는 쪽이 먼저 한다.
 */
#pragma once
#include "Core/Container/vector.h"

#include "Framework/TestCaseRegistration.h"

namespace sw::test
{
    struct OnlineCompletionTestUtil
    {
        /** @brief @p list 에 하나만 있다고 보고 그것을 돌려줍니다. 비었으면 단언 실패로 적고 @p fallback 입니다. */
        template <typename TItem>
        static TItem takeOnly( vector<TItem>& list, TItem fallback = TItem{} )
        {
            SW_EXPECT_EQUAL( size_t( 1 ), list.size() );
            return list.empty() ? std::move( fallback ) : std::move( list[0] );
        }

        /** @brief @p service 의 완료를 꺼내 하나뿐이고 요청 태그가 @p tag 인지 보고 돌려줍니다. 없으면 기본값입니다. */
        template <typename TCompletion, typename TService>
        static TCompletion takeSingle( TService& service, uint64 tag )
        {
            vector<TCompletion> listCompletion;
            service.takeCompletions( listCompletion );
            if ( listCompletion.empty() == false )
                SW_EXPECT_EQUAL( tag, listCompletion[0]._requestTag );
            return takeOnly( listCompletion );
        }

        /** @brief @p service 가 쌓은 알림을 모두 꺼냅니다. */
        template <typename TNotification, typename TService>
        static vector<TNotification> takeNotifications( TService& service )
        {
            vector<TNotification> listNotification;
            service.pollNotifications( listNotification );
            return listNotification;
        }
    };
} // namespace sw::test
