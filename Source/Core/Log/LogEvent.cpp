/**
 * @file LogEvent.cpp
 * @brief 로그 사건의 시각 · 순번 · 시계 · 스레드 · 문맥을 남기는 순간에 정합니다(`LogMetadata` · `LogEvent`, 선언은 `LogRecord.h`).
 */
#include "pch.h"

#include "Core/Container/IDAllocator.h"
#include "Core/Log/LogRecord.h"
#include "Core/Log/Logger.h"
#include "Core/Time/WallClock.h"

namespace sw
{
    namespace
    {
        /** @brief 줄을 남긴 순번입니다. 스레드 사이 앞뒤는 원자 더하기의 전체 순서가 정해서 다른 메모리를 동기화할 일이 없다. */
        IDAllocator<uint64, IDPolicy::AtomicMonotonic> s_logSequenceIDs{};
        IDAllocator<uint32, IDPolicy::AtomicMonotonic> s_logThreadIDs{};

        /** @brief 이 스레드의 번호입니다. 0 이면 아직 로그를 남긴 적이 없다. */
        thread_local uint32 t_logThreadID{ 0 };
    } // namespace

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

    LogEvent::LogEvent( LogLevel level, const utf8* pTag, const utf8* pMessage, const utf8* pFile, int32 line, const utf8* pID )
        : _metadata{ LogMetadata::captureNow() }
        , _pTag{ pTag }
        , _pMessage{ pMessage }
        , _pFile{ pFile }
        , _pID{ pID }
        , _line{ line }
        , _level{ level }
    {
    }
} // namespace sw
