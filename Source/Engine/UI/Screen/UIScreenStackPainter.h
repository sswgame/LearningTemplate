/**
 * @file UIScreenStackPainter.h
 * @brief 화면 스택을 그리기 순서로 칠해 `UICanvasPaintState` 의 그리기 목록 · 개발 겹치기 목록을 냅니다(`UISubsystem::update` 의 그리기 단계).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

namespace sw
{
    class UICanvasPaintState;
    class UIInputRouter;
    class UIScreen;
    struct UIPaintContext;

    /** @brief 이번 프레임에 칠할 화면 스택과 그 둘레입니다. 상태(그리기 목록 · 재사용 판정)는 `UICanvasPaintState` 가 들고, 이것은 칠하는 차례만 정한다. */
    struct UIScreenStackPainter
    {
        const vector<unique_ptr<UIScreen>>& _listScreen;   ///< 그리기 순서(레이어, 쌓인 순서)
        const UIInputRouter&                _input;        ///< 포커스 테두리를 그릴지 정하는 입력 방식 · 포커스
        float2                              _physicalSize; ///< 대상 크기(뷰포트의 물리 크기)
        bool                                _bSuppressed;  ///< 화면 그리기를 막았다(`UISubsystem::setOnScreenSuppressed`)

        /**
         * @brief 개발 겹치기 화면을 따로 칠한 뒤 게임 화면을 칠합니다. 지난 프레임과 같은 화면 · 같은 출력이면 이어 붙이기를 건너뛰고 지난 목록을 다시 쓴다.
         * @details 화면을 그리기 순서로 이어 붙이면서 화면마다 위젯 그리기 캐시를 연결하고, 탐색 입력 방식이면 포커스 테두리를 그 화면 위에 덧그린다.
         */
        void paint( UICanvasPaintState& state, const UIPaintContext& context ) const;
        /** @brief 게임 화면 수입니다. 개발 겹치기 화면(`UIScreen::isDevOverlay`)은 세지 않아 HUD 를 띄운 실행과 아닌 실행의 값이 같다. */
        [[nodiscard]] static uint32 countGameScreens( const vector<unique_ptr<UIScreen>>& listScreen );

    private:
        /** @brief 개발 겹치기 화면(`UIScreen::isDevOverlay`)만 따로 칠해 개발 겹치기 목록(`UICanvasPaintState::getDevOverlay`)을 냅니다. */
        void paintDevOverlay( UICanvasPaintState& state, const UIPaintContext& context ) const;
    };
} // namespace sw
