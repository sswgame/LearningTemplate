/**
 * @file FunctionNetRole.h
 * @brief 리플렉션 함수의 네트워크 역할 열거와 식별자 글 변환입니다(목록은 `PredefinedFunctionNetRole.xxx`).
 * @details 반사 코드 생성기(ReflectionParser)는 Core 만 링크하므로 생성기와 런타임(Foundation/Reflection)이 함께 읽는 스키마 값은 Core 에 둔다
 *          (C++ 판 언리얼 UHT 가 CoreUObject 를 링크해 `EFunctionFlags` 를 엔진과 함께 쓴 자리).
 */
#pragma once
#include "Core/Base/TypeAliases.h"

namespace sw
{
    /// @brief 함수의 네트워크 역할입니다. 목록은 PredefinedFunctionNetRole.xxx 에 있습니다.
    enum class FunctionNetRole : uint8
    {
#define REGISTER_FUNCTION_NET_ROLE( Name ) Name,
#include "Core/Predefined/PredefinedFunctionNetRole.xxx"

#undef REGISTER_FUNCTION_NET_ROLE
    };

    /** @brief 문자열로 변환합니다. 소스 철자 읽기 · 생성 코드 식은 반사 코드 생성기가 이 글로 만든다. */
    inline const utf8* toString( const FunctionNetRole role ) noexcept
    {
        switch ( role )
        {
#define REGISTER_FUNCTION_NET_ROLE( Name ) \
    case FunctionNetRole::Name:            \
        return #Name;
#include "Core/Predefined/PredefinedFunctionNetRole.xxx"

#undef REGISTER_FUNCTION_NET_ROLE
        }
        return "Local";
    }
} // namespace sw
