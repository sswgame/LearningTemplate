#include "pch.h"

#include "Engine/Network/Server/ServerFrameHistory.h"

#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct ServerFrameHistoryInternal
        {
            /** @brief 칸 하나의 줄(`tick=N body_us=N connections=N dropped=N`)을 @p pOutText 에 씁니다. 할당하지 않는다(크래시 경로도 쓴다). 쓴 길이입니다. */
            static uint32 formatSample( utf8* pOutText, uint32 room, const ServerFrameSample& sample )
            {
                return formatstring( pOutText, room, "tick=%# body_us=%# connections=%# dropped=%#\n", sample._tick, sample._bodyMicroseconds, sample._connectionCount,
                                     sample._droppedTickTotal )
                    .getLength();
            }
        };
    } // namespace

    ServerFrameHistory::ServerFrameHistory()
        : _ring{}
    {
    }

    void ServerFrameHistory::initialize( uint32 capacity )
    {
        _ring.initialize( capacity );
    }

    void ServerFrameHistory::record( const ServerFrameSample& sample )
    {
        _ring.push( sample ); // 꺼진 링(용량 0)은 남기지 않는다
    }

    bool ServerFrameHistory::tryGetSample( uint32 index, ServerFrameSample& outSample ) const
    {
        if ( index >= _ring.size() )
            return false;
        outSample = _ring[index];
        return true;
    }

    bool ServerFrameHistory::tryGetLatest( ServerFrameSample& outSample ) const
    {
        return _ring.empty() == false && tryGetSample( _ring.size() - 1, outSample );
    }

    uint32 ServerFrameHistory::writeCrashTail( utf8* pOutText, uint32 capacity, uint32 maxTicks ) const
    {
        if ( pOutText == nullptr || capacity == 0 )
            return 0;
        pOutText[0]        = '\0';
        const uint32 total = getCapacity();
        const uint32 count = _ring.size() < total ? _ring.size() : total; // 읽는 도중 값이 바뀌어도 칸 수는 용량을 넘지 않는다
        if ( total == 0 || count == 0 )
            return 0;
        const uint32 take  = count < maxTicks ? count : maxTicks;
        const uint32 first = count - take;
        uint32       length{ 0 };
        const auto   append = [&]( const ServerFrameSample* pSample )
        {
            const uint32 room = capacity - length;
            if ( room < 2 )
                return false;
            if ( pSample == nullptr )
                length += formatstring( pOutText + length, room, "ticks    : last %# of %# kept (oldest first)\n", take, count ).getLength();
            else
                length += ServerFrameHistoryInternal::formatSample( pOutText + length, room, *pSample );
            return true;
        };
        if ( append( nullptr ) == false )
            return 0;
        for ( uint32 index = first; index < count; ++index )
        {
            const ServerFrameSample sample = _ring[index];
            if ( append( &sample ) == false )
                break;
        }
        return length;
    }

    void ServerFrameHistory::writeReport( string& outText, string_view reason, string_view sessionID, string_view extraText ) const
    {
        int64  sumMicroseconds{ 0 };
        int64  maxMicroseconds{ 0 };
        uint64 maxTick{ 0 };
        for ( uint32 index = 0; index < _ring.size(); ++index )
        {
            ServerFrameSample sample;
            if ( tryGetSample( index, sample ) == false )
                continue;
            sumMicroseconds += sample._bodyMicroseconds;
            if ( sample._bodyMicroseconds > maxMicroseconds )
            {
                maxMicroseconds = sample._bodyMicroseconds;
                maxTick         = sample._tick;
            }
        }
        const int64 averageMicroseconds = _ring.empty() ? 0 : sumMicroseconds / static_cast<int64>( _ring.size() );
        outText.append( "reason " ).append( reason ).append( "\n" );
        outText.append( "session " ).append( sessionID ).append( "\n" );
        outText.append( "samples " ).append( to_string( _ring.size() ) ).append( " capacity " ).append( to_string( getCapacity() ) ).append( "\n" );
        outText.append( "body_us avg " ).append( to_string( averageMicroseconds ) ).append( " max " ).append( to_string( maxMicroseconds ) ).append( " at tick " ).append( to_string( maxTick ) ).append( "\n" );
        for ( uint32 index = 0; index < _ring.size(); ++index )
        {
            ServerFrameSample sample;
            if ( tryGetSample( index, sample ) == false )
                continue;
            utf8         line[constant::buffer::kMax256];
            const uint32 length = ServerFrameHistoryInternal::formatSample( line, static_cast<uint32>( sizeof( line ) ), sample );
            outText.append( string_view( line, length ) );
        }
        if ( extraText.empty() == false )
            outText.append( extraText ).append( "\n" );
    }
} // namespace sw
