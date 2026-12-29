#include "pch.h"

#include "Engine/UI/Render/UICanvasPaintState.h"

#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Canvas/CanvasPainter.h"
#include "Engine/UI/Input/UIInputRouter.h"
#include "Engine/UI/Interface/IUILayerVisibility.h"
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

    CanvasDrawList& UICanvasOutput::beginPaint( const float2& targetSize )
    {
        _scratch.clear();
        _scratch._targetSize = targetSize;
        return _scratch;
    }

    void UICanvasOutput::endPaint()
    {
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
        if ( measuredCount == 0 && UIPaintContext::canReuseOutput( tree, context, targetSize ) )
            return;
        CanvasDrawList& canvas = beginPaint( targetSize );
        CanvasPainter   painter( canvas, context._uiScale );
        (void)UIPaintContext::paint( tree, context, painter, canvas );
        endPaint();
    }

    UICanvasPaintState::UICanvasPaintState()
        : _canvas{}
        , _paintScratch{}
        , _listPaintedTree{}
        , _deferredGlyphCount{ 0 }
        , _arrLayerHideCount{}
        , _hiddenLayers{ UILayerMask::None }
        , _paintedHiddenLayers{ UILayerMask::None }
        , _bLastCanvasReusable{ SW_FALSE }
        , _bJobSuppressed{ SW_FALSE }
        , _pListJobScreen{ nullptr }
        , _pJobInput{ nullptr }
        , _jobContext{}
        , _jobPhysicalSize{}
        , _paintJob{ make_unique<FrameJob>( "UIPaint" ) }
    {
    }

    UICanvasPaintState::~UICanvasPaintState() = default;

    void UICanvasPaintState::waitPaint() const
    {
        _paintJob->wait();
    }

    void UICanvasPaintState::launchPaint( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize,
                                          bool bSuppressed )
    {
        waitPaint(); // 앞 그리기가 아래 값을 읽는다
        _pListJobScreen  = &listScreen;
        _pJobInput       = &input;
        _jobContext      = context;
        _jobPhysicalSize = physicalSize;
        _bJobSuppressed  = bSuppressed ? SW_TRUE : SW_FALSE;
        _paintJob->launch( SW_DELEGATE_METHOD( Delegate<void()>, &UICanvasPaintState::runPaintScreensJob, this ) );
    }

    void UICanvasPaintState::runPaintScreensJob()
    {
        // 스레드 안전: 화면 트리 · 입력 라우터의 포커스 · 문맥을 읽고 트리의 그리기 캐시 · 그리기 목록 · 글리프 캐시를 쓴다. 기다리기 전까지 다른 코드는 이것들에 닿지 않는다.
        paintScreens( *_pListJobScreen, *_pJobInput, _jobContext, _jobPhysicalSize, _bJobSuppressed == SW_TRUE );
    }

    void UICanvasPaintState::addLayerHideRequest( UILayerMask layers )
    {
        waitPaint(); // 그리기가 `_hiddenLayers` 를 읽고, 부르는 쪽이 이어서 화면의 숨김 깃발을 고친다
        for ( uint32 layerIndex = 0; layerIndex < kUILayerCount; ++layerIndex )
        {
            if ( IUILayerVisibility::hasUILayer( layers, static_cast<UILayer>( layerIndex ) ) )
                ++_arrLayerHideCount[layerIndex];
        }
        rebuildHiddenLayers();
    }

    void UICanvasPaintState::removeLayerHideRequest( UILayerMask layers )
    {
        waitPaint();
        for ( uint32 layerIndex = 0; layerIndex < kUILayerCount; ++layerIndex )
        {
            if ( IUILayerVisibility::hasUILayer( layers, static_cast<UILayer>( layerIndex ) ) == false )
                continue;
            SW_ASSERT( _arrLayerHideCount[layerIndex] > 0 );
            if ( _arrLayerHideCount[layerIndex] > 0 )
                --_arrLayerHideCount[layerIndex];
        }
        rebuildHiddenLayers();
    }

    void UICanvasPaintState::rebuildHiddenLayers()
    {
        UILayerMask hidden = UILayerMask::None;
        for ( uint32 layerIndex = 0; layerIndex < kUILayerCount; ++layerIndex )
        {
            if ( _arrLayerHideCount[layerIndex] > 0 )
                hidden = EnumUtil::setFlag( hidden, IUILayerVisibility::toUILayerMask( static_cast<UILayer>( layerIndex ) ) );
        }
        _hiddenLayers = hidden;
    }

    bool UICanvasPaintState::canReuseLastCanvas( bool bReusableFrame, size_t screenCount, const float2& targetSize ) const
    {
        return _bLastCanvasReusable == SW_TRUE && bReusableFrame && _paintedHiddenLayers == _hiddenLayers && _listPaintedTree.size() == screenCount &&
               _canvas.getCanvas()._targetSize == targetSize;
    }

    CanvasDrawList& UICanvasPaintState::beginPaint( bool bReusableFrame, const float2& targetSize )
    {
        _listPaintedTree.clear();
        _bLastCanvasReusable = bReusableFrame ? SW_TRUE : SW_FALSE;
        _paintedHiddenLayers = _hiddenLayers;
        return _canvas.beginPaint( targetSize );
    }

    void UICanvasPaintState::endPaint( uint32 deferredGlyphCount )
    {
        _deferredGlyphCount = deferredGlyphCount;
        SW_PROFILE_SCOPE( "Job.UI.Paint.Compare" ); // 목록 전체의 바이트 비교 — 사각형 수에 비례한다
        _canvas.endPaint();
    }

    void UICanvasPaintState::paintScreens( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize,
                                           bool bSuppressed )
    {
        SW_PROFILE_SCOPE( "Job.UI.Paint" ); // 화면 스택의 그리기는 태스크에서 돈다(`launchPaint`). 여기서는 기다리는 접근자를 부르지 않는다(자기를 기다려 멈춘다)
        // 지난 프레임과 같은 화면이 같은 순서이고 트리마다 지난 출력을 그대로 낼 수 있으며 포커스 테두리가 없으면, 목록은 지난 것과 같다 —
        // 이어 붙이기와 같은 내용 비교(사각형 수 × 144 바이트씩)를 건너뛴다. 움직이는 화면 마커만 있는 프레임이 이 길이다(앵커만 바뀐다).
        // 판정 순서(프레임 조건 → 트리마다 같은 트리인지 → `canReuseOutput`)를 바꾸지 않는다 — 재사용을 잘못 고르면 화면이 깜박인다.
        const bool bFocusRingMode = input.getInputMode() == UIInputMode::Navigation && input.getFocusManager().findFocusedTree() != nullptr;
        const bool bReusableFrame = bFocusRingMode == false && bSuppressed == false;
        bool       bUnchanged     = canReuseLastCanvas( bReusableFrame, listScreen.size(), physicalSize );
        for ( size_t index = 0; bUnchanged && index < listScreen.size(); ++index )
        {
            const WidgetTree& tree = listScreen[index]->getTree();
            bUnchanged             = isPaintedTree( index, tree ) && UIPaintContext::canReuseOutput( tree, context, physicalSize );
        }
        if ( bUnchanged )
        {
            markLastCanvasReused();
            SW_PROFILE_COUNT( "UI.PaintWidgets", 0 );
            SW_PROFILE_COUNT( ProfileKey::kCanvasQuads.c_str(), _canvas.getCanvas()._listQuad.size() );
            return;
        }
        CanvasDrawList& target = beginPaint( bReusableFrame, physicalSize );
        for ( const unique_ptr<UIScreen>& screen : listScreen )
        {
            addPaintedTree( screen->getTree() );
        }
        CanvasPainter painter( target, context._uiScale );
        uint32        paintedCount = 0;
        for ( const unique_ptr<UIScreen>& screen : listScreen )
        {
            if ( bSuppressed )
                break; // 그리기 목록을 비운다. 아래 같은 내용 확인이 바뀐 것으로 보고 번호를 올린다
            if ( screen->isHiddenByLayer() )
                continue; // 레이어 숨김 요청(`addLayerHideRequest`)이 가린 화면 — 포커스 테두리도 그리지 않는다
            WidgetTree& tree = screen->getTree();
            paintedCount += UIPaintContext::paint( tree, context, painter, target );
            // 포커스 테두리는 패드나 키보드로 다룰 때만 그린다(언리얼 CommonUI, 콘솔 게임과 같다). 그 화면 위, 위 화면 아래에 놓는다.
            if ( input.getInputMode() != UIInputMode::Navigation || input.getFocusManager().findFocusedTree() != &tree )
                continue;
            const Widget* pFocused = tree.findWidgetByID( input.getFocusManager().getFocusedWidget() );
            if ( pFocused != nullptr && pFocused->isVisible() )
                UIPaintContext::paintFocusRing( *pFocused, painter );
        }
        SW_PROFILE_COUNT( "UI.PaintWidgets", paintedCount );
        SW_PROFILE_COUNT( ProfileKey::kCanvasQuads.c_str(), target._listQuad.size() );
        endPaint( painter.getDeferredGlyphCount() );
    }
} // namespace sw
