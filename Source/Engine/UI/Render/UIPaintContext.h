/**
 * @file UIPaintContext.h
 * @brief 위젯이 칠할 때 받는 문맥입니다. 순회(`UIPaintPass`)와 나눠, 칠하기만 재정의하는 위젯이 순회 헤더를 끌어오지 않게 합니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Engine/UI/Layout/UILayoutPass.h"

namespace sw
{
    struct UIPaintScratch;

    class GlyphCache;

    /**
     * @struct UIPaintContext
     * @brief 위젯이 칠할 때 필요한 것입니다. 레이아웃 문맥(텍스트 배치 · 배율 · 문화권 · 뷰포트)에 글리프 캐시, 프레임 번호, 순회 스크래치를 더한 것입니다.
     * @details 두 순회가 같은 배율 · 글자 배율 · 텍스트 버전을 읽어야 잰 크기와 칠한 글이 맞는다. 그래서 겹치는 칸을 따로 적지 않고 레이아웃 문맥을 물려받는다.
     */
    struct UIPaintContext : public UILayoutContext
    {
        UIPaintScratch* _pScratch{ nullptr };    ///< 순회 스크래치입니다. 필수 — 없으면 `UIPaintPass::paint` 가 오류로 멈춥니다.
        GlyphCache*     _pGlyphCache{ nullptr }; ///< 글리프 아틀라스입니다(없으면 텍스트 위젯은 칠하지 않습니다).
        uint64          _frameIndex{ 0 };        ///< 글리프 캐시의 최근 사용 프레임입니다.
        uint32          _atlasGeneration{ 0 };   ///< 글리프 아틀라스 세대입니다. 바뀌면 텍스트 위젯을 다시 칠합니다.
    };
} // namespace sw
