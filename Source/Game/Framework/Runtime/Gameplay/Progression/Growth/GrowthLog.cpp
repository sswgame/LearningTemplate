#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/GrowthLog.h"

#include "Core/Log/Logger.h"

namespace sw
{
    GrowthLog::GrowthLog()
        : _listEntry{}
        , _recordedCount{ 0 }
    {
    }

    void GrowthLog::record( GrowthEventType type, string_view subject, string_view what, int64 value, string_view source )
    {
        GrowthEvent entry;
        entry._subject.assignTruncated( subject ); // 표시 글이라 글자 경계에서 자르고 표지를 붙인다
        entry._what.assignTruncated( what );
        entry._source.assignTruncated( source );
        entry._value = value;
        entry._type  = type;
        _listEntry.push( entry );
        ++_recordedCount;
    }

    void GrowthLog::clear()
    {
        _listEntry.clear();
    }

    const GrowthEvent& GrowthLog::getEntry( uint32 index ) const
    {
        // 링의 첨자 검사는 배포에서 빠지므로 범위 밖을 물으면 모든 빌드에서 멈춘다.
        if ( index >= _listEntry.size() )
            FatalFormat::reportFatalError( "Growth log entry %# is outside %# entries", index, _listEntry.size() );
        return _listEntry[index];
    }

    uint32 GrowthLog::countOfType( GrowthEventType type ) const
    {
        uint32 typeCount = 0;
        for ( const GrowthEvent& entry : _listEntry )
        {
            typeCount += entry._type == type ? 1u : 0u;
        }
        return typeCount;
    }
} // namespace sw
