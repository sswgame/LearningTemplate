/**
 * @file UILayoutPass.h
 * @brief 레이아웃의 두 순회를 정의합니다. measure(아래에서 위로, 가용 크기를 받음)와 arrange(위에서 아래로, 슬롯을 적용)입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Base/EngineConstants.h"
#include "Engine/UI/Layout/WidgetLayoutSlot.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

namespace sw
{
    struct UIActionGlyphSource;
    struct WidgetGeometry;

    class LocalizationSubsystem;
    class TextLayoutEngine;
    class PanelWidget;
    class Widget;
    class WidgetTree;
} // namespace sw

namespace sw
{
    /** @brief 무한 가용 크기입니다. 그 축으로는 "원하는 만큼" 측정합니다. 비교는 `UILayoutPass::isUnbounded` 로 합니다(여백을 빼도 무한으로 남게 하기 위해서입니다). */
    inline constexpr float32 kUIUnbounded = 1.0e9f;

    /**
     * @struct UILayoutContext
     * @brief 레이아웃이 필요로 하는 것입니다. 텍스트 측정, 배율, 뷰포트, 안전 영역이 있습니다.
     */
    struct UILayoutContext
    {
        TextLayoutEngine*            _pTextLayout{ nullptr };                         ///< 텍스트 측정 엔진입니다(없으면 텍스트 위젯의 크기가 0).
        float4                       _safeInsets{};                                   ///< 뷰포트 안전 영역입니다(왼쪽, 위, 오른쪽, 아래, UI 단위).
        float2                       _viewportSize{};                                 ///< 뷰포트 크기입니다(UI 단위). 트리 루트가 놓이는 사각형입니다.
        float32                      _uiScale{ 1.0f };                                ///< UI 단위에서 물리 픽셀로의 배율입니다. 픽셀 맞춤에 씁니다.
        float32                      _textScale{ 1.0f };                              ///< 글자 크기 배율입니다(gv_uiTextScale). 텍스트 측정에만 곱합니다.
        TextDirection                _cultureDirection{ TextDirection::LeftToRight }; ///< 문화권의 쓰기 방향입니다(`UILayoutPass::getCultureDirection`). 흐름 방향을 정하지 않은 루트가 이 값을 따릅니다.
        const LocalizationSubsystem* _pLocalization{ nullptr };                       ///< 텍스트 위젯이 키를 해석하는 문화권입니다(없으면 텍스트 그대로).
        uint32                       _textRevision{ 0 };                              ///< 그 문화권의 텍스트 버전입니다(`getTextRevision`). 텍스트 위젯의 해석 캐시 키입니다.
        uint32                       _glyphRevision{ 0 };                             ///< 액션 글리프가 바뀔 때마다 오르는 번호입니다(입력 장치 종류 · 키 재배치).
        const UIActionGlyphSource*   _pActionGlyphs{ nullptr };                       ///< `[action=이름]` 태그의 글리프 출처입니다(없으면 태그를 해석하지 않습니다).
    };
} // namespace sw

namespace sw
{
    /**
     * @class UILayoutPass
     * @brief 트리의 레이아웃을 실행합니다. 더티한 루트만 measure 와 arrange 를 합니다(언리얼 Slate, WPF, Yoga 의 두 순회에 해당).
     * @details measure 는 가용 크기를 받는다(WPF, Yoga 와 같다. 그래서 높이가 너비에 의존하는 줄 바꿈 텍스트도 같은 프레임에 맞는다. Slate 는 지난 프레임의 너비를 쓴다).
     *          결과는 위젯에 캐시하며(같은 가용 크기이고 더티하지 않으면 다시 측정하지 않는다), arrange 는 기하가 바뀐 위젯만 그리기 더티로 만든다.
     *          회전과 기울임이 없는 축은 물리 픽셀에 맞춘다(Slate 의 픽셀 스냅이며, 1 px 테두리가 번지지 않는다). 게임 스레드에서만 쓴다.
     */
    class SW_API UILayoutPass
    {
    public:
        /**
         * @brief 트리의 더티한 루트만 다시 측정합니다. 루트는 뷰포트 전체에, 다른 루트(레이아웃 경계, 배치만 더티한 위젯)는 지난 arrange 의 위치에 다시 배치합니다.
         * @details 배율이나 글자 배율이 지난 순회와 다르면 트리 전체를 다시 측정한다. 뷰포트 크기가 바뀌면 루트부터 다시 측정한다.
         * @return 이번에 다시 측정한 위젯 수입니다(`computeDesiredSize` 호출 수이며 프로파일 카운터 UI.LayoutWidgets).
         */
        static uint32 update( WidgetTree& tree, const UILayoutContext& context );
        /**
         * @brief 위젯 하나를 가용 크기로 측정합니다. 더티하지 않고 같은 가용 크기면 캐시를 반환합니다.
         * @details 슬롯 크기 덮어쓰기와 최소, 최대를 적용한 값이다(여백은 넣지 않으며 부모가 더한다). Collapsed 면 0 이다.
         */
        static float2 measure( Widget& widget, const UILayoutContext& context, const float2& availableSize );
        /**
         * @brief 보이는 자식마다 슬롯 여백을 뺀 가용 크기로 재고 여백을 더한 크기의 축별 최댓값입니다.
         * @details 자식을 한 칸에 겹쳐 놓는 패널(`OverlayPanel` · `SafeZonePanel`)의 원하는 크기다. Collapsed 자식은 건너뛴다.
         */
        static float2 measureOverlayChildren( const PanelWidget& panel, const UILayoutContext& context, const float2& availableSize );
        /**
         * @brief 위젯을 부모 로컬 사각형(@p slotPosition, @p slotSize)에 배치합니다. 슬롯 여백과 정렬을 적용하고, 패널이면 자식을 배치합니다.
         * @param parentGeometry 부모의 기하입니다(루트면 뷰포트 사각형). 자식 기하는 부모 기하, 위치 이동, 자식 렌더 변환을 차례로 합성한 것입니다.
         */
        static void arrange( Widget& widget, const UILayoutContext& context, const WidgetGeometry& parentGeometry, const float2& slotPosition,
                             const float2& slotSize );
        /** @brief 문화권의 쓰기 방향입니다(`UILayoutContext::_cultureDirection` 을 채웁니다). @p pLocalization 이 nullptr 이면 바인딩된 엔진 서비스를 쓰고, 그것도 없으면 왼쪽에서 오른쪽입니다. */
        static TextDirection getCultureDirection( const LocalizationSubsystem* pLocalization = nullptr );
        /** @brief 트리의 모든 위젯을 레이아웃 더티로 표시합니다(배율, 글자 배율, 글꼴이 바뀐 경우). */
        static void invalidateAllLayout( WidgetTree& tree );

        /** @brief 길이가 무한 가용 크기인지 반환합니다(무한에서 여백을 뺀 값도 무한입니다). */
        static bool isUnbounded( float32 length ) { return length >= kUIUnbounded * 0.5f; }
        /** @brief 가용 길이에서 @p used 를 뺍니다. 무한은 무한으로 남고, 음수는 0 입니다. */
        static float32 computeRemaining( float32 available, float32 used );
        /**
         * @brief 슬롯 사각형 안에서 위젯 사각형을 정합니다(여백, 정렬, 정해진 크기, 최대).
         * @param fixedSize 위젯의 정해진 크기입니다(`Widget::computeFixedSize`, 0 인 축은 정해지지 않음).
         * @param desired 위젯의 원하는 크기입니다(measure 결과). Fill 정렬이면 쓰지 않습니다.
         */
        static void applySlot( const WidgetLayoutSlot& slot, const float2& fixedSize, const float2& desired, const float2& slotPosition, const float2& slotSize,
                               float2& outPosition, float2& outSize );
        /** @brief 정렬이 남은 공간 @p freeSpace 에서 앞쪽으로 띄우는 길이입니다(Fill 과 Start 는 0, Center 는 절반, End 는 전부). */
        static float32 computeAlignmentOffset( UIAlignment alignment, float32 freeSpace );

        // 주축과 교차축 도우미(상자, 흐름 패널). 가로면 주축이 x 입니다.
        static float32 getMainAxis( UIOrientation orientation, const float2& value ) { return orientation == UIOrientation::Horizontal ? value._x : value._y; }
        static float32 getCrossAxis( UIOrientation orientation, const float2& value ) { return orientation == UIOrientation::Horizontal ? value._y : value._x; }
        static float2  makeAxisVector( UIOrientation orientation, float32 main, float32 cross )
        {
            return orientation == UIOrientation::Horizontal ? float2{ main, cross } : float2{ cross, main };
        }
        /** @brief 여백(왼쪽, 위, 오른쪽, 아래)의 주축 합입니다. */
        static float32 getMainPadding( UIOrientation orientation, const float4& padding )
        {
            return orientation == UIOrientation::Horizontal ? padding._x + padding._z : padding._y + padding._w;
        }
        /** @brief 여백의 교차축 합입니다. */
        static float32 getCrossPadding( UIOrientation orientation, const float4& padding )
        {
            return orientation == UIOrientation::Horizontal ? padding._y + padding._w : padding._x + padding._z;
        }

    private:
        /** @brief 이번 순회에서 다시 측정해야 하는지 반환합니다(측정한 적이 없거나, 레이아웃 더티가 이번 순회 전의 것인 경우). */
        static bool isMeasureStale( const Widget& widget );
        /** @brief 레이아웃 비트를 지웁니다. 비트가 있는 위젯만 따라 내려가며, Collapsed 는 내려가지 않고 kChildLayout 을 남깁니다(다시 보일 때 그 아래를 다시 측정하게 하기 위해서입니다). */
        static void clearLayoutFlags( Widget& widget );
        /** @brief 트리 루트를 뷰포트 전체에 측정하고 배치합니다. */
        static void layoutTreeRoot( Widget& root, const UILayoutContext& context );
    };
} // namespace sw
