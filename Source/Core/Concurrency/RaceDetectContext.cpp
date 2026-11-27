#include "pch.h"

#include "Core/Concurrency/RaceDetectContext.h"

#if defined( SW_DO_CHECKS )
    #include <cstdio>
    #include <functional>
    #include <thread>
#endif

namespace sw
{
    namespace
    {
        /** @brief 걸린 경합 보고 함수입니다. 경합을 찾았을 때만 읽습니다. */
        ObserverSlot<DataRaceReportSignature> s_reportFunctionSlot{};

#if defined( SW_DO_CHECKS )
        static constexpr uint32 kWriterBitShift = 16;
        static constexpr uint32 kCountMask      = 0xFFFF;
        static constexpr uint32 kWriterUnit     = 1u << kWriterBitShift;

        /**
         * @brief 현재 스레드를 가리키는 0 이 아닌 값입니다.
         * @details 0 은 "주인 없음" 을 뜻하므로 쓸 수 없습니다. 해시가 0 으로 나오는 드문 경우에는 1 로 바꿉니다. 어떤 값이든
         *          스레드마다 다르기만 하면 되기 때문입니다.
         */
        uint64 currentThreadID()
        {
            const uint64 id = static_cast<uint64>( std::hash<std::thread::id>{}( std::this_thread::get_id() ) );
            return ( id != 0 ) ? id : 1;
        }
#endif
    } // namespace
} // namespace sw

namespace sw
{
    RaceDetectContext::ReportFunctionSubscription RaceDetectContext::bindReportFunction( DataRaceReportFunction pFunction )
    {
        return s_reportFunctionSlot.bind( pFunction );
    }

    RaceDetectContext::ReportFunctionSuspension RaceDetectContext::suspendReportFunction()
    {
        return ReportFunctionSuspension{ s_reportFunctionSlot };
    }

    DataRaceReportFunction RaceDetectContext::getReportFunction()
    {
        return s_reportFunctionSlot.get();
    }

#if defined( SW_DO_CHECKS )
    bool RaceDetectContext::isOwnedByCurrentThread() const
    {
        const uint64 ownerID = _ownerThreadID.load( std::memory_order_relaxed );
        return ownerID != 0 && ownerID == currentThreadID();
    }

    /**
     * @brief 읽기 구간에 들어갑니다.
     */
    void RaceDetectContext::enterRead()
    {
        // 하위 16비트(읽기 수)를 원자적으로 1 올린다
        uint32 oldState = _state.fetch_add( 1, std::memory_order_acquire );
        uint32 writers  = oldState >> kWriterBitShift;
        uint32 readers  = oldState & kCountMask;

        if ( writers == 0 )
        {
            // 처음 들어온 스레드가 주인이 된다. 읽기끼리는 서로 보고하지 않으므로 누가 주인이어도 상관없다.
            if ( readers == 0 )
                _ownerThreadID.store( currentThreadID(), std::memory_order_relaxed );
            return;
        }

        // 쓰는 스레드가 있다. 그 스레드가 현재 스레드 자신이면 레이스가 아니다(같은 스레드의 재진입).
        if ( isOwnedByCurrentThread() )
            return;

        triggerDataRace( "Concurrent read/write access detected! (Reader entered while Writer is active)" );
    }

    /**
     * @brief 읽기 구간에서 나옵니다.
     */
    void RaceDetectContext::exitRead()
    {
        // 마지막 하나가 나가면 주인 자리를 비운다.
        if ( _state.fetch_sub( 1, std::memory_order_release ) == 1 )
            _ownerThreadID.store( 0, std::memory_order_relaxed );
    }

    /**
     * @brief 쓰기 구간(독점)에 들어갑니다.
     */
    void RaceDetectContext::enterWrite()
    {
        // 상위 16비트(쓰기 수)를 원자적으로 1 올린다
        uint32 oldState = _state.fetch_add( kWriterUnit, std::memory_order_acquire );
        uint32 readers  = oldState & kCountMask;
        uint32 writers  = oldState >> kWriterBitShift;

        if ( writers == 0 && readers == 0 )
        {
            _ownerThreadID.store( currentThreadID(), std::memory_order_relaxed );
            return;
        }

        // 이미 누가 들어와 있다. 그게 현재 스레드 자신이면 레이스가 아니다(같은 스레드의 재진입).
        // 쓰기 가드를 잡은 채 같은 객체의 다른 가드 메서드를 부르는 경우가 그렇다.
        if ( isOwnedByCurrentThread() )
            return;

        // 다른 쓰기가 이미 진행 중이면 쓰기/쓰기 충돌
        if ( writers > 0 )
            triggerDataRace( "Concurrent write/write access detected! (Writer entered while another Writer is active)" );
        // 읽기가 진행 중이면 읽기/쓰기 충돌
        else
            triggerDataRace( "Concurrent read/write access detected! (Writer entered while Reader is active)" );
    }

    /**
     * @brief 쓰기 구간에서 나옵니다.
     */
    void RaceDetectContext::exitWrite()
    {
        if ( _state.fetch_sub( kWriterUnit, std::memory_order_release ) == kWriterUnit )
            _ownerThreadID.store( 0, std::memory_order_relaxed );
    }

    /**
     * @brief 레이스를 찾았을 때 보고 함수(로그 · 콜 스택)를 부르고 디버거에서 멈춥니다.
     */
    void RaceDetectContext::triggerDataRace( const utf8* pMessage )
    {
        const uint32                 state   = _state.load( std::memory_order_relaxed );
        const uint32                 readers = state & kCountMask;
        const uint32                 writers = ( state >> kWriterBitShift ) & kCountMask;
        const DataRaceReportFunction pReport = s_reportFunctionSlot.get();
        // 보고 스택은 지금(늦게 들어온) 스레드 것뿐이다 — 먼저 들어와 있던 스레드(주인)를 id 로 함께 적어 상대를 찾을 수 있게 한다.
        // id 는 GL 컨텍스트 로그 · 크래시 보고와 같은 `std::hash<std::thread::id>` 값이라 렌더 스레드 등과 맞춰 볼 수 있다.
        char arrMessage[256]{};
        (void)std::snprintf( arrMessage, sizeof( arrMessage ), "%s (this thread %llu, already inside: thread %llu)", pMessage,
                             static_cast<unsigned long long>( currentThreadID() ), static_cast<unsigned long long>( _ownerThreadID.load( std::memory_order_relaxed ) ) );
        if ( pReport != nullptr )
            pReport( arrMessage, this, readers, writers );

        SW_DEBUG_BREAK();
    }
#endif
} // namespace sw
