/**
 * @file TileMapCanvasView.h
 * @brief 칠하는 캔버스의 보기(격자까지의 거리와 확대, 휠 · 끌기)입니다. ImGui 를 모릅니다(EditorTest 가 테스트합니다).
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/VectorMath.h"

namespace sw::editor
{
    /**
     * @class TileMapCanvasView
     * @brief 칠하는 캔버스의 보기입니다. 격자까지의 거리와 확대를 들고 휠 · 끌기를 받습니다(유니티 씬 뷰 2D).
     */
    class TileMapCanvasView
    {
    public:
        /** @brief 확대 1 의 칸 한 변(96 DPI px)입니다. */
        static constexpr float32 kBaseCellSize = 18.0f;
        /** @brief 확대 범위입니다. */
        static constexpr float32 kMinZoom = 0.25f;
        static constexpr float32 kMaxZoom = 4.0f;
        /** @brief 캔버스 왼쪽 위와 격자 사이의 처음 여백(px)입니다. */
        static constexpr float32 kMargin = 4.0f;

        /** @brief 처음 보기(확대 1, 여백만큼 떨어진 격자)로 만듭니다. */
        TileMapCanvasView();

        /** @brief 처음 보기로 되돌립니다. */
        void reset();
        /** @brief 휠 @p wheel 만큼 확대합니다. 캔버스 안 위치 @p pointer 아래의 격자 자리는 그대로 남습니다. */
        void applyWheel( float32 wheel, const float2& pointer );
        /** @brief 격자를 @p delta 만큼 옮깁니다. */
        void applyDrag( const float2& delta );

        const float2& getPan() const { return _pan; }
        float32       getZoom() const { return _zoom; }
        /** @brief 화면 배율 @p dpiScale 에서 칸 한 변(px)입니다. */
        float32 computeCellSize( float32 dpiScale ) const { return kBaseCellSize * dpiScale * _zoom; }

    private:
        float2  _pan;  ///< 캔버스 왼쪽 위에서 격자 왼쪽 위까지의 거리(px)
        float32 _zoom; ///< 칸 크기 배율
    };
} // namespace sw::editor
