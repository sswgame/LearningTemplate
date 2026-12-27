#include "pch.h"

#include "Dev/Tools/Console/DebugStatHistory.h"

#include "Core/Base/Constants.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

namespace sw
{
    void DebugStatHistory::clear()
    {
        _seriesList.clear();
        _sampleCount = 0;
    }

    void DebugStatHistory::record( const DebugHUDSectionWriter& writer )
    {
        if ( _sampleCount == kMaxSamples )
        {
            for ( Series& series : _seriesList )
            {
                series._valueList.erase( series._valueList.begin() );
            }
            --_sampleCount;
        }
        for ( Series& series : _seriesList )
        {
            series._valueList.push_back( optional<float32>{} );
        }
        ++_sampleCount;
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            const DebugHUDLine& line = writer.getLineAt( index );
            float32             number{ 0.0f };
            if ( StringUtil::parseFloat( string_view( line._value ).substr( 0, line._value.find( ' ' ) ), number ) == false )
                continue;
            Series* pSeries = nullptr;
            for ( Series& series : _seriesList )
            {
                if ( series._label == line._label )
                {
                    pSeries = &series;
                    break;
                }
            }
            if ( pSeries == nullptr )
            {
                _seriesList.push_back( Series{ line._label, {} } );
                pSeries = &_seriesList.back();
                pSeries->_valueList.resize( _sampleCount );
            }
            // 같은 이름 줄이 둘이면 먼저 적힌 것을 담는다.
            if ( pSeries->_valueList.back().has_value() == false )
                pSeries->_valueList.back() = number;
        }
    }

    bool DebugStatHistory::collectSeries( string_view label, vector<float32>& outValues ) const
    {
        outValues.clear();
        for ( const Series& series : _seriesList )
        {
            if ( string_view( series._label ) != label )
                continue;
            for ( const optional<float32>& value : series._valueList )
            {
                if ( value.has_value() )
                    outValues.push_back( *value );
            }
            break;
        }
        return outValues.empty() == false;
    }

    CSVTable DebugStatHistory::makeTable() const
    {
        CSVTable table{};
        table._headers.push_back( "Sample" );
        for ( const Series& series : _seriesList )
        {
            table._headers.push_back( series._label );
        }
        for ( uint32 sample = 0; sample < _sampleCount; ++sample )
        {
            vector<string>                         rows;
            fixed_string<constant::buffer::kMax32> cell;
            formatstring( cell, "%#", sample );
            rows.push_back( string( cell.view() ) );
            for ( const Series& series : _seriesList )
            {
                const optional<float32>& value = series._valueList[sample];
                if ( value.has_value() == false )
                {
                    rows.push_back( string{} );
                    continue;
                }
                formatstring( cell, "%.3f", *value );
                rows.push_back( string( cell.view() ) );
            }
            table._rows.push_back( std::move( rows ) );
        }
        return table;
    }
} // namespace sw
