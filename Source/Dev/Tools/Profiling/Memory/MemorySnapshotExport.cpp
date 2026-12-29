#include "pch.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"

#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/Log/Logger.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Dev/Tools/Profiling/Memory/MemoryDiffStatus.h"

#include "Engine/Data/Serialization/JSON/JSONDocument.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct MemorySnapshotExportInternal
        {
            /** @brief 같은 초에 잡을 수 있는 폴더 수입니다(`-2` … — BugReport 와 같은 상한). */
            static constexpr uint32 kMaxSameSecondSuffix = 100;

            /** @brief 칸 하나를 CSV 표 줄에 더합니다 — 바이트 칸은 원값과 MB 둘, 수는 원값, 글은 그대로. */
            static void appendCells( const MemoryColumn& column, const MemoryCell& cell, vector<string>& outCells )
            {
                switch ( column._type )
                {
                    case MemoryColumnType::Text:
                    {
                        outCells.push_back( cell._text );
                        return;
                    }
                    case MemoryColumnType::Count:
                    {
                        outCells.push_back( to_string( cell._value ) );
                        return;
                    }
                    case MemoryColumnType::Bytes:
                    {
                        outCells.push_back( to_string( cell._value ) );
                        outCells.push_back( MemorySnapshotExport::formatMegabytes( static_cast<float64>( cell._value ) ) );
                        return;
                    }
                }
            }

            /** @brief 칸 서술 @p column 의 머리말(바이트는 둘)을 더합니다. */
            static void appendHeader( const MemoryColumn& column, vector<string>& outHeaders )
            {
                if ( column._type != MemoryColumnType::Bytes )
                {
                    outHeaders.push_back( column._pName );
                    return;
                }
                StringBuilder<constant::buffer::kMax128>::emplaceFormatTo( outHeaders, "%# (bytes)", column._pName );
                StringBuilder<constant::buffer::kMax128>::emplaceFormatTo( outHeaders, "%# (MB)", column._pName );
            }

            static void appendNamedRow( CSVTable& outTable, string_view name, string value )
            {
                outTable._rows.push_back( vector<string>{ string{ name }, std::move( value ) } );
            }

            /** @brief 칸 하나를 @p outText 뒤에 씁니다. 쉼표 · 따옴표 · 줄바꿈이 있으면 따옴표로 감싸고 안의 따옴표는 두 번 쓴다. */
            static void appendField( string& outText, string_view field )
            {
                const bool bQuote = field.find_first_of( ",\"\r\n" ) != string_view::npos;
                if ( bQuote == false )
                {
                    outText += field;
                    return;
                }
                outText += '"';
                for ( const utf8 character : field )
                {
                    if ( character == '"' )
                        outText += '"'; // RFC 4180 — 칸 안의 따옴표는 두 번
                    outText += character;
                }
                outText += '"';
            }

            /** @brief 스냅숏 머리(이름 · 원천 · GPU · 합 · 시트별 줄 수)를 CSV 표로 바꿉니다. */
            static CSVTable makeSummaryTable( const MemorySnapshot& snapshot )
            {
                using Internal = MemorySnapshotExportInternal;
                CSVTable table{};
                table._headers = { "Field", "Value" };
                Internal::appendNamedRow( table, "Label", snapshot._label );
                Internal::appendNamedRow( table, "Source", snapshot._source );
                Internal::appendNamedRow( table, "GPU", snapshot._gpuDescription );
                Internal::appendNamedRow( table, "CPU Live (bytes)", to_string( snapshot._cpuLiveBytes ) );
                Internal::appendNamedRow( table, "CPU Live (MB)", MemorySnapshotExport::formatMegabytes( static_cast<float64>( snapshot._cpuLiveBytes ) ) );
                Internal::appendNamedRow( table, "GPU Live (bytes)", to_string( snapshot._gpuLiveBytes ) );
                Internal::appendNamedRow( table, "GPU Live (MB)", MemorySnapshotExport::formatMegabytes( static_cast<float64>( snapshot._gpuLiveBytes ) ) );
                for ( uint32 sheetIndex = 0; sheetIndex < kEnumCount<MemorySheetType>; ++sheetIndex )
                {
                    const MemorySheetType                   type = static_cast<MemorySheetType>( sheetIndex );
                    fixed_string<constant::buffer::kMax128> name;
                    formatTruncated( name, "%# rows", MemorySheetSchema::find( type )._pName );
                    Internal::appendNamedRow( table, name.view(), to_string( snapshot.getSheet( type )._rows.size() ) );
                }
                return table;
            }
        };
    } // namespace

    string CSVTable::writeText() const
    {
        string     text{ kByteOrderMark };
        const auto appendLine = [&text]( const vector<string>& cells )
        {
            for ( size_t index = 0; index < cells.size(); ++index )
            {
                if ( index > 0 )
                    text += ',';
                MemorySnapshotExportInternal::appendField( text, cells[index] );
            }
            text += "\r\n"; // RFC 4180 의 줄 끝 — 엑셀 · 스프레드시트가 둘 다 읽는다
        };
        appendLine( _headers );
        for ( const vector<string>& cells : _rows )
        {
            appendLine( cells );
        }
        return text;
    }

    bool CSVTable::writeFile( const AbsolutePath& path ) const
    {
        return FileUtil::writeFile( path, writeText() ).has_value();
    }

    void MemorySnapshotPolicy::validate( ValidationContext& context ) const
    {
        const bool bBadFolder = _exportFolder.empty() || _exportFolder.find_first_of( "/\\:" ) != string::npos || _exportFolder == ".." || _exportFolder == ".";
        if ( bBadFolder )
            context.addError( "MemorySnapshotPolicy.Invalid", "_exportFolder must be one folder name" );
    }

    string MemorySnapshotExport::formatMegabytes( float64 bytes )
    {
        string text;
        StringUtil::appendNumber( text, bytes / static_cast<float64>( constant::memory::kBytesPerMegabyte ), 3 );
        return text;
    }

    CSVTable MemorySnapshotExport::makeSheetTable( const MemorySnapshot& snapshot, MemorySheetType type )
    {
        using Internal                  = MemorySnapshotExportInternal;
        const MemorySheetSchema& schema = MemorySheetSchema::find( type );
        CSVTable                 table{};
        for ( uint32 column = 0; column < schema._columnCount; ++column )
        {
            Internal::appendHeader( schema._pColumn[column], table._headers );
        }
        const MemorySheet& sheet = snapshot.getSheet( type );
        table._rows.reserve( sheet._rows.size() );
        for ( const MemoryRow& row : sheet._rows )
        {
            vector<string>& cells = table._rows.emplace_back();
            cells.reserve( table._headers.size() );
            for ( uint32 column = 0; column < schema._columnCount; ++column )
            {
                Internal::appendCells( schema._pColumn[column], column < row._cells.size() ? row._cells[column] : MemoryCell{}, cells );
            }
        }
        return table;
    }

    CSVTable MemorySnapshotExport::makeDiffTable( const MemorySheetDiff& diff )
    {
        const MemorySheetSchema& schema = MemorySheetSchema::find( diff._type );
        const bool               bBytes = schema._pColumn[schema._sizeColumn]._type == MemoryColumnType::Bytes;
        CSVTable                 table{};
        for ( uint32 column = 0; column < schema._columnCount; ++column )
        {
            if ( schema._pColumn[column]._role == MemoryColumnRole::Key )
                table._headers.push_back( schema._pColumn[column]._pName );
        }
        const string sizeName{ schema._pColumn[schema._sizeColumn]._pName };
        for ( const utf8* pSide : { "Before", "After", "Delta" } )
        {
            StringBuilder<constant::buffer::kMax128>::emplaceFormatTo( table._headers, "%# %#%#", sizeName, pSide, bBytes ? " (bytes)" : "" );
            if ( bBytes )
                StringBuilder<constant::buffer::kMax128>::emplaceFormatTo( table._headers, "%# %# (MB)", sizeName, pSide );
        }
        table._headers.push_back( "Status" );

        table._rows.reserve( diff._rows.size() );
        for ( const MemoryDiffRow& row : diff._rows )
        {
            vector<string>& cells = table._rows.emplace_back( row._keyTexts );
            for ( const uint64 value : { row._before, row._after } )
            {
                cells.push_back( to_string( value ) );
                if ( bBytes )
                    cells.push_back( formatMegabytes( static_cast<float64>( value ) ) );
            }
            string delta;
            StringUtil::appendNumber( delta, row._delta );
            cells.push_back( std::move( delta ) );
            if ( bBytes )
                cells.push_back( formatMegabytes( static_cast<float64>( row._delta ) ) );
            cells.push_back( getEnumName( row._status ) );
        }
        return table;
    }

    AbsolutePath MemorySnapshotExport::getDefaultRoot( const MemorySnapshotPolicy& policy )
    {
        const ProcessRoots& roots = ProcessRoots::get();
        return ( roots._bRunFromParent == 1 ? roots._run : roots._output ).join( policy._exportFolder );
    }

    AbsolutePath MemorySnapshotExport::reserveFolder( const AbsolutePath& root )
    {
        // 같은 초에 다른 프로세스(병렬 실행)가 같은 이름을 고를 수 있다 — 만들기가 곧 자리 잡기다.
        return FileUtil::reserveUniquePath( root.join( MemorySnapshot::makeTimeLabel() ), {}, FileEntryType::Folder, MemorySnapshotExportInternal::kMaxSameSecondSuffix );
    }

    AbsolutePath MemorySnapshotExport::findLatestFolder( const AbsolutePath& root )
    {
        return FileUtil::findLatestReservedFolder( root ); // 이름이 yyyyMMdd-HHmmss(-n) 이라 자연 순서가 시간 순이다(`-10` 이 `-9` 뒤)
    }

    expected<MemoryExportFile> MemorySnapshotExport::writeTable( const CSVTable& table, const AbsolutePath& path )
    {
        if ( table.writeFile( path ) == false )
            return unexpected( Error{ ErrorType::ExternalFailure, "could not write the CSV file", path.str() } );
        MemoryExportFile file{};
        file._path     = string{ path.str() };
        file._rowCount = static_cast<uint32>( table._rows.size() );
        SW_LOG_INFO_ID( "MemoryExport.SheetWritten", "memory export: %# rows=%# columns=%#", file._path, file._rowCount, table._headers.size() );
        return file;
    }

    expected<MemoryExportResult> MemorySnapshotExport::writeSnapshot( const MemorySnapshot& snapshot, const AbsolutePath& folder )
    {
        MemoryExportResult result{};
        result._folder                     = string{ folder.str() };
        expected<MemoryExportFile> summary = writeTable( MemorySnapshotExportInternal::makeSummaryTable( snapshot ), folder.join( kSummaryFileName ) );
        if ( summary.has_value() == false )
            return unexpected( summary.error() );
        result._files.push_back( std::move( *summary ) );
        for ( uint32 sheetIndex = 0; sheetIndex < kEnumCount<MemorySheetType>; ++sheetIndex )
        {
            const MemorySheetType                    type = static_cast<MemorySheetType>( sheetIndex );
            StringBuilder<constant::buffer::kMax128> fileName;
            fileName.appendFormat( "%#.csv", MemorySheetSchema::find( type )._pName );
            expected<MemoryExportFile> file = writeTable( makeSheetTable( snapshot, type ), folder.join( fileName.view() ) );
            if ( file.has_value() == false )
                return unexpected( file.error() );
            result._files.push_back( std::move( *file ) );
        }
        SW_LOG_INFO_ID( "MemoryExport.Written", "memory export: %# files in %#", result._files.size(), result._folder );
        return result;
    }
} // namespace sw
