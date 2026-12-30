/**
 * @file EditorPlaneCanvas.h
 * @brief 평면(가로 · 세로 두 축의 데이터 단위)을 패널 안 사각형에 그리고 점 손잡이를 끌게 하는 캔버스 위젯입니다.
 * @details 기술의 히트박스(앞 · 위), 일정의 장소 · 카트 코스의 조절점(월드 X · Z)처럼 데이터가 평면 좌표인 편집 창이 쓴다. 뷰포트 기즈모가 아니라 패널 안 2D 보기다
 *          (언리얼 Paper2D · 유니티 Sprite Editor 의 평면 캔버스 자리). 보이는 범위는 부르는 쪽이 정하고 가로 · 세로 축척은 같게 맞춘다(모양이 찌그러지지 않는다).
 *          손잡이는 끄는 동안 놓일 자리에 그리고 놓을 때 한 번 알린다 — 끌기 한 번이 되돌리기 한 단계다(`EditorTimeline` 의 키 · 구간 끌기와 같다).
 *          격자 걸음은 보이는 범위에서만 정해(1 · 2 · 5 × 10^n) 창 크기가 달라도 같은 격자점 표식(`<앞말>.grid.<가로 번호>_<세로 번호>`)이 남는다 — 시나리오가 손잡이를 격자점으로 끈다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/VectorMath.h"

#include "Editor/Shell/Widget/EditorWidgets.h"

namespace sw::editor
{
    /**
     * @class EditorPlaneCanvas
     * @brief 캔버스 한 번 그리기의 범위입니다. 만들 때 자리와 바탕을 잡고, 사라질 때 그 자리를 항목 하나로 닫습니다(다음 위젯은 캔버스 아래에 온다).
     */
    class SW_EDITOR_API EditorPlaneCanvas
    {
    public:
        /** @brief 캔버스 하나가 프레임 사이에 드는 값입니다(끄는 손잡이). 패널이 멤버로 든다. */
        struct State
        {
            float2 _dragOffset{};    ///< 끄는 손잡이가 누른 자리에서 옮겨 간 양(평면 단위, 맞추기 전)
            uint32 _dragItemID{ 0 }; ///< 끄는 손잡이의 ImGui id(0 이면 끌지 않는다)
        };

        /** @brief 손잡이 하나를 그린 결과입니다. */
        struct HandleResult
        {
            float2 _position{};         ///< 그린 자리(끄는 중 · 놓은 프레임이면 격자에 맞춘 새 자리)
            bool   _bPressed{ false };  ///< 이번 프레임에 눌렀다(고르기)
            bool   _bReleased{ false }; ///< 끌어서 다른 자리에 놓았다 — `_position` 을 모델 명령에 넘긴다
        };

        /** @brief 손잡이를 놓는 맞춤 걸음은 격자 걸음을 이 수로 나눈 것입니다. */
        static constexpr float32 kSnapDivisions = 5.0f;

        /**
         * @param pID 캔버스의 ImGui id 범위입니다.
         * @param height 캔버스 높이입니다(줄 수나 논리 px — 폭은 남은 폭 전부다).
         * @param viewMin 보일 범위의 왼쪽 아래(평면 단위). 세로는 위가 + 다.
         * @param viewMax 보일 범위의 오른쪽 위입니다. 두 축의 축척을 같게 맞추고 남는 쪽은 가운데에 둔다.
         * @param state 끄는 손잡이를 프레임 사이에 드는 칸입니다.
         */
        EditorPlaneCanvas( const utf8* pID, const EditorHeight& height, const float2& viewMin, const float2& viewMax, State& state );
        ~EditorPlaneCanvas();
        EditorPlaneCanvas( const EditorPlaneCanvas& )            = delete;
        EditorPlaneCanvas& operator=( const EditorPlaneCanvas& ) = delete;

        /** @brief 평면 점의 화면 자리입니다. */
        float2 toScreen( const float2& point ) const;
        /** @brief 격자선을 그리고, 자동화가 켜져 있으면 격자점마다 표식 `<pMarkPrefix>.grid.<가로 번호>_<세로 번호>`(번호 = 좌표 / 걸음)를 남깁니다. */
        void drawGrid( const utf8* pMarkPrefix ) const;
        void drawLine( const float2& from, const float2& to, uint32 color, float32 thickness ) const;
        /** @brief 두 구석 @p min · @p max 의 사각형 테두리입니다. */
        void drawRectangle( const float2& min, const float2& max, uint32 color ) const;
        /** @brief 두 구석 @p min · @p max 의 채운 사각형입니다(칸으로 된 지도의 한 칸). */
        void drawFilledRectangle( const float2& min, const float2& max, uint32 color ) const;
        /** @brief 반지름 @p radius(평면 단위)의 원 테두리입니다. */
        void drawCircle( const float2& center, float32 radius, uint32 color ) const;
        /**
         * @brief 보이는 범위 전체를 누르는 항목 하나로 두고, 이번 프레임에 누른 평면 자리를 돌려줍니다(칸을 칠하는 지도). 돌아온 뒤의 "마지막 항목" 은 이 범위다.
         * @details 범위를 모두 덮으므로 점 손잡이(`drawHandle`)와 한 캔버스에 함께 쓰지 않는다.
         */
        [[nodiscard]] optional<float2> drawPressArea() const;
        /**
         * @brief 점 손잡이 하나입니다. 돌아온 뒤의 "마지막 항목" 은 손잡이라 부르는 쪽이 바로 뒤에 자동화 표식을 찍는다.
         * @param handleID 캔버스 안에서 손잡이를 가리는 번호입니다(ImGui id).
         * @param position 모델이 든 자리입니다. 끄는 동안에도 모델 값을 넘긴다(새 자리는 결과로 받는다).
         */
        [[nodiscard]] HandleResult drawHandle( int32 handleID, const float2& position, bool bSelected );

    private:
        ScopedEditorID _idScope; ///< 손잡이의 id 가 캔버스마다 갈리게 하는 id 범위(이 객체의 수명)
        State&         _state;
        float2         _origin;  ///< 캔버스 왼쪽 위(화면)
        float2         _size;    ///< 캔버스 크기(화면 px)
        float2         _viewMin; ///< 보이는 범위(평면)
        float2         _viewMax;
        float2         _viewCenter; ///< 보이는 범위의 가운데(평면)
        float32        _scale;      ///< 평면 단위 하나의 화면 px
        float32        _gridStep;   ///< 격자 걸음(평면 단위)
    };
} // namespace sw::editor
