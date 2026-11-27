/**
 * @file EditorNetModeCombo.h
 * @brief 툴바와 Multiplayer 창이 같이 그리는 Net Mode 고르기(Standalone · 전용 서버 · 리슨 호스트 + 플레이어 수)입니다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Editor/Common/EditorExports.h"

namespace sw::editor
{
    struct EditorNetPlayOptions;

    /**
     * @struct EditorNetModeCombo
     * @brief Net Mode 드롭다운과 플레이어 수 입력입니다. 툴바(GUI 층)가 패널(Panels 층)을 include 하지 않도록 위젯 층에 둡니다.
     */
    struct SW_EDITOR_API EditorNetModeCombo
    {
        /** @brief 플레이어 수 입력의 상한입니다. */
        static constexpr int32 kMaxPlayerCount = 8;

        /**
         * @brief 구성 @p inoutPlayOptions 의 모드 · 플레이어 수를 고르는 위젯을 그립니다. @p bLocked(세션이 도는 동안)면 잠깁니다. 바꿨으면 true 입니다(바뀐 구성은 다음 Play 에 쓰인다).
         * @details 세션이 아니라 구성 값을 받는다 — Multiplayer 창은 ViewModel 이 모은 구성 사본을 고쳐 돌려주고(MVVM), 툴바는 세션의 구성을 그대로 준다.
         * @param pMark 드롭다운의 레이블입니다. 툴바와 Multiplayer 창이 함께 보이면 같은 레이블이 두 자리에 남으므로 자리마다 다르다.
         */
        static bool draw( EditorNetPlayOptions& inoutPlayOptions, bool bLocked, const utf8* pMark );
    };
} // namespace sw::editor
