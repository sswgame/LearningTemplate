/**
 * @file LogRecord.h
 * @brief 로그 한 줄을 나타내는 값 타입들입니다(`LogContext` · `LogLevel` · `ParsedLogLine` · `LogEvent` · `LogEntry` · `LogRecord`).
 *
 * `Logger`(파사드)와 `ILogOutput`(출력 장치)이 둘 다 이 타입들을 쓰므로 따로 둡니다. 한쪽 헤더에 두면 장치 헤더가
 * 파사드를 include 하게 되어 의존 방향이 뒤집힙니다. `Logger.h` 가 이 헤더를 include 합니다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Hash/ID128.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/TimePoint.h"

/// @brief 수준 번호의 이름입니다. 전처리기 조건(`SW_LOG_LEVEL_COMPILED`)은 열거자를 쓸 수 없어 매크로가 필요하고, `LogLevel` 열거자가 이 값으로 정의돼 둘이 어긋날 수 없다.
#define SW_LOG_VERBOSITY_ERROR   0
#define SW_LOG_VERBOSITY_WARNING 1
#define SW_LOG_VERBOSITY_INFO    2
#define SW_LOG_VERBOSITY_TRACE   3

namespace sw
{
    // ------------------------------------------------------------------------------
    // 0) LogContext — 지금 스레드가 처리하는 요청의 추적 id(128 비트)와 주체(계정 id). 문맥이 있는 스레드의 로그 줄에 `[trace=… acct=…]` 가 붙는다.
    //    스레드 로컬이다(Java MDC · .NET `Activity.Current` 와 같은 자리). 비동기 경계(저장소 일 · 작업 큐)를 넘을 때는 넘기는 쪽이 `getCurrent()` 를
    //    복사해 들고 받는 쪽이 `LogContext::Scope` 로 다시 건다(`ServiceStoreJob` 가 그 예). 게임 · 렌더 · 에디터 스레드는 문맥이 없어 줄이 바이트 하나
    //    다르지 않다. 추적 id 는 W3C `traceparent` 의 trace-id 와 같은 크기다. 지표 라벨에는 추적 id · 계정 id 를 넣지 않는다.
    // ------------------------------------------------------------------------------
    /** @brief 로그 문맥 하나입니다. */
    struct LogContext
    {
        class Scope; // 문맥을 바꾸는 RAII 범위(아래에 정의한다 — 앞 문맥을 값으로 들어 `LogContext` 가 다 선언된 뒤라야 한다)

        /** @brief `formatTag` 가 쓰는 최대 길이(널 포함). `[trace=<32 자> acct=<16 자>] ` 는 63 자다. */
        static constexpr int32 kMaxTagSize = 64;

        LogTraceID _traceID{};
        uint64     _principalID{ 0 }; ///< 계정 id(0 = 없음)

        /**
         * @brief 로그 줄 꼬리표 `[trace=<16 진 32> acct=<16 진 16>] `(있는 칸만)를 @p pOutBuffer 에 널로 끝나게 씁니다. 빈 문맥이면 빈 글입니다.
         * @return 쓴 글자 수(널 제외). @p capacity 가 `kMaxTagSize` 보다 작으면 빈 글로 0 입니다.
         */
        SW_API int32 formatTag( utf8* pOutBuffer, int32 capacity ) const;

        /** @brief 이 스레드의 문맥을 복사해 돌려줍니다(없으면 빈 문맥). 바꾸는 길은 `LogContext::Scope` 하나다. */
        SW_API static LogContext getCurrent();

    private:
        friend struct LogContextTestAccess; ///< 테스트만 비공개 멤버를 본다

        bool isEmpty() const { return _traceID.isValid() == false && _principalID == 0; }
    };

    /** @class LogContext::Scope @brief 사는 동안 이 스레드의 문맥을 바꾸고, 사라질 때 앞의 문맥으로 되돌립니다. */
    class SW_API LogContext::Scope
    {
    public:
        explicit Scope( const LogContext& context );
        ~Scope();

        Scope( const Scope& )            = delete;
        Scope& operator=( const Scope& ) = delete;

    private:
        LogContext _previous;
    };

    // ------------------------------------------------------------------------------
    // 1) LogLevel / LogEvent / LogEntry / LogRecord — 심각도 · 남긴 순간의 사건 · 리스너가 받는 줄 · 비동기 큐 레코드
    // ------------------------------------------------------------------------------
    /**
     * @enum LogLevel
     * @brief 로그의 심각도 수준입니다.
     */
    // NOLINTNEXTLINE(readability-enum-initial-value): 수준 값은 `SW_LOG_VERBOSITY_*` 와 같고 `Count` 는 마지막 다음 값으로 따라온다
    enum class LogLevel
    {
        Error   = SW_LOG_VERBOSITY_ERROR,   /**< 심각한 오류. 프로그램 흐름에 영향을 준다 */
        Warning = SW_LOG_VERBOSITY_WARNING, /**< 경고. 잠재적인 문제가 있다 */
        Info    = SW_LOG_VERBOSITY_INFO,    /**< 일반 정보(초기화, 종료 등) */
        Trace   = SW_LOG_VERBOSITY_TRACE,   /**< 자세한 디버그 추적 정보 */
        Count,                              /**< 로그 수준의 개수 */
    };

    /** @brief 로그 줄에 붙는 호스트 시계의 종류입니다(`Logger::setClockNumber`). */
    enum class LogClock : uint8
    {
        Tick = 0, ///< 고정 틱(전용 서버) — `[tick=N]`
        Frame,    ///< 가변 프레임(리슨 호스트 App) — `[frame=N]`
    };

    // 텍스트 줄 모양: `[시각] [태그] [수준] [tick=N] 문맥 - [id:영역.사건] 본문`(tick · 문맥 · id 칸은 없을 수 있다). 쓰는 쪽은 `AsyncLogBackend`, 읽는 쪽은
    // 자식 프로세스의 출력만 보는 곳(에디터 멀티플레이 중계 · 테스트 실행 창)이라 읽고 쓰는 정의를 여기 하나로 둔다.
    /** @brief 텍스트 로그 줄 하나를 읽은 결과입니다. 글 조각은 읽은 줄을 가리킨다(줄보다 오래 들지 않는다). */
    struct SW_API ParsedLogLine
    {
        LogLevel    _level{ LogLevel::Info };
        string_view _id{};      ///< 종류 id(`[id:…]` 꼬리표). 꼬리표가 없으면 빈 글이다
        string_view _message{}; ///< ` - ` 뒤의 본문

        /** @brief 머리와 본문을 가르는 글입니다. 쓰는 쪽(`AsyncLogBackend::formatLine`)도 이 값을 잇는다. */
        static constexpr string_view kMessageSeparator = "- ";
        /** @brief id 가 든 줄의 본문 앞에 붙는 꼬리표 `[id:영역.사건] ` 의 앞 · 뒤 글입니다. 쓰는 쪽(`AsyncLogBackend`)도 이 값을 잇는다. */
        static constexpr string_view kIDTagOpen  = "[id:";
        static constexpr string_view kIDTagClose = "] ";

        /** @brief 줄 머리의 수준 이름표(`Error` · `Warning` · `Info` · `Trace`)입니다. */
        static const utf8* getLevelLabel( LogLevel level );
        /** @brief @p line 이 로그 줄 모양이면 수준 · id · 본문을 @p outLine 에 담고 true 입니다. 로그 줄이 아니면(소스 위치 줄 ` -> `, 맨 출력) false 입니다. */
        [[nodiscard]] static bool tryParse( string_view line, ParsedLogLine& outLine );
    };

    /**
     * @brief 로그 사건 하나입니다. 남기는 순간에 만들어지고, 백엔드는 이 값을 쓰기만 합니다(`ILogBackend::writeEvent`).
     * @details 글은 빌린다 — 태그 · 파일 · id 는 글자 상수, 본문은 부르는 동안만 산다. 나중에 쓸 줄은 본문을 따로 들고 `withMessage` 로 잇는다(시각 · 순번은 그대로).
     */
    struct SW_API LogEvent
    {
        /**
         * @brief 줄을 남긴 순간의 시각 · 순번 · 시계 · 스레드 · 문맥입니다. 재는 곳은 `LogEvent` 의 생성자 하나다(`captureNow` 는 비공개).
         * @details 미룬 줄(`ScopedDeferredLog`) · 백엔드 앞의 backlog · 비동기 큐가 모두 이 값을 나른다 — 쓰는 순간에 다시 재면 늦게 쓴 줄의 시각 · 프레임이 틀린다.
         *          spdlog `log_msg`(시각 · 스레드를 부른 자리에서 담는다) · 언리얼 `FOutputDevice::Serialize` 의 `Time` 인자와 같은 자리다.
         */
        struct SW_API Metadata
        {
            UnixMilliseconds _time{ 0 };     ///< UTC 벽시계
            uint64           _sequence{ 0 }; ///< 프로세스에서 줄을 남긴 순서(1 부터). 시각이 같거나 벽시계가 거꾸로 가도 스레드 사이의 앞뒤를 가른다
            uint64           _clockNumber{ 0 };
            LogContext       _context{};     ///< 남긴 스레드의 로그 문맥(요청 추적 id · 주체)
            uint32           _threadID{ 0 }; ///< 남긴 스레드의 번호(이 프로세스에서 처음 로그를 남긴 순서, 1 부터)
            LogClock         _clock{ LogClock::Tick };
            bool             _bHasClock{ false };

            /** @brief 다음에 남길 줄이 받을 순번입니다. 이 순간을 경계로 앞뒤 줄을 가를 때 쓴다(자동화의 프레임 시작). */
            static uint64 getNextSequence();
        };

        Metadata    _metadata{};
        const utf8* _pTag{ nullptr };
        const utf8* _pMessage{ nullptr };
        const utf8* _pFile{ nullptr };
        const utf8* _pID{ nullptr }; ///< 줄의 종류 id(`SW_LOG_ERROR_ID`)의 정적 글자. 없으면 nullptr
        int32       _line{ 0 };
        LogLevel    _level{ LogLevel::Info };

        /** @brief 빈 칸입니다(고정 배열의 자리). 줄이 아니다 — 순번이 0 이다. */
        constexpr LogEvent() noexcept = default;
        /** @brief 지금 이 스레드가 남기는 줄입니다. 시각 · 순번 · 시계 · 스레드 · 문맥을 여기서 정합니다. */
        LogEvent( LogLevel level, const utf8* pTag, const utf8* pMessage, source_location location, const utf8* pID = nullptr );

        /** @brief 본문 포인터만 바꾼 같은 사건입니다. */
        [[nodiscard]] LogEvent withMessage( const utf8* pMessage ) const
        {
            LogEvent event  = *this;
            event._pMessage = pMessage;
            return event;
        }

    private:
        /** @brief 지금 이 스레드의 시각 · 순번 · 시계 · 스레드 번호 · 문맥을 담습니다. */
        static Metadata captureNow();
    };

    /** @brief 백엔드 · 리스너에 넘기는 로그 한 줄입니다. */
    struct LogEntry
    {
        string             _tag;
        string             _message;
        string             _file;
        string             _timeText;       ///< `_metadata._time` 의 지역 시각 글
        LogEvent::Metadata _metadata{};     ///< 줄을 남긴 순간(시각 · 순번 · 시계 · 스레드 · 문맥) — 리스너가 줄을 거르고 순서를 견준다
        const utf8*        _pID{ nullptr }; ///< 줄의 종류 id(`SW_LOG_ERROR_ID`)의 정적 글자. id 없이 남긴 줄은 nullptr — 문구가 바뀌어도 같은 사건을 가리킨다
        int32              _line{ 0 };
        LogLevel           _level = LogLevel::Info;

        /** @brief 줄의 범주 — id 의 영역(`"Automation.Step"` 의 `Automation`)입니다. id 없는 줄은 빈 글입니다. */
        string_view getCategory() const
        {
            const string_view id = _pID != nullptr ? string_view{ _pID } : string_view{};
            return id.substr( 0, id.find( '.' ) );
        }
    };

    /**
     * @brief 비동기 lock-free 큐로 보내는 로그 레코드입니다. 출력 장치에 필요한 것이 모두 들어 있습니다.
     * @details 포맷은 이미 끝나 있고(`_formatted`), 날짜 필드는 남긴 순간의 시각(`LogEvent::Metadata::_time`)이고 파일 출력이 시간별로 파일을 바꿀지 판단할 때 씁니다.
     *          콘솔은 `_level` 로 색만 고릅니다.
     */
    struct LogRecord
    {
        /**
         * @brief 로그 한 줄의 완성된 글입니다. 짧은 줄(대부분)은 레코드 안 고정 칸에, 칸을 넘는 긴 줄만 힙 글에 둡니다.
         * @details 줄마다 `string` 을 할당하면 로그 한 줄이 힙 할당 하나였고, 크래시 처리기가 큐를 비울 때(`AsyncLogBackend::flushForCrash`) 레코드 소멸이 힙을 불렀다 —
         *          할당기 안에서 죽은 크래시면 거기서 멈출 수 있다. 고정 칸 줄은 할당도 해제도 없다(빈 힙 글은 할당하지 않는다).
         *          칸 크기 × 큐 칸(4096)이 상주 메모리다.
         */
        class LineText
        {
        public:
            /** @brief 고정 칸 크기(끝의 널 포함)입니다. 이보다 긴 줄은 힙 글에 둡니다. */
            static constexpr uint32 kInlineCapacity = 256;

            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-member-init): 고정 칸은 첫 바이트만 널로 세운다 — 줄마다 256 B 를 0 으로 채우지 않는다
            LineText() noexcept
                : _length{ 0 }
            {
                _arrInline[0] = '\0';
            }

            /** @brief @p text 를 담습니다. 칸에 들어가면 칸에, 아니면 힙 글에 복사합니다. */
            LineText& operator=( string_view text )
            {
                _length = static_cast<uint32>( text.size() );
                if ( text.size() < kInlineCapacity )
                {
                    Memory::copy( _arrInline, text.data(), text.size() );
                    _arrInline[text.size()] = '\0';
                    _heapText.clear();
                }
                else
                {
                    _heapText.assign( text.data(), text.size() );
                }
                return *this;
            }

            /** @brief 널로 끝나는 글입니다. */
            [[nodiscard]] const utf8* c_str() const noexcept { return isInline() ? _arrInline : _heapText.c_str(); }
            /** @brief 글의 보기입니다. */
            [[nodiscard]] string_view view() const noexcept { return string_view{ c_str(), _length }; }
            /** @brief 글자 수(바이트)입니다. */
            [[nodiscard]] size_t size() const noexcept { return _length; }

        private:
            friend struct LogRecordLineTextTestAccess; ///< 테스트만 비공개 멤버를 본다

            /** @brief 칸에 담겼으면 true(힙 글을 쓰지 않는다)입니다. */
            [[nodiscard]] bool isInline() const noexcept { return _length < kInlineCapacity; }

        private:
            utf8   _arrInline[kInlineCapacity];
            uint32 _length;
            string _heapText; ///< 칸을 넘는 줄만 — 짧은 줄에서는 비어 있어 할당하지 않는다
        };

        LineText _formatted; ///< 파일 · 콘솔이 쓰는 완성된 줄. 짧은 줄은 레코드 안 칸이라 할당하지 않는다
        string   _json;      ///< JSON lines 한 줄(끝의 줄바꿈 포함). `ILogOutput::needsStructuredProperties` 장치가 달려 있을 때만 채운다(아니면 빈 글)
        int32    _year{ 0 };
        int32    _month{ 0 };
        int32    _day{ 0 };
        int32    _hour{ 0 };
        LogLevel _level = LogLevel::Info;
    };

    using LogWrittenDelegate = Delegate<void( const LogEntry& )>;
} // namespace sw
