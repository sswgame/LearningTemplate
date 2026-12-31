#include "pch.h"

#include "Engine/UI/Render/UIPaintPass.h"

#include "Core/Base/Constants.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Task/TaskSubsystem.h"
#include "Core/Time/MonotonicClock.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/Text/TextLayoutEngine.h"
#include "Engine/UI/Interface/WidgetVisibility.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/Style/WidgetStyle.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Foundation/Reflection/HasStaticType.h"

#include <cstdlib>

namespace sw
{
    /** @struct UIPaintRepaintItem @brief 다시 칠할 위젯 하나와 그때의 칠하기 상태입니다. */
    struct UIPaintRepaintItem
    {
        Widget*              _pWidget{ nullptr };
        CanvasPainter::State _state{};                 ///< 조상의 자르기 · 앵커(자기 자르기는 들어 있지 않다)
        uint32               _firstGlyph{ 0 };         ///< 이 위젯이 그릴 글리프의 자리(`UIPaintPassBuffers::_listGlyph`)
        uint32               _glyphCount{ 0 };         ///< 이 위젯이 그릴 글리프 수
        uint32               _deferredGlyphCount{ 0 }; ///< 칠하며 미룬 글리프 수(칠한 스레드가 적는다)
    };

    /** @struct UIPaintCollector @brief 순회 하나(또는 나눈 순회의 묶음 하나)가 쌓아 가는 자르기 · 앵커와, 그리기 순서로 모은 결과입니다. 묶음끼리 나누는 칸이 없습니다. */
    struct UIPaintCollector
    {
        CanvasDrawList                 _unused{};                 ///< 만들 때 받는 목록(순회는 칠하지 않는다)
        CanvasPainter                  _painter{ _unused, 1.0f }; ///< 조상의 자르기 · 앵커. 다시 칠할 위젯마다 그 상태를 떠 둔다
        vector<UIPaintRepaintItem>     _listRepaint{};            ///< 다시 칠할 위젯. 그리기 순서(부모가 자식보다 앞)
        vector<CanvasDrawList::Source> _listSource{};             ///< 이어 붙일 위젯 캐시. 그리기 순서(자식 아래 목록, 자손, 자식 위 목록)
        vector<vector<uint32>>         _listPaintOrderByDepth{};  ///< z 순서 패널의 그리기 순서(자식 인덱스). 자식이 z 순서 패널이면 재귀하므로 깊이마다 하나다
        uint32                         _paintOrderDepth{ 0 };     ///< 지금 도는 z 순서 패널의 깊이
        UIPaintPassBuffers*            _pSplitBuffers{ nullptr }; ///< 자식 묶음을 나눠 돌 때 쓰는 도구. 묶음 안에서는 nullptr 이고 다시 나누지 않는다
        ClockReference                 _scheduleClock{ ClockReference::realTime() };

        /** @brief 지난 결과를 비우고 @p state 아래에서 시작합니다(용량은 남깁니다). */
        void begin( const CanvasPainter::State& state )
        {
            _painter.restoreState( state );
            _listRepaint.clear();
            _listSource.clear();
            _paintOrderDepth = 0;
        }
    };

    /** @struct UIPaintCollectChunk @brief 나눈 순회의 묶음 하나입니다. 패널의 그리기 순서 [`_begin`, `_end`) 를 돕니다. */
    struct UIPaintCollectChunk
    {
        uint32           _begin{ 0 };
        uint32           _end{ 0 };
        UIPaintCollector _collector{};
    };

    /** @struct UIPaintWorker @brief 스레드 칸 하나의 칠하기 도구입니다. 글리프는 위젯마다 미리 찾아 둔 것을 받습니다(`CanvasPainter::setPreparedGlyphs`). */
    struct UIPaintWorker
    {
        CanvasDrawList _unused{}; ///< 만들 때 받는 목록(칠할 때마다 위젯 캐시로 바꾼다)
        CanvasPainter  _painter{ _unused, 1.0f };
    };

    /** @struct UITextLayoutSlot @brief 스레드 칸 하나의 배치기와 그 칸이 이번 묶음에서 본문을 돈 시간입니다. 칸마다 따로 잡아 이웃 칸과 캐시 줄을 나누지 않습니다. */
    struct UITextLayoutSlot
    {
        TextLayoutEngine _engine;
        uint64           _bodyNanos; ///< 프레임 계측이 켜진 묶음에서만 잰다. `UIPaintPass::prepareText` 가 합류 뒤 읽고 0 으로 되돌린다

        explicit UITextLayoutSlot( FontSubsystem& fontSubsystem )
            : _engine{ fontSubsystem }
            , _bodyNanos{ 0 }
        {
        }
    };

    /** @struct UIPaintPassBuffers @brief 순회 한 번이 모은 목록과, 다시 쓰는 배치기 · 칠하기 도구입니다(`UIPaintScratch` 가 쥔다). */
    struct UIPaintPassBuffers
    {
        UIPaintCollector                        _collector{}; ///< 트리 전체의 결과. 나눈 묶음의 결과도 순서대로 여기에 이어진다
        vector<unique_ptr<UIPaintCollectChunk>> _listChunk{}; ///< 나눈 순회의 묶음. 앞에서부터 다시 쓴다
        vector<TextWidget::LayoutRequest>       _listRequest{};
        vector<GlyphCache::Request>             _listGlyphRequest{};        ///< 다시 칠할 글의 글리프(그리기 순서)
        vector<const CachedGlyph*>              _listGlyph{};               ///< `_listGlyphRequest` 마다 찾아 둔 글리프(미뤘으면 nullptr). 이번 칠하기에서만 유효하다
        vector<unique_ptr<UITextLayoutSlot>>    _listLayoutSlot{};          ///< 번호 = `EngineThreadAccess::getParallelScratchSlot()`
        vector<unique_ptr<UIPaintWorker>>       _listWorker{};              ///< 번호 = `EngineThreadAccess::getParallelScratchSlot()`
        FontSubsystem*                          _pFontSubsystem{ nullptr }; ///< 배치기가 읽는 글꼴 서비스(달라지면 다시 만든다)

        /**
         * @brief 요청 하나를 지금 스레드의 칸 @p slot 의 배치기로 돕니다. 읽는 것은 위젯의 글 · 요청에 든 면 연쇄 · 열어 둔 글꼴이고, 쓰는 것은 제 칸(배치기의 스크래치 · 본문 시간)과 그 위젯의 배치 캐시뿐입니다.
         * @param bMeasure 본문 시간을 제 칸에 더할지입니다(프레임 계측이 켜진 묶음).
         */
        static void runRequest( UITextLayoutSlot& slot, const TextWidget::LayoutRequest& request, bool bMeasure )
        {
            if ( bMeasure == false )
            {
                request.run( slot._engine );
                return;
            }
            const Stopwatch stopwatch;
            request.run( slot._engine );
            slot._bodyNanos += static_cast<uint64>( stopwatch.getElapsed().toNanoseconds() );
        }

        /**
         * @brief 이번 묶음의 본문 시간을 카운터로 내고 칸을 0 으로 되돌립니다. 합류 뒤 `parallelFor` 를 부른 스레드가 부릅니다.
         * @details 벽시계(`Job.UI.Paint.TextLayout.Shape`)와 견줘 나눈 배치가 건수에 비례하는 까닭을 가른다(ui_widgets 글 30 · 120 건에 건당 20.1 · 17.9 us).
         *          본문 합이 벽시계와 같고 부른 스레드 몫이 본문 합과 같으면 워커가 붙지 않은 것이고(건당 비용 = 본문 합 / 요청 수), 본문 합이 벽시계의 여러 배면
         *          함께 돈 본문이 서로 막은 것이며, 본문 합이 벽시계보다 한참 작으면 나누고 깨우고 기다리는 비용이다.
         */
        void recordLayoutBodyTime()
        {
            const uint32 callerSlot  = EngineThreadAccess::getParallelScratchSlot();
            uint64       bodyNanos   = 0;
            uint64       callerNanos = 0;
            for ( size_t slotIndex = 0; slotIndex < _listLayoutSlot.size(); ++slotIndex )
            {
                UITextLayoutSlot& slot = *_listLayoutSlot[slotIndex];
                bodyNanos += slot._bodyNanos;
                if ( slotIndex == callerSlot )
                    callerNanos = slot._bodyNanos;
                slot._bodyNanos = 0;
            }
            const uint64 nanosPerMicro = static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond );
            SW_PROFILE_COUNT( "UI.TextLayout.Requests", _listRequest.size() );
            SW_PROFILE_COUNT( "UI.TextLayout.bodyMicros", bodyNanos / nanosPerMicro );
            SW_PROFILE_COUNT( "UI.TextLayout.callerBodyMicros", callerNanos / nanosPerMicro );
        }
    };

    UIPaintScratch::UIPaintScratch()
        : _listSource{}
        , _listQuadCopy{}
        , _focusRing{}
        , _passBuffers{}
        , _scheduleClock{ ClockReference::realTime() }
    {
    }

    UIPaintScratch::~UIPaintScratch()                                      = default;
    UIPaintScratch::UIPaintScratch( UIPaintScratch&& ) noexcept            = default;
    UIPaintScratch& UIPaintScratch::operator=( UIPaintScratch&& ) noexcept = default;

    namespace
    {
        struct UIPaintPassInternal
        {
            /** @brief 이 위젯만 다시 칠하게 하는 무효화입니다. `Style` 은 보지도 지우지도 않습니다 — 스타일 순회가 맞춘 뒤 `Paint` 를 걸고, 스타일 단계 뒤에 걸린 것(배치가 만든 줄 · 첫 포커스)은 다음 갱신의 몫이라 여기서 지우면 사라집니다. */
            static constexpr WidgetDirty kSelfPaintBits = WidgetDirty::Paint | WidgetDirty::Transform | WidgetDirty::Visibility;
            /** @brief 자손까지 다시 칠하게 하는 무효화입니다. 렌더 변환과 앵커는 자손 캐시에 반영되어 있기 때문입니다. 불투명도(`Opacity`)는 캐시에 없어 다시 칠하지 않습니다. */
            static constexpr WidgetDirty kSubtreePaintBits = WidgetDirty::Transform | WidgetDirty::Visibility;
            /** @brief 자르기 밖이라 순회하지 않은 위젯에 남기는 비트입니다. 다시 보일 때 자기와 자손을 다시 칠합니다(배율이나 아틀라스가 바뀐 뒤의 옛 캐시). */
            static constexpr WidgetDirty kCulledRepaintBits = WidgetDirty::Transform;
            /** @brief 순회가 끝나면 지우는 비트입니다. */
            static constexpr WidgetDirty kClearBits = kSelfPaintBits | WidgetDirty::Opacity;

            /** @brief 보이는 자식 범위를 이분 탐색으로 찾는 자식 수 임계값입니다. 그보다 적으면 자식마다 자르기 검사하는 편이 더 쌉니다. */
            static constexpr uint32 kVisibleRangeSearchMinChildCount = 64;

            /** @brief 자식을 나눠 돌기 시작하는 자식 수입니다. 그보다 적으면 묶음을 차리고 잇는 비용이 아끼는 것보다 크다. 나눌지는 첫 묶음을 잰 비용이 다시 정한다. */
            static constexpr uint32 kSplitMinChildCount = 32;
            /** @brief 묶음 하나의 최소 자식 수입니다(위젯 몇십 개, 십수 us — 워커를 깨우는 비용보다 크다). */
            static constexpr uint32 kSplitMinChunkChildCount = 8;
            /** @brief 묶음 수의 상한입니다. 자식이 아주 많으면 묶음을 키워 묶음 도구가 늘지 않게 한다. */
            static constexpr uint32 kSplitMaxChunkCount = 64;

            /**
             * @brief 자식 슬롯이 위에서 아래로 놓인 패널에서 자르기 안에 들 수 있는 자식 범위 [@p outBegin, @p outEnd) 를 찾습니다.
             * @details 슬롯 위 변(`_lastSlotPosition._y`, 패널 로컬)이 자식 순서대로 같거나 커지므로, 위 변이 (자르기 위 − 최대 슬롯 높이) 보다 작은 자식은
             *          아래 변도 자르기 위에 있다. 끝은 위 변이 자르기 아래를 넘는 첫 자식이다. 탐색이 Collapsed 자식(지난 슬롯이 낡았다)을 만나면
             *          범위를 줄이지 않는다(0 부터 자식 수까지). 패널 기하가 축 정렬이 아니거나 자르기가 없으면 false 를 반환한다.
             */
            [[nodiscard]] static bool tryGetVisibleChildRange( const PanelWidget& panel, const CanvasPainter& painter, uint32& outBegin, uint32& outEnd )
            {
                outBegin           = 0;
                outEnd             = panel.getChildCount();
                float32 clipTop    = 0.0f;
                float32 clipBottom = 0.0f;
                if ( panel.getChildCount() < kVisibleRangeSearchMinChildCount || panel.isChildOrderTopToBottom() == false )
                    return false;
                const WidgetGeometry& geometry = panel.getGeometry();
                if ( geometry.isAxisAligned() == false || painter.tryGetClipVerticalRange( clipTop, clipBottom ) == false )
                    return false;
                const float32 localTop    = clipTop - geometry._translation._y - panel.getMaxChildSlotHeight();
                const float32 localBottom = clipBottom - geometry._translation._y;

                // 첫 자식: 슬롯 위 변이 localTop 이상인 첫 위치.
                uint32 low  = 0;
                uint32 high = panel.getChildCount();
                while ( low < high )
                {
                    const uint32  middle = low + ( high - low ) / 2;
                    const Widget& child  = *panel.getChild( middle );
                    if ( child.getVisibility() == WidgetVisibility::Collapsed )
                        return false;
                    if ( child.getSlotPosition()._y < localTop )
                        low = middle + 1;
                    else
                        high = middle;
                }
                const uint32 begin = low;
                // 끝: 슬롯 위 변이 localBottom 을 넘는 첫 위치.
                high = panel.getChildCount();
                while ( low < high )
                {
                    const uint32  middle = low + ( high - low ) / 2;
                    const Widget& child  = *panel.getChild( middle );
                    if ( child.getVisibility() == WidgetVisibility::Collapsed )
                        return false;
                    if ( child.getSlotPosition()._y <= localBottom )
                        low = middle + 1;
                    else
                        high = middle;
                }
                outBegin = begin;
                outEnd   = low;
                return true;
            }

            /** @brief 위젯 기하(로컬에서 화면 UI 단위)를 칠하기 변환으로 바꿉니다. */
            static CanvasTransform makeWidgetTransform( const WidgetGeometry& geometry )
            {
                CanvasTransform transform{};
                transform._axisX       = geometry._axisX;
                transform._axisY       = geometry._axisY;
                transform._translation = geometry._translation;
                return transform;
            }
        };
    } // namespace

    bool UIPaintPass::canReuseOutput( const WidgetTree& tree, const UIPaintContext& context, const float2& targetSize )
    {
        const WidgetTree::PaintState& state = tree._paint;
        if ( state._output == nullptr )
            return false;
        const bool bSameScaleAndAtlas = state._uiScale == context._uiScale && state._atlasGeneration == context._atlasGeneration;
        return state._bOutputStale == SW_FALSE && bSameScaleAndAtlas && state._output->_targetSize == targetSize;
    }

    uint32 UIPaintPass::paintSources( WidgetTree& tree, const UIPaintContext& context, const float2& targetSize, CanvasPainter& painter )
    {
        // 스크래치는 칠하는 쪽이 소유해 넘기는 필수 값이다. 없으면 모은 캐시를 돌려줄 곳이 없으므로 멈춘다.
        if ( context._pScratch == nullptr )
            FatalFormat::reportFatalError( "UIPaintPass::paintSources needs UIPaintContext::_pScratch - the painting owner must pass its scratch" );
        // 지난 순회 뒤 트리에 무효화가 하나도 없고 배율과 아틀라스도 그대로면 순회하지 않고 지난 캐시 줄을 다시 낸다.
        UIPaintScratch&         scratch       = *context._pScratch;
        WidgetTree::PaintState& state         = tree._paint;
        const bool              bReuseOutput  = canReuseOutput( tree, context, targetSize );
        const bool              bScaleChanged = state._uiScale != context._uiScale;
        const bool              bAtlasChanged = state._atlasGeneration != context._atlasGeneration;
        state._uiScale                        = context._uiScale;
        state._atlasGeneration                = context._atlasGeneration;
        if ( state._output == nullptr )
            state._output = make_unique<UIPaintOutput>();
        UIPaintOutput& output = *state._output;
        if ( bReuseOutput )
        {
            scratch._listSource.insert( scratch._listSource.end(), output._listSource.begin(), output._listSource.end() );
            return 0;
        }
        output._targetSize = targetSize;
        if ( scratch._passBuffers == nullptr )
            scratch._passBuffers = make_unique<UIPaintPassBuffers>();
        UIPaintPassBuffers& buffers   = *scratch._passBuffers;
        UIPaintCollector&   collector = buffers._collector;
        collector.begin( painter.captureState() );
        collector._pSplitBuffers = &buffers;
        collector._scheduleClock = scratch._scheduleClock;
        Widget* pRoot            = tree.getRoot();
        if ( pRoot != nullptr )
        {
            SW_PROFILE_SCOPE( "Job.UI.Paint.Collect" );
            collectWidget( *pRoot, collector, 1.0f, bScaleChanged, bAtlasChanged );
        }
        prepareText( context, buffers );
        repaintWidgets( context, buffers, targetSize );
        // 모은 줄은 트리에 남기고, 지난 줄의 용량은 다음 순회가 쓴다.
        output._listSource.swap( collector._listSource );
        scratch._listSource.insert( scratch._listSource.end(), output._listSource.begin(), output._listSource.end() );
        state._bOutputStale = SW_FALSE;
        // 아직 굽지 못해 글리프를 미룬 위젯은 다음 프레임에 다시 칠한다. 위에서 내린 뒤에 무효화해야 트리의 "바뀜" 표시가 남는다.
        for ( const UIPaintRepaintItem& item : collector._listRepaint )
        {
            if ( item._deferredGlyphCount == 0 )
                continue;
            painter.addDeferredGlyphCount( item._deferredGlyphCount );
            item._pWidget->invalidate( WidgetDirty::Paint );
        }
        return static_cast<uint32>( collector._listRepaint.size() );
    }

    uint32 UIPaintPass::paint( WidgetTree& tree, const UIPaintContext& context, CanvasPainter& painter, CanvasDrawList& outCanvas )
    {
        const uint32                    paintedCount = paintSources( tree, context, outCanvas._targetSize, painter );
        vector<CanvasDrawList::Source>& listSource   = context._pScratch->_listSource;
        for ( const CanvasDrawList::Source& source : listSource )
        {
            outCanvas.appendDrawList( *source._pList, source._opacity );
        }
        listSource.clear();
        return paintedCount;
    }

    void UIPaintPass::prepareText( const UIPaintContext& context, UIPaintPassBuffers& buffers )
    {
        if ( context._pTextLayout == nullptr )
            return;
        {
            SW_PROFILE_SCOPE( "Job.UI.Paint.TextLayout" );
            buffers._listRequest.clear();
            // 모으기는 직렬이다 — 글 해석과 면 열기(`prepareTextLayout`)는 공유 상태를 고친다. 연 연쇄는 요청에 실려 본문이 글꼴 서비스에서 다시 찾지 않는다.
            for ( const UIPaintRepaintItem& item : buffers._collector._listRepaint )
            {
                const TextWidget*         pText = TypeCastUtil::castTo<TextWidget>( item._pWidget );
                TextWidget::LayoutRequest request{};
                if ( pText == nullptr || pText->prepareTextLayout( context, request ) == false )
                    continue;
                buffers._listRequest.push_back( std::move( request ) );
            }
            if ( buffers._listRequest.empty() == false )
            {
                FontSubsystem& fontSubsystem = context._pTextLayout->getFontSubsystem();
                if ( buffers._pFontSubsystem != &fontSubsystem )
                {
                    buffers._listLayoutSlot.clear();
                    buffers._pFontSubsystem = &fontSubsystem;
                }
                const uint32 slotCount = EngineThreadAccess::getParallelScratchSlotCount();
                while ( buffers._listLayoutSlot.size() < slotCount )
                {
                    buffers._listLayoutSlot.push_back( make_unique<UITextLayoutSlot>( fontSubsystem ) );
                }
                const bool bMeasure = FrameProfilerSubsystem::isEngineEnabled();
                {
                    // 바깥 구간(`TextLayout`)에서 이 구간을 뺀 것이 위의 직렬 모으기다.
                    SW_PROFILE_SCOPE( "Job.UI.Paint.TextLayout.Shape" );
                    // 작은 묶음은 `byCost` 가 이 스레드에서 끝낸다. 본문은 칸 목록 대신 배열을 받는다 — 함께 읽는 `vector` 는 건마다 경합 계수기를 적는다.
                    const unique_ptr<UITextLayoutSlot>* const pArrSlot = buffers._listLayoutSlot.data();
                    EngineThreadAccess::parallelFor( span<TextWidget::LayoutRequest>( buffers._listRequest ), ParallelSchedule::byCost( context._pScratch->_scheduleClock ),
                                                     [pArrSlot, bMeasure]( uint32 /*index*/, TextWidget::LayoutRequest& request )
                    { UIPaintPassBuffers::runRequest( *pArrSlot[EngineThreadAccess::getParallelScratchSlot()], request, bMeasure ); } );
                }
                if ( bMeasure )
                    buffers.recordLayoutBodyTime();
                buffers._listRequest.clear(); // 위젯이 든 글을 가리키는 값은 이 호출 밖에 남기지 않는다
            }
        }
        // 글리프 캐시(래스터화 순서 · LRU · 시간 예산)는 순서에 결과가 달려 있어 그리기 순서로 모아 여기서 고친다(굽기만 캐시가 워커에 나눈다). 병렬 칠하기는 읽기만 한다.
        SW_PROFILE_SCOPE( "Job.UI.Paint.Glyphs" );
        buffers._listGlyphRequest.clear();
        for ( UIPaintRepaintItem& item : buffers._collector._listRepaint )
        {
            item._firstGlyph = static_cast<uint32>( buffers._listGlyphRequest.size() );
            if ( const TextWidget* pText = TypeCastUtil::castTo<TextWidget>( item._pWidget ) )
                pText->collectGlyphs( context, buffers._listGlyphRequest );
            item._glyphCount = static_cast<uint32>( buffers._listGlyphRequest.size() ) - item._firstGlyph;
        }
        if ( buffers._listGlyphRequest.empty() == false )
            context._pGlyphCache->createGlyphs( span<const GlyphCache::Request>{ buffers._listGlyphRequest.data(), buffers._listGlyphRequest.size() }, context._frameIndex, buffers._listGlyph );
    }

    void UIPaintPass::repaintWidgets( const UIPaintContext& context, UIPaintPassBuffers& buffers, const float2& targetSize )
    {
        if ( buffers._collector._listRepaint.empty() )
            return;
        SW_PROFILE_SCOPE( "Job.UI.Paint.Repaint" );
        const uint32 slotCount = EngineThreadAccess::getParallelScratchSlotCount();
        while ( buffers._listWorker.size() < slotCount )
        {
            buffers._listWorker.push_back( make_unique<UIPaintWorker>() );
        }
        // 본문이 읽는 것은 제 위젯과 문맥 · 찾아 둔 글리프이고, 쓰는 것은 제 칸의 칠하기 도구, 제 항목, 그 위젯의 캐시뿐이다.
        // 칸 목록과 글리프는 배열로 받고 글리프 표는 찾지 않는다 — 함께 읽는 sw 컨테이너는 읽을 때마다 경합 계수기를 적어, 글리프마다 표를 찾으면 나눈 이득이 사라진다.
        const unique_ptr<UIPaintWorker>* const pArrWorker = buffers._listWorker.data();
        const CachedGlyph* const* const        pArrGlyph  = buffers._listGlyph.data();
        EngineThreadAccess::parallelFor( span<UIPaintRepaintItem>( buffers._collector._listRepaint ), ParallelSchedule::byCost( context._pScratch->_scheduleClock ),
                                         [&context, pArrWorker, pArrGlyph, &targetSize]( uint32 /*index*/, UIPaintRepaintItem& item )
        {
            CanvasPainter& painter = pArrWorker[EngineThreadAccess::getParallelScratchSlot()]->_painter;
            painter.restoreState( item._state );
            painter.setPreparedGlyphs( span<const CachedGlyph* const>{ item._glyphCount > 0 ? pArrGlyph + item._firstGlyph : nullptr, item._glyphCount } );
            const uint32      deferredBefore = painter.getDeferredGlyphCount();
            WidgetPaintCache& cache          = *item._pWidget->_paintCache;
            repaintCache( *item._pWidget, context, painter, targetSize, cache._under, false );
            repaintCache( *item._pWidget, context, painter, targetSize, cache._over, true );
            item._deferredGlyphCount = painter.getDeferredGlyphCount() - deferredBefore;
        } );
    }

    void UIPaintPass::paintFocusRing( const Widget& widget, CanvasPainter& painter )
    {
        const UIWidgetSkin::FocusRing& skin     = engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>().loadSkin()._focusRing;
        const WidgetGeometry&          geometry = widget.getGeometry();
        CanvasBrush                    ring{};
        ring._color                   = float4{};
        const UIComputedStyle* pStyle = widget.getComputedStyle();
        ring._borderColor             = pStyle != nullptr && pStyle->has<&WidgetStyle::_focusRingColor>() ? pStyle->_value._focusRingColor : skin._color;
        ring._borderWidth             = skin._width;
        ring._cornerRadius            = skin._cornerRadius;
        painter.pushTransform( UIPaintPassInternal::makeWidgetTransform( geometry ) );
        painter.fillRect( float2{ -skin._outset, -skin._outset }, float2{ geometry._size._x + 2.0f * skin._outset, geometry._size._y + 2.0f * skin._outset }, ring );
        painter.popTransform();
    }

    void UIPaintPass::collectWidget( Widget& widget, UIPaintCollector& collector, float32 parentOpacity, bool bForce, bool bAtlasChanged )
    {
        using Internal = UIPaintPassInternal;
        if ( widget.isVisible() == false )
            return;

        const WidgetDirty flags       = widget._dirtyFlags;
        const bool        bNoCache    = widget._paintCache == nullptr;
        const bool        bSelfDirty  = bForce || bNoCache || EnumUtil::hasAnyFlag( flags, Internal::kSelfPaintBits ) || ( bAtlasChanged && widget.usesGlyphAtlas() );
        const bool        bChildForce = bForce || EnumUtil::hasAnyFlag( flags, Internal::kSubtreePaintBits );
        if ( bNoCache )
            widget._paintCache = make_unique<WidgetPaintCache>();
        const WidgetPaintCache& cache   = *widget._paintCache;
        CanvasPainter&          painter = collector._painter;

        // 화면 앵커 — 이 아래 사각형은 앵커 점 기준이다. 대상 픽셀의 가위는 앵커를 따라가지 않으므로 앵커 위와 아래에 자르기가 없어야 한다.
        const uint32 previousAnchor = painter.getAnchor();
        if ( widget._paintAnchor != constant::InvalidIndex::kUint32 )
        {
            SW_ASSERT( painter.hasClip() == false );
            painter.setAnchor( widget._paintAnchor );
        }
        const float32 opacity = parentOpacity * MathUtil::saturate( widget.computeEffectiveOpacity() );
        if ( bSelfDirty )
            collector._listRepaint.push_back( UIPaintRepaintItem{ &widget, painter.captureState(), 0, 0, 0 } );
        // 다시 칠하지 않는 빈 캐시(대부분의 배치 패널, 자식 위 그림이 없는 위젯)는 이어 붙일 것이 없다.
        if ( bSelfDirty || cache._under.isEmpty() == false )
            collector._listSource.push_back( CanvasDrawList::Source{ &cache._under, opacity } );

        PanelWidget* const pPanel = widget.asPanel();
        if ( pPanel != nullptr && pPanel->getChildCount() > 0 )
        {
            const bool bClip = pPanel->shouldClipChildren();
            SW_ASSERT( bClip == false || painter.getAnchor() == constant::InvalidIndex::kUint32 );
            if ( bClip )
            {
                painter.pushTransform( UIPaintPassInternal::makeWidgetTransform( widget.getGeometry() ) );
                painter.pushClip( float2{}, widget.getGeometry()._size, 0.0f );
                painter.popTransform();
            }
            if ( pPanel->hasCustomPaintOrder() )
            {
                // 바깥 배열이 재귀 중에 커져도 안쪽 목록의 버퍼는 그대로 옮겨진다. 목록 참조가 아니라 배열을 넘긴다.
                const uint32 depth = collector._paintOrderDepth;
                if ( collector._listPaintOrderByDepth.size() <= depth )
                    collector._listPaintOrderByDepth.resize( depth + 1 );
                pPanel->collectPaintOrder( collector._listPaintOrderByDepth[depth] );
                const uint32* const pArrOrder  = collector._listPaintOrderByDepth[depth].data();
                const uint32        orderCount = static_cast<uint32>( collector._listPaintOrderByDepth[depth].size() );
                ++collector._paintOrderDepth;
                collectChildren( *pPanel, pArrOrder, 0, orderCount, collector, opacity, bChildForce, bAtlasChanged );
                --collector._paintOrderDepth;
            }
            else
            {
                // 범위 밖 자식은 순회하지 않는다. 자르기 밖 자식과 같게 강제 칠하기를 비트로 남긴다.
                uint32     begin    = 0;
                uint32     end      = pPanel->getChildCount();
                const bool bRepaint = bChildForce || bAtlasChanged;
                if ( Internal::tryGetVisibleChildRange( *pPanel, painter, begin, end ) && bRepaint )
                {
                    for ( uint32 index = 0; index < begin; ++index )
                    {
                        pPanel->getChild( index )->_dirtyFlags |= Internal::kCulledRepaintBits;
                    }
                    for ( uint32 index = end; index < pPanel->getChildCount(); ++index )
                    {
                        pPanel->getChild( index )->_dirtyFlags |= Internal::kCulledRepaintBits;
                    }
                }
                collectChildren( *pPanel, nullptr, begin, end, collector, opacity, bChildForce, bAtlasChanged );
            }
            if ( bClip )
                painter.popClip();
        }

        if ( bSelfDirty || cache._over.isEmpty() == false )
            collector._listSource.push_back( CanvasDrawList::Source{ &cache._over, opacity } );
        painter.setAnchor( previousAnchor );
        widget._dirtyFlags &= ~Internal::kClearBits;
    }

    void UIPaintPass::collectChild( Widget& widget, UIPaintCollector& collector, float32 parentOpacity, bool bForce, bool bAtlasChanged )
    {
        // 자르는 조상 밖에 통째로 있는 자식은 순회하지 않는다. 더티 비트와 강제 칠하기는 위젯에 남아 다시 보일 때 칠한다(스크롤 목록 1 만 칸 중 보이는 칸만큼만 처리한다).
        // 강제(배율이나 아틀라스가 바뀜)는 순회하지 않은 위젯에 비트로 남긴다. 다음에 보일 때 그 그리기 캐시는 옛 배율이므로 다시 칠해야 한다.
        const WidgetGeometry& geometry = widget.getGeometry();
        const bool            bOutside = collector._painter.isOutsideClip( UIPaintPassInternal::makeWidgetTransform( geometry ), geometry._size );
        if ( bOutside )
        {
            if ( bForce || bAtlasChanged )
                widget._dirtyFlags |= UIPaintPassInternal::kCulledRepaintBits;
            return;
        }
        collectWidget( widget, collector, parentOpacity, bForce, bAtlasChanged );
    }

    void UIPaintPass::collectChildren( const PanelWidget& panel, const uint32* pArrOrder, uint32 begin, uint32 end, UIPaintCollector& collector, float32 opacity, bool bForce,
                                       bool bAtlasChanged )
    {
        using Internal = UIPaintPassInternal;
        // 자식 목록은 배열로 읽는다 — 묶음이 함께 읽는 `vector` 는 읽을 때마다 경합 계수기를 적는다.
        const unique_ptr<Widget>* const pArrChild = panel._listChild.data();
        const uint32                    count     = end > begin ? end - begin : 0;
        if ( collector._pSplitBuffers == nullptr || count < Internal::kSplitMinChildCount )
        {
            for ( uint32 index = begin; index < end; ++index )
            {
                collectChild( *pArrChild[pArrOrder != nullptr ? pArrOrder[index] : index], collector, opacity, bForce, bAtlasChanged );
            }
            return;
        }

        const uint32                             chunkSize  = MathUtil::max( Internal::kSplitMinChunkChildCount, MathUtil::divideAndRoundUp( count, Internal::kSplitMaxChunkCount ) );
        const uint32                             chunkCount = MathUtil::divideAndRoundUp( count, chunkSize );
        vector<unique_ptr<UIPaintCollectChunk>>& listChunk  = collector._pSplitBuffers->_listChunk;
        while ( listChunk.size() < chunkCount )
        {
            listChunk.push_back( make_unique<UIPaintCollectChunk>() );
        }
        const CanvasPainter::State state = collector._painter.captureState();
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            UIPaintCollectChunk& chunk = *listChunk[chunkIndex];
            chunk._begin               = begin + chunkIndex * chunkSize;
            chunk._end                 = MathUtil::min( end, chunk._begin + chunkSize );
            chunk._collector.begin( state );
        }
        // 본문이 읽는 것은 제 자식 하위 트리와 순서 배열이고, 쓰는 것은 제 묶음의 결과와 그 하위 트리 위젯의 더티 비트 · 캐시뿐이다(자식끼리 하위 트리가 겹치지 않는다).
        EngineThreadAccess::parallelFor( span<unique_ptr<UIPaintCollectChunk>>{ listChunk.data(), chunkCount }, ParallelSchedule::byCost( collector._scheduleClock ),
                                         [pArrChild, pArrOrder, opacity, bForce, bAtlasChanged]( uint32 /*index*/, unique_ptr<UIPaintCollectChunk>& chunk )
        {
            for ( uint32 index = chunk->_begin; index < chunk->_end; ++index )
            {
                collectChild( *pArrChild[pArrOrder != nullptr ? pArrOrder[index] : index], chunk->_collector, opacity, bForce, bAtlasChanged );
            }
        } );
        for ( uint32 chunkIndex = 0; chunkIndex < chunkCount; ++chunkIndex )
        {
            const UIPaintCollector& part = listChunk[chunkIndex]->_collector;
            collector._listRepaint.insert( collector._listRepaint.end(), part._listRepaint.begin(), part._listRepaint.end() );
            collector._listSource.insert( collector._listSource.end(), part._listSource.begin(), part._listSource.end() );
        }
    }

    void UIPaintPass::repaintCache( const Widget& widget, const UIPaintContext& context, CanvasPainter& painter, const float2& targetSize, CanvasDrawList& outCache,
                                    bool bOver )
    {
        outCache.clear();
        outCache._targetSize = targetSize;
        painter.setDrawList( outCache );
        painter.pushTransform( UIPaintPassInternal::makeWidgetTransform( widget.getGeometry() ) );
        if ( bOver )
            widget.paintOverChildren( painter, context );
        else
            widget.paint( painter, context );
        painter.popTransform();
    }
} // namespace sw
