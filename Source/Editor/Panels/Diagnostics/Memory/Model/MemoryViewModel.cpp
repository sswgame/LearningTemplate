#include "pch.h"

#include "Editor/Panels/Diagnostics/Memory/Model/MemoryViewModel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Dev/Tools/Profiling/Memory/MemoryDiffStatus.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/NetPlay/EditorNetPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/NetPlay/EditorRemoteInspector.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"
#include "Editor/Shell/Widget/Model/EditorListFilter.h"

#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/System/Config/ConfigReader.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw::editor
{
    namespace
    {
        struct MemoryViewModelInternal
        {
            /** @brief 요약에 보이는 태그 막대 수입니다(큰 태그부터). */
            static constexpr uint32 kTagBarCount = 8;
            /** @brief 정렬 · 거르기 전의 칸 하나입니다(숫자 칸은 값으로 정렬한다). */
            struct SortCell
            {
                string _text;
                int64  _value{ 0 };
            };

            /** @brief 정렬 · 거르기 전의 줄 하나입니다. */
            struct SortRow
            {
                vector<SortCell> _listCell;
                string           _keyText; ///< 이름 거르기가 보는 글(키 칸을 이은 글)
                string           _filterText;
                string           _assetPath;
                MemoryDiffStatus _status{ MemoryDiffStatus::Same };
            };

            /** @brief 거르고 정렬해 그릴 줄로 옮깁니다. 숫자 칸 @p listNumeric 은 값으로, 나머지는 글로 정렬한다(같으면 원래 순서 — 안정 정렬). */
            static void sortAndEmit( vector<SortRow>& inoutListRow, const vector<MemoryTableColumn>& listColumn, uint32 sortColumn, SortOrder order, string_view nameFilter,
                                     string_view filterText, vector<MemoryTableRow>& outListRow )
            {
                vector<SortRow*> listKept;
                listKept.reserve( inoutListRow.size() );
                const EditorListFilter nameListFilter{ nameFilter };
                for ( SortRow& row : inoutListRow )
                {
                    const bool bNameMatch   = nameListFilter.matches( row._keyText );
                    const bool bFilterMatch = filterText.empty() || row._filterText == filterText;
                    if ( bNameMatch && bFilterMatch )
                        listKept.push_back( &row );
                }
                if ( sortColumn < listColumn.size() )
                {
                    const bool bNumeric = listColumn[sortColumn]._bNumeric != SW_FALSE;
                    VectorUtil::sort<SortStability::Stable>( listKept, [sortColumn, bNumeric, order]( const SortRow* pLhs, const SortRow* pRhs )
                    {
                        const SortCell& lhs = ( order == SortOrder::Descending ? pRhs : pLhs )->_listCell[sortColumn];
                        const SortCell& rhs = ( order == SortOrder::Descending ? pLhs : pRhs )->_listCell[sortColumn];
                        return bNumeric ? lhs._value < rhs._value : lhs._text < rhs._text;
                    } );
                }
                outListRow.clear();
                outListRow.reserve( listKept.size() );
                for ( const SortRow* pRow : listKept )
                {
                    MemoryTableRow& row = outListRow.emplace_back();
                    row._listCell.reserve( pRow->_listCell.size() );
                    for ( const SortCell& cell : pRow->_listCell )
                    {
                        row._listCell.push_back( cell._text );
                    }
                    row._assetPath = pRow->_assetPath;
                    row._status    = pRow->_status;
                }
            }

            /** @brief 크기 칸 종류에 맞춘 글입니다(바이트는 사람용 단위, 수는 그대로). */
            static string formatValue( MemoryColumnType type, uint64 value )
            {
                return type == MemoryColumnType::Bytes ? StringUtil::formatByteSize( value ) : to_string( value );
            }

            /** @brief 내보내기 잡의 워커 본문입니다(`EditorBackgroundJob::start`). 종료 신호를 보지 않고 늘 싣는다 — 시나리오의 정지 대기가 끝난 수를 센다. */
            static optional<MemoryViewModel::PanelExportResult> writeExport( const MemoryViewModel::ExportRequest& input, const StopToken& /*stopToken*/ );

            /** @brief 부호 있는 바이트(비교의 차이)를 `+` · `-` 를 붙인 글로 씁니다. */
            static string formatSignedBytes( int64 bytes )
            {
                if ( bytes == 0 )
                    return string{ "0 B" };
                const uint64                            magnitude = bytes < 0 ? static_cast<uint64>( -bytes ) : static_cast<uint64>( bytes );
                StringBuilder<constant::buffer::kMax32> deltaBuilder;
                deltaBuilder.appendFormat( "%#%#", bytes < 0 ? '-' : '+', StringUtil::formatByteSize( magnitude ) );
                return deltaBuilder.toString();
            }
        };

        /**
         * @brief 힙 @p heap 의 빈 바이트 가운데 가장 큰 빈 구간에 들지 못한 몫(0 ~ 1)입니다. 빈 바이트가 없으면 0 이다.
         * @details 1 - 가장 큰 빈 구간 / 빈 바이트 합. 0 이면 빈 곳이 한 덩어리라 그만한 자원이 바로 들어가고, 1 에 가까우면 빈 곳이 잘게 흩어져 있다.
         */
        [[nodiscard]] float32 computeHeapFragmentation( const RHIMemoryHeapStats& heap )
        {
            const uint64 freeBytes = heap._blockBytes > heap._allocationBytes ? heap._blockBytes - heap._allocationBytes : 0;
            if ( freeBytes == 0 )
                return 0.0f;
            const uint64 largest = MathUtil::min( heap._largestFreeRangeBytes, freeBytes );
            return 1.0f - static_cast<float32>( static_cast<float64>( largest ) / static_cast<float64>( freeBytes ) );
        }
    } // namespace

    optional<MemoryViewModel::PanelExportResult> MemoryViewModelInternal::writeExport( const MemoryViewModel::ExportRequest& input, const StopToken& /*stopToken*/ )
    {
        optional<MemoryViewModel::PanelExportResult> jobResult{ std::in_place };
        jobResult->_folder = input._folder.str();
        if ( input._bWholeSnapshot != SW_FALSE && input._pSnapshot != nullptr )
        {
            const expected<MemorySnapshotExport::Result> result = MemorySnapshotExport::writeSnapshot( *input._pSnapshot, input._folder );
            if ( result.has_value() )
                jobResult->_fileCount = static_cast<uint32>( result->_listFile.size() );
            else
                jobResult->_error = StringUtil::toString( result.error() );
        }
        else
        {
            const expected<MemorySnapshotExport::File> file = MemorySnapshotExport::writeTable( input._table, input._folder.join( input._fileName ) );
            if ( file.has_value() )
                jobResult->_fileCount = 1;
            else
                jobResult->_error = StringUtil::toString( file.error() );
        }
        return jobResult;
    }

    MemoryViewModel::MemoryViewModel()
        : _listSnapshot{}
        , _listSnapshotHeap{}
        , _currentIndex{}
        , _compareIndex{}
        , _sheet{ MemorySheetType::Tags }
        , _sortColumn{ MemorySheetSchema::find( MemorySheetType::Tags )._sizeColumn }
        , _nameFilter{}
        , _statusLine{}
        , _visibleRowCount{ 0 }
        , _finishedExportCount{ 0 }
        , _exportJob{}
        , _filterIndex{ 0 }
        , _sortOrder{ SortOrder::Descending }
        , _mutationGeneration{ 1 }
    {
    }

    void MemoryViewModel::populateSheetTable( const MemorySnapshot& snapshot, MemorySheetType sheet, uint32 sortColumn, SortOrder order, string_view nameFilter, string_view filterText,
                                              vector<MemoryTableColumn>& outListColumn, vector<MemoryTableRow>& outListRow )
    {
        using Internal                  = MemoryViewModelInternal;
        const MemorySheetSchema& schema = MemorySheetSchema::find( sheet );
        outListColumn.clear();
        for ( uint32 column = 0; column < schema._columnCount; ++column )
        {
            outListColumn.push_back( MemoryTableColumn{ schema._pColumn[column]._pName, static_cast<uint8>( schema._pColumn[column]._type != MemoryColumnType::Text ? SW_TRUE : SW_FALSE ) } );
        }
        vector<Internal::SortRow> listRow;
        listRow.reserve( snapshot.getSheet( sheet )._listRow.size() );
        for ( const MemorySheet::Row& source : snapshot.getSheet( sheet )._listRow )
        {
            if ( source._listCell.size() != schema._columnCount )
                continue;
            Internal::SortRow& row = listRow.emplace_back();
            for ( uint32 column = 0; column < schema._columnCount; ++column )
            {
                const MemorySheetSchema::Column& columnSchema = schema._pColumn[column];
                const MemorySheet::Row::Cell&    cell         = source._listCell[column];
                if ( columnSchema._type == MemoryColumnType::Text )
                {
                    row._listCell.push_back( Internal::SortCell{ cell._text, 0 } );
                    if ( columnSchema._role == MemoryColumnRole::Key )
                    {
                        row._keyText += cell._text;
                        row._keyText += ' ';
                    }
                }
                else
                {
                    row._listCell.push_back( Internal::SortCell{ Internal::formatValue( columnSchema._type, cell._value ), static_cast<int64>( cell._value ) } );
                }
            }
            if ( schema._filterColumn != kMemoryNoColumn )
                row._filterText = source._listCell[schema._filterColumn]._text;
            if ( sheet == MemorySheetType::Assets )
                row._assetPath = source._listCell[1]._text; // Path 칸
        }
        Internal::sortAndEmit( listRow, outListColumn, sortColumn, order, nameFilter, filterText, outListRow );
    }

    void MemoryViewModel::populateDiffTable( const MemorySheetDiff& diff, uint32 sortColumn, SortOrder order, string_view nameFilter, string_view filterText,
                                             vector<MemoryTableColumn>& outListColumn, vector<MemoryTableRow>& outListRow )
    {
        using Internal                  = MemoryViewModelInternal;
        const MemorySheetSchema& schema = MemorySheetSchema::find( diff._type );
        const MemoryColumnType   type   = schema._pColumn[schema._sizeColumn]._type;
        outListColumn.clear();
        uint32 keyCount{ 0 };
        uint32 filterKeyIndex{ kMemoryNoColumn }; // 거르기 칸이 키 칸이면 키 글 안의 자리
        uint32 pathKeyIndex{ kMemoryNoColumn };
        for ( uint32 column = 0; column < schema._columnCount; ++column )
        {
            if ( schema._pColumn[column]._role != MemoryColumnRole::Key )
                continue;
            if ( column == schema._filterColumn )
                filterKeyIndex = keyCount;
            if ( diff._type == MemorySheetType::Assets && column == 1 )
                pathKeyIndex = keyCount;
            outListColumn.push_back( MemoryTableColumn{ schema._pColumn[column]._pName, SW_FALSE } );
            ++keyCount;
        }
        for ( const utf8* pName : { "Before", "After", "Delta" } )
        {
            outListColumn.push_back( MemoryTableColumn{ pName, SW_TRUE } );
        }
        outListColumn.push_back( MemoryTableColumn{ "Status", SW_FALSE } );

        vector<Internal::SortRow> listRow;
        listRow.reserve( diff._listRow.size() );
        for ( const MemorySheetDiff::Row& source : diff._listRow )
        {
            Internal::SortRow& row = listRow.emplace_back();
            for ( const string& keyText : source._listKeyText )
            {
                row._listCell.push_back( Internal::SortCell{ keyText, 0 } );
                row._keyText += keyText;
                row._keyText += ' ';
            }
            row._listCell.push_back( Internal::SortCell{ Internal::formatValue( type, source._before ), static_cast<int64>( source._before ) } );
            row._listCell.push_back( Internal::SortCell{ Internal::formatValue( type, source._after ), static_cast<int64>( source._after ) } );
            string deltaText = type == MemoryColumnType::Bytes ? MemoryViewModelInternal::formatSignedBytes( source._delta ) : string{};
            if ( type != MemoryColumnType::Bytes )
            {
                if ( source._delta > 0 )
                    deltaText += '+';
                StringUtil::appendNumber( deltaText, source._delta );
            }
            row._listCell.push_back( Internal::SortCell{ std::move( deltaText ), source._delta } );
            row._listCell.push_back( Internal::SortCell{ EnumNameCache::getEnumName( source._status ), static_cast<int64>( source._status ) } );
            row._status = source._status;
            if ( filterKeyIndex < source._listKeyText.size() )
                row._filterText = source._listKeyText[filterKeyIndex];
            if ( pathKeyIndex < source._listKeyText.size() )
                row._assetPath = source._listKeyText[pathKeyIndex];
        }
        Internal::sortAndEmit( listRow, outListColumn, sortColumn, order, nameFilter, filterText, outListRow );
    }

    void MemoryViewModel::collectFilterChoices( vector<string>& outListChoice ) const
    {
        outListChoice.clear();
        const MemorySheetSchema& schema = MemorySheetSchema::find( _sheet );
        if ( schema._filterColumn == kMemoryNoColumn || _currentIndex.isSet() == false )
            return;
        if ( isCompareMode() && schema._pColumn[schema._filterColumn]._role != MemoryColumnRole::Key )
            return; // 비교 표에는 키 칸만 남는다
        vector<string> listValue;
        for ( const MemorySheet::Row& row : _listSnapshot[static_cast<size_t>( _currentIndex.get() )]->getSheet( _sheet )._listRow )
        {
            if ( schema._filterColumn < row._listCell.size() )
                listValue.push_back( row._listCell[schema._filterColumn]._text );
        }
        VectorUtil::sortUnique( listValue );
        outListChoice.push_back( SW_LOCKEY( "EditorMemory", "AllTypes" ) );
        for ( string& value : listValue )
        {
            outListChoice.push_back( std::move( value ) );
        }
    }

    void MemoryViewModel::gather( MemoryViewState& outState )
    {
        PanelExportResult    jobResult;
        const AsyncLoadState poll = _exportJob.take( jobResult );
        if ( poll == AsyncLoadState::Ready )
        {
            ++_finishedExportCount;
            if ( jobResult._error.empty() )
            {
                SW_LOG_INFO_ID( "MemoryPanel.Exported", "Memory panel exported %# file(s) to %#", jobResult._fileCount, jobResult._folder );
                _statusLine = SW_LOCKEYFORMAT( "EditorMemory", "ExportedStatus", TextArgumentList().addInteger( "fileCount", jobResult._fileCount ).addText( "folder", jobResult._folder ) );
            }
            else
            {
                SW_LOG_WARNING_ID( "MemoryPanel.ExportFailed", "Memory panel export failed: %#", jobResult._error );
                _statusLine = SW_LOCKEYFORMAT( "EditorMemory", "ExportFailedStatus", TextArgumentList().addText( "reason", jobResult._error ) );
            }
        }
        outState._bExportPending = poll == AsyncLoadState::Pending ? SW_TRUE : SW_FALSE;

        outState._statusLine       = _statusLine;
        outState._bRemoteAvailable = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().getRemoteInspector().isConnected() ? SW_TRUE : SW_FALSE;
        // 아래는 스냅숏 · 보기 설정이 바뀐 때만 짓는다. 안 바뀐 프레임에 시트 전체의 글 · 정렬 · 거르기(에셋 시트는 수천 줄)를 다시 짓지 않는다.
        if ( outState._builtGeneration == _mutationGeneration )
            return;
        outState._builtGeneration = _mutationGeneration;

        outState._listSnapshotLabel.clear();
        for ( const shared_ptr<const MemorySnapshot>& pSnapshot : _listSnapshot )
        {
            StringBuilder<constant::buffer::kMax256> labelBuilder;
            labelBuilder.appendFormat( "%# · %#", pSnapshot->_label, pSnapshot->_source );
            outState._listSnapshotLabel.push_back( labelBuilder.toString() );
        }
        outState._currentIndex = _currentIndex.get();
        outState._compareIndex = isCompareMode() ? _compareIndex.get() : ListSelection::kNone;
        outState._bCompareMode = isCompareMode() ? SW_TRUE : SW_FALSE;
        outState._sheet        = _sheet;
        outState._sortColumn   = _sortColumn;
        outState._sortOrder    = _sortOrder;
        outState._listTagBar.clear();
        outState._listColumn.clear();
        outState._listRow.clear();
        outState._listFilterChoice.clear();
        outState._sheetRowCount = 0;
        _visibleRowCount        = 0;
        if ( _currentIndex.isSet() == false )
            return;

        const MemorySnapshot& snapshot                       = *_listSnapshot[static_cast<size_t>( _currentIndex.get() )];
        outState._cpuText                                    = StringUtil::formatByteSize( snapshot._cpuLiveBytes );
        outState._gpuText                                    = StringUtil::formatByteSize( snapshot._gpuLiveBytes );
        outState._gpuDescription                             = snapshot._gpuDescription;
        outState._source                                     = snapshot._source;
        const optional<vector<RHIMemoryHeapStats>>& listHeap = _listSnapshotHeap[static_cast<size_t>( _currentIndex.get() )];
        outState._listHeapRow.clear();
        if ( listHeap.has_value() )
            populateHeapRows( *listHeap, outState._listHeapRow );

        // 태그 막대 — 살아 있는 바이트가 큰 태그부터(로그 보고 · Profiler 메모리 탭과 같은 순서).
        vector<const MemorySheet::Row*> listTag;
        for ( const MemorySheet::Row& row : snapshot.getSheet( MemorySheetType::Tags )._listRow )
        {
            listTag.push_back( &row );
        }
        VectorUtil::sort<SortStability::Stable>( listTag, []( const MemorySheet::Row* pLhs, const MemorySheet::Row* pRhs )
        { return pLhs->_listCell[1]._value > pRhs->_listCell[1]._value; } );
        for ( size_t index = 0; index < listTag.size() && index < MemoryViewModelInternal::kTagBarCount; ++index )
        {
            const uint64 bytes = listTag[index]->_listCell[1]._value;
            if ( bytes == 0 )
                break;
            const float32 fraction = snapshot._cpuLiveBytes == 0 ? 0.0f : static_cast<float32>( static_cast<float64>( bytes ) / static_cast<float64>( snapshot._cpuLiveBytes ) );
            outState._listTagBar.push_back( MemoryViewState::TagBar{ listTag[index]->_listCell[0]._text, StringUtil::formatByteSize( bytes ), fraction } );
        }

        collectFilterChoices( outState._listFilterChoice );
        if ( _filterIndex >= outState._listFilterChoice.size() )
            _filterIndex = 0;
        outState._filterIndex        = _filterIndex;
        const string_view filterText = _filterIndex > 0 ? string_view{ outState._listFilterChoice[_filterIndex] } : string_view{};
        if ( isCompareMode() )
        {
            const MemorySheetDiff diff = MemorySheetDiff::compare( *_listSnapshot[static_cast<size_t>( _compareIndex.get() )], snapshot, _sheet );
            outState._sheetRowCount    = static_cast<uint32>( diff._listRow.size() );
            populateDiffTable( diff, _sortColumn, _sortOrder, _nameFilter, filterText, outState._listColumn, outState._listRow );
        }
        else
        {
            outState._sheetRowCount = static_cast<uint32>( snapshot.getSheet( _sheet )._listRow.size() );
            populateSheetTable( snapshot, _sheet, _sortColumn, _sortOrder, _nameFilter, filterText, outState._listColumn, outState._listRow );
        }
        _visibleRowCount = static_cast<uint32>( outState._listRow.size() );
    }

    void MemoryViewModel::addSnapshot( MemorySnapshot snapshot )
    {
        if ( _listSnapshot.size() >= kMaxSnapshotCount )
        {
            _listSnapshot.erase( _listSnapshot.begin() );
            _listSnapshotHeap.erase( _listSnapshotHeap.begin() );
            _compareIndex.onItemRemoved( 0 );
        }
        _listSnapshot.push_back( make_shared<const MemorySnapshot>( std::move( snapshot ) ) );
        _listSnapshotHeap.push_back( nullopt );
        _currentIndex.select( static_cast<int32>( _listSnapshot.size() ) - 1 );
        ++_mutationGeneration;
    }

    void MemoryViewModel::captureLocal()
    {
        const expected<MemorySnapshotPolicy> policy = ConfigReader::readConfig( MemorySnapshotPolicy::kConfigFile );
        if ( policy.has_value() == false )
        {
            _statusLine = SW_LOCKEYFORMAT( "EditorMemory", "NoPolicyStatus", TextArgumentList().addText( "reason", string{ policy.error().detail() } ) );
            return;
        }
        addSnapshot( MemorySnapshotSources::captureLocal( *policy ) );
        // 힙 통계는 할당기가 모든 블록을 도는 질의라 찍을 때만 묻는다(유니티 Memory Profiler 도 스냅숏에 힙을 담는다).
        const IRHIDevice* const pDevice = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().getRHIDevice();
        if ( pDevice != nullptr )
        {
            _listSnapshotHeap.back() = pDevice->queryGPUMemoryHeaps();
            ++_mutationGeneration;
        }
    }

    void MemoryViewModel::populateHeapRows( const vector<RHIMemoryHeapStats>& listHeap, vector<MemoryHeapRow>& outListRow )
    {
        outListRow.clear();
        for ( const RHIMemoryHeapStats& heap : listHeap )
        {
            MemoryHeapRow&                          row = outListRow.emplace_back();
            StringBuilder<constant::buffer::kMax64> nameBuilder;
            nameBuilder.appendFormat( "Heap %# (%#)", heap._heapIndex, heap._bDeviceLocal != SW_FALSE ? "device local" : "system" );
            row._name            = nameBuilder.toString();
            row._allocatedText   = StringUtil::formatByteSize( heap._allocationBytes );
            row._reservedText    = StringUtil::formatByteSize( heap._blockBytes );
            row._budgetText      = heap._bBudgetKnown != SW_FALSE ? StringUtil::formatByteSize( heap._budgetBytes ) : string{ "-" };
            row._largestFreeText = StringUtil::formatByteSize( heap._largestFreeRangeBytes );
            row._fragmentation   = computeHeapFragmentation( heap );
            StringUtil::appendNumber( row._fragmentationText, static_cast<float64>( row._fragmentation ) * constant::ratio::kPercent<float64>, 1 );
            row._fragmentationText += " %";
        }
    }

    void MemoryViewModel::captureRemote()
    {
        EditorRemoteInspector& inspector = editor::EditorSubsystem::getSubsystem<EditorNetPlaySessionSubsystem>().getRemoteInspector();
        string                 body;
        MemorySnapshot         snapshot;
        // 요청은 루프백 채널에서 답을 기다리는 동기 방식이다 — 누를 때만 묻는다(Multiplayer 창 Inspector 와 같은 규칙).
        const bool bSnapshotRead = inspector.isConnected() && inspector.request( "memory.snapshot", body ) && MemorySnapshot::readText( body, snapshot );
        if ( bSnapshotRead == false )
        {
            const string reason = inspector.isConnected() == false ? string{ "not attached (Multiplayer > Inspector)" } : inspector.getLastError().empty() ? body
                                                                                                                                                           : inspector.getLastError();
            SW_LOG_WARNING_ID( "MemoryPanel.RemoteFailed", "Memory panel could not read the remote snapshot: %#", reason );
            _statusLine = SW_LOCKEYFORMAT( "EditorMemory", "RemoteFailedStatus", TextArgumentList().addText( "reason", reason ) );
            return;
        }
        snapshot._source = inspector.getRemoteAddress().toString();
        addSnapshot( std::move( snapshot ) );
    }

    void MemoryViewModel::selectSnapshot( int32 index )
    {
        if ( VectorUtil::isValidIndex( _listSnapshot, index ) == false )
            return;
        _currentIndex.select( index );
        ++_mutationGeneration;
    }

    void MemoryViewModel::setCompareIndex( int32 index )
    {
        _compareIndex.select( VectorUtil::isValidIndex( _listSnapshot, index ) ? index : ListSelection::kNone );
        selectSheet( _sheet ); // 칸이 바뀌므로 정렬 · 거르기를 처음으로
    }

    void MemoryViewModel::compareWithPrevious()
    {
        if ( _currentIndex.get() > 0 )
            setCompareIndex( _currentIndex.get() - 1 );
    }

    void MemoryViewModel::selectSheet( MemorySheetType sheet )
    {
        ++_mutationGeneration;
        _sheet       = sheet;
        _sortOrder   = SortOrder::Descending;
        _filterIndex = 0;
        if ( isCompareMode() )
        {
            // 비교 표는 차이(Delta) 칸 내림차순 — 늘어난 것부터. 키 칸 수 + Before · After 다음이 Delta 다.
            uint32                   keyCount{ 0 };
            const MemorySheetSchema& schema = MemorySheetSchema::find( sheet );
            for ( uint32 column = 0; column < schema._columnCount; ++column )
            {
                keyCount += schema._pColumn[column]._role == MemoryColumnRole::Key ? 1u : 0u;
            }
            _sortColumn = keyCount + 2;
            return;
        }
        _sortColumn = MemorySheetSchema::find( sheet )._sizeColumn;
    }

    void MemoryViewModel::setSort( uint32 column, SortOrder order )
    {
        _sortColumn = column;
        _sortOrder  = order;
        ++_mutationGeneration;
    }

    void MemoryViewModel::setNameFilter( string_view text )
    {
        _nameFilter = string{ text };
        ++_mutationGeneration;
    }

    void MemoryViewModel::setFilterIndex( uint32 index )
    {
        _filterIndex = index;
        ++_mutationGeneration;
    }

    AbsolutePath MemoryViewModel::reserveExportFolder()
    {
        const expected<MemorySnapshotPolicy> policy = ConfigReader::readConfig( MemorySnapshotPolicy::kConfigFile );
        if ( policy.has_value() == false )
        {
            _statusLine = SW_LOCKEYFORMAT( "EditorMemory", "NoPolicyStatus", TextArgumentList().addText( "reason", string{ policy.error().detail() } ) );
            return {};
        }
        const AbsolutePath folder = MemorySnapshotExport::reserveFolder( MemorySnapshotExport::getDefaultRoot( *policy ) );
        if ( folder.empty() )
            _statusLine = SW_LOCKEYFORMAT( "EditorMemory", "ExportFailedStatus", TextArgumentList().addText( "reason", "could not create the export folder" ) );
        return folder;
    }

    void MemoryViewModel::exportTable()
    {
        if ( _currentIndex.isSet() == false )
            return;
        const AbsolutePath folder = reserveExportFolder();
        if ( folder.empty() )
            return;
        const MemorySnapshot& snapshot = *_listSnapshot[static_cast<size_t>( _currentIndex.get() )];
        const string_view     name{ MemorySheetSchema::find( _sheet )._pName };
        ExportRequest         request{};
        request._folder = folder;
        if ( isCompareMode() )
        {
            request._table = MemorySnapshotExport::makeDiffTable( MemorySheetDiff::compare( *_listSnapshot[static_cast<size_t>( _compareIndex.get() )], snapshot, _sheet ) );
            StringBuilder<constant::buffer::kMax256> fileNameBuilder;
            fileNameBuilder.appendFormat( "%#-Compare.csv", name );
            request._fileName = fileNameBuilder.toString();
        }
        else
        {
            request._table = MemorySnapshotExport::makeSheetTable( snapshot, _sheet );
            StringBuilder<constant::buffer::kMax256> fileNameBuilder;
            fileNameBuilder.appendFormat( "%#.csv", name );
            request._fileName = fileNameBuilder.toString();
        }
        _exportJob.start<&MemoryViewModelInternal::writeExport>( "MemoryExportWrite", std::move( request ) );
    }

    void MemoryViewModel::exportSnapshot()
    {
        if ( _currentIndex.isSet() == false )
            return;
        const AbsolutePath folder = reserveExportFolder();
        if ( folder.empty() )
            return;
        ExportRequest request{};
        request._pSnapshot      = _listSnapshot[static_cast<size_t>( _currentIndex.get() )];
        request._folder         = folder;
        request._bWholeSnapshot = SW_TRUE;
        _exportJob.start<&MemoryViewModelInternal::writeExport>( "MemoryExportWrite", std::move( request ) );
    }
} // namespace sw::editor
