#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/GrowthLog.h"

#include "Core/Base/BuildConfig.h"
#include "Core/Log/Logger.h"

namespace sw
{
    GrowthLog::GrowthLog()
        : _listEntry{}
        , _recordedCount{ 0 }
    {
    }

    void GrowthLog::record( GrowthEventKind kind, string_view subject, string_view what, int64 value, string_view source )
    {
        if constexpr ( build::kShipping == false )
        {
            GrowthEvent entry;
            entry._subject.assignTruncated( subject ); // 디버그 HUD 표시 글이라 글자 경계에서 자르고 표지를 붙인다
            entry._what.assignTruncated( what );
            entry._source.assignTruncated( source );
            entry._value = value;
            entry._kind  = kind;
            _listEntry.push( entry );
            ++_recordedCount;
        }
        else
        {
            (void)kind;
            (void)subject;
            (void)what;
            (void)value;
            (void)source;
        }
    }

    void GrowthLog::clear()
    {
        _listEntry.clear();
    }

    const GrowthEvent& GrowthLog::getEntry( uint32 index ) const
    {
        // 링의 첨자 검사는 배포에서 빠진다. HUD · 감시 값이 범위 밖을 물으면 모든 빌드에서 멈춘다.
        if ( index >= _listEntry.size() )
            reportFatalError( "Growth log entry %# is outside %# entries", index, _listEntry.size() );
        return _listEntry[index];
    }

    uint32 GrowthLog::countKind( GrowthEventKind kind ) const
    {
        uint32 kindCount = 0;
        for ( const GrowthEvent& entry : _listEntry )
        {
            kindCount += entry._kind == kind ? 1u : 0u;
        }
        return kindCount;
    }
} // namespace sw
