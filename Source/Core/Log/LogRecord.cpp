/**
 * @file LogRecord.cpp
 * @brief `LogRecord.h` 의 구현입니다 — 로그 문맥(`LogContext` · `ScopedLogContext`)과, 남기는 순간에 시각 · 순번 · 시계 · 스레드 · 문맥을 정하는 사건(`LogMetadata` · `LogEvent`), 텍스트 로그 줄 읽기(`ParsedLogLine`)입니다.
 */
#include "pch.h"

#include "Core/Log/LogRecord.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Log/Logger.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"
#include "Core/Time/WallClock.h"

namespace sw
{
    namespace
    {
        thread_local LogContext t_logContext{};

        /** @brief 줄을 남긴 순번입니다. 스레드 사이 앞뒤는 원자 더하기의 전체 순서가 정해서 다른 메모리를 동기화할 일이 없다. */
        IDAllocator<uint64, IDPolicy::AtomicMonotonic> s_logSequenceIDs{};
        IDAllocator<uint32, IDPolicy::AtomicMonotonic> s_logThreadIDs{};

        /** @brief 이 스레드의 번호입니다. 0 이면 아직 로그를 남긴 적이 없다. */
        thread_local uint32 t_logThreadID{ 0 };

        struct LogRecordInternal
        {
            static int32 appendText( utf8* pOutBuffer, int32 length, const utf8* pText )
            {
                for ( const utf8* pCharacter = pText; *pCharacter != '\0'; ++pCharacter )
                {
                    pOutBuffer[length++] = *pCharacter;
                }
                return length;
            }

            static int32 appendHex64( utf8* pOutBuffer, int32 length, uint64 value )
            {
                CharUtil::writeHexDigits( pOutBuffer + length, value, CharUtil::kMaxHexDigitCount, HexCase::Lower );
                return length + static_cast<int32>( CharUtil::kMaxHexDigitCount );
            }

            static constexpr auto kArrLevelLabel = makeKeyedEnumTable<LogLevel, const utf8*>( {
                {  LogLevel::Error,   "Error"},
                {LogLevel::Warning, "Warning"},
                {   LogLevel::Info,    "Info"},
                {  LogLevel::Trace,   "Trace"},
            } );
        };
    } // namespace
} // namespace sw

namespace sw
{
    int32 LogContext::formatTag( utf8* pOutBuffer, int32 capacity ) const
    {
        if ( pOutBuffer == nullptr || capacity <= 0 )
            return 0;
        pOutBuffer[0] = '\0';
        if ( isEmpty() || capacity < kMaxTagSize )
            return 0;
        int32 length = LogRecordInternal::appendText( pOutBuffer, 0, "[" );
        if ( _traceID.isValid() )
        {
            length = LogRecordInternal::appendText( pOutBuffer, length, "trace=" );
            _traceID.writeText( pOutBuffer + length );
            length += static_cast<int32>( LogTraceID::kTextLength );
        }
        if ( _principalID != 0 )
        {
            length = LogRecordInternal::appendText( pOutBuffer, length, length > 1 ? " acct=" : "acct=" );
            length = LogRecordInternal::appendHex64( pOutBuffer, length, _principalID );
        }
        length             = LogRecordInternal::appendText( pOutBuffer, length, "] " );
        pOutBuffer[length] = '\0';
        return length;
    }

    const LogContext& LogContext::getCurrent()
    {
        return t_logContext;
    }

    ScopedLogContext::ScopedLogContext( const LogContext& context )
        : _previous{ t_logContext }
    {
        t_logContext = context;
    }

    ScopedLogContext::~ScopedLogContext()
    {
        t_logContext = _previous;
    }

    uint64 LogMetadata::getNextSequence()
    {
        return s_logSequenceIDs.getNextValue();
    }

    LogMetadata LogMetadata::captureNow()
    {
        if ( t_logThreadID == 0 )
            t_logThreadID = s_logThreadIDs.allocate();

        LogMetadata metadata;
        metadata._sequence  = s_logSequenceIDs.allocate();
        metadata._time      = WallClock::nowUnixMilliseconds();
        metadata._bHasClock = Logger::getClockNumber( metadata._clock, metadata._clockNumber );
        metadata._context   = LogContext::getCurrent();
        metadata._threadID  = t_logThreadID;
        return metadata;
    }

    LogEvent::LogEvent( LogLevel level, const utf8* pTag, const utf8* pMessage, SourceLocation location, const utf8* pID )
        : _metadata{ LogMetadata::captureNow() }
        , _pTag{ pTag }
        , _pMessage{ pMessage }
        , _pFile{ location._pFile }
        , _pID{ pID }
        , _line{ location._line }
        , _level{ level }
    {
    }

    const utf8* ParsedLogLine::getLevelLabel( LogLevel level )
    {
        return LogRecordInternal::kArrLevelLabel[level];
    }

    bool ParsedLogLine::tryParse( string_view line, ParsedLogLine& outLine )
    {
        // 머리 줄만 칸 0 에서 시작한다. 본문의 이어지는 줄과 소스 위치 줄(` -> 파일:줄`)은 공백으로 시작한다 — 본문에 든 `[…] [Error] - ` 를 머리로 읽지 않는다.
        if ( line.empty() || line.front() == ' ' )
            return false;
        // 머리의 수준 칸 `[수준] ` 은 줄에서 가장 앞에 나오는 것이다(본문에도 같은 글이 있을 수 있다).
        size_t levelEnd = string_view::npos;
        for ( const LogLevel level : EnumRange<LogLevel>{} )
        {
            fixed_string<constant::buffer::kMax32> label;
            formatTruncated( label, "[%#] ", LogRecordInternal::kArrLevelLabel[level] );
            const size_t found     = line.find( label.view() );
            const bool   bEarliest = levelEnd == string_view::npos || found + label.size() < levelEnd;
            if ( found != string_view::npos && bEarliest )
            {
                levelEnd       = found + label.size();
                outLine._level = level;
            }
        }
        if ( levelEnd == string_view::npos )
            return false;
        const size_t separator = line.find( kMessageSeparator, levelEnd );
        if ( separator == string_view::npos )
            return false;
        // id 꼬리표 `[id:영역.사건] ` 는 구분 뒤 본문 맨 앞에 붙는다(`AsyncLogBackend::formatLine`).
        string_view body = line.substr( separator + kMessageSeparator.size() );
        outLine._id      = string_view{};
        if ( body.substr( 0, LogIDTag::kOpen.size() ) == LogIDTag::kOpen )
        {
            const size_t idClose = body.find( LogIDTag::kClose, LogIDTag::kOpen.size() );
            if ( idClose != string_view::npos )
            {
                outLine._id = body.substr( LogIDTag::kOpen.size(), idClose - LogIDTag::kOpen.size() );
                body        = body.substr( idClose + LogIDTag::kClose.size() );
            }
        }
        outLine._message = body;
        return true;
    }
} // namespace sw
