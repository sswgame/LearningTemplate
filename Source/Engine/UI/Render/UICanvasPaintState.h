/**
 * @file UICanvasPaintState.h
 * @brief 화면 UI 그리기 목록과 그 재사용 판정 상태, 레이어 숨김 요청 수입니다(`UISubsystem` 의 값 멤버).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/UI/Interface/UILayer.h"
#include "Engine/UI/Render/UIPaintContext.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class UICanvasOutput
     * @brief 그리기 목록 하나의 공유 출력입니다 — 칠하는 중인 목록, 낸 불변 목록, 그 전 목록(저장소 재사용), 내용 번호를 듭니다.
     * @details 화면 UI 목록과 오프스크린 화면 목록(`UIOffscreenScreensSubsystem`)이 같은 모양으로 쓴다. 렌더 스레드가 지난 목록을 들고 있을 수 있어 제자리에 쓰지 않는다.
     */
    class SW_API UICanvasOutput
    {
    public:
        UICanvasOutput();

        /** @brief 칠하는 중인 목록을 비워 대상 크기 @p targetSize 로 돌려줍니다. */
        CanvasDrawList& beginPaint( const float2& targetSize );
        /** @brief 칠한 목록이 낸 목록과 다를 때만 새 공유 목록으로 내고(맞바꾼다) 내용 번호를 올립니다. */
        void endPaint();
        /**
         * @brief 트리 하나를 칠해 @p targetSize 크기의 목록으로 냅니다(`beginPaint` · `UIPaintContext::paint` · `endPaint`). 칠하기 배율은 @p context 의 것입니다.
         * @details 방금 다시 잰 위젯이 없고(@p measuredCount 0) 트리가 지난 출력을 그대로 낼 수 있으면 이어 붙이기와 같은 내용 비교를 건너뛴다. 그때 낸 목록은 지난 것 그대로다.
         */
        void paintTree( WidgetTree& tree, uint32 measuredCount, const UIPaintContext& context, const float2& targetSize );
        /** @brief 내용은 그대로 두고 번호만 올립니다. 목록을 받는 대상이 바뀌어 내용을 처음부터 받아야 할 때 씁니다. */
        void bumpRevision() { ++_revision; }

        const CanvasDrawList&                   getCanvas() const { return *_pCanvas; }
        const shared_ptr<const CanvasDrawList>& getSharedCanvas() const { return _pCanvas; }
        uint64                                  getRevision() const { return _revision; }

    private:
        shared_ptr<const CanvasDrawList> _pCanvas;      ///< 낸 목록입니다(늘 있다. 패킷이 함께 쥔다).
        shared_ptr<CanvasDrawList>       _pCanvasSpare; ///< 그 전 목록입니다. 아무도 쥐지 않으면 다음 바뀐 목록의 저장소로 다시 쓴다.
        CanvasDrawList                   _scratch;      ///< 칠하는 중인 목록입니다(같은 내용이면 버립니다).
        uint64                           _revision;     ///< `_pCanvas` 내용의 번호입니다.
    };

    class UIInputRouter;
    class FrameJob;
    class UIScreen;
    class WidgetTree;

    /**
     * @class UICanvasPaintState
     * @brief 이번 프레임 그리기 목록(`_canvas`)과 칠하는 중인 목록, 내용 번호, 지난 그리기의 트리 순서 · 숨김 레이어, 레이어마다의 숨김 요청 수를 듭니다.
     * @details 화면 스택 칠하기(`paintScreens`)도 맡는다. "지난 목록을 그대로 쓸 수 있는가" 의 판정 순서(프레임 조건 → 트리마다 `isPaintedTree` →
     *          `UIPaintContext::canReuseOutput`)는 `paintScreens` 본문이 기준이다.
     *          태스크로 띄운 그리기(`launchPaint`)는 이 클래스가 쥔다. 결과를 읽는 접근자와 태스크가 읽는 값을 고치는 함수는 스스로 기다린다 — 부르는 쪽이 순서를 기억하지 않는다.
     *          태스크가 읽는 화면 트리 · 입력 라우터는 `UISubsystem` 의 것이라, 그것을 고치는 `UISubsystem` 함수도 먼저 기다린다(`completePaint`).
     */
    REFLECT( DevReflect )
    class SW_API UICanvasPaintState
    {
    public:
        REFLECT_BODY( DevReflect );
        UICanvasPaintState();
        ~UICanvasPaintState();
        UICanvasPaintState( const UICanvasPaintState& )            = delete;
        UICanvasPaintState& operator=( const UICanvasPaintState& ) = delete;

        // --- 레이어 숨김 ---------------------------------------------------------------
        /** @brief @p layers 의 레이어마다 숨김 요청 수를 하나 올리고 숨긴 레이어 집합을 다시 만듭니다. */
        void addLayerHideRequest( UILayerMask layers );
        /** @brief @p layers 의 레이어마다 숨김 요청 수를 하나 내리고(0 아래로는 내리지 않는다) 숨긴 레이어 집합을 다시 만듭니다. */
        void        removeLayerHideRequest( UILayerMask layers );
        UILayerMask getHiddenLayers() const { return _hiddenLayers; }

        // --- 그리기 목록 ---------------------------------------------------------------
        /** @brief `paintScreens` 를 태스크로 띄웁니다(작업 풀이 없으면 그 자리에서 칠한다). @p listScreen · @p input 은 기다리기 전까지 살아 있고 고치지 않는다. */
        void launchPaint( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize, bool bSuppressed );
        /** @brief 띄운 그리기를 기다립니다. 띄운 것이 없으면 바로 돌아옵니다. 그리기 태스크 안에서는 부르지 않는다. */
        void waitPaint() const;
        /** @brief 칠하기 문맥(`UIPaintContext::_pScratch`)으로 넘기는 순회 스크래치입니다. */
        UIPaintScratch* getPaintScratch() const
        {
            waitPaint();
            return &_paintScratch;
        }
        /** @brief 기동 뒤 자란 스크래치를 놓습니다(종료 누수 보고가 이 상태의 소멸보다 먼저다). */
        void releasePaintScratch()
        {
            waitPaint();
            _paintScratch = UIPaintScratch{};
        }

        const CanvasDrawList& getCanvas() const
        {
            waitPaint();
            return _canvas.getCanvas();
        }
        /** @brief 이번 프레임의 그리기 목록을 불변 공유 값으로 줍니다(패킷이 베끼지 않고 싣는다). 내용이 그대로면 같은 포인터입니다. */
        const shared_ptr<const CanvasDrawList>& getSharedCanvas() const
        {
            waitPaint();
            return _canvas.getSharedCanvas();
        }
        uint64 getCanvasRevision() const
        {
            waitPaint();
            return _canvas.getRevision();
        }
        uint32 getDeferredGlyphCount() const
        {
            waitPaint();
            return _deferredGlyphCount;
        }

    private:
        /** @brief 레이어마다의 숨김 요청 수에서 `_hiddenLayers` 를 다시 만듭니다. */
        void rebuildHiddenLayers();
        /** @brief 띄운 그리기의 본문입니다(`launchPaint` 가 담은 값으로 `paintScreens`). */
        void runPaintScreensJob();
        /**
         * @brief 화면을 그리기 순서(@p listScreen)로 칠합니다. 지난 프레임과 같은 화면 · 같은 출력이면 이어 붙이기를 건너뛰고 지난 목록을 다시 쓴다.
         * @details 탐색 입력 방식이면 포커스 테두리를 그 화면 위에 덧그린다(@p input). @p bSuppressed 면 게임 화면 목록을 비운다(`UISubsystem::setOnScreenSuppressed`).
         */
        FUNCTION( TestCallable )
        void paintScreens( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize, bool bSuppressed );
        /**
         * @brief 트리 순회 앞의 재사용 조건입니다. 지난 목록이 트리 출력만으로 이루어졌고 @p bReusableFrame(포커스 테두리 · 화면 막기 없음)이며
         *        숨긴 레이어 · 화면 수 · 대상 크기가 지난 그리기와 같으면 true 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool canReuseLastCanvas( bool bReusableFrame, size_t screenCount, const float2& targetSize ) const;
        /** @brief 지난 그리기의 @p index 번째 트리가 @p tree 이면 true 입니다(`canReuseLastCanvas` 가 화면 수를 맞춘 뒤에 부른다). */
        [[nodiscard]] FUNCTION( TestCallable )
        bool isPaintedTree( size_t index, const WidgetTree& tree ) const { return _listPaintedTree[index] == &tree; }
        /** @brief 지난 목록을 그대로 쓴다. 미룬 위젯은 다시 무효화되므로 재사용한 프레임에는 미룬 글리프가 없다. */
        FUNCTION( TestCallable )
        void markLastCanvasReused() { _deferredGlyphCount = 0; }
        /**
         * @brief 새로 칠할 준비를 합니다. 지난 트리 순서를 비우고(부르는 쪽이 `addPaintedTree` 로 채운다) 재사용 조건과 숨긴 레이어를 기록한 뒤,
         *        칠하는 중인 목록을 비워 대상 크기 @p targetSize 로 돌려줍니다.
         */
        FUNCTION( TestCallable )
        CanvasDrawList& beginPaint( bool bReusableFrame, const float2& targetSize );
        FUNCTION( TestCallable )
        void addPaintedTree( const WidgetTree& tree ) { _listPaintedTree.push_back( &tree ); }
        /**
         * @brief 칠하기를 끝냅니다. 칠한 목록이 지난 목록과 내용이 다를 때만 새 공유 목록으로 내고(복사하지 않는다 — 맞바꾼다) 내용 번호를 올립니다.
         * @details 렌더 스레드가 지난 목록을 들고 있을 수 있어 제자리에 쓰지 않는다. 아무도 들고 있지 않은 그 전 목록이 있으면 그 저장소를 다시 쓴다.
         */
        FUNCTION( TestCallable )
        void endPaint( uint32 deferredGlyphCount );

    private:
        UICanvasOutput            _canvas;             ///< 화면 UI 의 그리기 목록(사진 캡처가 읽는 출력에 그린다)
        mutable UIPaintScratch    _paintScratch;       ///< 그리기 순회 스크래치입니다. 칠하기 문맥으로 넘기고, 이 상태와 함께 사라집니다.
        vector<const WidgetTree*> _listPaintedTree;    ///< 지난 그리기의 화면 트리 순서입니다(같고 모두 재사용이면 이어 붙이기를 건너뛴다).
        uint32                    _deferredGlyphCount; ///< 지난 그리기가 래스터화 예산 때문에 미룬 글리프 수입니다.
        PROPERTY( NoSave )
        array<uint16, kUILayerCount> _arrLayerHideCount;   ///< 레이어마다 건 숨김 요청 수입니다.
        UILayerMask                  _hiddenLayers;        ///< 숨김 요청이 하나라도 걸린 레이어입니다(`_arrLayerHideCount` 에서 만든 값).
        UILayerMask                  _paintedHiddenLayers; ///< 지난 그리기가 따른 `_hiddenLayers` 입니다(달라지면 목록을 다시 만든다).
        uint8                        _bLastCanvasReusable; ///< 지난 그리기 목록이 트리 출력만으로 이루어졌다(포커스 테두리 · 숨김 없음).
        uint8                        _bJobSuppressed;      ///< 띄운 그리기가 화면을 비울지

        const vector<unique_ptr<UIScreen>>* _pListJobScreen; ///< 띄운 그리기가 칠할 화면(빌린 것)
        const UIInputRouter*                _pJobInput;      ///< 띄운 그리기가 읽는 포커스(빌린 것)
        UIPaintContext                      _jobContext;     ///< 띄운 그리기가 읽는 문맥
        float2                              _jobPhysicalSize;
        unique_ptr<FrameJob>                _paintJob; ///< 띄운 그리기. 읽는 멤버보다 뒤에 둔다(먼저 소멸하며 기다린다)
    };
} // namespace sw
