#include "pch.h"

#include "Core/Process/StandardInputReader.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/FatalFormat.h"

namespace sw
{
    namespace
    {
        /** @brief `stop` 이 막힌 읽기의 취소를 다시 거는 간격입니다. 멈춤 확인과 읽기 진입 사이에 온 취소는 걸린 읽기가 없어 헛돈다 — 그때만 이만큼 늦는다. */
        constexpr uint32 kCancelRetryMilliseconds = 10;
        /** @brief 취소를 다시 거는 횟수의 상한입니다(간격과 곱해 5 초). 취소가 듣지 않는 입력이면 종료가 영영 서지 않게 오류로 멈춘다. */
        constexpr uint32 kMaxCancelRetry = 500;
    } // namespace

    StandardInputReader::StandardInputReader()
        : _thread{}
        , _mutex{}
        , _listLine{}
        , _partialLine{}
        , _endOfInput{ 0 }
        , _readLoopDone{ 0 }
    {
    }

    StandardInputReader::~StandardInputReader()
    {
        stop();
    }

    void StandardInputReader::start()
    {
        if ( _thread.joinable() )
            return;
        _readLoopDone.store( 0, std::memory_order_release );
        _endOfInput.store( 0 ); // 앞 실행이 입력 끝을 봤어도 다시 띄운 읽기는 처음부터 읽는다
        _thread = sw::thread( ThreadCreationKey{}, &StandardInputReader::readLoop, this );
    }

    void StandardInputReader::stop()
    {
        if ( _thread.joinable() )
        {
            _thread.request_stop();
            // 읽기 스레드가 끝났다고 알릴 때까지 기다리며 막힌 읽기를 취소한다. 대개 첫 취소에 끝나고 그 알림이 바로 깨운다.
            uint32 retryCount = 0;
            while ( _readLoopDone.load( std::memory_order_acquire ) == 0 )
            {
                if ( retryCount == kMaxCancelRetry )
                    reportFatalError( "표준 입력 읽기 스레드가 취소를 %# 번 걸어도 끝나지 않았다", kMaxCancelRetry );
                ++retryCount;
                cancelReadPlatform();
                (void)Futex::waitFor( _readLoopDone, 0, kCancelRetryMilliseconds );
            }
            _thread.join();
        }
        // 버퍼도 놓는다 — 엔진 종료의 누수 보고(기동 뒤 기준선)보다 먼저 멈추는 쪽이 읽고 남긴 용량을 늘어난 메모리로 찍지 않게.
        {
            ScopedLock<mutex> lock{ _mutex };
            vector<string>{}.swap( _listLine );
        }
        string{}.swap( _partialLine );
        _pendingHighSurrogate = 0;
    }

    void StandardInputReader::pollLines( vector<string>& outListLine )
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( string& line : _listLine )
        {
            outListLine.push_back( std::move( line ) );
        }
        _listLine.clear();
    }

    void StandardInputReader::readLoop( const StopToken& stopToken )
    {
        ThreadName::setCurrentThreadName( "StandardInput" );
        string line;
        while ( stopToken.isStopRequested() == false )
        {
            if ( readLinePlatform( stopToken, line ) == false )
            {
                if ( _endOfInput.load() != 0 )
                    break; // 입력이 닫혔다 — 프로세스는 계속 돈다(신호 · 서비스 정지 · 다른 길로 끝낸다)
                continue;
            }
            ScopedLock<mutex> lock{ _mutex };
            _listLine.push_back( line );
        }
        _readLoopDone.store( 1, std::memory_order_release );
        Futex::wakeAll( _readLoopDone );
    }
} // namespace sw
