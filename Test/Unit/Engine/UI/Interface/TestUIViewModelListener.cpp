// UIViewModel 관찰자 — 뷰모델이 지워질 때의 알림은 멀티캐스트 델리게이트와 같은 순회 중 해제 규칙을 따른다(nogpu).
#include "pch.h"

#include "Core/Delegate/Subscription.h"

#include "Engine/UI/Interface/UIViewModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUIViewModelListener )

using namespace sw;

namespace
{
    struct UIViewModelListenerTestInternal
    {
        /** @brief 알림을 세는 관찰자입니다. 알림을 받으면 @p _pOther 의 구독을 풀어 그 관찰자가 사라진 것처럼 만듭니다. */
        class Listener : public IUIViewModelListener
        {
        public:
            Subscription _subscription;
            Listener*    _pOther{ nullptr };
            int32        _notifiedCount{ 0 };
            int32        _notifiedAfterReleaseCount{ 0 };

            void onViewModelDestroyed( UIViewModel& viewModel ) override
            {
                (void)viewModel;
                ++_notifiedCount;
                if ( _subscription.isActive() == false )
                    ++_notifiedAfterReleaseCount; // 풀린 관찰자는 불리면 안 된다(쓰는 곳에서는 이미 해제된 객체다)
                _subscription.reset();
                if ( _pOther != nullptr )
                    _pOther->_subscription.reset();
            }
        };
    };
} // namespace

/**
 * @brief [UIViewModelListenerTest] 앞 관찰자가 알림 안에서 뒤 관찰자의 구독을 풀면 뒤 관찰자는 불리지 않는다
 * @details 소멸자가 관찰자 목록의 사본을 돌던 때는 앞 관찰자가 푼(해제한) 뒤 관찰자를 그대로 불렀다.
 */
SW_TEST_CASE( UIViewModelListenerTest, ObserverReleasedDuringDestroyNoticeIsNotCalled )
{
    UIViewModelListenerTestInternal::Listener first;
    UIViewModelListenerTestInternal::Listener second;
    first._pOther = &second;
    {
        UIViewModel viewModel;
        first._subscription  = viewModel.subscribeListener( first );
        second._subscription = viewModel.subscribeListener( second );
        SW_REQUIRE_TRUE( second._subscription.isActive() );
    }
    SW_EXPECT_EQUAL( 1, first._notifiedCount );
    SW_EXPECT_EQUAL( 0, second._notifiedCount );
    SW_EXPECT_EQUAL( 0, second._notifiedAfterReleaseCount );
}

/**
 * @brief [UIViewModelListenerTest] 구독을 먼저 푼 관찰자는 알림을 받지 않고, 남은 관찰자는 한 번씩 받는다
 */
SW_TEST_CASE( UIViewModelListenerTest, ReleasedObserverIsNotNotified )
{
    UIViewModelListenerTestInternal::Listener first;
    UIViewModelListenerTestInternal::Listener second;
    {
        UIViewModel viewModel;
        first._subscription  = viewModel.subscribeListener( first );
        second._subscription = viewModel.subscribeListener( second );
        first._subscription.reset();
    }
    SW_EXPECT_EQUAL( 0, first._notifiedCount );
    SW_EXPECT_EQUAL( 1, second._notifiedCount );
    SW_EXPECT_FALSE( second._subscription.isActive() );
}

SW_TEST_FILE_END()
