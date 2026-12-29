// EventDispatcherSubsystem — 즉시 발행 · 큐(push → processEvents) · 고정 ID 이벤트 · 채널 필터 · 아레나 넘침(정렬 포함) · 재진입 거절 · 큐에 남은 이벤트의 파괴(clear · 소멸자) ·
// 워커 스레드의 push · 버스 스레드 판정 · 복사한 이벤트의 큐 링크.
#include "pch.h"

#include "Core/Concurrency/thread.h"
#include "Core/Event/EventDispatcherSubsystem.h"
#include "Core/Memory/Memory.h"

#include "Framework/ScopedAssertCapture.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"

namespace sw
{
    /** @brief 안을 보는 테스트 창구입니다(`friend`). */
    struct EventDispatcherSubsystemTestAccess
    {
        /** @brief 큐에 대기 중인 이벤트 수입니다. */
        static size_t getPendingEventCount( const EventDispatcherSubsystem& dispatcher )
        {
            ScopedLock<SpinLock> lock{ dispatcher._queueSpinLock };
            size_t               count = 0;
            for ( const EventBase* pCurrent = dispatcher._queue._pHead; pCurrent != nullptr; pCurrent = pCurrent->_pNext )
            {
                ++count;
            }
            return count;
        }

        /** @brief 구독 표의 (채널, 타입) 칸 수입니다. */
        static size_t getChannelCount( const EventDispatcherSubsystem& dispatcher )
        {
            ScopedLock<SpinLock> lock{ dispatcher._busSpinLock };
            return dispatcher._mapChannelDispatchTable.size();
        }
    };
} // namespace sw

SW_TEST_FILE_BEGIN( TestEvent )

namespace
{
    /** @brief 고정 ID 이벤트(`SW_REGISTER_EVENT_ID`) 테스트가 쓰는 엔진 예약 구간(1..255)의 번호입니다. */
    constexpr sw::EventTypeID kActivateTestEventID = 1;
    constexpr sw::EventTypeID kCloseTestEventID    = 2;
    constexpr sw::EventTypeID kResizeTestEventID   = 3;

    /** @brief 고정 ID 이벤트 테스트용입니다 — 예약 ID 를 쓰는 값 타입의 모양(크기 페이로드)만 흉내 냅니다. */
    struct ResizeTestEvent final : sw::EventBase
    {
        int32 _width{ 0 };
        int32 _height{ 0 };

        SW_REGISTER_EVENT_ID( kResizeTestEventID );
    };

    /** @brief 페이로드 없는 고정 ID 이벤트입니다. */
    struct CloseTestEvent final : sw::EventBase
    {
        SW_REGISTER_EVENT_ID( kCloseTestEventID );
    };

    /** @brief 불리언 하나를 싣는 고정 ID 이벤트입니다. */
    struct ActivateTestEvent final : sw::EventBase
    {
        uint8 _bActive : 1;

        ActivateTestEvent()
            : _bActive{ SW_FALSE }
        {
        }

        SW_REGISTER_EVENT_ID( kActivateTestEventID ); // 매크로가 private: 로 끝난다 — 생성자는 그 앞에 둔다
    };

    int32 s_LastResizeWidth{ 0 };
    int32 s_LastResizeHeight{ 0 };

    /** @brief 리사이즈 이벤트에서 너비·높이를 기록합니다. */
    void onResizeTestEvent( const ResizeTestEvent& e )
    {
        s_LastResizeWidth  = e._width;
        s_LastResizeHeight = e._height;
    }

    bool s_bCloseReceived{ false };
    bool s_bActivateReceived{ false };

    /** @brief 닫기 이벤트를 받았음을 기록합니다. */
    void onCloseTestEvent( const CloseTestEvent& )
    {
        s_bCloseReceived = true;
    }

    /** @brief 활성 이벤트의 값을 기록합니다. */
    void onActivateTestEvent( const ActivateTestEvent& e )
    {
        s_bActivateReceived = e._bActive;
    }

    /** @brief 소멸 횟수를 세는 테스트용 이벤트 — 큐에 남은 것이 실제로 파괴되는지 본다. */
    struct DestructorCountingEvent final : sw::EventBase
    {
        static int32 s_liveCount;

        sw::string _payload; ///< 실제 게임플레이 이벤트처럼 힙을 드는 멤버

        DestructorCountingEvent() { ++s_liveCount; }
        DestructorCountingEvent( const DestructorCountingEvent& other )
            : sw::EventBase( other )
            , _payload{ other._payload }
        {
            ++s_liveCount;
        }
        ~DestructorCountingEvent() override { --s_liveCount; }

        SW_DECLARE_GAMEPLAY_EVENT( DestructorCountingEvent );
    };

    int32 DestructorCountingEvent::s_liveCount = 0;

    // 네임스페이스만 다른 같은 이름의 이벤트 둘 — 이름 글의 해시였던 ID 는 둘이 같아 한쪽 구독자가 다른 형식의 이벤트를 받았다.
    namespace SameNameTestA
    {
        struct SameNameEvent final : sw::EventBase
        {
            int32 _value{ 0 };

            SW_DECLARE_GAMEPLAY_EVENT( SameNameEvent );
        };
    } // namespace SameNameTestA
    namespace SameNameTestB
    {
        struct SameNameEvent final : sw::EventBase
        {
            float32 _arrValue[4]{};

            SW_DECLARE_GAMEPLAY_EVENT( SameNameEvent );
        };
    } // namespace SameNameTestB

    /** @brief `alignof` 가 64 인 이벤트 — 아레나를 넘친 블록도 정렬을 지키는지 본다. */
    struct alignas( 64 ) OverAlignedEvent final : sw::EventBase
    {
        float32 _arrValue[4]{};

        SW_DECLARE_GAMEPLAY_EVENT( OverAlignedEvent );
    };

    /** @brief `PushOnDestroyEvent` 가 사라질 때 닫기 이벤트를 넣을 디스패처입니다. 버리는 호출 동안만 걸어 둔다(그 밖의 사본 소멸은 아무것도 넣지 않는다). */
    sw::EventDispatcherSubsystem* s_pPushOnDestroyTarget{ nullptr };

    /** @brief 사라질 때 디스패처에 이벤트를 하나 더 넣는 이벤트 — 큐를 버리는 길이 소멸자를 큐 잠금 밖에서 부르는지 본다. */
    struct PushOnDestroyEvent final : sw::EventBase
    {
        ~PushOnDestroyEvent() override
        {
            if ( s_pPushOnDestroyTarget != nullptr )
                s_pPushOnDestroyTarget->push( sw::EventDispatcherSubsystem::getDefaultChannel(), CloseTestEvent{} );
        }

        SW_DECLARE_GAMEPLAY_EVENT( PushOnDestroyEvent );
    };
} // namespace

/**
 * @brief 네임스페이스만 다른 같은 이름의 게임플레이 이벤트는 ID 가 다르고, 한 형식의 구독자는 다른 형식의 이벤트를 받지 않는다
 */
SW_TEST_CASE( EventTest, SameNameInAnotherNamespaceIsAnotherEvent )
{
    const SameNameTestA::SameNameEvent eventA;
    const SameNameTestB::SameNameEvent eventB;
    SW_EXPECT_TRUE( eventA.getEventType() != eventB.getEventType() );
    SW_EXPECT_TRUE( eventA.getEventType() >= sw::EventBase::kFirstGameplayTypeID );

    sw::EventDispatcherSubsystem dispatcher;
    uint32                       receivedCountA = 0;
    const sw::Subscription       subscription   = dispatcher.subscribe<SameNameTestA::SameNameEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&receivedCountA]( const SameNameTestA::SameNameEvent& ) { ++receivedCountA; } );
    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), eventB );
    dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), eventB );
    dispatcher.processEvents();
    SW_EXPECT_EQUAL( 0u, receivedCountA );
    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), eventA );
    SW_EXPECT_EQUAL( 1u, receivedCountA );
}

/**
 * @brief [EventTest] 큐를 비우는 일은 부른 쪽이 아니라 디스패처의 용도로 센다 — 엔진 루프 · 모듈 다시 읽기 어디서 불러도 같다
 * @details 변이: `processEvents` 가 제 구간을 열지 않으면 부른 쪽의 `Audio` 가 보인다. 구독자는 용도 없이(`Unknown`) 구독해 지금 태그를 그대로 본다.
 */
SW_TEST_CASE( EventTest, ProcessEventsRunsUnderDispatcherMemoryTag )
{
    if constexpr ( sw::kMemoryTagScopesEnabled )
    {
        sw::EventDispatcherSubsystem dispatcher;
        sw::MemoryTag                seenTag      = sw::MemoryTag::Unknown;
        const sw::Subscription       subscription = [&]()
        {
            const sw::ScopedMemoryTag subscribeScope{ sw::MemoryTag::Unknown };
            return dispatcher.subscribe<CloseTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&seenTag]( const CloseTestEvent& ) { seenTag = sw::Memory::getCurrentMemoryTag(); } );
        }();
        const sw::ScopedMemoryTag callerScope{ sw::MemoryTag::Audio };
        dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), CloseTestEvent{} );
        dispatcher.processEvents();
        SW_EXPECT_TRUE( seenTag == sw::EventDispatcherSubsystem::kSubsystemMemoryTag );
        SW_EXPECT_TRUE( sw::Memory::getCurrentMemoryTag() == sw::MemoryTag::Audio );
    }
}

/**
 * @brief 디스패처 push 와 dispatch
 */
SW_TEST_CASE( EventTest, DispatcherPushAndDispatch )
{
    s_LastResizeWidth  = 0;
    s_LastResizeHeight = 0;

    sw::EventDispatcherSubsystem dispatcher;
    sw::Subscription             subscription = dispatcher.subscribe<ResizeTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), &onResizeTestEvent );

    ResizeTestEvent event;
    event._width  = 1920;
    event._height = 1080;
    dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), event );

    SW_EXPECT_EQUAL( 0, s_LastResizeWidth );

    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), event );

    SW_EXPECT_EQUAL( 1920, s_LastResizeWidth );
    SW_EXPECT_EQUAL( 1080, s_LastResizeHeight );

    subscription.reset();
    dispatcher.clear();
}

/**
 * @brief 닫기·활성화 이벤트
 */
SW_TEST_CASE( EventTest, DispatcherCloseAndActivateEvents )
{
    s_bCloseReceived    = false;
    s_bActivateReceived = false;

    sw::EventDispatcherSubsystem dispatcher;
    const sw::Subscription       closeSubscription    = dispatcher.subscribe<CloseTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), &onCloseTestEvent );
    const sw::Subscription       activateSubscription = dispatcher.subscribe<ActivateTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), &onActivateTestEvent );

    CloseTestEvent    closeEvt;
    ActivateTestEvent activateEvt;
    activateEvt._bActive = SW_TRUE;

    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), closeEvt );
    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), activateEvt );

    SW_EXPECT_TRUE( s_bCloseReceived );
    SW_EXPECT_TRUE( s_bActivateReceived );

    SW_EXPECT_EQUAL( kCloseTestEventID, closeEvt.getEventType() );
    SW_EXPECT_EQUAL( kActivateTestEventID, activateEvt.getEventType() );

    dispatcher.clear();
}

/**
 * @brief 지연 이벤트 큐
 */
SW_TEST_CASE( EventTest, DeferredEventQueueTest )
{
    s_LastResizeWidth  = 0;
    s_LastResizeHeight = 0;

    sw::EventDispatcherSubsystem dispatcher;
    sw::Subscription             subscription = dispatcher.subscribe<ResizeTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), &onResizeTestEvent );

    ResizeTestEvent event;
    event._width  = 2560;
    event._height = 1440;

    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), event );
    SW_EXPECT_EQUAL( 2560, s_LastResizeWidth );
    SW_EXPECT_EQUAL( 1440, s_LastResizeHeight );

    subscription.reset();
    s_LastResizeWidth = 0;
    dispatcher.publish( sw::EventDispatcherSubsystem::getDefaultChannel(), event );
    SW_EXPECT_TRUE_MSG( s_LastResizeWidth == 0, "풀린 구독이 아직 받는다" );
    dispatcher.clear();
}

/**
 * @brief 큐에 넣은 이벤트는 넣은 차례로 나뉘고, 나눈 뒤 큐는 빈다
 */
SW_TEST_CASE( EventTest, QueuedEventsDispatchInPushOrder )
{
    sw::EventDispatcherSubsystem dispatcher;
    sw::vector<int32>            listWidth;
    sw::Subscription             subscription = dispatcher.subscribe<ResizeTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&listWidth]( const ResizeTestEvent& event ) { listWidth.push_back( event._width ); } );

    for ( int32 width = 1; width <= 4; ++width )
    {
        ResizeTestEvent event;
        event._width = width;
        dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), event );
    }
    SW_EXPECT_EQUAL( size_t{ 4 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );

    dispatcher.processEvents();
    SW_REQUIRE_EQUAL( size_t{ 4 }, listWidth.size() );
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_EQUAL( index + 1, listWidth[static_cast<size_t>( index )] );
    }
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );
    subscription.reset();
}

/**
 * @brief 큐의 차례는 채널을 가리지 않는다 — 다른 채널에 먼저 넣은 이벤트가 먼저 나간다
 * @details 변이: 채널마다 줄을 따로 두면 처음 쓴 채널의 이벤트가 모두 앞에 나가 1 · 3 · 2 · 4 가 된다.
 */
SW_TEST_CASE( EventTest, QueuedEventsKeepPushOrderAcrossChannels )
{
    sw::EventDispatcherSubsystem dispatcher;
    sw::vector<int32>            listWidth;
    const sw::hashed_string      firstChannel( "First_Channel" );
    const sw::hashed_string      secondChannel( "Second_Channel" );
    sw::Subscription firstSubscription  = dispatcher.subscribe<ResizeTestEvent>( firstChannel, [&listWidth]( const ResizeTestEvent& event ) { listWidth.push_back( event._width ); } );
    sw::Subscription secondSubscription = dispatcher.subscribe<ResizeTestEvent>( secondChannel, [&listWidth]( const ResizeTestEvent& event ) { listWidth.push_back( event._width ); } );

    for ( int32 width = 1; width <= 4; ++width )
    {
        ResizeTestEvent event;
        event._width = width;
        dispatcher.push( width % 2 == 1 ? firstChannel : secondChannel, event );
    }
    dispatcher.processEvents();
    SW_REQUIRE_EQUAL( size_t{ 4 }, listWidth.size() );
    for ( int32 index = 0; index < 4; ++index )
    {
        SW_EXPECT_EQUAL( index + 1, listWidth[static_cast<size_t>( index )] );
    }
    firstSubscription.reset();
    secondSubscription.reset();
}

/**
 * @brief 채널 필터링
 */
SW_TEST_CASE( EventTest, EventDispatcherChannelFiltering )
{
    sw::EventDispatcherSubsystem dispatcher;

    static int32 s_uiChannelReceived{ 0 };
    static int32 s_audioChannelReceived{ 0 };
    s_uiChannelReceived    = 0; // --test-repeat 의 다음 회차가 앞 회차 값을 보지 않게
    s_audioChannelReceived = 0;

    sw::hashed_string uiChannel( "UI_Channel" );
    sw::hashed_string audioChannel( "Audio_Channel" );

    const sw::Subscription uiSubscription    = dispatcher.subscribe<ResizeTestEvent>( uiChannel, []( const ResizeTestEvent& e ) { s_uiChannelReceived = e._width; } );
    const sw::Subscription audioSubscription = dispatcher.subscribe<ResizeTestEvent>( audioChannel, []( const ResizeTestEvent& e ) { s_audioChannelReceived = e._height; } );

    ResizeTestEvent event;
    event._width  = 1280;
    event._height = 720;

    dispatcher.publish<ResizeTestEvent>( uiChannel, event );
    SW_EXPECT_EQUAL( 1280, s_uiChannelReceived );
    SW_EXPECT_EQUAL( 0, s_audioChannelReceived );

    dispatcher.publish<ResizeTestEvent>( audioChannel, event );
    SW_EXPECT_EQUAL( 720, s_audioChannelReceived );

    dispatcher.clear();
}

/**
 * @brief 64KB 프레임 할당자를 초과하는 대량 이벤트 큐잉 시 오버플로우 메모리 처리 및 0-유실 검증
 */
SW_TEST_CASE( EventTest, FrameAllocatorOverflowFallback )
{
    sw::EventDispatcherSubsystem dispatcher;

    int32 receivedCount{ 0 };
    int32 lastReceivedIndex{ -1 };

    const sw::Subscription subscription = dispatcher.subscribe<ResizeTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&]( const ResizeTestEvent& e )
    {
        ++receivedCount;
        SW_EXPECT_EQUAL( lastReceivedIndex + 1, e._width );
        lastReceivedIndex = e._width;
    } );

    // Push 3000 events (> 90 KB, exceeding default 64KB linear arena)
    constexpr int32 kTotalEvents = 3000;
    for ( int32 index = 0; index < kTotalEvents; ++index )
    {
        ResizeTestEvent evt;
        evt._width  = index;
        evt._height = index * 2;
        dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), evt );
    }

    SW_EXPECT_EQUAL( 0, receivedCount );

    dispatcher.processEvents();

    SW_EXPECT_EQUAL( kTotalEvents, receivedCount );
    SW_EXPECT_EQUAL( kTotalEvents - 1, lastReceivedIndex );

    dispatcher.clear();
}

/**
 * @brief 아레나를 넘쳐 따로 잡은 블록에 든 이벤트도 제 정렬을 지킨다
 * @details 넘친 블록을 정렬 없이 잡으면 `alignof` 가 16 을 넘는 이벤트(SIMD 행렬 등)가 어긋난 주소에 올라간다.
 */
SW_TEST_CASE( EventTest, OverflowBlockKeepsEventAlignment )
{
    sw::EventDispatcherSubsystem dispatcher;
    int32                        receivedCount{ 0 };
    int32                        misalignedCount{ 0 };
    const sw::Subscription       subscription = dispatcher.subscribe<OverAlignedEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&]( const OverAlignedEvent& e )
    {
        ++receivedCount;
        if ( reinterpret_cast<uintptr_t>( &e ) % alignof( OverAlignedEvent ) != 0 )
            ++misalignedCount;
    } );

    constexpr int32 kTotalEvents = 2000; // 이벤트 하나가 64 바이트라 기본 64KB 아레나를 넘친다
    for ( int32 index = 0; index < kTotalEvents; ++index )
    {
        dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), OverAlignedEvent{} );
    }
    dispatcher.processEvents();

    SW_EXPECT_EQUAL( kTotalEvents, receivedCount );
    SW_EXPECT_EQUAL( 0, misalignedCount );
    dispatcher.clear();
}

/**
 * @brief 이벤트 콜백 안에서 `processEvents` · `clear` 를 다시 부르면 거절하고, 바깥 차례는 남은 이벤트를 끝까지 나눠 준다
 * @details 안쪽 차례가 아레나를 되감거나 풀면 바깥이 아직 나눠 주는 이벤트 메모리를 다른 것이 덮는다.
 */
SW_TEST_CASE( EventTest, ReentrantProcessEventsIsRefused )
{
    SW_EXPECT_LOG( SW_ASSERT_LOG_ID );
    sw::test::ScopedAssertCapture assertCapture;
    sw::EventDispatcherSubsystem  dispatcher;
    int32                         receivedCount{ 0 };
    int32                         lastWidth{ -1 };
    const sw::Subscription        subscription = dispatcher.subscribe<ResizeTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&]( const ResizeTestEvent& e )
    {
        ++receivedCount;
        lastWidth = e._width;
        if ( e._width == 0 )
        {
            dispatcher.processEvents();
            dispatcher.clear();
        }
    } );

    for ( int32 index = 0; index < 3; ++index )
    {
        ResizeTestEvent evt;
        evt._width = index;
        dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), evt );
    }
    dispatcher.processEvents();

    SW_EXPECT_EQUAL( 3, receivedCount );
    SW_EXPECT_EQUAL( 2, lastWidth );
    if constexpr ( sw::test::ScopedAssertCapture::kAssertsAreActive )
        SW_EXPECT_EQUAL( 2u, assertCapture.getCount() );
    dispatcher.clear();
}

/**
 * @brief `clear()` 는 큐에 남은 이벤트를 파괴하고 버린다
 * @details `processEvents` 는 방송한 뒤 `pEvent->~EventBase()` 를 부른다. `clear()` 가 큐 맵만
 *          비우고 아레나를 되감으면 안 된다. 이벤트는 아레나에 placement new 로 올라가므로, 소멸자를
 *          부르지 않으면 멤버가 든 힙이 그대로 샌다(게임플레이 이벤트는 `sw::string` 을 든다).
 *          소멸자가 도는지를 살아 있는 개수로 본다.
 */
SW_TEST_CASE( EventTest, ClearDestroysQueuedEvents )
{
    sw::EventDispatcherSubsystem dispatcher;

    DestructorCountingEvent::s_liveCount = 0;
    {
        DestructorCountingEvent queued;
        queued._payload = "게임 세이브 경로처럼 힙을 드는 문자열";
        dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), queued ); // 큐에 복사본이 하나 더 생긴다
        SW_EXPECT_EQUAL( 2, DestructorCountingEvent::s_liveCount );
    }
    // 지역 변수는 죽고 큐에 든 복사본만 남는다.
    SW_EXPECT_EQUAL( 1, DestructorCountingEvent::s_liveCount );
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );

    dispatcher.clear();

    SW_EXPECT_TRUE_MSG( DestructorCountingEvent::s_liveCount == 0,
                        "clear() 가 큐에 남은 이벤트의 소멸자를 부르지 않았다 — 멤버가 든 힙이 샌다" );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );
}

/**
 * @brief 게임 인스턴스가 끝나면 큐에 남은 이벤트만 버리고 구독은 남긴다 — 구독은 건 쪽(살아 있는 게임 인스턴스 · 엔진)이 푼다
 * @details 앞 게임이 마지막 프레임에 넣은 이벤트가 다음 게임의 구독자에게 나가면 안 되고, 타이틀 복귀에서 구독까지 지우면 이어 사는 인스턴스가 이벤트를 잃는다.
 */
SW_TEST_CASE( EventTest, GameInstanceEndDropsQueuedEventsAndKeepsSubscriptions )
{
    sw::EventDispatcherSubsystem dispatcher;
    uint32                       receivedCount = 0;
    const sw::Subscription       subscription  = dispatcher.subscribe<DestructorCountingEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&receivedCount]( const DestructorCountingEvent& ) { ++receivedCount; } );

    DestructorCountingEvent::s_liveCount = 0;
    dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), DestructorCountingEvent{} );
    SW_EXPECT_TRUE( dispatcher.findGameInstanceStateName() != nullptr );
    dispatcher.resetGameInstanceState( sw::GameInstanceBoundary::Ended );
    SW_EXPECT_TRUE( dispatcher.findGameInstanceStateName() == nullptr );
    SW_EXPECT_EQUAL( 0, DestructorCountingEvent::s_liveCount );
    dispatcher.processEvents();
    SW_EXPECT_EQUAL( 0u, receivedCount );

    dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), DestructorCountingEvent{} );
    dispatcher.processEvents();
    SW_EXPECT_EQUAL( 1u, receivedCount );
}

/**
 * @brief 디스패처가 죽을 때도 큐에 남은 이벤트를 파괴한다
 * @details `clear()` 와 같은 계약이다. 소멸자가 큐에 남은 이벤트를 파괴하지 않으면 종료 시점에 그대로 샌다.
 */
SW_TEST_CASE( EventTest, DestructorDestroysQueuedEvents )
{
    DestructorCountingEvent::s_liveCount = 0;
    {
        sw::EventDispatcherSubsystem dispatcher;
        {
            DestructorCountingEvent queued;
            queued._payload = "종료 직전에 밀어 넣은 이벤트";
            dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), queued );
        }
        SW_EXPECT_EQUAL( 1, DestructorCountingEvent::s_liveCount );
    }

    SW_EXPECT_TRUE_MSG( DestructorCountingEvent::s_liveCount == 0,
                        "디스패처가 죽을 때 큐에 남은 이벤트의 소멸자를 부르지 않았다" );
}

/**
 * @brief 다른 스레드에서 `push` 한 이벤트가 퍼내는 스레드에 도착한다
 * @details 이것이 이 클래스가 실제로 쓰이는 방식이자, 교차 스레드로 지원되는 유일한 입구다.
 *          워커가 큐에 밀어 넣고(`_queueSpinLock` + 프레임 아레나가 지킨다), 버스를 퍼내는
 *          스레드가 프레임마다 `processEvents` 로 빼서 방송한다(`Engine::update`).
 *          버스 쪽(subscribe/publish)은 퍼내는 스레드 전용이며 Debug 에서 확인한다.
 */
SW_TEST_CASE( EventTest, PushFromWorkerThreadsReachesPollingThread )
{
    sw::EventDispatcherSubsystem dispatcher;

    int32                  receivedCount = 0;
    int32                  widthSum      = 0;
    const sw::Subscription subscription  = dispatcher.subscribe<ResizeTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&]( const ResizeTestEvent& e )
    {
        ++receivedCount;
        widthSum += e._width;
    } );

    constexpr int32 kThreadCount     = 4;
    constexpr int32 kEventsPerThread = 25;

    sw::thread arrWorker[kThreadCount];
    for ( int32 threadIndex = 0; threadIndex < kThreadCount; ++threadIndex )
    {
        arrWorker[threadIndex] = sw::thread( sw::ThreadTestAccess::getKey(), "TestWorker", [&dispatcher]()
        {
            for ( int32 eventIndex = 0; eventIndex < kEventsPerThread; ++eventIndex )
            {
                ResizeTestEvent resizeEvent;
                resizeEvent._width  = 1;
                resizeEvent._height = 1;
                dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), resizeEvent );
            }
        } );
    }
    for ( sw::thread& worker : arrWorker )
    {
        worker.join();
    }

    SW_EXPECT_EQUAL( static_cast<size_t>( kThreadCount * kEventsPerThread ), sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );

    dispatcher.processEvents();

    SW_EXPECT_EQUAL( kThreadCount * kEventsPerThread, receivedCount );
    SW_EXPECT_EQUAL( kThreadCount * kEventsPerThread, widthSum );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );

    dispatcher.clear();
}

/**
 * @brief 버스 스레드는 큐를 비우는 스레드다 — 주인이 정해지기 전에는 어느 스레드든, 정해진 뒤에는 그 스레드만 바로 발행할 수 있다
 * @details 바로 알리고 싶은 쪽(`GameEventUtil::send`)이 `publish` 와 `push` 를 고르는 물음이다. 주인을 Debug 에서만 기억하면(단언용) 배포본에서
 *          물을 수 없어 게임플레이 이벤트가 늘 큐로 실려 한 프레임 늦는다.
 */
SW_TEST_CASE( EventTest, BusThreadIsTheThreadThatProcessesEvents )
{
    sw::EventDispatcherSubsystem dispatcher;
    bool                         bOtherThreadBeforeOwner = false;
    sw::thread                   before( sw::ThreadTestAccess::getKey(), "TestWorker", [&dispatcher, &bOtherThreadBeforeOwner]()
                      { bOtherThreadBeforeOwner = dispatcher.isBusThread(); } );
    before.join();
    SW_EXPECT_TRUE( bOtherThreadBeforeOwner );
    SW_EXPECT_TRUE( dispatcher.isBusThread() );

    dispatcher.processEvents(); // 이 스레드가 주인이 된다
    SW_EXPECT_TRUE( dispatcher.isBusThread() );
    bool       bOtherThreadAfterOwner = true;
    sw::thread after( sw::ThreadTestAccess::getKey(), "TestWorker", [&dispatcher, &bOtherThreadAfterOwner]()
    { bOtherThreadAfterOwner = dispatcher.isBusThread(); } );
    after.join();
    SW_EXPECT_FALSE( bOtherThreadAfterOwner );
}

/**
 * @brief 복사 · 이동으로 만든 이벤트는 어느 큐에도 매달리지 않은 상태(`_next == nullptr`)로 시작한다
 * @details 큐 링크는 복사하지 않는 것이 계약이다. 생성자가 링크를 목록에 두지 않으면 사본은 그 메모리에 있던 값을 링크로 들고 시작한다 —
 *          그래서 0xFF 로 채운 메모리 위에 만들어 본다.
 */
SW_TEST_CASE( EventTest, CopiedEventStartsUnlinked )
{
    const CloseTestEvent source{};

    alignas( CloseTestEvent ) uint8 arrStorage[sizeof( CloseTestEvent )];
    sw::Memory::set( arrStorage, 0xFF, sizeof( arrStorage ) );
    CloseTestEvent* pCopy = sw_placement_new( arrStorage ) CloseTestEvent( source );
    SW_EXPECT_TRUE( pCopy->_pNext == nullptr );
    pCopy->~CloseTestEvent();

    sw::Memory::set( arrStorage, 0xFF, sizeof( arrStorage ) );
    CloseTestEvent  moveSource{};
    CloseTestEvent* pMoved = sw_placement_new( arrStorage ) CloseTestEvent( std::move( moveSource ) );
    SW_EXPECT_TRUE( pMoved->_pNext == nullptr );
    pMoved->~CloseTestEvent();
}

/**
 * @brief 큐를 버리는 길(`discardQueuedEvents` · `clear`)은 이벤트의 소멸자를 큐 잠금 밖에서 부른다 — 소멸자가 다시 `push` 해도 멈추지 않는다(감사 G)
 * @details 잠금 안에서 부르던 때는 소멸자의 `push` 가 재귀하지 않는 큐 잠금을 다시 잡아 그 자리에서 멈췄다. 소멸자가 넣은 이벤트는 큐에 남고,
 *          `clear` 는 그 이벤트가 든 아레나를 풀지 않는다(다음 `processEvents` 가 온전한 이벤트를 나눈다).
 */
SW_TEST_CASE( EventTest, DiscardingRunsEventDestructorsOutsideTheQueueLock )
{
    sw::EventDispatcherSubsystem dispatcher;
    dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), PushOnDestroyEvent{} );
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );

    s_pPushOnDestroyTarget = &dispatcher;
    dispatcher.discardQueuedEvents();
    s_pPushOnDestroyTarget = nullptr;
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) ); // 소멸자가 넣은 닫기 이벤트

    dispatcher.push( sw::EventDispatcherSubsystem::getDefaultChannel(), PushOnDestroyEvent{} );
    s_pPushOnDestroyTarget = &dispatcher;
    dispatcher.clear();
    s_pPushOnDestroyTarget = nullptr;
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );

    uint32                 receivedCount = 0;
    const sw::Subscription subscription  = dispatcher.subscribe<CloseTestEvent>( sw::EventDispatcherSubsystem::getDefaultChannel(), [&receivedCount]( const CloseTestEvent& ) { ++receivedCount; } );
    dispatcher.processEvents();
    SW_EXPECT_EQUAL( 1u, receivedCount );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::EventDispatcherSubsystemTestAccess::getPendingEventCount( dispatcher ) );
}

/**
 * @brief 구독자가 없는 채널에 발행해도 구독 표에 빈 칸이 생기지 않는다 — 뒤에 구독하면 그때부터 받는다(감사 H)
 */
SW_TEST_CASE( EventTest, PublishWithoutSubscribersLeavesNoChannelEntry )
{
    sw::EventDispatcherSubsystem dispatcher;
    const sw::hashed_string      channel{ "EventTestUnsubscribedChannel" };
    dispatcher.publish( channel, CloseTestEvent{} );
    SW_EXPECT_EQUAL( size_t{ 0 }, sw::EventDispatcherSubsystemTestAccess::getChannelCount( dispatcher ) );

    uint32                 receivedCount = 0;
    const sw::Subscription subscription  = dispatcher.subscribe<CloseTestEvent>( channel, [&receivedCount]( const CloseTestEvent& ) { ++receivedCount; } );
    SW_EXPECT_EQUAL( size_t{ 1 }, sw::EventDispatcherSubsystemTestAccess::getChannelCount( dispatcher ) );
    dispatcher.publish( channel, CloseTestEvent{} );
    SW_EXPECT_EQUAL( 1u, receivedCount );
}

SW_TEST_FILE_END()
