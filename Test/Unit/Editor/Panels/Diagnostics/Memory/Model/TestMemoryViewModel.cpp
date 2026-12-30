/**
 * @file TestMemoryViewModel.cpp
 * @brief Memory 창 ViewModel 테스트 — 시트 표의 정렬(숫자 칸은 값, 글 칸은 글) · 이름 거르기 · 형식 거르기, 비교 표의 칸과 늘어난 것 순, 스냅숏 고르기 · 비교.
 */
#include "pch.h"

#include "Dev/Tools/Profiling/Memory/MemoryDiffStatus.h"

#include "Editor/Panels/Diagnostics/Memory/Model/MemoryViewModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestMemoryViewModel )

using namespace sw;
using namespace sw::editor;

namespace
{
    /** @struct MemoryViewModelTestAccess @brief `MemoryViewModel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct MemoryViewModelTestAccess
    {
        static constexpr const utf8* kAddSnapshot = "addSnapshot";
        static constexpr const utf8* kPopulateSheetTable = "populateSheetTable";
        static constexpr const utf8* kPopulateDiffTable = "populateDiffTable";
        static constexpr const utf8* kPopulateHeapRows = "populateHeapRows";

        static void addSnapshot( MemoryViewModel& self, MemorySnapshot snapshot ) { test::ReflectedMethod<void( MemorySnapshot )>::call( self, kAddSnapshot, snapshot ); }
        static void populateSheetTable( const MemorySnapshot& snapshot, MemorySheetType sheet, uint32 sortColumn, SortOrder order, string_view nameFilter, string_view filterText, vector<MemoryTableColumn>& outListColumn, vector<MemoryTableRow>& outListRow ) { test::ReflectedMethod<void( const MemorySnapshot&, MemorySheetType, uint32, SortOrder, string_view, string_view, vector<MemoryTableColumn>&, vector<MemoryTableRow>& )>::callStatic<MemoryViewModel>( kPopulateSheetTable, snapshot, sheet, sortColumn, order, nameFilter, filterText, outListColumn, outListRow ); }
        static void populateDiffTable( const MemorySheetDiff& diff, uint32 sortColumn, SortOrder order, string_view nameFilter, string_view filterText, vector<MemoryTableColumn>& outListColumn, vector<MemoryTableRow>& outListRow ) { test::ReflectedMethod<void( const MemorySheetDiff&, uint32, SortOrder, string_view, string_view, vector<MemoryTableColumn>&, vector<MemoryTableRow>& )>::callStatic<MemoryViewModel>( kPopulateDiffTable, diff, sortColumn, order, nameFilter, filterText, outListColumn, outListRow ); }
        static void populateHeapRows( const vector<RHIMemoryHeapStats>& listHeap, vector<MemoryHeapRow>& outListRow ) { test::ReflectedMethod<void( const vector<RHIMemoryHeapStats>&, vector<MemoryHeapRow>& )>::callStatic<MemoryViewModel>( kPopulateHeapRows, listHeap, outListRow ); }
    };

    struct MemoryViewModelTestUtil
    {
        /** @brief 에셋 시트에 줄 하나를 더합니다(Type · Path · Total · CPU · GPU · References). */
        static void addAsset( MemorySnapshot& snapshot, string_view type, string_view path, uint64 cpuBytes, uint64 gpuBytes )
        {
            snapshot.getSheet( MemorySheetType::Assets )
                ._listRow.push_back( MemorySheet::Row{
                    { MemorySheet::Row::Cell{ string{ type }, 0 }, MemorySheet::Row::Cell{ string{ path }, 0 }, MemorySheet::Row::Cell{ string{}, cpuBytes + gpuBytes },
                     MemorySheet::Row::Cell{ string{}, cpuBytes }, MemorySheet::Row::Cell{ string{}, gpuBytes }, MemorySheet::Row::Cell{ string{}, 1 } }
            } );
        }

        static MemorySnapshot makeSnapshot( string_view label )
        {
            MemorySnapshot snapshot;
            snapshot._label  = string{ label };
            snapshot._source = "local";
            addAsset( snapshot, "Texture", "game/rock.dds", 100, 9000 );
            addAsset( snapshot, "Mesh", "game/rock.mesh", 500, 2000 );
            addAsset( snapshot, "Texture", "game/sky.dds", 100, 300 );
            return snapshot;
        }
    };
} // namespace

/**
 * @brief [MemoryViewModelTest] 힙 줄은 힙 번호 · 자리를 이름에 적고, 모르는 예산은 0 이 아니라 "-" 이며, 조각화는 백분율 소수 한 자리다
 * @details 조각화는 빈 바이트 가운데 가장 큰 빈 구간에 들지 못한 몫이다. 빈 곳이 한 덩어리이거나 빈 바이트가 없으면 0 이다.
 */
SW_TEST_CASE( MemoryViewModelTest, HeapRowsMarkUnknownBudgetAndFragmentation )
{
    RHIMemoryHeapStats local{};
    local._heapIndex             = 0;
    local._bDeviceLocal          = SW_TRUE;
    local._bBudgetKnown          = SW_TRUE;
    local._budgetBytes           = 2048;
    local._blockBytes            = 1000;
    local._allocationBytes       = 600;
    local._largestFreeRangeBytes = 100;
    RHIMemoryHeapStats system{};
    system._heapIndex = 1;
    RHIMemoryHeapStats oneFreeRange    = local;
    oneFreeRange._largestFreeRangeBytes = 400;
    RHIMemoryHeapStats full = local;
    full._allocationBytes   = full._blockBytes;

    vector<MemoryHeapRow> listRow;
    MemoryViewModelTestAccess::populateHeapRows( { local, system, oneFreeRange, full }, listRow );
    SW_REQUIRE_EQUAL( 4u, static_cast<uint32>( listRow.size() ) );
    SW_EXPECT_EQUAL( string{ "Heap 0 (device local)" }, listRow[0]._name );
    SW_EXPECT_EQUAL( string{ "2.00 KB" }, listRow[0]._budgetText );
    SW_EXPECT_EQUAL( string{ "75.0 %" }, listRow[0]._fragmentationText );
    SW_EXPECT_EQUAL( string{ "Heap 1 (system)" }, listRow[1]._name );
    SW_EXPECT_EQUAL( string{ "-" }, listRow[1]._budgetText );
    SW_EXPECT_EQUAL( string{ "0.0 %" }, listRow[1]._fragmentationText );
    SW_EXPECT_EQUAL( string{ "0.0 %" }, listRow[2]._fragmentationText );
    SW_EXPECT_EQUAL( string{ "0.0 %" }, listRow[3]._fragmentationText );
}

/**
 * @brief [MemoryViewModelTest] 시트 표는 숫자 칸을 값으로 정렬하고(글 순이면 "9 KB" 가 "10 KB" 앞에 온다), 이름 · 형식 거르기를 함께 걸며, 에셋 줄은 경로를 들고 있다
 */
SW_TEST_CASE( MemoryViewModelTest, SheetTableSortsByValueAndFilters )
{
    const MemorySnapshot      snapshot = MemoryViewModelTestUtil::makeSnapshot( "a" );
    vector<MemoryTableColumn> listColumn;
    vector<MemoryTableRow>    listRow;

    MemoryViewModelTestAccess::populateSheetTable( snapshot, MemorySheetType::Assets, 2, SortOrder::Descending, "", "", listColumn, listRow );
    SW_REQUIRE_EQUAL( size_t{ 6 }, listColumn.size() );
    SW_EXPECT_TRUE( listColumn[2]._bNumeric != SW_FALSE );
    SW_EXPECT_TRUE( listColumn[1]._bNumeric == SW_FALSE );
    SW_REQUIRE_EQUAL( size_t{ 3 }, listRow.size() );
    SW_EXPECT_EQUAL( string( "game/rock.dds" ), listRow[0]._assetPath );
    SW_EXPECT_EQUAL( string( "game/rock.mesh" ), listRow[1]._assetPath );
    SW_EXPECT_EQUAL( string( "game/sky.dds" ), listRow[2]._assetPath );

    MemoryViewModelTestAccess::populateSheetTable( snapshot, MemorySheetType::Assets, 1, SortOrder::Ascending, "", "", listColumn, listRow ); // 경로 글 오름차순
    SW_EXPECT_EQUAL( string( "game/rock.dds" ), listRow[0]._listCell[1] );
    SW_EXPECT_EQUAL( string( "game/sky.dds" ), listRow[2]._listCell[1] );

    MemoryViewModelTestAccess::populateSheetTable( snapshot, MemorySheetType::Assets, 2, SortOrder::Descending, "ROCK", "", listColumn, listRow ); // 이름 거르기는 대소문자 무시
    SW_EXPECT_EQUAL( size_t{ 2 }, listRow.size() );
    MemoryViewModelTestAccess::populateSheetTable( snapshot, MemorySheetType::Assets, 2, SortOrder::Descending, "rock", "Texture", listColumn, listRow ); // 형식 거르기와 함께
    SW_REQUIRE_EQUAL( size_t{ 1 }, listRow.size() );
    SW_EXPECT_EQUAL( string( "game/rock.dds" ), listRow[0]._assetPath );
    SW_EXPECT_EQUAL( string( "8.89 KB" ), listRow[0]._listCell[2] ); // 9100 바이트
}

/**
 * @brief [MemoryViewModelTest] 비교 표는 키 칸 · Before · After · Delta · Status 이고 늘어난 것이 먼저이며, 에셋 비교 줄도 경로를 들어 콘텐츠 브라우저로 갈 수 있다
 */
SW_TEST_CASE( MemoryViewModelTest, DiffTableListsGrownFirstWithStatus )
{
    MemorySnapshot before = MemoryViewModelTestUtil::makeSnapshot( "a" );
    MemorySnapshot after  = MemoryViewModelTestUtil::makeSnapshot( "b" );
    MemoryViewModelTestUtil::addAsset( after, "Mesh", "game/tree.mesh", 4000, 4000 );

    const MemorySheetDiff     diff = MemorySheetDiff::compare( before, after, MemorySheetType::Assets );
    vector<MemoryTableColumn> listColumn;
    vector<MemoryTableRow>    listRow;
    MemoryViewModelTestAccess::populateDiffTable( diff, 4, SortOrder::Descending, "", "", listColumn, listRow ); // Type · Path · Before · After · Delta(4) · Status
    SW_REQUIRE_EQUAL( size_t{ 6 }, listColumn.size() );
    SW_EXPECT_EQUAL( string( "Delta" ), listColumn[4]._name );
    SW_REQUIRE_EQUAL( size_t{ 4 }, listRow.size() );
    SW_EXPECT_EQUAL( string( "game/tree.mesh" ), listRow[0]._assetPath );
    SW_EXPECT_TRUE( listRow[0]._status == MemoryDiffStatus::New );
    SW_EXPECT_EQUAL( string( "+7.81 KB" ), listRow[0]._listCell[4] );
    SW_EXPECT_EQUAL( string( "New" ), listRow[0]._listCell[5] );
    SW_EXPECT_TRUE( listRow[1]._status == MemoryDiffStatus::Same );

    MemoryViewModelTestAccess::populateDiffTable( diff, 4, SortOrder::Descending, "", "Texture", listColumn, listRow ); // 거르기 칸(Type)이 키라 비교에도 걸린다
    SW_EXPECT_EQUAL( size_t{ 2 }, listRow.size() );
}

/**
 * @brief [MemoryViewModelTest] 앞 스냅숏과 비교하면 표가 비교 표가 되고, 보는 스냅숏을 바꿔도 비교의 앞은 그대로이며, 상한을 넘으면 가장 오래된 스냅숏을 버린다
 */
SW_TEST_CASE( MemoryViewModelTest, CompareWithPreviousSwitchesToDiffTable )
{
    MemoryViewModel viewModel;
    MemoryViewState state;
    MemoryViewModelTestAccess::addSnapshot( viewModel, MemoryViewModelTestUtil::makeSnapshot( "a" ) );
    MemorySnapshot after = MemoryViewModelTestUtil::makeSnapshot( "b" );
    MemoryViewModelTestUtil::addAsset( after, "Mesh", "game/tree.mesh", 10, 10 );
    MemoryViewModelTestAccess::addSnapshot( viewModel, std::move( after ) );
    viewModel.selectSheet( MemorySheetType::Assets );
    viewModel.gather( state );
    SW_EXPECT_EQUAL( 1, state._currentIndex );
    SW_EXPECT_TRUE( state._bCompareMode == SW_FALSE );
    SW_EXPECT_EQUAL( 4u, viewModel.getVisibleRowCount() );

    viewModel.compareWithPrevious();
    viewModel.gather( state );
    SW_EXPECT_TRUE( state._bCompareMode != SW_FALSE );
    SW_EXPECT_EQUAL( 0, state._compareIndex );
    SW_REQUIRE_EQUAL( size_t{ 4 }, state._listRow.size() );
    SW_EXPECT_TRUE( state._listRow[0]._status == MemoryDiffStatus::New );
    SW_EXPECT_EQUAL( 4u, state._sortColumn ); // 키 둘(Type · Path) + Before · After 다음이 Delta

    viewModel.selectSnapshot( 0 ); // 앞과 같아지면 비교를 끈다
    viewModel.gather( state );
    SW_EXPECT_TRUE( state._bCompareMode == SW_FALSE );

    for ( uint32 index = 0; index < MemoryViewModel::kMaxSnapshotCount; ++index )
    {
        MemoryViewModelTestAccess::addSnapshot( viewModel, MemoryViewModelTestUtil::makeSnapshot( "more" ) );
    }
    SW_EXPECT_EQUAL( MemoryViewModel::kMaxSnapshotCount, viewModel.getSnapshotCount() );
}

/**
 * @brief [MemoryViewModelTest] 모델이 안 바뀐 프레임은 표를 다시 짓지 않고(같은 세대), 보기 설정이 바뀌면 같은 상태로 다시 짓는다
 */
SW_TEST_CASE( MemoryViewModelTest, GatherRebuildsOnlyWhenModelChanges )
{
    MemoryViewModel viewModel;
    MemoryViewState state;
    MemorySnapshot  snapshot = MemoryViewModelTestUtil::makeSnapshot( "a" );
    MemoryViewModelTestUtil::addAsset( snapshot, "Mesh", "game/tree.mesh", 10, 10 );
    MemoryViewModelTestAccess::addSnapshot( viewModel, std::move( snapshot ) );
    viewModel.selectSheet( MemorySheetType::Assets );
    viewModel.gather( state );
    const uint64 builtGeneration = state._builtGeneration;
    const size_t rowCount        = state._listRow.size();
    SW_EXPECT_TRUE( rowCount > 0 );

    viewModel.gather( state ); // 바뀐 것 없음
    SW_EXPECT_EQUAL( builtGeneration, state._builtGeneration );
    SW_EXPECT_EQUAL( rowCount, state._listRow.size() );

    viewModel.setNameFilter( "no-such-asset" );
    viewModel.gather( state );
    SW_EXPECT_TRUE( state._builtGeneration != builtGeneration );
    SW_EXPECT_EQUAL( size_t{ 0 }, state._listRow.size() );
}

SW_TEST_FILE_END()
