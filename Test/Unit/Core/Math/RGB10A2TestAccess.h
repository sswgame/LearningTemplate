/**
 * @file RGB10A2TestAccess.h
 * @brief 테스트가 `RGB10A2` 의 비공개 함수와 값을 보는 곳입니다. 테스트(`Test/`)만 include 한다.
 */
#pragma once
#include "Core/Math/PackedValues.h"

#if defined( SW_SHIPPING )
    #error "RGB10A2TestAccess.h is test-only"
#endif

namespace sw
{
    /** @struct RGB10A2TestAccess @brief `RGB10A2` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct RGB10A2TestAccess
    {
        static constexpr RGB10A2 fromRaw( const uint32 red, const uint32 green, const uint32 blue, const uint32 alpha ) { return RGB10A2::fromRaw( red, green, blue, alpha ); }
        static constexpr uint32  getRed( const RGB10A2& self ) { return self.getRed(); }
        static constexpr uint32  getGreen( const RGB10A2& self ) { return self.getGreen(); }
        static constexpr uint32  getBlue( const RGB10A2& self ) { return self.getBlue(); }
        static constexpr uint32  getAlpha( const RGB10A2& self ) { return self.getAlpha(); }
    };
} // namespace sw
