#include "pch.h"

#include "Core/Process/StandardInputReader.h"

#include "Core/Concurrency/Futex.h"
#include "Core/Concurrency/ThreadName.h"
#include "Core/Concurrency/thread.h"

namespace sw
{
    namespace
    {
        /** @brief `stop` 이 막힌 읽기의 취소를 다시 거는 간격입니다. 멈춤 확인과 읽기 진입 사이에 온 취소는 걸린 읽기가 없어 헛돈다 — 그때만 이만큼 늦는다. */
        constexpr uint32 kCancelRetryMilliseconds = 10;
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
        _thread = sw::thread( ThreadCreationKey{}, &StandardInputReader::readLoop, this );
    }

    void StandardInputReader::stop()
    {
        if ( _thread.joinable() )
        {
            _thread.request_stop();
            // 읽기 스레드가 끝났다고 알릴 때까지 기다리며 막힌 읽기를 취소한다. 대개 첫 취소에 끝나고 그 알림이 바로 깨운다.
            while ( _readLoopDone.load( std::memory_order_acquire ) == 0 )
            {
                cancelReadPlatform();
                (void)Futex::waitFor( _readLoopDone, 0, kCancelRetryMilliseconds );
            }
            _thread.join();
        }
        // 버퍼도 놓는다 — 엔진 종료의 누수 보고(기동 뒤 기준선)보다 먼저 멈추는 쪽이 읽고 남긴 용량을 늘어난 메모리로 찍지 않게.
        vector<string>{}.swap( _listLine );
        string{}.swap( _partialLine );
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
