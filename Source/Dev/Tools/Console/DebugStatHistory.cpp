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
        _listSeries.clear();
        _sampleCount = 0;
    }

    void DebugStatHistory::record( const DebugHUDSectionWriter& writer )
    {
        if ( _sampleCount == kMaxSamples )
        {
            for ( Series& series : _listSeries )
            {
                series._listValue.erase( series._listValue.begin() );
            }
            --_sampleCount;
        }
        for ( Series& series : _listSeries )
        {
            series._listValue.push_back( optional<float32>{} );
        }
        ++_sampleCount;
        for ( uint32 index = 0; index < writer.getLineCount(); ++index )
        {
            const DebugHUDLine& line = writer.getLineAt( index );
            float32             number{ 0.0f };
            if ( StringUtil::parseFloat( string_view( line._value ).substr( 0, line._value.find( ' ' ) ), number ) == false )
                continue;
            Series* pSeries = nullptr;
            for ( Series& series : _listSeries )
            {
                if ( series._label == line._label )
                {
                    pSeries = &series;
                    break;
                }
            }
            if ( pSeries == nullptr )
            {
                _listSeries.push_back( Series{ line._label, {} } );
                pSeries = &_listSeries.back();
                pSeries->_listValue.resize( _sampleCount );
            }
            // 같은 이름 줄이 둘이면 먼저 적힌 것을 담는다.
            if ( pSeries->_listValue.back().has_value() == false )
                pSeries->_listValue.back() = number;
        }
    }

    bool DebugStatHistory::collectSeries( string_view label, vector<float32>& outValue ) const
    {
        outValue.clear();
        for ( const Series& series : _listSeries )
        {
            if ( string_view( series._label ) != label )
                continue;
            for ( const optional<float32>& value : series._listValue )
            {
                if ( value.has_value() )
                    outValue.push_back( *value );
            }
            break;
        }
        return outValue.empty() == false;
    }

    CSVTable DebugStatHistory::makeTable() const
    {
        CSVTable table{};
        table._listHeader.push_back( "Sample" );
        for ( const Series& series : _listSeries )
        {
            table._listHeader.push_back( series._label );
        }
        for ( uint32 sample = 0; sample < _sampleCount; ++sample )
        {
            vector<string>                         row;
            fixed_string<constant::buffer::kMax32> cell;
            formatstring( cell, "%#", sample );
            row.push_back( string( cell.view() ) );
            for ( const Series& series : _listSeries )
            {
                const optional<float32>& value = series._listValue[sample];
                if ( value.has_value() == false )
                {
                    row.push_back( string{} );
                    continue;
                }
                formatstring( cell, "%.3f", *value );
                row.push_back( string( cell.view() ) );
            }
            table._listRow.push_back( std::move( row ) );
        }
        return table;
    }
} // namespace sw
