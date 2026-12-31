/**
 * @file UIPaintPass.h
 * @brief 그리기 순회를 정의합니다. 그리기 더티인 위젯만 자기 그리기 캐시를 다시 칠하고, 프레임 목록은 그리기 순서로 캐시를 이어 붙입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Time/IClock.h"

#include "Engine/Rendering/Graphics/Canvas/CanvasDrawList.h"

namespace sw
{
    struct UIPaintCollector;
    struct UIPaintContext;
    struct UIPaintPassBuffers;

    class CanvasPainter;
    class PanelWidget;
    class Widget;
    class WidgetTree;

    /**
     * @struct UIPaintScratch
     * @brief 그리기 순회가 다시 쓰는 임시 목록입니다. 칠하는 쪽(`UISubsystem`)이 소유하고 칠하기 문맥(`UIPaintContext::_pScratch`)으로 넘깁니다.
     * @details 소유자가 사라질 때 함께 사라지므로, 스레드 지역으로 두었을 때처럼 종료 때 따로 비울 일이 없다(스레드 소멸은 종료 누수 보고 뒤다).
     */
    struct SW_API UIPaintScratch
    {
        vector<CanvasDrawList::Source>   _listSource;    ///< 화면마다 `UIPaintPass::paintSources` 가 그리기 순서로 이어 붙인 위젯 캐시입니다. 목록으로 옮긴 쪽이 비운다(가리키는 위젯보다 오래 남기지 않는다).
        vector<CanvasDrawList::QuadCopy> _listQuadCopy;  ///< `CanvasDrawList::assignDrawLists` 의 재사용 목록입니다.
        CanvasDrawList                   _focusRing;     ///< 포커스 테두리입니다(위젯 캐시와 같은 줄에 끼운다. 한 번 칠할 때 하나뿐이다).
        unique_ptr<UIPaintPassBuffers>   _passBuffers;   ///< 순회가 모은 목록과 스레드 칸마다의 배치기 · 칠하기 도구입니다(처음 쓸 때 만든다).
        ClockReference                   _scheduleClock; ///< 병렬로 나눌지 재는 시계(`ParallelSchedule::byCost`)입니다. 테스트가 제 시계를 넣는다.

        UIPaintScratch();
        ~UIPaintScratch();
        UIPaintScratch( UIPaintScratch&& ) noexcept;
        UIPaintScratch& operator=( UIPaintScratch&& ) noexcept;
    };

    /**
     * @struct UIPaintOutput
     * @brief 지난 순회가 낸 트리 하나의 그림입니다(`WidgetTree::PaintState`). 사각형을 베끼지 않고 위젯 캐시를 그리기 순서로 가리킵니다.
     * @details 트리에 무효화가 하나도 없는 동안만 읽는다(`UIPaintPass::canReuseOutput`). 위젯이 트리에서 떨어지면 트리가 비운다(`WidgetTree::unregisterWidget`).
     */
    struct UIPaintOutput
    {
        vector<CanvasDrawList::Source> _listSource{};
        float2                         _targetSize{}; ///< 칠한 대상 픽셀 크기(위젯 캐시의 가위가 이 안으로 잘려 있다)
    };

    /**
     * @class UIPaintPass
     * @brief 트리 하나를 그리기 목록으로 냅니다(언리얼 Slate 의 캐시된 요소 목록과 전역 무효화, 유니티 UIR 의 더티 요소 다시 칠하기에 해당).
     * @details 그리기 순서(자식 순서이며, z 순서 패널은 `collectPaintOrder`)로 트리를 순회해 다시 칠할 위젯과 이어 붙일 캐시의 순서를 모은다(자식이 많은 패널은 자식을 묶어 나눠 돌고 순서대로 잇는다).
     *          그다음 글 배치(병렬) → 글리프 만들기(직렬, 그리기 순서) → 위젯 캐시 다시 칠하기(병렬) 순으로 돈다.
     *          캐시를 목록 하나로 잇는 일(일괄 합치기는 직렬, 사각형 복사는 병렬)은 화면을 모두 모은 뒤 부르는 쪽이 한 번 한다(`UICanvasOutput::publish`).
     */
    class SW_API UIPaintPass
    {
    public:
        /**
         * @brief @p tree 의 바뀐 위젯 캐시를 다시 칠하고, 트리 전체의 캐시를 그리기 순서로 @p context 의 스크래치(`UIPaintScratch::_listSource`) 뒤에 잇습니다. 사각형은 옮기지 않습니다.
         * @param targetSize 대상 픽셀 크기입니다(위젯 캐시의 가위를 이 안으로 자릅니다).
         * @param painter 조상의 자르기 · 앵커를 읽고 미룬 글리프 수를 더합니다. 이 도구로 칠하지는 않습니다.
         * @return 이번에 다시 칠한 위젯 수입니다(`Widget::paint` 호출 수이며 프로파일 카운터 UI.PaintWidgets).
         */
        static uint32 paintSources( WidgetTree& tree, const UIPaintContext& context, const float2& targetSize, CanvasPainter& painter );
        /**
         * @brief `paintSources` 로 칠한 @p tree 를 이미 그림이 든 @p outCanvas 뒤에 바로 이어 붙입니다(개발 겹치기). 화면 목록은 `UICanvasOutput` 이 한 번에 잇습니다.
         * @return `paintSources` 와 같습니다.
         */
        static uint32 paint( WidgetTree& tree, const UIPaintContext& context, CanvasPainter& painter, CanvasDrawList& outCanvas );
        /** @brief @p tree 가 순회 없이 지난 출력을 그대로 낼 수 있으면 true 입니다(무효화가 없고 배율 · 아틀라스 세대 · 대상 크기 @p targetSize 가 같다). */
        static bool canReuseOutput( const WidgetTree& tree, const UIPaintContext& context, const float2& targetSize );
        /** @brief 포커스 테두리를 @p widget 둘레에 칠합니다(캐시하지 않고 지금 목록에 바로 칠합니다). 탐색 입력 방식일 때 `UISubsystem` 이 부릅니다. */
        static void paintFocusRing( const Widget& widget, CanvasPainter& painter );

    private:
        /**
         * @brief 위젯 하나와 그 아래를 순회해 다시 칠할 위젯과 이어 붙일 캐시를 @p collector 에 그리기 순서로 담습니다. @p bForce 면 이 위젯과 자손을 모두 다시 칠합니다.
         * @param parentOpacity 조상 불투명도의 곱입니다. 캐시를 이어 붙일 때 곱한다(`CanvasDrawList::assignDrawLists`).
         */
        static void collectWidget( Widget& widget, UIPaintCollector& collector, float32 parentOpacity, bool bForce, bool bAtlasChanged );
        /** @brief 패널의 자식 하나를 처리합니다. 지금 자르기 영역 밖에 통째로 있으면 순회하지 않고(강제 칠하기는 비트로 남깁니다), 아니면 `collectWidget` 을 부릅니다. */
        static void collectChild( Widget& widget, UIPaintCollector& collector, float32 parentOpacity, bool bForce, bool bAtlasChanged );
        /**
         * @brief @p panel 의 자식을 그리기 순서 @p begin 부터 @p end 앞까지 `collectChild` 로 돕니다. 자식이 많으면 묶어 작업 풀에 나누고, 묶음의 결과를 순서대로 잇습니다.
         * @param pArrOrder 그리기 순서의 자식 인덱스 배열입니다. nullptr 이면 자식 순서입니다.
         */
        static void collectChildren( const PanelWidget& panel, const uint32* pArrOrder, uint32 begin, uint32 end, UIPaintCollector& collector, float32 opacity, bool bForce,
                                     bool bAtlasChanged );
        /** @brief 다시 칠할 텍스트 위젯의 배치를 나눠 돌고, 그 글리프를 그리기 순서로 만듭니다. */
        static void prepareText( const UIPaintContext& context, UIPaintPassBuffers& buffers );
        /** @brief 모은 위젯의 캐시를 나눠 다시 칠합니다. 위젯마다 자기 캐시만 씁니다. */
        static void repaintWidgets( const UIPaintContext& context, UIPaintPassBuffers& buffers, const float2& targetSize );
        /** @brief 위젯 하나의 캐시(@p outCache)를 다시 칠합니다. 목록을 비우고 위젯 변환 아래에서 @p bOver 에 따라 `paint` 또는 `paintOverChildren` 을 부릅니다. */
        static void repaintCache( const Widget& widget, const UIPaintContext& context, CanvasPainter& painter, const float2& targetSize, CanvasDrawList& outCache,
                                  bool bOver );
    };

    /** @brief 위젯 하나의 그리기 캐시입니다(물리 픽셀 사각형이며, 조상의 자르기는 반영되어 있고 불투명도는 이어 붙일 때 곱합니다). */
    struct WidgetPaintCache
    {
        CanvasDrawList _under{}; ///< 자식 아래에 그리는 목록입니다(`Widget::paint`).
        CanvasDrawList _over{};  ///< 자식 위에 그리는 목록입니다(`Widget::paintOverChildren`).
    };
} // namespace sw
