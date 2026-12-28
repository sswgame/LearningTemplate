#include "pch.h"

#include "Engine/UI/Layout/GridPanel.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/UI/Layout/UILayoutPass.h"

namespace sw
{
    namespace
    {
        /** @brief 자식 하나가 덮는 칸입니다(트랙 범위로 제한한 뒤). */
        struct GridPlacement
        {
            Widget* _pChild{ nullptr };
            uint32  _column{ 0 };
            uint32  _row{ 0 };
            uint32  _columnSpan{ 1 };
            uint32  _rowSpan{ 1 };
        };

        struct GridPanelInternal
        {
            /** @brief 트랙 정의가 없을 때 쓸 트랙 수입니다. 자식들의 최대 (행 또는 열 + 넓이)이며 1 ~ `kMaxImplicitTrackCount` 입니다. 넘친 자식은 트랙 밖 자식처럼 마지막 트랙에 놓인다. */
            static void countTracks( const PanelWidget& panel, uint32& outColumnCount, uint32& outRowCount )
            {
                outColumnCount = 1;
                outRowCount    = 1;
                for ( uint32 index = 0; index < panel.getChildCount(); ++index )
                {
                    const WidgetLayoutSlot& slot = panel.getChild( index )->getLayoutSlot();
                    outColumnCount               = MathUtil::max( outColumnCount, static_cast<uint32>( slot._column ) + MathUtil::max<uint32>( 1u, slot._columnSpan ) );
                    outRowCount                  = MathUtil::max( outRowCount, static_cast<uint32>( slot._row ) + MathUtil::max<uint32>( 1u, slot._rowSpan ) );
                }
                outColumnCount = MathUtil::min( outColumnCount, GridPanel::kMaxImplicitTrackCount );
                outRowCount    = MathUtil::min( outRowCount, GridPanel::kMaxImplicitTrackCount );
            }

            /** @brief 앞 @p count 개 트랙과 그 뒤 간격까지의 길이입니다. 트랙 @p count 의 시작 위치이기도 합니다. */
            static float32 computeTrackOffset( const vector<float32>& sizes, uint32 count, float32 spacing )
            {
                float32 offset = spacing * static_cast<float32>( count );
                for ( uint32 index = 0; index < count; ++index )
                {
                    offset += sizes[index];
                }
                return offset;
            }

            /** @brief 트랙 정의가 비었으면 @p scratchList 에 @p count 개의 Fill 트랙을 채워 돌려주고, 아니면 정의를 복사 없이 그대로 돌려줍니다. */
            static const vector<UIGridTrack>& selectTracks( const vector<UIGridTrack>& definedList, uint32 count, vector<UIGridTrack>& scratchList )
            {
                if ( definedList.empty() == false )
                    return definedList;
                scratchList.assign( count, UIGridTrack{} );
                return scratchList;
            }
            static const vector<UIGridTrack>& selectTracks( vector<UIGridTrack>&& definedList, uint32 count, vector<UIGridTrack>& scratchList ) = delete; ///< 임시 값을 받으면 돌려준 참조가 끊긴다

            /** @brief 한 축의 칸 시작과 넓이를 트랙 수 안으로 제한합니다. 범위 밖이면 true 를 반환합니다(마지막 트랙으로 옮겼습니다). */
            static bool clampSpan( uint32 trackCount, uint32& inoutStart, uint32& inoutSpan )
            {
                const bool bOutOfRange = trackCount <= inoutStart;
                if ( bOutOfRange )
                    inoutStart = trackCount - 1;
                inoutSpan = MathUtil::clamp( inoutSpan, 1u, trackCount - inoutStart );
                return bOutOfRange;
            }

            /** @brief 덮은 트랙 길이 합 + 사이 간격입니다. */
            static float32 sumSpan( const vector<float32>& sizes, uint32 start, uint32 span, float32 spacing )
            {
                float32 total = spacing * static_cast<float32>( span - 1 );
                for ( uint32 index = start; index < start + span; ++index )
                {
                    total += sizes[index];
                }
                return total;
            }

            /** @brief 덮은 트랙이 모두 Fixed 면 그 합(가용 길이로 씁니다)을, 아니면 무한을 반환합니다. */
            static float32 computeFixedSpan( const vector<UIGridTrack>& tracks, uint32 start, uint32 span, float32 spacing )
            {
                float32 total = spacing * static_cast<float32>( span - 1 );
                for ( uint32 index = start; index < start + span; ++index )
                {
                    if ( tracks[index]._sizeMode != UIGridTrackSizeMode::Fixed )
                        return kUIUnbounded;
                    total += tracks[index]._value;
                }
                return total;
            }

            /**
             * @brief 한 축의 트랙 내용 길이를 정합니다(Fill 트랙도 내용 크기를 씁니다. 원하는 크기 계산).
             * @param extents 칸마다 그 축의 (원하는 크기 + 여백)입니다.
             */
            static void resolveContentTracks( const vector<UIGridTrack>& tracks, float32 spacing, const vector<GridPlacement>& placements, const vector<float32>& extents,
                                              bool bColumn, vector<float32>& outSizes )
            {
                const uint32 trackCount = static_cast<uint32>( tracks.size() );
                outSizes.assign( trackCount, 0.0f );
                for ( uint32 index = 0; index < trackCount; ++index )
                {
                    if ( tracks[index]._sizeMode == UIGridTrackSizeMode::Fixed )
                        outSizes[index] = MathUtil::max( 0.0f, tracks[index]._value );
                }
                // 1) 넓이 1 자식: Auto 와 Fill 트랙의 내용 크기.
                for ( uint32 index = 0; index < static_cast<uint32>( placements.size() ); ++index )
                {
                    const GridPlacement& placement = placements[index];
                    const uint32         start     = bColumn ? placement._column : placement._row;
                    const uint32         span      = bColumn ? placement._columnSpan : placement._rowSpan;
                    if ( span != 1 || tracks[start]._sizeMode == UIGridTrackSizeMode::Fixed )
                        continue;
                    outSizes[start] = MathUtil::max( outSizes[start], extents[index] );
                }
                // 2) 넓이 2 이상: 모자란 만큼을 덮은 Auto 트랙들에 고르게 더한다.
                for ( uint32 index = 0; index < static_cast<uint32>( placements.size() ); ++index )
                {
                    const GridPlacement& placement = placements[index];
                    const uint32         start     = bColumn ? placement._column : placement._row;
                    const uint32         span      = bColumn ? placement._columnSpan : placement._rowSpan;
                    if ( span < 2 )
                        continue;
                    const float32 shortfall = extents[index] - sumSpan( outSizes, start, span, spacing );
                    uint32        autoCount = 0;
                    for ( uint32 track = start; track < start + span; ++track )
                    {
                        if ( tracks[track]._sizeMode == UIGridTrackSizeMode::Auto )
                            ++autoCount;
                    }
                    if ( shortfall <= 0.0f || autoCount == 0 )
                        continue;
                    const float32 share = shortfall / static_cast<float32>( autoCount );
                    for ( uint32 track = start; track < start + span; ++track )
                    {
                        if ( tracks[track]._sizeMode == UIGridTrackSizeMode::Auto )
                            outSizes[track] += share;
                    }
                }
            }

            /** @brief 내용 길이를 정한 @p inoutSizes 의 Fill 트랙에 남은 길이를 가중치로 나눕니다(가용 길이가 무한이면 내용 크기 그대로). */
            static void shareFillTracks( const vector<UIGridTrack>& tracks, float32 available, float32 spacing, vector<float32>& inoutSizes )
            {
                if ( UILayoutPass::isUnbounded( available ) )
                    return;
                const uint32 trackCount  = static_cast<uint32>( tracks.size() );
                float32      used        = spacing * static_cast<float32>( trackCount > 0 ? trackCount - 1 : 0 );
                float32      totalWeight = 0.0f;
                for ( uint32 index = 0; index < trackCount; ++index )
                {
                    if ( tracks[index]._sizeMode == UIGridTrackSizeMode::Fill )
                        totalWeight += MathUtil::max( 0.0f, tracks[index]._value );
                    else
                        used += inoutSizes[index];
                }
                const float32 remaining = MathUtil::max( 0.0f, available - used );
                for ( uint32 index = 0; index < trackCount; ++index )
                {
                    if ( tracks[index]._sizeMode != UIGridTrackSizeMode::Fill )
                        continue;
                    inoutSizes[index] = totalWeight > 0.0f ? remaining * MathUtil::max( 0.0f, tracks[index]._value ) / totalWeight : 0.0f;
                }
            }

            /** @brief 트랙 길이 합 + 간격입니다. */
            static float32 sumAll( const vector<float32>& sizes, float32 spacing )
            {
                return sizes.empty() ? 0.0f : sumSpan( sizes, 0, static_cast<uint32>( sizes.size() ), spacing );
            }

            /** @brief 보이는 자식의 칸을 트랙 안으로 제한해 모읍니다. 트랙 밖에 있던 자식 수를 반환합니다. */
            static uint32 collectPlacements( const PanelWidget& panel, const vector<UIGridTrack>& columnTracks, const vector<UIGridTrack>& rowTracks,
                                             vector<GridPlacement>& outPlacements )
            {
                uint32 outOfRangeCount = 0;
                for ( uint32 index = 0; index < panel.getChildCount(); ++index )
                {
                    Widget* const pChild = panel.getChild( index );
                    if ( pChild->getVisibility() == WidgetVisibility::Collapsed )
                        continue;
                    const WidgetLayoutSlot& slot = pChild->getLayoutSlot();
                    GridPlacement           placement{ pChild, slot._column, slot._row, slot._columnSpan, slot._rowSpan };
                    const bool              bColumnOut = clampSpan( static_cast<uint32>( columnTracks.size() ), placement._column, placement._columnSpan );
                    const bool              bRowOut    = clampSpan( static_cast<uint32>( rowTracks.size() ), placement._row, placement._rowSpan );
                    if ( bColumnOut || bRowOut )
                        ++outOfRangeCount;
                    outPlacements.push_back( placement );
                }
                return outOfRangeCount;
            }
        };
    } // namespace

    GridPanel::GridPanel()
        : PanelWidget{}
        , _arrangedColumnSizes{}
        , _arrangedRowSizes{}
        , _outOfRangeCellCount{ 0 }
        , _bWarnedOutOfRange{ SW_FALSE }
    {
    }

    GridPanel::~GridPanel() = default;

    void GridPanel::setColumns( const vector<UIGridTrack>& columns )
    {
        _columns = columns;
        invalidate( WidgetDirty::kLayout );
    }

    void GridPanel::setRows( const vector<UIGridTrack>& rows )
    {
        _rows = rows;
        invalidate( WidgetDirty::kLayout );
    }

    void GridPanel::setCellSpacing( const float2& cellSpacing )
    {
        if ( _cellSpacing == cellSpacing )
            return;
        _cellSpacing = cellSpacing;
        invalidate( WidgetDirty::kLayout );
    }

    float2 GridPanel::computeDesiredSize( const UILayoutContext& context, const float2& availableSize ) const
    {
        uint32 columnCount = 0;
        uint32 rowCount    = 0;
        GridPanelInternal::countTracks( *this, columnCount, rowCount );
        vector<UIGridTrack>        columnScratchList;
        vector<UIGridTrack>        rowScratchList;
        const vector<UIGridTrack>& columnTracks = GridPanelInternal::selectTracks( _columns, columnCount, columnScratchList );
        const vector<UIGridTrack>& rowTracks    = GridPanelInternal::selectTracks( _rows, rowCount, rowScratchList );
        vector<GridPlacement>      placements;
        _outOfRangeCellCount = GridPanelInternal::collectPlacements( *this, columnTracks, rowTracks, placements );
        if ( _outOfRangeCellCount > 0 && _bWarnedOutOfRange == false )
        {
            _bWarnedOutOfRange = true;
            SW_LOG_WARNING_ID( "GridPanel.GridPanelChildrenOutside", "[UI] Grid panel '%#' has %# children outside its tracks - they are placed in the last track", getName().c_str(), _outOfRangeCellCount );
        }

        // 1) 열: 덮은 트랙이 모두 Fixed 면 그 너비, 아니면 무한으로 측정한다.
        vector<float32> extents( placements.size(), 0.0f );
        for ( uint32 index = 0; index < static_cast<uint32>( placements.size() ); ++index )
        {
            const GridPlacement& placement       = placements[index];
            const float4&        padding         = placement._pChild->getLayoutSlot()._padding;
            const float32        padX            = padding._x + padding._z;
            const float32        padY            = padding._y + padding._w;
            const float32        columnAvailable = GridPanelInternal::computeFixedSpan( columnTracks, placement._column, placement._columnSpan, _cellSpacing._x );
            const float32        rowAvailable    = GridPanelInternal::computeFixedSpan( rowTracks, placement._row, placement._rowSpan, _cellSpacing._y );
            const float2         desired         = UILayoutPass::measure( *placement._pChild, context,
                                                                          float2{ UILayoutPass::computeRemaining( columnAvailable, padX ), UILayoutPass::computeRemaining( rowAvailable, padY ) } );
            extents[index]                       = desired._x + padX;
        }
        vector<float32> columnContents;
        GridPanelInternal::resolveContentTracks( columnTracks, _cellSpacing._x, placements, extents, true, columnContents );
        vector<float32> columnSizes = columnContents; // 행 측정에 쓰는 너비는 Fill 이 남은 길이를 나눈 값이다
        GridPanelInternal::shareFillTracks( columnTracks, availableSize._x, _cellSpacing._x, columnSizes );

        // 2) 행: 정한 열 너비로 다시 측정한다(줄 바꿈 텍스트의 높이).
        for ( uint32 index = 0; index < static_cast<uint32>( placements.size() ); ++index )
        {
            const GridPlacement& placement    = placements[index];
            const float4&        padding      = placement._pChild->getLayoutSlot()._padding;
            const float32        padX         = padding._x + padding._z;
            const float32        padY         = padding._y + padding._w;
            const float32        columnWidth  = GridPanelInternal::sumSpan( columnSizes, placement._column, placement._columnSpan, _cellSpacing._x );
            const float32        rowAvailable = GridPanelInternal::computeFixedSpan( rowTracks, placement._row, placement._rowSpan, _cellSpacing._y );
            const float32        width        = UILayoutPass::isUnbounded( availableSize._x ) ? kUIUnbounded : columnWidth;
            const float2         desired      = UILayoutPass::measure( *placement._pChild, context,
                                                                       float2{ UILayoutPass::computeRemaining( width, padX ), UILayoutPass::computeRemaining( rowAvailable, padY ) } );
            extents[index]                    = desired._y + padY;
        }
        vector<float32> rowContents;
        GridPanelInternal::resolveContentTracks( rowTracks, _cellSpacing._y, placements, extents, false, rowContents );
        return float2{ GridPanelInternal::sumAll( columnContents, _cellSpacing._x ), GridPanelInternal::sumAll( rowContents, _cellSpacing._y ) };
    }

    void GridPanel::arrangeChildren( const UILayoutContext& context, const float2& size )
    {
        uint32 columnCount = 0;
        uint32 rowCount    = 0;
        GridPanelInternal::countTracks( *this, columnCount, rowCount );
        vector<UIGridTrack>        columnScratchList;
        vector<UIGridTrack>        rowScratchList;
        const vector<UIGridTrack>& columnTracks = GridPanelInternal::selectTracks( _columns, columnCount, columnScratchList );
        const vector<UIGridTrack>& rowTracks    = GridPanelInternal::selectTracks( _rows, rowCount, rowScratchList );
        vector<GridPlacement>      placements;
        (void)GridPanelInternal::collectPlacements( *this, columnTracks, rowTracks, placements );
        vector<float32> extentXs;
        vector<float32> extentYs;
        extentXs.reserve( placements.size() );
        extentYs.reserve( placements.size() );
        for ( const GridPlacement& placement : placements )
        {
            const float4& padding = placement._pChild->getLayoutSlot()._padding;
            const float2  desired = placement._pChild->getDesiredSize();
            extentXs.push_back( desired._x + padding._x + padding._z );
            extentYs.push_back( desired._y + padding._y + padding._w );
        }
        // 결과는 멤버에 바로 받아 배치마다 용량을 버리고 다시 잡지 않는다(편집기 미리보기가 마지막 배치 값으로 읽는다).
        GridPanelInternal::resolveContentTracks( columnTracks, _cellSpacing._x, placements, extentXs, true, _arrangedColumnSizes );
        GridPanelInternal::shareFillTracks( columnTracks, size._x, _cellSpacing._x, _arrangedColumnSizes );
        GridPanelInternal::resolveContentTracks( rowTracks, _cellSpacing._y, placements, extentYs, false, _arrangedRowSizes );
        GridPanelInternal::shareFillTracks( rowTracks, size._y, _cellSpacing._y, _arrangedRowSizes );

        for ( const GridPlacement& placement : placements )
        {
            const float32 x      = GridPanelInternal::computeTrackOffset( _arrangedColumnSizes, placement._column, _cellSpacing._x );
            const float32 y      = GridPanelInternal::computeTrackOffset( _arrangedRowSizes, placement._row, _cellSpacing._y );
            const float32 width  = GridPanelInternal::sumSpan( _arrangedColumnSizes, placement._column, placement._columnSpan, _cellSpacing._x );
            const float32 height = GridPanelInternal::sumSpan( _arrangedRowSizes, placement._row, placement._rowSpan, _cellSpacing._y );
            arrangeChild( context, *placement._pChild, float2{ x, y }, float2{ width, height } );
        }
    }
} // namespace sw
