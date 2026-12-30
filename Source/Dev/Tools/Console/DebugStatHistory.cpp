#include "pch.h"

#include "Dev/Tools/Console/DebugStatHistory.h"

#include "Core/Base/Constants.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Console/Interface/DebugHUDRegistrySubsystem.h"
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
            const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
            float32                            number{ 0.0f };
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

    bool DebugStatHistory::collectSeries( string_view label, vector<float32>& outListValue ) const
    {
        outListValue.clear();
        for ( const Series& series : _listSeries )
        {
            if ( string_view( series._label ) != label )
                continue;
            for ( const optional<float32> value : series._listValue )
            {
                if ( value.has_value() )
                    outListValue.push_back( *value );
            }
            break;
        }
        return outListValue.empty() == false;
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
            vector<string>                         listRow;
            fixed_string<constant::buffer::kMax32> cell;
            formatstring( cell, "%#", sample );
            listRow.push_back( cell.toString() );
            for ( const Series& series : _listSeries )
            {
                const optional<float32> value = series._listValue[sample];
                if ( value.has_value() == false )
                {
                    listRow.push_back( string{} );
                    continue;
                }
                formatstring( cell, "%.3f", *value );
                listRow.push_back( cell.toString() );
            }
            table._listRow.push_back( std::move( listRow ) );
        }
        return table;
    }
} // namespace sw
