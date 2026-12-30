#include "pch.h"

#include "Core/Log/Backend/AsyncLogBackend.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/CharUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Concurrency/thread.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Output/ConsoleLogOutput.h"
#include "Core/Log/Output/FileLogOutput.h"
#include "Core/Log/Output/ILogOutput.h"
#include "Core/Log/Output/JSONLinesLogOutput.h"
#include "Core/Memory/Memory.h"
#include "Core/Process/Process.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/MonotonicClock.h"
#include "Core/Time/WallClock.h"

namespace sw
{
    namespace
    {
        /**
         * @struct LogReentryDepth
         * @brief 이 스레드가 백엔드 안에서 되돌아 들어온 깊이입니다. 스레드마다 다른 값이라 백엔드 멤버로 둘 수 없어 한 `thread_local` 에 모읍니다.
         */
        struct LogReentryDepth
        {
            /**
             * @brief 지금 출력 장치의 `write` 를 부르는 중인 깊이입니다(`OutputSet::Snapshot::write`).
             * @details 안전망입니다. 이 백엔드의 락은 로그를 부르는 구간에 쥐지 않게 짰지만(`OutputSet`), 장치는 자기 락을 쥔 채 `write` 하고
             *          그 안에서 남기는 로그를 백엔드가 막을 형식이 없습니다. 그 로그가 같은 장치의 `write` 로 되돌아오면 장치 락에서 영구 정지하거나(재진입 불가)
             *          끝없이 되풀이합니다. 그래서 이 깊이가 0 이 아닐 때 들어온 로그는 큐에 넣지 않고 stderr 로 바로 씁니다(버리지 않는다).
             *          `open` · `close` 에는 걸지 않습니다 — 그 안의 로그는 정상 경로로 가야 하고, 장치가 락을 쥐지 않는 것이 계약입니다(`ILogOutput::open`).
             */
            uint32 deviceWrite{ 0 };

            /// @brief 지금 "잠금을 쥔 채 로그" 단언을 보고하는 중인 깊이입니다. 단언의 보고도 로그로 오므로 그 줄은 다시 단언하지 않는다.
            uint32 heldLockReport{ 0 };
        };
        thread_local LogReentryDepth t_reentryDepth{};

        /**
         * @brief 스레드마다 둔 날짜 문자열 캐시입니다. 같은 초 안의 줄은 달력 변환(`WallClock::toLocalCalendar`) · 포맷을 다시 하지 않습니다.
         * @details 시각은 백엔드와 상관없는 값이라 스레드마다 하나면 되고, 잠금이 필요 없습니다(전에는 백엔드의 뮤텍스 하나를 모든 생산자가 줄마다 잡았다).
         */
        struct LogDateCache
        {
            static constexpr int64 kNoDateSecond = -1; ///< 아직 날짜를 푼 적이 없다
            int64                  _unixSeconds{ kNoDateSecond };
            int32                  _year{ 0 };
            int32                  _month{ 0 };
            int32                  _day{ 0 };
            int32                  _hour{ 0 };
            utf8                   _arrDate[LocalCalendarTime::kDisplayTextLength + 1]{};
        };

        thread_local LogDateCache t_logDateCache{};

        // 이 안의 서식은 모두 자르는 이름(`*Truncated`)이다. 넘침을 멈춤으로 알리는 길(`SW_LOW_LEVEL_FATAL`)이 다시 이 백엔드로 로그를 쓴다.
        struct AsyncLogBackendInternal
        {
            static constexpr uint8  kDeleteByte    = 0x7F; ///< ASCII DEL — 제어 문자다
            static constexpr size_t kEscapeReserve = 16;   ///< 바꾼 글자 몇 개 몫

            static constexpr const utf8* kDefaultLogTag  = "Engine";  ///< 태그 없이 남긴 줄의 태그
            static constexpr const utf8* kDefaultLogFile = "unknown"; ///< 파일 없이 남긴 줄의 파일

            /** @brief 로그 줄에 찍는 시각 문자열(밀리초까지)과, 레코드가 나르는 달력 값(로그 파일 이름용)입니다. */
            struct DateText
            {
                fixed_string<constant::buffer::kMax32> _text{};
                int32                                  _year{ 0 };
                int32                                  _month{ 0 };
                int32                                  _day{ 0 };
                int32                                  _hour{ 0 };
            };

            /** @brief 사건의 시각 @p time 을 지역 달력 글로 바꿉니다. 같은 초 안에서는 스레드의 캐시를 재사용합니다. */
            static DateText makeDateText( UnixMilliseconds time )
            {
                DateText      dateText{};
                LogDateCache& cache       = t_logDateCache;
                const int64   unixSeconds = time.toSeconds();
                if ( unixSeconds != cache._unixSeconds )
                {
                    // 로그 줄은 날짜를 못 바꿔도 남긴다 — 바꾸지 못한 시각(플랫폼 범위 밖)은 0 날짜로 찍혀 눈에 띈다.
                    LocalCalendarTime localTime{};
                    (void)WallClock::toLocalCalendar( unixSeconds, localTime );
                    localTime.writeDisplayText( cache._arrDate ); // 칸마다 0 을 채운 고정 폭이라 줄을 글자 차례로 정렬해도 시간 차례다
                    cache._unixSeconds = unixSeconds;
                    cache._year        = localTime._year;
                    cache._month       = localTime._month;
                    cache._day         = localTime._day;
                    cache._hour        = localTime._hour;
                }
                // 밀리초는 줄마다 다르다 — 미룬 줄이 같은 초 안의 다른 줄보다 먼저 남았는지 글에서도 보인다(언리얼 로그 줄의 밀리초와 같다).
                formatstring( dateText._text, "%#.%03d", cache._arrDate, static_cast<int32>( time.count() % constant::time::kMillisecondsPerSecond ) );
                dateText._year  = cache._year;
                dateText._month = cache._month;
                dateText._day   = cache._day;
                dateText._hour  = cache._hour;
                return dateText;
            }

            /** @brief 시계 레이블(`Logger::setClockNumber` — 전용 서버의 틱, 리슨 호스트의 프레임)입니다. 남긴 순간 정하지 않았으면 빈 글입니다. */
            static fixed_string<constant::buffer::kMax32> makeClockTag( const LogEvent::Metadata& metadata )
            {
                fixed_string<constant::buffer::kMax32> tickTag{};
                if ( metadata._bHasClock )
                    formatstring( tickTag, ( metadata._clock == LogClock::Frame ) ? "[frame=%#] " : "[tick=%#] ", metadata._clockNumber );
                return tickTag;
            }

            /**
             * @brief 줄의 종류 id(`SW_LOG_WARNING_ID` · `SW_LOG_ERROR_ID`)를 본문 앞에 붙일 꼬리표 `[id:영역.사건] ` 로 만듭니다. id 가 없으면 빈 글입니다.
             * @details 자식 프로세스의 출력만 본 쪽(시나리오의 로그 게이트)도 허용 목록의 id 로 줄을 가릴 수 있게 한다. 줄 전체가 버퍼를 넘으면 `formatLine` 이 자른다.
             */
            static fixed_string<constant::buffer::kMax128> makeIDTag( const utf8* pID )
            {
                fixed_string<constant::buffer::kMax128> idTag{};
                if ( StringUtil::isNullOrEmpty( pID ) == false )
                    formatstring( idTag, "%#%#%#", ParsedLogLine::kIDTagOpen, pID, ParsedLogLine::kIDTagClose );
                return idTag;
            }

            /**
             * @brief 로그 한 줄을 @p outBuffer 에 한 번만 포맷합니다(스택 버퍼라 힙 할당이 없다). 범주는 id 꼬리표가 담는다(따로 칸이 없다).
             * @details 버퍼를 0 으로 채우지 않는다. 쓴 글 뒤에 널 하나만 둔다(줄마다 8 KB 를 두 번 채우던 몫).
             */
            static void formatLine( utf8 ( &outBuffer )[constant::buffer::kMax8192], const DateText& dateText, LogLevel level, const utf8* pTag, const utf8* pTickTag,
                                    const utf8* pContextTag, const utf8* pIDTag, const utf8* pMessage, const utf8* pFile, int32 line )
            {
                const utf8* pHeader = ParsedLogLine::getLevelLabel( level ); // 읽는 쪽(`ParsedLogLine::tryParse`)과 같은 표
                (void)formatstring( outBuffer, constant::buffer::kMax8192, "[%#] [%#] [%#] %#%#%#%#%#\n -> %#:%#\n", dateText._text.c_str(), pTag, pHeader, pTickTag,
                                    pContextTag, ParsedLogLine::kMessageSeparator, pIDTag, pMessage, pFile, line );
            }

            /** @brief 본문에 텍스트 줄의 모양을 바꾸는 글자(줄바꿈 · 탭 밖의 제어 문자)가 있으면 true 입니다. */
            static bool needsLineEscape( string_view message )
            {
                return ContainerUtil::containsIf( message, &isEscapedControl );
            }

            /** @brief 텍스트 줄에서 바꿀 제어 문자(줄바꿈 포함, 탭 제외)면 true 입니다. */
            static bool isEscapedControl( utf8 ch )
            {
                const uint8 byte = static_cast<uint8>( ch );
                return ch != '\t' && ( byte < ' ' || byte == kDeleteByte );
            }

            /**
             * @brief 본문이 텍스트 줄을 흉내내지 못하게 바꾼 사본입니다. 줄바꿈 뒤에는 공백 하나를 둔다(이어지는 줄은 칸 0 에서 시작하지 않는다 —
             *        `ParsedLogLine::tryParse` 는 공백으로 시작하는 줄을 머리로 읽지 않는다). 그 밖의 제어 문자는 `\xNN` 이다(`StringUtil::escapeInvalidUTF8` 와 같은 꼴).
             * @details 여러 줄 본문(단언 보고)은 그대로 여러 줄로 읽히고, 본문에 든 `\n[…] [Error] - [id:X]` 가 자식 출력을 읽는 쪽에 가짜 Error 줄로 보이지 않는다.
             */
            static string escapeLineBreaks( string_view message )
            {
                string escaped;
                escaped.reserve( message.size() + kEscapeReserve );
                for ( const utf8 ch : message )
                {
                    if ( ch == '\n' )
                    {
                        escaped.append( "\n " );
                    }
                    else if ( isEscapedControl( ch ) )
                    {
                        utf8 arrDigit[2]{};
                        CharUtil::writeHexDigits( arrDigit, static_cast<uint8>( ch ), 2, HexCase::Upper );
                        escaped.append( "\\x" );
                        escaped.append( arrDigit, 2 );
                    }
                    else
                    {
                        escaped.push_back( ch );
                    }
                }
                return escaped;
            }
        };
    } // namespace

    AsyncLogBackend::OutputSet::OutputSet()
        : _mutex{}
        , _listOutput{}
        , _bNeedsStructured{ false }
    {
    }

    bool AsyncLogBackend::OutputSet::add( unique_ptr<ILogOutput> output, const bool bOpen )
    {
        if ( output == nullptr )
            return false;
        const bool bStructured = output->needsStructuredProperties();

        // 락 안에서는 목록만 만진다. 거절 경고(`SW_LOG_WARNING`)는 이 백엔드로 되돌아와 같은 `_mutex` 를 잡고(`Snapshot`),
        // 리스너가 있으면 방송(`_onLogWritten`)까지 하므로 락 밖에서 남긴다.
        // 상한을 여기서 확인한다. 디스패치는 고정 배열로 복사해 가므로, 일단 받아 두면 열어 놓고도 한 줄도 받지 못하는
        // 장치가 생긴다. 그 실패는 붙인 쪽에서 보이지 않는다.
        bool bRejected{ false };
        {
            scoped_lock<mutex> lock{ _mutex };
            bRejected = _listOutput.size() >= kMaxOutput;
        }

        if ( bRejected == false )
        {
            // 열기도 락 밖이다 — 장치가 열다가 남기는 로그가 되돌아온다.
            if ( bOpen )
                (void)output->open(); // 열지 못한 출력은 쓰기를 무시한다 — 장치가 이유를 남긴다

            // 열기 사이에 다른 스레드가 자리를 채웠을 수 있어 같은 락 안에서 다시 확인하고 넣는다.
            scoped_lock<mutex> lock{ _mutex };
            bRejected = _listOutput.size() >= kMaxOutput;
            if ( bRejected == false )
            {
                _listOutput.push_back( std::move( output ) );
                if ( bStructured )
                    _bNeedsStructured.store( true, std::memory_order_release );
            }
        }

        if ( bRejected )
        {
            SW_LOG_WARNING_ID( "Log.OutputRejected", "At most %# log outputs are allowed. Rejecting the extra one.", kMaxOutput );
            return false;
        }
        return true;
    }

    AsyncLogBackend::OutputSet::Snapshot AsyncLogBackend::OutputSet::snapshot()
    {
        scoped_lock<mutex> lock{ _mutex };
        return copyLocked();
    }

    bool AsyncLogBackend::OutputSet::trySnapshot( Snapshot& outSnapshot )
    {
        if ( _mutex.try_lock() == false )
            return false;
        outSnapshot = copyLocked();
        _mutex.unlock();
        return true;
    }

    AsyncLogBackend::OutputSet::Snapshot AsyncLogBackend::OutputSet::copyLocked() const
    {
        Snapshot snapshot;
        for ( const unique_ptr<ILogOutput>& output : _listOutput )
        {
            if ( output != nullptr && snapshot._count < kMaxOutput )
                snapshot._arrDevice[snapshot._count++] = output.get();
        }
        return snapshot;
    }

    uint32 AsyncLogBackend::OutputSet::Snapshot::openAll() const
    {
        uint32 failedCount{ 0 };
        for ( uint32 index = 0; index < _count; ++index )
        {
            if ( _arrDevice[index]->open() == false )
                ++failedCount;
        }
        return failedCount;
    }

    void AsyncLogBackend::OutputSet::Snapshot::closeAll() const
    {
        for ( uint32 index = 0; index < _count; ++index )
        {
            _arrDevice[index]->close();
        }
    }

    void AsyncLogBackend::OutputSet::Snapshot::write( const LogRecord& record ) const
    {
        ++t_reentryDepth.deviceWrite;
        for ( uint32 index = 0; index < _count; ++index )
        {
            _arrDevice[index]->write( record );
        }
        --t_reentryDepth.deviceWrite;
    }

    void AsyncLogBackend::OutputSet::Snapshot::writeWithoutWaiting( const LogRecord& record ) const
    {
        for ( uint32 index = 0; index < _count; ++index )
        {
            _arrDevice[index]->writeWithoutWaiting( record );
        }
    }

    void AsyncLogBackend::OutputSet::Snapshot::flushWithoutWaiting() const
    {
        for ( uint32 index = 0; index < _count; ++index )
        {
            _arrDevice[index]->flushWithoutWaiting();
        }
    }

    AsyncLogBackend::Writer::Writer( OutputSet& outputSet )
        : _outputSet{ outputSet }
        , _pQueue{ make_unique<ConcurrentQueue<LogRecord, kQueueCapacity>>() }
        , _workerThread{}
        , _cv{}
        , _cvMutex{}
        , _bIsRunning{ false }
        , _bStarted{ false }
        , _bWorkerSleeping{ false }
    {
    }

    AsyncLogBackend::Writer::~Writer()
    {
        stop();
    }

    void AsyncLogBackend::Writer::start()
    {
        _bIsRunning.store( true, std::memory_order_release );
        _workerThread = sw::thread( ThreadCreationKey{}, "Logger", &Writer::workerLoop, this );
        _bStarted     = true;
    }

    void AsyncLogBackend::Writer::stop()
    {
        if ( _bStarted == false )
            return;

        _bIsRunning.store( false, std::memory_order_release );
        _cv.notify_all();

        if ( _workerThread.joinable() )
            _workerThread.join();

        flushQueue();
        _bStarted = false;
    }

    void AsyncLogBackend::Writer::workerLoop()
    {
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        // 파일 출력은 Warning 이하를 stdio 버퍼에 둔다(줄마다 fflush 하면 느리다). 버퍼가 찰 때까지 디스크에 닿지 않으면, 로그 크기로 자식이 일하는지 보는 감시
        // (`AutomationPerBackend`)가 드문드문 줄을 내며 일하는 자식(긴 셰이더 컴파일의 진행 줄)을 멈춘 것으로 보고 죽였다. 쉬는 동안 쓴 것이 있으면 간격마다 내보낸다
        // (언리얼 로그 파일 출력의 주기 flush 와 같은 자리).
        constexpr Duration   kIdleFlushInterval = Duration::fromSeconds( 1 );
        bool                 bUnflushed         = false;
        MonotonicNanoseconds lastFlush          = MonotonicClock::now();
        while ( _bIsRunning.load( std::memory_order_acquire ) || _pQueue->empty() == false )
        {
            LogRecord record;
            bool      bProcessedAny = false;
            while ( _pQueue->dequeue( record ) )
            {
                bProcessedAny = true;
                _outputSet.snapshot().write( record );
            }
            bUnflushed = bUnflushed || bProcessedAny;
            if ( bUnflushed && MonotonicClock::now() - lastFlush >= kIdleFlushInterval )
            {
                _outputSet.snapshot().flushWithoutWaiting();
                bUnflushed = false;
                lastFlush  = MonotonicClock::now();
            }

            if ( bProcessedAny == false && _bIsRunning.load( std::memory_order_acquire ) )
            {
                unique_lock<mutex> lock{ _cvMutex };
                // 잠든다고 알린 뒤에 큐를 본다(아래 술어). 생산자는 넣은 뒤 이 값을 보므로 둘 중 하나는 상대를 본다.
                _bWorkerSleeping.store( true, std::memory_order_seq_cst );
                std::atomic_thread_fence( std::memory_order_seq_cst );
                _cv.wait_for( lock, Duration::fromMilliseconds( 5 ).toWaitChrono(), [this]
                {
                    return _bIsRunning.load( std::memory_order_relaxed ) == false || _pQueue->empty() == false;
                } );
                _bWorkerSleeping.store( false, std::memory_order_relaxed );
            }
        }
    }

    void AsyncLogBackend::Writer::flushQueue()
    {
        LogRecord record;
        while ( _pQueue->dequeue( record ) )
        {
            _outputSet.snapshot().write( record );
        }
    }

    void AsyncLogBackend::Writer::submit( LogRecord&& record ) // NOLINT(cppcoreguidelines-rvalue-reference-param-not-moved): 큐의 `tryEnqueue( T& )` 가 넣을 때만 옮겨 간다(실패하면 그대로 남아 다시 넣는다)
    {
        // 시작 전이거나 종료 중이면 이 스레드에서 바로 쓴다.
        if ( _bStarted == false || _bIsRunning.load( std::memory_order_relaxed ) == false )
        {
            _outputSet.snapshot().write( record );
            return;
        }

        // 큐가 찼으면 작업 스레드가 자리를 낼 때까지 기다린다(spdlog 의 block 정책). 이 스레드에서 바로 쓰면 큐에 먼저 들어간 줄보다 앞서 나가
        // 순서가 뒤집힌다 — 크래시 직전 줄을 읽는 사람이 원인과 결과를 거꾸로 본다. 작업 스레드는 큐에 넣지 않으므로(장치 안의 로그는 stderr) 서로 기다리지 않는다.
        while ( _pQueue->tryEnqueue( record ) == false )
        {
            if ( _bIsRunning.load( std::memory_order_acquire ) == false )
            {
                flushQueue(); // 작업 스레드가 끝났다 — 먼저 들어간 줄부터 이 스레드가 쓴다
                _outputSet.snapshot().write( record );
                return;
            }
            wake();
            ThreadUtil::yield();
        }
        wake();

        // 위의 "실행 중" 확인과 넣기 사이에 종료가 시작됐으면, 작업 스레드는 이미 큐를 마지막으로 비우고 끝났을 수 있다 — 그러면 이 줄은
        // 큐에 영영 남는다. 여기서 직접 비운다(장치가 이미 닫혔으면 장치가 조용히 버린다).
        if ( _bIsRunning.load( std::memory_order_acquire ) == false )
            flushQueue();
    }

    void AsyncLogBackend::Writer::wake()
    {
        // 작업 스레드가 잠들려 하거나 잠들어 있을 때만 깨운다(줄마다 조건 변수의 내부 잠금을 잡지 않는다). 넣기 → 펜스 → 확인이 작업 스레드의
        // 알리기 → 펜스 → 큐 확인과 짝을 이룬다. `_cvMutex` 를 한 번 잡았다 놓아, 작업 스레드가 큐 확인과 잠들기 사이에 있으면 잠든 뒤에 깨우게 한다.
        std::atomic_thread_fence( std::memory_order_seq_cst );
        if ( _bWorkerSleeping.load( std::memory_order_relaxed ) )
        {
            {
                scoped_lock<mutex> lock{ _cvMutex };
            }
            _cv.notify_one();
        }
    }

    AsyncLogBackend::AsyncLogBackend( AbsolutePath fixedLogFilePath )
        : _onLogWritten{}
        , _onceClaims{}
        , _outputSet{}
        , _pFileOutput{ nullptr }
        , _writer{ _outputSet }
        , _bJSONLinesEnabled{ false }
    {
        // 기본 장치 두 개. 다른 구성이 필요하면 addOutput 으로 더 붙인다.
        unique_ptr<FileLogOutput> fileOutput = make_unique<FileLogOutput>( std::move( fixedLogFilePath ) );
        _pFileOutput                         = fileOutput.get();
        (void)_outputSet.add( make_unique<ConsoleLogOutput>(), false ); // 빈 목록이라 상한에 걸리지 않는다
        (void)_outputSet.add( std::move( fileOutput ), false );

        // 루트 표를 등록(`initialize`) 전에 세운다. 표를 세우는 동안(`ProcessRoots::make`) 남긴 로그 · 치명 보고는 백엔드가 없어 stderr 와 쌓인 줄로만 가고,
        // 그 줄이 장치 · 리스너를 거쳐 아직 초기화 중인 `ProcessRoots::get` 에 다시 들어갈 수 없다(함수 정적 초기화 재진입은 멈춘다).
        (void)ProcessRoots::get();
    }

    AsyncLogBackend::~AsyncLogBackend()
    {
        _globalBackendSubscription.reset(); // 다른 멤버가 내려가기 전에 매크로가 이 백엔드로 오지 않게 먼저 걷는다
    }

    /**
     * @brief 출력 장치를 열고(로그 폴더 생성 포함) 비동기 작업 스레드를 시작합니다.
     */
    void AsyncLogBackend::initialize()
    {
        if ( _writer.isStarted() )
            return;

        // 장치는 `OutputSet` 의 락 밖에서 연다. 열다가 남기는 로그(로그 폴더를 못 만든 오류 등)는 이 백엔드로 되돌아와 같은 락을 잡는다 —
        // 락을 쥔 채 열면 같은 스레드가 영구 정지한다(재진입 불가).
        const OutputSet::Snapshot outputs     = _outputSet.snapshot();
        const uint32              failedCount = outputs.openAll();
        // 열지 못한 장치는 쓰기를 무시한다. 장치가 이유를 이미 남겼으므로(락 밖이라 남길 수 있다) 여기서는 몇 개인지만 알린다.
        if ( failedCount > 0 )
            SW_LOG_WARNING_ID( "AsyncLogBackend.LogOutputsCouldNot", "%# of %# log outputs could not be opened - they drop every line", failedCount, outputs._count );

        _writer.start();

        // 장치를 연 뒤에 전역 칸에 건다. 걸 때 백엔드 앞에 쌓인 줄이 넘어오는데, 장치를 열기 전이면 파일 장치가 그 줄을 버린다.
        // 쌓인 줄은 이미 stderr 에도 나갔지만 콘솔 장치도 다시 쓴다. stderr 줄은 백엔드가 끝내 서지 않을 때의 대비라 id 꼬리표가 없고,
        // 자식 출력을 읽는 쪽(`ParsedLogLine::tryParse`)은 콘솔 줄만 읽는다.
        // 칸이 이미 이 백엔드면(테스트가 먼저 건 경우 · shutdown 뒤 다시 initialize) 빈 토큰으로 쥔 토큰을 덮지 않는다.
        if ( _globalBackendSubscription.isActive() == false )
            _globalBackendSubscription = Logger::registerGlobalBackend( this );
    }

    /**
     * @brief 큐에 남은 로그를 모두 쓰고, 작업 스레드를 멈춘 뒤 출력 장치를 닫습니다.
     */
    void AsyncLogBackend::shutdown()
    {
        if ( _writer.isStarted() == false )
            return;

        _writer.stop();
        // 장치는 `OutputSet` 의 락 밖에서 닫는다(`initialize` 와 같은 이유 — 장치가 닫다가 남기는 로그가 이 백엔드로 되돌아온다).
        _outputSet.snapshot().closeAll();
        _onLogWritten.removeAll(); // 남은 구독도 무효로 — 뒤늦은 해제가 비운 목록을 찾지 않는다
    }

    /**
     * @brief 로그가 쓰일 때 알림을 받을 리스너를 등록합니다(예: ImGui 에디터 콘솔 창).
     */
    Subscription AsyncLogBackend::registerLogWrittenListener( const LogWrittenDelegate& listener )
    {
        return _onLogWritten.add( listener );
    }

    void AsyncLogBackend::flushForCrash()
    {
        // 크래시 경로다. 로거 락을 쥔 채 죽은 스레드가 있으면 기다리지 않고 포기한다.
        OutputSet::Snapshot outputs;
        if ( _outputSet.trySnapshot( outputs ) == false )
            return;

        // 큐는 여러 스레드가 함께 꺼내도 되는 큐다. 작업 스레드가 동시에 꺼내도 한 줄은 한 번만 쓰인다.
        // 장치 락에서 기다리지 않는다(`writeWithoutWaiting`) — 장치 락을 쥔 채 죽은 스레드가 있으면 `write` 는 크래시를 멈춤으로 바꾼다.
        LogRecord record;
        while ( _writer.tryDequeue( record ) )
        {
            outputs.writeWithoutWaiting( record );
        }
        outputs.flushWithoutWaiting();
    }

    bool AsyncLogBackend::addOutput( unique_ptr<ILogOutput> output )
    {
        return _outputSet.add( std::move( output ), _writer.isStarted() );
    }

    bool AsyncLogBackend::enableJSONLinesOutput()
    {
        if ( _bJSONLinesEnabled.exchange( true, std::memory_order_acq_rel ) )
            return true;
        if ( addOutput( make_unique<JSONLinesLogOutput>() ) == false )
        {
            _bJSONLinesEnabled.store( false, std::memory_order_release );
            return false;
        }
        // 장치가 달린 뒤에 콘솔을 끈다 — 그 사이의 줄은 두 모양으로 나가도 사라지지는 않는다.
        ConsoleLogOutput::setMuted( true );
        return true;
    }

    string_view AsyncLogBackend::getLogFolderPath() const
    {
        if ( _pFileOutput == nullptr )
            return {};
        return _pFileOutput->getLogFolderPath().str();
    }

    string AsyncLogBackend::getLogFilePath() const
    {
        if ( _pFileOutput == nullptr )
            return {};
        return _pFileOutput->getCurrentLogFilePath();
    }

    void AsyncLogBackend::writeEvent( const LogEvent& event )
    {
        using Internal = AsyncLogBackendInternal;
        if ( t_reentryDepth.deviceWrite > 0 )
        {
            // 출력 장치가 `write` 안에서 로그를 남겼다 — 장치의 락과 이 줄이 되돌아갈 `write` 가 맞물려 멈추므로 장치를 거치지 않고 stderr 로 바로 쓴다.
            internal::LowLevelReportUtil::writeStandardError( "[Logger] Log written from inside a log output, redirected to stderr: %s -> %s:%d\n", event._pMessage != nullptr ? event._pMessage : "",
                                                              event._pFile != nullptr ? event._pFile : "", event._line );
            return;
        }
        // 잠금은 잎 잠금이다(결정 5-3) — 쥔 채 남긴 로그는 그 잠금을 다시 잡는 백엔드 · 장치 · 리스너와 맞물려 멈출 수 있다.
        // 형식(-Wthread-safety)은 호출 그래프를 건너는 위반을 못 보므로 검사 구성에서 쥔 잠금 수를 센다. 줄은 그대로 남긴다.
        // 고치는 법: 로그를 잠금 밖으로 옮기거나, 잠금 안의 호출이 남기는 줄이면 가드 앞에 `ScopedDeferredLog` 을 둔다.
#if defined( SW_DO_CHECKS )
        const bool bLoggedUnderLock = LockDiagnostics::getHeldLockDepth() != 0 && t_reentryDepth.heldLockReport == 0;
        if ( bLoggedUnderLock )
        {
            ++t_reentryDepth.heldLockReport;
            SW_LOW_LEVEL_ASSERT( bLoggedUnderLock == false, "Logged while holding a sw::mutex or sw::spin_lock (%u held) - locks are leaf locks, log after releasing: %s",
                                 LockDiagnostics::getHeldLockDepth(), event._pMessage != nullptr ? event._pMessage : "" );
            --t_reentryDepth.heldLockReport;
        }
#endif
        const ScopedMemoryTag memoryScope{ kMemoryTag };
        // 1단계: 사건의 시각을 글로 바꾼다(같은 초 안에서는 캐시한 문자열을 재사용한다). 시각 · 시계 · 문맥은 남긴 순간의 것이다 — 여기서 재지 않는다
        const Internal::DateText dateText = Internal::makeDateText( event._metadata._time );

        const utf8* pEffectiveTag     = StringUtil::isNullOrEmpty( event._pTag ) ? Internal::kDefaultLogTag : event._pTag;
        const utf8* pEffectiveFile    = StringUtil::isNullOrEmpty( event._pFile ) ? Internal::kDefaultLogFile : event._pFile;
        const utf8* pEffectiveMessage = ( event._pMessage != nullptr ) ? event._pMessage : "";

        // 문맥이 없으면 꼬리표가 빈 글이다.
        utf8 arrContextTag[LogContext::kMaxTagSize];
        (void)event._metadata._context.formatTag( arrContextTag, LogContext::kMaxTagSize );
        const fixed_string<constant::buffer::kMax32> tickTag = Internal::makeClockTag( event._metadata );

        // 2단계: 스택의 8KB 버퍼에 한 번만 포맷한다(힙 할당 없음). 본문의 줄바꿈 · 제어 문자는 텍스트 줄에서만 바꾼다 — 리스너 · JSON 은 원문을 받는다.
        string      lineSafeMessage;
        const utf8* pLineMessage = pEffectiveMessage;
        if ( Internal::needsLineEscape( pEffectiveMessage ) )
        {
            lineSafeMessage = Internal::escapeLineBreaks( pEffectiveMessage );
            pLineMessage    = lineSafeMessage.c_str();
        }
        utf8                                          arrFormatted[constant::buffer::kMax8192]; // 채우지 않는다 — formatLine 이 널까지 쓴다
        const fixed_string<constant::buffer::kMax128> idTag = Internal::makeIDTag( event._pID );
        Internal::formatLine( arrFormatted, dateText, event._level, pEffectiveTag, tickTag.c_str(), arrContextTag, idTag.c_str(), pLineMessage, pEffectiveFile, event._line );

        // 3단계: 64비트 SWAR 로 UTF-8 인지 빠르게 검증하고, 아니면 잘못된 바이트만 `\xNN` 으로 바꾼다. 줄 전체를 로캘 변환하면
        //        C 로캘(아무도 `setlocale` 을 부르지 않는다)이라 멀쩡한 한글까지 깨지거나(Windows) 줄이 빈다(glibc).
        string      fallbackUTF8;
        const utf8* pFormattedBuffer = arrFormatted;
        if ( StringUtil::isValidUTF8( pFormattedBuffer ) == false )
        {
            fallbackUTF8     = StringUtil::escapeInvalidUTF8( string_view{ pFormattedBuffer } );
            pFormattedBuffer = fallbackUTF8.c_str();
        }

        // 4단계: 리스너에게 락 밖에서 알린다. 리스너가 없으면 락도 잡지 않는다.
        if ( _onLogWritten.isBound() )
        {
            LogEntry entry;
            entry._level    = event._level;
            entry._tag      = pEffectiveTag;
            entry._message  = pEffectiveMessage;
            entry._file     = pEffectiveFile;
            entry._line     = event._line;
            entry._pID      = event._pID;
            entry._timeText = dateText._text.c_str();
            entry._metadata = event._metadata;
            _onLogWritten.broadcast( entry );
        }

        // 5단계: 비동기 I/O 큐에 넣는다
        LogRecord record;
        record._level     = event._level;
        record._formatted = pFormattedBuffer;
        record._year      = dateText._year;
        record._month     = dateText._month;
        record._day       = dateText._day;
        record._hour      = dateText._hour;
        if ( _outputSet.needsStructured() )
        {
            // 메시지만 UTF-8 이 아닐 수 있다(태그 · 파일은 소스의 글자 상수). 잘못된 바이트는 줄 전체와 같은 방식으로 바꾼다.
            string      escapedMessage;
            string_view message{ pEffectiveMessage };
            if ( StringUtil::isValidUTF8( pEffectiveMessage ) == false )
            {
                escapedMessage = StringUtil::escapeInvalidUTF8( message );
                message        = escapedMessage;
            }
            JSONLinesLogOutput::Line line;
            line._metadata = event._metadata;
            line._time     = dateText._text.c_str();
            line._level    = event._level;
            line._tag      = pEffectiveTag;
            line._message  = message;
            line._id       = event._pID != nullptr ? string_view{ event._pID } : string_view{};
            line._file     = pEffectiveFile;
            line._line     = event._line;
            JSONLinesLogOutput::appendLine( record._json, line );
        }
        _writer.submit( std::move( record ) );
    }
} // namespace sw
