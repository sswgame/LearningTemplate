/**
 * @file AnimationDebugText.h
 * @brief 애니메이션 진단 층(`AnimationDebugLayer`)을 사람이 읽는 글로 바꿉니다 — 감시 값(`Animation.DebugState`)과 되감기 창이 같은 꼴을 씁니다.
 */
#pragma once
#include "Core/Container/string.h"

namespace sw
{
    struct AnimationDebugLayer;

    /** @class AnimationDebugText @brief 파일 머리말 참고. */
    class SW_DEV_TOOLS_API AnimationDebugText
    {
    public:
        /** @brief `Walk 65% + Run 35%` 꼴의 클립 목록 글입니다. */
        static string makeClipText( const AnimationDebugLayer& layer );
        /** @brief `Walk -> Run 35% (0.13 s)` 꼴의 섞임 진행 글입니다. 섞이는 중이 아니면 빈 글입니다. */
        static string makeTransitionText( const AnimationDebugLayer& layer );
    };
} // namespace sw
