#include "pch.h"

#include "Engine/UI/Render/UICanvasPaintState.h"

#include "Core/Container/span.h"
#include "Core/Log/FatalFormat.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Interface/IUILayerVisibility.h"
#include "Engine/UI/Render/UIPaintContext.h"
#include "Engine/UI/Render/UIPaintPass.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/Widget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

namespace sw
{
    UICanvasOutput::UICanvasOutput()
        : _pCanvas{ make_shared<CanvasDrawList>() }
        , _pCanvasSpare{}
        , _scratch{}
        , _revision{ 1 }
    {
    }

    void UICanvasOutput::publish( UIPaintScratch& scratch, const float2& targetSize )
    {
        {
            // 사각형은 위젯 캐시에서 이 목록으로 한 번만 옮긴다. 예전에는 트리마다 제 목록에 잇고 그것을 다시 베꼈다(ui_widgets x60 에서 약 700 KB).
            SW_PROFILE_SCOPE( "Job.UI.Paint.Append" );
            _scratch._targetSize = targetSize;
            _scratch.assignDrawLists( span<const CanvasDrawList::Source>{ scratch._listSource.data(), scratch._listSource.size() }, scratch._listQuadCopy );
            scratch._listSource.clear(); // 위젯을 가리키는 값은 이 호출 밖에 남기지 않는다
        }
        SW_PROFILE_SCOPE( "Job.UI.Paint.Compare" ); // 목록 전체의 바이트 비교 — 사각형 수에 비례한다
        if ( _scratch.isSameContent( *_pCanvas ) )
            return;
        // 바뀐 목록은 새 공유 목록으로 낸다 — 패킷(렌더 스레드)이 지난 목록을 쥐고 있을 수 있어 제자리에 쓰지 않는다.
        // 그 전 목록을 아무도 쥐지 않았으면(use_count 1 — 새 참조는 여기서만 생긴다) 그것을 맞바꿔 저장소를 다시 쓴다.
        shared_ptr<CanvasDrawList> pNext = ( _pCanvasSpare != nullptr && _pCanvasSpare.use_count() == 1 ) ? std::move( _pCanvasSpare ) : make_shared<CanvasDrawList>();
        std::swap( *pNext, _scratch );
        _pCanvasSpare = const_pointer_cast<CanvasDrawList>( _pCanvas );
        _pCanvas      = std::move( pNext );
        ++_revision;
    }

    void UICanvasOutput::paintTree( WidgetTree& tree, uint32 measuredCount, const UIPaintContext& context, const float2& targetSize )
    {
        if ( measuredCount == 0 && UIPaintPass::canReuseOutput( tree, context, targetSize ) )
            return;
        CanvasDrawList unused{}; // 순회는 이 도구로 칠하지 않는다
        CanvasPainter  painter( unused, context._uiScale );
        (void)UIPaintPass::paintSources( tree, context, targetSize, painter );
        publish( *context._pScratch, targetSize );
    }

    UICanvasPaintState::UICanvasPaintState()
        : _canvas{}
        , _paintScratch{ make_unique<UIPaintScratch>() }
        , _listPaintedTree{}
        , _deferredGlyphCount{ 0 }
        , _paintedHiddenLayers{ UILayerMask::None }
        , _bLastCanvasReusable{ SW_FALSE }
        , _bJobSuppressed{ SW_FALSE }
        , _jobHiddenLayers{ UILayerMask::None }
        , _pListJobScreen{ nullptr }
        , _pJobInput{ nullptr }
        , _jobContext{ make_unique<UIPaintContext>() }
        , _jobPhysicalSize{}
        , _paintJob{ make_unique<FrameJob>( "UIPaint" ) }
    {
    }

    UICanvasPaintState::~UICanvasPaintState() = default;

    void UICanvasPaintState::waitPaint() const
    {
        _paintJob->wait();
    }

    void UICanvasPaintState::releasePaintScratch()
    {
        waitPaint();
        *_paintScratch = UIPaintScratch{};
    }

    void UICanvasPaintState::launchPaint( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize,
                                          UILayerMask hiddenLayers, bool bSuppressed )
    {
        waitPaint(); // 앞 그리기가 아래 값을 읽는다
        _pListJobScreen  = &listScreen;
        _pJobInput       = &input;
        *_jobContext     = context;
        _jobPhysicalSize = physicalSize;
        _jobHiddenLayers = hiddenLayers;
        _bJobSuppressed  = bSuppressed ? SW_TRUE : SW_FALSE;
        _paintJob->launch( SW_DELEGATE_METHOD( Delegate<void()>, &UICanvasPaintState::runPaintScreensJob, this ) );
    }

    void UICanvasPaintState::runPaintScreensJob()
    {
        // 스레드 안전: 화면 트리 · 입력 라우터의 포커스 · 문맥을 읽고 트리의 그리기 캐시 · 그리기 목록 · 글리프 캐시를 쓴다. 기다리기 전까지 다른 코드는 이것들에 닿지 않는다.
        paintScreens( *_pListJobScreen, *_pJobInput, *_jobContext, _jobPhysicalSize, _jobHiddenLayers, _bJobSuppressed == SW_TRUE );
    }

    bool UICanvasPaintState::canReuseLastCanvas( bool bReusableFrame, UILayerMask hiddenLayers, size_t screenCount, const float2& targetSize ) const
    {
        return _bLastCanvasReusable == SW_TRUE && bReusableFrame && _paintedHiddenLayers == hiddenLayers && _listPaintedTree.size() == screenCount &&
               _canvas.getCanvas()._targetSize == targetSize;
    }

    void UICanvasPaintState::beginPaint( bool bReusableFrame, UILayerMask hiddenLayers )
    {
        _listPaintedTree.clear();
        _bLastCanvasReusable = bReusableFrame ? SW_TRUE : SW_FALSE;
        _paintedHiddenLayers = hiddenLayers;
    }

    void UICanvasPaintState::endPaint( UIPaintScratch& scratch, const float2& targetSize, uint32 deferredGlyphCount )
    {
        _deferredGlyphCount = deferredGlyphCount;
        _canvas.publish( scratch, targetSize );
    }

    void UICanvasPaintState::paintScreens( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize,
                                           UILayerMask hiddenLayers, bool bSuppressed )
    {
        SW_PROFILE_SCOPE( "Job.UI.Paint" ); // 화면 스택의 그리기는 태스크에서 돈다(`launchPaint`). 여기서는 기다리는 접근자를 부르지 않는다(자기를 기다려 멈춘다)
        // 지난 프레임과 같은 화면이 같은 순서이고 트리마다 지난 출력을 그대로 낼 수 있으며 포커스 테두리가 없으면, 목록은 지난 것과 같다 —
        // 이어 붙이기와 같은 내용 비교(사각형 수 × 144 바이트씩)를 건너뛴다. 움직이는 화면 마커만 있는 프레임이 이 길이다(앵커만 바뀐다).
        // 판정 순서(프레임 조건 → 트리마다 같은 트리인지 → `canReuseOutput`)를 바꾸지 않는다 — 재사용을 잘못 고르면 화면이 깜박인다.
        const bool bFocusRingMode = input.getInputMode() == UIInputMode::Navigation && input.getFocusManager().findFocusedTree() != nullptr;
        const bool bReusableFrame = bFocusRingMode == false && bSuppressed == false;
        bool       bUnchanged     = canReuseLastCanvas( bReusableFrame, hiddenLayers, listScreen.size(), physicalSize );
        for ( size_t index = 0; bUnchanged && index < listScreen.size(); ++index )
        {
            const WidgetTree& tree = listScreen[index]->getTree();
            bUnchanged             = isPaintedTree( index, tree ) && UIPaintPass::canReuseOutput( tree, context, physicalSize );
        }
        if ( bUnchanged )
        {
            markLastCanvasReused();
            SW_PROFILE_COUNT( "UI.PaintWidgets", 0 );
            SW_PROFILE_COUNT( ProfileKey::kCanvasQuads.c_str(), _canvas.getCanvas()._listQuad.size() );
            return;
        }
        if ( context._pScratch == nullptr )
            FatalFormat::reportFatalError( "UICanvasPaintState::paintScreens needs UIPaintContext::_pScratch - the painting owner must pass its scratch" );
        UIPaintScratch& scratch = *context._pScratch;
        beginPaint( bReusableFrame, hiddenLayers );
        for ( const unique_ptr<UIScreen>& screen : listScreen )
        {
            addPaintedTree( screen->getTree() );
        }
        // 이 도구가 칠하는 것은 포커스 테두리뿐이다. 위젯은 제 캐시에 칠하고, 테두리도 캐시 하나처럼 그 화면의 캐시 뒤에 끼운다.
        scratch._focusRing.clear();
        scratch._focusRing._targetSize = physicalSize;
        CanvasPainter painter( scratch._focusRing, context._uiScale );
        uint32        paintedCount = 0;
        for ( const unique_ptr<UIScreen>& screen : listScreen )
        {
            if ( bSuppressed )
                break; // 그리기 목록을 비운다. 아래 같은 내용 확인이 바뀐 것으로 보고 번호를 올린다
            if ( IUILayerVisibility::hasUILayer( hiddenLayers, screen->getDesc()._layer ) )
                continue; // 레이어 숨김 요청(`UIScreenStack::addLayerHideRequest`)이 가린 화면 — 포커스 테두리도 그리지 않는다
            WidgetTree& tree = screen->getTree();
            paintedCount += UIPaintPass::paintSources( tree, context, physicalSize, painter );
            // 포커스 테두리는 패드나 키보드로 다룰 때만 그린다(언리얼 CommonUI, 콘솔 게임과 같다). 그 화면 위, 위 화면 아래에 놓는다.
            if ( input.getInputMode() != UIInputMode::Navigation || input.getFocusManager().findFocusedTree() != &tree )
                continue;
            const Widget* pFocused = tree.findWidgetByID( input.getFocusManager().getFocusedWidget() );
            if ( pFocused == nullptr || pFocused->isVisible() == false )
                continue;
            UIPaintPass::paintFocusRing( *pFocused, painter );
            scratch._listSource.push_back( CanvasDrawList::Source{ &scratch._focusRing, 1.0f } );
        }
        SW_PROFILE_COUNT( "UI.PaintWidgets", paintedCount );
        endPaint( scratch, physicalSize, painter.getDeferredGlyphCount() );
        SW_PROFILE_COUNT( ProfileKey::kCanvasQuads.c_str(), _canvas.getCanvas()._listQuad.size() );
    }
} // namespace sw
