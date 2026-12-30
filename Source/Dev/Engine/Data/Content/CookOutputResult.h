/**
 * @file CookOutputResult.h
 * @brief 쿠킹 출력 하나를 만드는 함수의 결과입니다. 쿠커(DevTools) · 씬 곁 출력 쓰기(EngineDev · 게임 개발 모듈)가 함께 쓴다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /** @brief 쿠킹 출력 하나를 베이크 · 쓰는 함수(쿠커의 `cookFile` 함수 · 씬 곁 출력 쓰기)가 알리는 결과입니다. */
    ENUM()
    enum class CookOutputResult : uint8
    {
        Written, ///< 출력 파일을 썼다
        Skipped, ///< 이 출력은 만들지 않는다(쿠킹 대상이 아니거나 바꿀 것이 없다). 기록을 남기지 않는다
        Failed,  ///< 베이크하지 못했다(이유는 함수가 오류로 남긴다)
    };
} // namespace sw
