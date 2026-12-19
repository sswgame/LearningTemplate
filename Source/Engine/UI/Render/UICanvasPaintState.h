/**
 * @file UICanvasPaintState.h
 * @brief 화면 UI 그리기 목록과 그 재사용 판정 상태, 레이어 숨김 요청 수입니다(`UISubsystem` 의 값 멤버).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Graphics/Canvas/CanvasDrawList.h"
#include "Engine/Presentation/UILayer.h"
#include "Engine/UI/Render/UIPaintContext.h"

namespace sw
{
    /**
     * @class UICanvasOutput
     * @brief 그리기 목록 하나의 공유 출력입니다 — 칠하는 중인 목록, 낸 불변 목록, 그 전 목록(저장소 재사용), 내용 번호를 듭니다.
     * @details 화면 UI 목록과 개발 겹치기 목록(`UIScreen::isDevOverlay`)이 같은 모양으로 쓴다. 렌더 스레드가 지난 목록을 들고 있을 수 있어 제자리에 쓰지 않는다.
     */
    class SW_API UICanvasOutput
    {
    public:
        UICanvasOutput();

        /** @brief 칠하는 중인 목록을 비워 대상 크기 @p targetSize 로 돌려줍니다. */
        CanvasDrawList& beginPaint( const float2& targetSize );
        /** @brief 칠한 목록이 낸 목록과 다를 때만 새 공유 목록으로 내고(맞바꾼다) 내용 번호를 올립니다. */
        void endPaint();

        const CanvasDrawList&                   getCanvas() const { return *_pCanvas; }
        const shared_ptr<const CanvasDrawList>& getSharedCanvas() const { return _pCanvas; }
        uint64                                  getRevision() const { return _revision; }

    private:
        shared_ptr<const CanvasDrawList> _pCanvas;      ///< 낸 목록입니다(늘 있다. 패킷이 함께 쥔다).
        shared_ptr<CanvasDrawList>       _pCanvasSpare; ///< 그 전 목록입니다. 아무도 쥐지 않으면 다음 바뀐 목록의 저장소로 다시 쓴다.
        CanvasDrawList                   _scratch;      ///< 칠하는 중인 목록입니다(같은 내용이면 버립니다).
        uint64                           _revision;     ///< `_pCanvas` 내용의 번호입니다.
    };
} // namespace sw

namespace sw
{
    class UIInputRouter;
    class UIScreen;
    class WidgetTree;

    /**
     * @class UICanvasPaintState
     * @brief 이번 프레임 그리기 목록(`_canvas`)과 칠하는 중인 목록, 내용 번호, 지난 그리기의 트리 순서 · 숨김 레이어, 레이어마다의 숨김 요청 수를 듭니다.
     * @details 화면 스택 칠하기(`paintScreens`)도 맡는다. "지난 목록을 그대로 쓸 수 있는가" 의 판정 순서(프레임 조건 → 트리마다 `isPaintedTree` →
     *          `UIPaintContext::canReuseOutput`)는 `paintScreens` 본문이 기준이다.
     */
    class SW_API UICanvasPaintState
    {
    public:
        UICanvasPaintState();
        ~UICanvasPaintState();
        UICanvasPaintState( const UICanvasPaintState& )            = delete;
        UICanvasPaintState& operator=( const UICanvasPaintState& ) = delete;

        // --- 레이어 숨김 ---------------------------------------------------------------
        /** @brief @p layers 의 레이어마다 숨김 요청 수를 하나 올리고 숨긴 레이어 집합을 다시 만듭니다. */
        void addLayerHideRequest( UILayerMask layers );
        /** @brief @p layers 의 레이어마다 숨김 요청 수를 하나 내리고(0 아래로는 내리지 않는다) 숨긴 레이어 집합을 다시 만듭니다. */
        void        removeLayerHideRequest( UILayerMask layers );
        bool        isLayerHidden( UILayer layer ) const { return _arrLayerHideCount[static_cast<uint32>( layer )] > 0; }
        UILayerMask getHiddenLayers() const { return _hiddenLayers; }

        // --- 그리기 목록 ---------------------------------------------------------------
        /**
         * @brief 개발 겹치기 화면을 따로 칠한 뒤 게임 화면을 그리기 순서(@p listScreen)로 칠합니다. 지난 프레임과 같은 화면 · 같은 출력이면 이어 붙이기를 건너뛰고 지난 목록을 다시 쓴다.
         * @details 탐색 입력 방식이면 포커스 테두리를 그 화면 위에 덧그린다(@p input). @p bSuppressed 면 게임 화면 목록을 비운다(`UISubsystem::setOnScreenSuppressed`).
         */
        void paintScreens( const vector<unique_ptr<UIScreen>>& listScreen, const UIInputRouter& input, const UIPaintContext& context, const float2& physicalSize, bool bSuppressed );
        /**
         * @brief 트리 순회 앞의 재사용 조건입니다. 지난 목록이 트리 출력만으로 이루어졌고 @p bReusableFrame(포커스 테두리 · 화면 막기 없음)이며
         *        숨긴 레이어 · 화면 수 · 대상 크기가 지난 그리기와 같으면 true 입니다.
         */
        [[nodiscard]] bool canReuseLastCanvas( bool bReusableFrame, size_t screenCount, const float2& targetSize ) const;
        /** @brief 지난 그리기의 @p index 번째 트리가 @p tree 이면 true 입니다(`canReuseLastCanvas` 가 화면 수를 맞춘 뒤에 부른다). */
        [[nodiscard]] bool isPaintedTree( size_t index, const WidgetTree& tree ) const { return _listPaintedTree[index] == &tree; }
        /** @brief 지난 목록을 그대로 쓴다. 미룬 위젯은 다시 무효화되므로 재사용한 프레임에는 미룬 글리프가 없다. */
        void markLastCanvasReused() { _deferredGlyphCount = 0; }
        /**
         * @brief 새로 칠할 준비를 합니다. 지난 트리 순서를 비우고(부르는 쪽이 `addPaintedTree` 로 채운다) 재사용 조건과 숨긴 레이어를 기록한 뒤,
         *        칠하는 중인 목록을 비워 대상 크기 @p targetSize 로 돌려줍니다.
         */
        CanvasDrawList& beginPaint( bool bReusableFrame, const float2& targetSize );
        void            addPaintedTree( const WidgetTree& tree ) { _listPaintedTree.push_back( &tree ); }
        /**
         * @brief 칠하기를 끝냅니다. 칠한 목록이 지난 목록과 내용이 다를 때만 새 공유 목록으로 내고(복사하지 않는다 — 맞바꾼다) 내용 번호를 올립니다.
         * @details 렌더 스레드가 지난 목록을 들고 있을 수 있어 제자리에 쓰지 않는다. 아무도 들고 있지 않은 그 전 목록이 있으면 그 저장소를 다시 쓴다.
         */
        void endPaint( uint32 deferredGlyphCount );
        /** @brief 칠하기 문맥(`UIPaintContext::_pScratch`)으로 넘기는 순회 스크래치입니다. */
        UIPaintScratch* getPaintScratch() const { return &_paintScratch; }
        /** @brief 기동 뒤 자란 스크래치를 놓습니다(종료 누수 보고가 이 상태의 소멸보다 먼저다). */
        void releasePaintScratch() { _paintScratch = UIPaintScratch{}; }

        const CanvasDrawList& getCanvas() const { return _canvas.getCanvas(); }
        /** @brief 이번 프레임의 그리기 목록을 불변 공유 값으로 줍니다(패킷이 베끼지 않고 싣는다). 내용이 그대로면 같은 포인터입니다. */
        const shared_ptr<const CanvasDrawList>& getSharedCanvas() const { return _canvas.getSharedCanvas(); }
        uint64                                  getCanvasRevision() const { return _canvas.getRevision(); }
        uint32                                  getDeferredGlyphCount() const { return _deferredGlyphCount; }

        // --- 개발 겹치기 목록 ---------------------------------------------------------
        /**
         * @brief 개발 겹치기 화면(`UIScreen::isDevOverlay`, 디버그 HUD)의 목록입니다. 화면 UI 목록과 따로 칠하고 따로 싣는다. 렌더러가 사진 캡처를 읽은 뒤에 화면에 합친다.
         * @details 그래서 사진 · 골든 · 에디터 UI 캡처에 들지 않는다. 겹치기 화면이 있는 프레임마다 다시 칠한다(재사용 판정 없음 — 개발 도구가 떠 있을 때만 드는 비용).
         */
        UICanvasOutput&       getDevOverlay() { return _devOverlay; }
        const UICanvasOutput& getDevOverlay() const { return _devOverlay; }

    private:
        /** @brief 레이어마다의 숨김 요청 수에서 `_hiddenLayers` 를 다시 만듭니다. */
        void rebuildHiddenLayers();
        /** @brief 개발 겹치기 화면(`UIScreen::isDevOverlay`)만 따로 칠해 개발 겹치기 목록을 냅니다. */
        void paintDevOverlay( const vector<unique_ptr<UIScreen>>& listScreen, const UIPaintContext& context, const float2& physicalSize, bool bSuppressed );

    private:
        UICanvasOutput            _canvas;                           ///< 화면 UI 의 그리기 목록(사진 캡처가 읽는 출력에 그린다)
        UICanvasOutput            _devOverlay;                       ///< 개발 겹치기 화면의 그리기 목록(사진 캡처 뒤에 화면에 합친다)
        mutable UIPaintScratch    _paintScratch;                     ///< 그리기 순회 스크래치입니다. 칠하기 문맥으로 넘기고, 이 상태와 함께 사라집니다.
        vector<const WidgetTree*> _listPaintedTree;                  ///< 지난 그리기의 화면 트리 순서입니다(같고 모두 재사용이면 이어 붙이기를 건너뛴다).
        uint32                    _deferredGlyphCount;               ///< 지난 그리기가 래스터화 예산 때문에 미룬 글리프 수입니다.
        uint16                    _arrLayerHideCount[kUILayerCount]; ///< 레이어마다 건 숨김 요청 수입니다.
        UILayerMask               _hiddenLayers;                     ///< 숨김 요청이 하나라도 걸린 레이어입니다(`_arrLayerHideCount` 에서 만든 값).
        UILayerMask               _paintedHiddenLayers;              ///< 지난 그리기가 따른 `_hiddenLayers` 입니다(달라지면 목록을 다시 만든다).
        uint8                     _bLastCanvasReusable;              ///< 지난 그리기 목록이 트리 출력만으로 이루어졌다(포커스 테두리 · 숨김 없음).
    };
} // namespace sw
