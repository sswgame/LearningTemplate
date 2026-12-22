/**
 * @file LogRecord.cpp
 * @brief `LogRecord.h` 의 구현입니다 — 로그 문맥(`LogContext` · `ScopedLogContext`)과, 남기는 순간에 시각 · 순번 · 시계 · 스레드 · 문맥을 정하는 사건(`LogMetadata` · `LogEvent`).
 */
#include "pch.h"

#include "Core/Log/LogRecord.h"

#include "Core/Base/CharUtil.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Log/Logger.h"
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
} // namespace sw
