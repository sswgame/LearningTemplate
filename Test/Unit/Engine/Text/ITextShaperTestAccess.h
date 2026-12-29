/**
 * @file ITextShaperTestAccess.h
 * @brief 테스트가 `ITextShaper` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Engine/Text/ITextShaper.h"

#if defined( SW_SHIPPING )
    #error "ITextShaperTestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct ITextShaperTestAccess @brief `ITextShaper` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ITextShaperTestAccess
    {
        static unique_ptr<ITextShaper> createSimple() { return ITextShaper::createSimple(); }
    };
} // namespace sw
