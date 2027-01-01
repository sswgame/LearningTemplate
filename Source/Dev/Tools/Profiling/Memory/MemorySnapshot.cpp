#include "pch.h"

#include "Dev/Tools/Profiling/Memory/MemorySnapshot.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/unordered_map.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/DateTime.h"
#include "Core/Time/WallClock.h"

#include "Dev/Tools/Profiling/Memory/MemoryDiffStatus.h"

namespace sw
{
    namespace
    {
        /** @brief 시트 하나의 이름 · 칸 · 크기 칸 · 거르기 칸입니다. 시트를 더하면 아래에 특수화 하나를 더한다(빠지면 표가 컴파일되지 않는다). */
        template <MemorySheetType kType>
        struct MemorySheetOf;

        template <>
        struct MemorySheetOf<MemorySheetType::Tags>
        {
            static constexpr const utf8*               kName         = "Tags";
            static constexpr uint32                    kSizeColumn   = 1;
            static constexpr uint32                    kFilterColumn = kMemoryNoColumn;
            static constexpr MemorySheetSchema::Column kArrColumn[]  = {
                {       "Tag",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {      "Live", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                {      "Peak", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                {    "Budget", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                { "LiveCount", MemoryColumnType::Count, MemoryColumnRole::Value},
                {"TotalCount", MemoryColumnType::Count, MemoryColumnRole::Value},
            };
        };

        template <>
        struct MemorySheetOf<MemorySheetType::AllocationSites>
        {
            static constexpr const utf8*               kName         = "AllocationSites";
            static constexpr uint32                    kSizeColumn   = 2;
            static constexpr uint32                    kFilterColumn = 0;
            static constexpr MemorySheetSchema::Column kArrColumn[]  = {
                {       "Tag",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {  "Location",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {      "Live", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                { "LiveCount", MemoryColumnType::Count, MemoryColumnRole::Value},
                {"TotalBytes", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                {"TotalCount", MemoryColumnType::Count, MemoryColumnRole::Value},
            };
        };

        template <>
        struct MemorySheetOf<MemorySheetType::Assets>
        {
            static constexpr const utf8*               kName         = "Assets";
            static constexpr uint32                    kSizeColumn   = 2;
            static constexpr uint32                    kFilterColumn = 0;
            static constexpr MemorySheetSchema::Column kArrColumn[]  = {
                {      "Type",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {      "Path",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {     "Total", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                {       "CPU", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                {       "GPU", MemoryColumnType::Bytes, MemoryColumnRole::Value},
                {"References", MemoryColumnType::Count, MemoryColumnRole::Value},
            };
        };

        template <>
        struct MemorySheetOf<MemorySheetType::GPUResources>
        {
            static constexpr const utf8*               kName         = "GPUResources";
            static constexpr uint32                    kSizeColumn   = 8;
            static constexpr uint32                    kFilterColumn = 2;
            static constexpr MemorySheetSchema::Column kArrColumn[]  = {
                {"Resource",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {    "Name",  MemoryColumnType::Text, MemoryColumnRole::Value},
                {    "Type",  MemoryColumnType::Text, MemoryColumnRole::Value},
                {  "Format",  MemoryColumnType::Text, MemoryColumnRole::Value},
                {   "Width", MemoryColumnType::Count, MemoryColumnRole::Value},
                {  "Height", MemoryColumnType::Count, MemoryColumnRole::Value},
                {  "Layers", MemoryColumnType::Count, MemoryColumnRole::Value},
                {    "Mips", MemoryColumnType::Count, MemoryColumnRole::Value},
                {   "Bytes", MemoryColumnType::Bytes, MemoryColumnRole::Value},
            };
        };

        template <>
        struct MemorySheetOf<MemorySheetType::Types>
        {
            static constexpr const utf8*               kName         = "Types";
            static constexpr uint32                    kSizeColumn   = 3;
            static constexpr uint32                    kFilterColumn = 0;
            static constexpr MemorySheetSchema::Column kArrColumn[]  = {
                {"Category",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {    "Type",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                {   "Count", MemoryColumnType::Count, MemoryColumnRole::Value},
                {   "Bytes", MemoryColumnType::Bytes, MemoryColumnRole::Value},
            };
        };

        template <>
        struct MemorySheetOf<MemorySheetType::Caches>
        {
            static constexpr const utf8*               kName         = "Caches";
            static constexpr uint32                    kSizeColumn   = 1;
            static constexpr uint32                    kFilterColumn = kMemoryNoColumn;
            static constexpr MemorySheetSchema::Column kArrColumn[]  = {
                { "Cache",  MemoryColumnType::Text,   MemoryColumnRole::Key},
                { "Items", MemoryColumnType::Count, MemoryColumnRole::Value},
                {  "Hits", MemoryColumnType::Count, MemoryColumnRole::Value},
                {"Misses", MemoryColumnType::Count, MemoryColumnRole::Value},
                {"Clears", MemoryColumnType::Count, MemoryColumnRole::Value},
            };
        };

        constexpr auto kArrSchema = EnumArray<MemorySheetType, MemorySheetSchema>::makeEach( []( auto key )
        {
            using Sheet = MemorySheetOf<decltype( key )::value>;
            return MemorySheetSchema{ Sheet::kName, Sheet::kArrColumn, static_cast<uint32>( SW_COUNT_OF( Sheet::kArrColumn ) ), Sheet::kSizeColumn, Sheet::kFilterColumn };
        } );

        struct MemorySnapshotInternal
        {
            /** @brief 전송 글의 첫 줄입니다(판이 바뀌면 숫자를 올린다). */
            static constexpr string_view kTextMagic = "swmem 2";

            /** @brief 전송 글에서 `\` 뒤 글자로 바뀌는 글자입니다(탭 · 줄바꿈 · 역슬래시). 쓰기와 읽기가 이 두 줄 하나를 같이 읽는다. */
            static constexpr string_view kEscapedChars  = "\\\t\n\r";
            static constexpr string_view kEscapeLetters = "\\tnr";

            /** @brief 글 칸을 전송 글로 씁니다 — 탭 · 줄바꿈 · 역슬래시만 바꾼다. */
            static void appendEscaped( StringBuilder<constant::buffer::kMax4096>& outText, string_view value )
            {
                for ( const utf8 character : value )
                {
                    const size_t escapeIndex = kEscapedChars.find( character );
                    if ( escapeIndex == string_view::npos )
                    {
                        outText.append( character );
                        continue;
                    }
                    outText.append( '\\' );
                    outText.append( kEscapeLetters[escapeIndex] );
                }
            }

            /** @brief `appendEscaped` 를 되돌립니다. 모르는 이스케이프는 false 입니다. */
            [[nodiscard]] static bool readEscaped( string_view value, string& outText )
            {
                outText.clear();
                for ( size_t index = 0; index < value.size(); ++index )
                {
                    if ( value[index] != '\\' )
                    {
                        outText += value[index];
                        continue;
                    }
                    const size_t escapeIndex = ++index < value.size() ? kEscapeLetters.find( value[index] ) : string_view::npos;
                    if ( escapeIndex == string_view::npos )
                        return false;
                    outText += kEscapedChars[escapeIndex];
                }
                return true;
            }

            /** @brief `<이름>\t<값>` 머리 줄 하나를 읽습니다. */
            [[nodiscard]] static bool readHeaderField( string_view text, size_t& inoutOffset, string_view name, string& outValue )
            {
                string_view line;
                if ( StringUtil::takeLine( text, inoutOffset, line ) == false )
                    return false;
                const vector<string_view> listColumn = StringUtil::split( line, "\t" ); // 빈 칸도 칸이다
                return listColumn.size() == 2 && listColumn[0] == name && readEscaped( listColumn[1], outValue );
            }

            /** @brief 같은 키의 줄을 더한 값입니다(비교의 한 쪽). */
            struct KeyedValue
            {
                vector<string> _listKeyText;
                uint64         _value{ 0 };
            };

            /** @brief 시트 @p sheet 의 줄을 키로 모아 크기 칸을 더합니다. */
            static void accumulate( const MemorySheetSchema& schema, const MemorySheet& sheet, unordered_map<string, KeyedValue>& outMapKeyToValue )
            {
                vector<string> listKeyText;
                for ( const MemorySheet::Row& row : sheet._listRow )
                {
                    if ( row._listCell.size() != schema._columnCount )
                        continue;
                    row.collectKeyText( schema, listKeyText );
                    StringBuilder<constant::buffer::kMax512> key;
                    for ( const string& keyText : listKeyText )
                    {
                        key.append( keyText );
                        key.append( '\x1f' ); // 키 글에 나올 수 없는 단위 구분자 — 두 칸을 이은 글이 다른 두 칸과 겹치지 않게
                    }
                    KeyedValue& value = outMapKeyToValue[key.toString()];
                    if ( value._listKeyText.empty() )
                        value._listKeyText = listKeyText;
                    value._value += row._listCell[schema._sizeColumn]._value;
                }
            }
        };
    } // namespace

    const MemorySheetSchema& MemorySheetSchema::find( MemorySheetType type )
    {
        return kArrSchema[type];
    }

    bool MemorySheetSchema::tryGetType( string_view name, MemorySheetType& outType )
    {
        return EnumRange<MemorySheetType>::tryGetEnumIf( [name]( MemorySheetType type )
        { return name == kArrSchema[type]._pName; }, outType );
    }

    string MemorySnapshot::writeText() const
    {
        StringBuilder<constant::buffer::kMax4096> text;
        text.appendFormat( "%#\nlabel\t", MemorySnapshotInternal::kTextMagic );
        MemorySnapshotInternal::appendEscaped( text, _label );
        text.append( "\nsource\t" );
        MemorySnapshotInternal::appendEscaped( text, _source );
        text.append( "\ngpu\t" );
        MemorySnapshotInternal::appendEscaped( text, _gpuDescription );
        text.appendFormat( "\ncpu\t%#\ngpubytes\t%#\n", _cpuLiveBytes, _gpuLiveBytes );
        for ( uint32 sheetIndex = 0; sheetIndex < kEnumCount<MemorySheetType>; ++sheetIndex )
        {
            const MemorySheetSchema& schema = kArrSchema[static_cast<MemorySheetType>( sheetIndex )];
            const MemorySheet&       sheet  = _arrSheet[sheetIndex];
            text.appendFormat( "sheet\t%#\t%#\n", schema._pName, static_cast<uint64>( sheet._listRow.size() ) );
            for ( const MemorySheet::Row& row : sheet._listRow )
            {
                for ( uint32 column = 0; column < schema._columnCount; ++column )
                {
                    if ( column > 0 )
                        text.append( '\t' );
                    const MemorySheet::Row::Cell* pCell = column < row._listCell.size() ? &row._listCell[column] : nullptr;
                    if ( schema._pColumn[column]._type == MemoryColumnType::Text )
                        MemorySnapshotInternal::appendEscaped( text, pCell != nullptr ? string_view{ pCell->_text } : string_view{} );
                    else
                        text.appendFormat( "%#", pCell != nullptr ? pCell->_value : 0ull );
                }
                text.append( '\n' );
            }
        }
        return text.toString();
    }

    bool MemorySnapshot::readText( string_view text, MemorySnapshot& outSnapshot )
    {
        outSnapshot = MemorySnapshot{};
        size_t      offset{ 0 };
        string_view line;
        if ( StringUtil::takeLine( text, offset, line ) == false || line != MemorySnapshotInternal::kTextMagic )
            return false;
        string     cpuText;
        string     gpuBytesText;
        const bool bHeader        = MemorySnapshotInternal::readHeaderField( text, offset, "label", outSnapshot._label ) &&
                                    MemorySnapshotInternal::readHeaderField( text, offset, "source", outSnapshot._source ) &&
                                    MemorySnapshotInternal::readHeaderField( text, offset, "gpu", outSnapshot._gpuDescription ) &&
                                    MemorySnapshotInternal::readHeaderField( text, offset, "cpu", cpuText ) &&
                                    MemorySnapshotInternal::readHeaderField( text, offset, "gpubytes", gpuBytesText );
        const bool bLiveBytesRead = bHeader && StringUtil::parseUint64( cpuText, outSnapshot._cpuLiveBytes ) && StringUtil::parseUint64( gpuBytesText, outSnapshot._gpuLiveBytes );
        if ( bLiveBytesRead == false )
            return false;

        vector<string_view> listColumn;
        for ( uint32 sheetIndex = 0; sheetIndex < kEnumCount<MemorySheetType>; ++sheetIndex )
        {
            const MemorySheetSchema& schema = kArrSchema[static_cast<MemorySheetType>( sheetIndex )];
            if ( StringUtil::takeLine( text, offset, line ) == false )
                return false;
            listColumn = StringUtil::split( line, "\t" );
            uint64     rowCount{ 0 };
            const bool bSheetHeader = listColumn.size() == 3 && listColumn[0] == "sheet" && listColumn[1] == schema._pName && StringUtil::parseUint64( listColumn[2], rowCount );
            if ( bSheetHeader == false )
                return false;
            MemorySheet& sheet = outSnapshot._arrSheet[sheetIndex];
            // 줄 수는 받은 글의 값이다. 한 줄은 한 바이트 이상이라 남은 글보다 많이 잡지 않는다(깨진 수가 거대한 예약으로 멈추지 않게).
            const uint64 remainingBytes = static_cast<uint64>( text.size() - offset );
            sheet._listRow.reserve( static_cast<size_t>( rowCount < remainingBytes ? rowCount : remainingBytes ) );
            for ( uint64 rowIndex = 0; rowIndex < rowCount; ++rowIndex )
            {
                if ( StringUtil::takeLine( text, offset, line ) == false )
                    return false;
                listColumn = StringUtil::split( line, "\t" );
                if ( listColumn.size() != schema._columnCount )
                    return false;
                MemorySheet::Row& row = sheet._listRow.emplace_back();
                row._listCell.resize( schema._columnCount );
                for ( uint32 column = 0; column < schema._columnCount; ++column )
                {
                    MemorySheet::Row::Cell& cell   = row._listCell[column];
                    const bool              bValid = schema._pColumn[column]._type == MemoryColumnType::Text ? MemorySnapshotInternal::readEscaped( listColumn[column], cell._text )
                                                                                                             : StringUtil::parseUint64( listColumn[column], cell._value );
                    if ( bValid == false )
                        return false;
                }
            }
        }
        return true;
    }

    void MemorySheet::Row::collectKeyText( const MemorySheetSchema& schema, vector<string>& outListKeyText ) const
    {
        outListKeyText.clear();
        for ( uint32 column = 0; column < schema._columnCount && column < _listCell.size(); ++column )
        {
            if ( schema._pColumn[column]._role == MemoryColumnRole::Key )
                outListKeyText.push_back( _listCell[column]._text );
        }
    }

    string MemorySnapshot::makeTimeLabel()
    {
        utf8 arrFileName[DateTime::kFileNameTextLength + 1];
        WallClock::getLocalCalendarNow().writeFileNameText( arrFileName ); // 바꾸지 못하면 0 날짜 이름이다(스크린샷 이름과 같은 규칙)
        return string{ arrFileName };
    }

    MemorySheetDiff MemorySheetDiff::compare( const MemorySnapshot& before, const MemorySnapshot& after, MemorySheetType type )
    {
        const MemorySheetSchema&                                  schema = MemorySheetSchema::find( type );
        unordered_map<string, MemorySnapshotInternal::KeyedValue> mapBefore;
        unordered_map<string, MemorySnapshotInternal::KeyedValue> mapAfter;
        MemorySnapshotInternal::accumulate( schema, before.getSheet( type ), mapBefore );
        MemorySnapshotInternal::accumulate( schema, after.getSheet( type ), mapAfter );

        MemorySheetDiff diff{};
        diff._type = type;
        diff._listRow.reserve( mapBefore.size() + mapAfter.size() );
        const auto addRow = [&diff]( const vector<string>& listKeyText, uint64 beforeValue, uint64 afterValue, MemoryDiffStatus status )
        {
            Row& row         = diff._listRow.emplace_back();
            row._listKeyText = listKeyText;
            row._before      = beforeValue;
            row._after       = afterValue;
            row._delta       = static_cast<int64>( afterValue ) - static_cast<int64>( beforeValue );
            row._status      = status;
            diff._totalDelta += row._delta;
        };
        for ( const auto& [key, afterValue] : mapAfter )
        {
            const auto beforeIt = mapBefore.find( key );
            if ( beforeIt == mapBefore.end() )
            {
                addRow( afterValue._listKeyText, 0, afterValue._value, MemoryDiffStatus::New );
                continue;
            }
            const uint64           beforeBytes = beforeIt->second._value;
            const MemoryDiffStatus status      = afterValue._value > beforeBytes ? MemoryDiffStatus::Grown
                                               : afterValue._value < beforeBytes ? MemoryDiffStatus::Shrunk
                                                                                 : MemoryDiffStatus::Same;
            addRow( afterValue._listKeyText, beforeBytes, afterValue._value, status );
        }
        for ( const auto& [key, beforeValue] : mapBefore )
        {
            if ( ContainerUtil::contains( mapAfter, key ) == false )
                addRow( beforeValue._listKeyText, beforeValue._value, 0, MemoryDiffStatus::Gone );
        }
        // 늘어난 것 먼저 — 같은 차이는 키 글 순(해시 표의 순서가 결과에 나오지 않게).
        VectorUtil::sort( diff._listRow, []( const Row& lhs, const Row& rhs )
        { return lhs._delta != rhs._delta ? lhs._delta > rhs._delta : lhs._listKeyText < rhs._listKeyText; } );
        return diff;
    }
} // namespace sw
