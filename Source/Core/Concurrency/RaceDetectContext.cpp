#include "pch.h"

#include "Core/Concurrency/RaceDetectContext.h"

#include "Core/Concurrency/thread.h"

namespace sw
{
    namespace
    {
        /** @brief 걸린 경합 보고 함수입니다. 경합을 찾았을 때만 읽습니다. */
        Subscription::Target<DataRaceReportSignature, Subscription::Capacity::Single> s_reportFunctionTarget{};

#if defined( SW_DO_CHECKS )
        constexpr uint32 kWriterBitShift = 16;
        constexpr uint32 kCountMask      = 0xFFFF;
        constexpr uint32 kWriterUnit     = 1u << kWriterBitShift;
        /** @brief 둘 이상의 스레드가 읽고 있다는 표시입니다. `getCurrentThreadID()` 는 이 값을 내지 않습니다. */
        constexpr uint64 kSharedReaders = ~uint64{ 0 };

        /**
         * @brief 현재 스레드를 가리키는 값입니다. 0(주인 없음)과 kSharedReaders 는 아닙니다.
         * @details 해시가 그 둘로 나오는 드문 경우에는 1 로 바꿉니다. 스레드마다 다르기만 하면 되기 때문입니다.
         */
        uint64 getCurrentThreadID()
        {
            const uint64 id = ThreadUtil::getCurrentThreadNumber();
            return ( id != 0 && id != kSharedReaders ) ? id : 1;
        }
#endif
    } // namespace

    Subscription RaceDetectContext::registerReportFunction( DataRaceReportFunction pFunction )
    {
        return s_reportFunctionTarget.bind( pFunction );
    }

    RaceDetectContext::ReportFunctionSuspension RaceDetectContext::suspendReportFunction()
    {
        return ReportFunctionSuspension{ s_reportFunctionTarget };
    }

    DataRaceReportFunction RaceDetectContext::getReportFunction()
    {
        return s_reportFunctionTarget.get();
    }

#if defined( SW_DO_CHECKS )
    /**
     * @brief 읽기 구간에 들어갑니다.
     */
    void RaceDetectContext::enterRead()
    {
        // 하위 16비트(읽기 수)를 원자적으로 1 올린다
        const uint32 oldState = _state.fetch_add( 1, std::memory_order_acquire );
        const uint32 writers  = oldState >> kWriterBitShift;
        const uint32 readers  = oldState & kCountMask;
        const uint64 threadID = getCurrentThreadID();

        // 읽기 주인은 읽기가 모두 한 스레드일 때만 그 스레드다. 다른 스레드가 섞이면 kSharedReaders 로 두어, 그 뒤 쓰기가 재진입으로 넘어가지 않게 한다.
        if ( readers == 0 )
            _readerThreadID.store( threadID, std::memory_order_relaxed );
        else if ( _readerThreadID.load( std::memory_order_relaxed ) != threadID )
            _readerThreadID.store( kSharedReaders, std::memory_order_relaxed );

        // 쓰는 스레드가 현재 스레드 자신이면 레이스가 아니다(같은 스레드의 재진입).
        if ( writers == 0 || _writerThreadID.load( std::memory_order_relaxed ) == threadID )
            return;

        triggerDataRace( "Concurrent read/write access detected! (Reader entered while Writer is active)" );
    }

    /**
     * @brief 읽기 구간에서 나옵니다.
     */
    void RaceDetectContext::exitRead()
    {
        // 마지막 읽기가 나가면 읽기 주인 자리를 비운다(쓰기 수는 보지 않는다).
        if ( ( _state.fetch_sub( 1, std::memory_order_release ) & kCountMask ) == 1 )
            _readerThreadID.store( 0, std::memory_order_relaxed );
    }

    /**
     * @brief 쓰기 구간(독점)에 들어갑니다.
     */
    void RaceDetectContext::enterWrite()
    {
        // 상위 16비트(쓰기 수)를 원자적으로 1 올린다
        const uint32 oldState = _state.fetch_add( kWriterUnit, std::memory_order_acquire );
        const uint32 readers  = oldState & kCountMask;
        const uint32 writers  = oldState >> kWriterBitShift;
        const uint64 threadID = getCurrentThreadID();

        if ( writers == 0 )
            _writerThreadID.store( threadID, std::memory_order_relaxed );

        // 들어와 있는 읽기 · 쓰기가 모두 현재 스레드 자신이면 레이스가 아니다(같은 스레드의 재진입).
        // 쓰기 가드를 잡은 채 같은 객체의 다른 가드 메서드를 부르는 경우가 그렇다.
        const bool bWritersAreMine = writers == 0 || _writerThreadID.load( std::memory_order_relaxed ) == threadID;
        const bool bReadersAreMine = readers == 0 || _readerThreadID.load( std::memory_order_relaxed ) == threadID;
        if ( bWritersAreMine && bReadersAreMine )
            return;

        if ( bWritersAreMine == false )
            triggerDataRace( "Concurrent write/write access detected! (Writer entered while another Writer is active)" );
        else
            triggerDataRace( "Concurrent read/write access detected! (Writer entered while Reader is active)" );
    }

    /**
     * @brief 쓰기 구간에서 나옵니다.
     */
    void RaceDetectContext::exitWrite()
    {
        // 마지막 쓰기가 나가면 쓰기 주인 자리를 비운다(읽기 수는 보지 않는다).
        if ( ( _state.fetch_sub( kWriterUnit, std::memory_order_release ) >> kWriterBitShift ) == 1 )
            _writerThreadID.store( 0, std::memory_order_relaxed );
    }

    /**
     * @brief 레이스를 찾았을 때 보고 함수(로그 · 콜 스택)를 부르고 디버거에서 멈춥니다.
     */
    void RaceDetectContext::triggerDataRace( const utf8* pMessage )
    {
        const uint32                 state   = _state.load( std::memory_order_relaxed );
        const uint32                 readers = state & kCountMask;
        const uint32                 writers = ( state >> kWriterBitShift ) & kCountMask;
        const DataRaceReportFunction pReport = s_reportFunctionTarget.get();
        // 보고 스택은 지금(늦게 들어온) 스레드 것뿐이다 — 먼저 들어와 있던 스레드(쓰기 · 읽기 주인)를 id 로 함께 적어 상대를 찾을 수 있게 한다.
        // id 는 GL 컨텍스트 로그 · 교착 보고와 같은 `ThreadUtil::getThreadNumber` 값이라 렌더 스레드 등과 맞춰 볼 수 있다.
        utf8 arrMessage[internal::kLowLevelMessageCapacity];
        internal::LowLevelReportUtil::formatLowLevelMessage( arrMessage, internal::kLowLevelMessageCapacity, "%s (this thread %llu, already inside: writer %llu, reader %llu)", pMessage,
                                                             static_cast<unsigned long long>( getCurrentThreadID() ), static_cast<unsigned long long>( _writerThreadID.load( std::memory_order_relaxed ) ),
                                                             static_cast<unsigned long long>( _readerThreadID.load( std::memory_order_relaxed ) ) );
        // 보고 함수의 로그는 비동기 큐라 아래 멈춤에서 잃을 수 있다. 다른 멈춤 자리(`reportIndexOutOfRange` · `printAssertFailure`)처럼 stderr 에 먼저 동기로 남긴다.
        SW_LOW_LEVEL_ERROR_ID( "RaceDetectContext.DataRace", "%s", arrMessage );
        if ( pReport != nullptr )
            pReport( arrMessage, this, readers, writers );

        SW_DEBUG_BREAK();
    }
#endif
} // namespace sw
