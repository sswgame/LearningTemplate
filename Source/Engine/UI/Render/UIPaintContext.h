/**
 * @file UIPaintContext.h
 * @brief 그리기 순회를 정의합니다. 그리기 더티인 위젯만 자기 그리기 캐시를 다시 칠하고, 프레임 목록은 그리기 순서로 캐시를 이어 붙입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"

namespace sw
{
    struct CanvasTransform;
    struct UIActionGlyphSource;
    struct UIPaintPass;
    struct WidgetGeometry;

    class CanvasPainter;
    class GlyphCache;
    class IClock;
    class LocalizationSubsystem;
    class TextLayoutEngine;
    class Widget;
    class WidgetTree;
} // namespace sw

namespace sw
{
    /**
     * @struct UIPaintScratch
     * @brief 그리기 순회가 다시 쓰는 임시 목록입니다. 칠하는 쪽(`UISubsystem`)이 소유하고 칠하기 문맥(`UIPaintContext::_pScratch`)으로 넘깁니다.
     * @details z 순서 패널의 그리기 순서 목록을 깊이마다 하나씩 둔다 — 자식이 z 순서 패널이면 `paintWidget` 이 재귀하므로 목록 하나를 나눠 쓸 수 없다.
     *          소유자가 사라질 때 함께 사라지므로, 스레드 지역으로 두었을 때처럼 종료 때 따로 비울 일이 없다(스레드 소멸은 종료 누수 보고 뒤다).
     */
    struct SW_API UIPaintScratch
    {
        vector<vector<uint32>>  _listPaintOrderByDepth; ///< 깊이마다의 그리기 순서(자식 인덱스)
        uint32                  _paintOrderDepth;       ///< 지금 칠하는 z 순서 패널의 깊이
        unique_ptr<UIPaintPass> _pPass;                 ///< 순회가 모은 목록과 스레드 칸마다의 배치기 · 칠하기 도구입니다(처음 쓸 때 만든다).
        const IClock*           _pScheduleClock;        ///< 병렬로 나눌지 재는 시계(`ParallelSchedule::byCost`). nullptr 은 운영 시계이고 테스트가 제 시계를 넣는다.

        UIPaintScratch();
        ~UIPaintScratch();
        UIPaintScratch( UIPaintScratch&& ) noexcept;
        UIPaintScratch& operator=( UIPaintScratch&& ) noexcept;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct UIPaintContext
     * @brief 위젯이 칠할 때 필요한 것입니다. 텍스트 배치, 글리프 캐시, 프레임 번호, 배율, 순회 스크래치가 있습니다.
     */
    struct SW_API UIPaintContext
    {
        UIPaintScratch*              _pScratch{ nullptr };      ///< 순회 스크래치입니다. 필수 — 없으면 `UIPaintContext::paint` 가 오류로 멈춥니다.
        TextLayoutEngine*            _pTextLayout{ nullptr };   ///< 텍스트 배치입니다(없으면 텍스트 위젯은 칠하지 않습니다).
        GlyphCache*                  _pGlyphCache{ nullptr };   ///< 글리프 아틀라스입니다(없으면 텍스트 위젯은 칠하지 않습니다).
        uint64                       _frameIndex{ 0 };          ///< 글리프 캐시의 최근 사용 프레임입니다.
        float32                      _uiScale{ 1.0f };          ///< UI 단위에서 물리 픽셀로의 배율입니다.
        float32                      _textScale{ 1.0f };        ///< 글자 배율(gv_uiTextScale)입니다. 레이아웃 컨텍스트와 같은 값입니다.
        uint32                       _atlasGeneration{ 0 };     ///< 글리프 아틀라스 세대입니다. 바뀌면 텍스트 위젯을 다시 칠합니다.
        const LocalizationSubsystem* _pLocalization{ nullptr }; ///< 텍스트 위젯이 키를 해석하는 문화권입니다(레이아웃 컨텍스트와 같은 값).
        uint32                       _textRevision{ 0 };        ///< 그 문화권의 텍스트 버전입니다.
        const UIActionGlyphSource*   _pActionGlyphs{ nullptr }; ///< `[action=이름]` 태그의 글리프 출처입니다(레이아웃 컨텍스트와 같은 값).

        // 트리 하나를 그리기 목록으로 냅니다(언리얼 Slate 의 캐시된 요소 목록과 전역 무효화, 유니티 UIR 의 더티 요소 다시 칠하기에 해당).
        // 그리기 순서(자식 순서이며, z 순서 패널은 `collectPaintOrder`)로 트리를 순회해 다시 칠할 위젯과 이어 붙일 캐시의 순서를 모은다(직렬).
        // 그다음 글 배치(병렬) → 글리프 만들기(직렬, 그리기 순서) → 위젯 캐시 다시 칠하기(병렬) → 캐시 이어 붙이기(직렬) 순으로 돈다.
        /**
         * @brief @p tree 를 칠해 @p outCanvas 뒤에 이어 붙입니다. @p painter 는 칠할 목록을 위젯 캐시마다 바꿔 쓰고, 끝나면 @p outCanvas 로 되돌려 놓습니다.
         * @return 이번에 다시 칠한 위젯 수입니다(`Widget::paint` 호출 수이며 프로파일 카운터 UI.PaintWidgets).
         */
        static uint32 paint( WidgetTree& tree, const UIPaintContext& context, CanvasPainter& painter, CanvasDrawList& outCanvas );
        /** @brief @p tree 가 순회 없이 지난 출력을 그대로 낼 수 있으면 true 입니다(무효화가 없고 배율 · 아틀라스 세대 · 대상 크기 @p targetSize 가 같다). */
        static bool canReuseOutput( const WidgetTree& tree, const UIPaintContext& context, const float2& targetSize );
        /** @brief 포커스 테두리를 @p widget 둘레에 칠합니다(캐시하지 않고 지금 목록에 바로 칠합니다). 탐색 입력 방식일 때 `UISubsystem` 이 부릅니다. */
        static void paintFocusRing( const Widget& widget, CanvasPainter& painter );
        /** @brief 위젯 기하(로컬에서 화면 UI 단위)를 칠하기 변환으로 바꿉니다. */
        static CanvasTransform makeWidgetTransform( const WidgetGeometry& geometry );

    private:
        /**
         * @brief 위젯 하나와 그 아래를 순회해 다시 칠할 위젯과 이어 붙일 캐시를 @p pass 에 그리기 순서로 담습니다. @p bForce 면 이 위젯과 자손을 모두 다시 칠합니다.
         * @param painter       조상의 자르기 · 앵커를 쌓아 가는 도구입니다(칠하지 않는다). 다시 칠할 위젯마다 그 상태를 떠 둡니다.
         * @param parentOpacity 조상 불투명도의 곱입니다. 캐시를 이어 붙일 때 곱한다(`CanvasDrawList::appendDrawList`).
         */
        static void collectWidget( Widget& widget, const UIPaintContext& context, CanvasPainter& painter, UIPaintPass& pass, float32 parentOpacity, bool bForce,
                                   bool bAtlasChanged );
        /** @brief 패널의 자식 하나를 처리합니다. 지금 자르기 영역 밖에 통째로 있으면 순회하지 않고(강제 칠하기는 비트로 남깁니다), 아니면 `collectWidget` 을 부릅니다. */
        static void collectChild( Widget& widget, const UIPaintContext& context, CanvasPainter& painter, UIPaintPass& pass, float32 parentOpacity, bool bForce,
                                  bool bAtlasChanged );
        /** @brief 다시 칠할 텍스트 위젯의 배치를 나눠 돌고, 그 글리프를 그리기 순서로 만듭니다. */
        static void prepareText( const UIPaintContext& context, UIPaintPass& pass );
        /** @brief 모은 위젯의 캐시를 나눠 다시 칠합니다. 위젯마다 자기 캐시만 씁니다. */
        static void repaintWidgets( const UIPaintContext& context, UIPaintPass& pass, const float2& targetSize );
        /** @brief 위젯 하나의 캐시(@p outCache)를 다시 칠합니다. 목록을 비우고 위젯 변환 아래에서 @p bOver 에 따라 `paint` 또는 `paintOverChildren` 을 부릅니다. */
        static void repaintCache( const Widget& widget, const UIPaintContext& context, CanvasPainter& painter, const float2& targetSize, CanvasDrawList& outCache,
                                  bool bOver );
    };
} // namespace sw

namespace sw
{
    /** @brief 위젯 하나의 그리기 캐시입니다(물리 픽셀 사각형이며, 조상의 자르기는 반영되어 있고 불투명도는 이어 붙일 때 곱합니다). */
    struct WidgetPaintCache
    {
        CanvasDrawList _under{}; ///< 자식 아래에 그리는 목록입니다(`Widget::paint`).
        CanvasDrawList _over{};  ///< 자식 위에 그리는 목록입니다(`Widget::paintOverChildren`).
    };
} // namespace sw
