/**
 * @file BuiltinTypeGenerator.h
 * @brief 내장 형식 등록 파일(`ReflectBuiltins.gen.cpp`)의 생성기입니다. 입력 헤더 없이 내장 표만 읽습니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

namespace sw
{
    /** @brief 내장 표(`ReflectBuiltins.xxx`)의 TYPE 줄을 등록 코드로 냅니다. */
    struct BuiltinTypeGenerator
    {
        /**
         * @brief 내장 표의 TYPE 줄마다 primitive TypeAutoRegister 를 담은 `ReflectBuiltins.gen.cpp` 의 내용입니다(`--emit-builtins-gen` 모드).
         * @param moduleName 내장 타입이 오르는 런타임 모듈 이름(`--module`)입니다.
         */
        static string makeReflectBuiltinsText( string_view moduleName );
    };
} // namespace sw
