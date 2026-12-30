/**
 * @file ShaderScalarType.h
 * @brief 셰이더 변수 성분의 수 종류입니다. 셰이더 리플렉션과 머티리얼 프로퍼티 형식(`MaterialPropertyTypeInfo`)이 함께 읽는다.
 */
#pragma once
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @brief 멤버 성분 하나의 수 종류입니다(벡터 · 행렬 · 배열은 그 성분의 종류). 리플렉터가 형식 정보(D3D `D3D_SHADER_VARIABLE_TYPE` · SPIR-V `OpTypeFloat` 등)에서 바로 낸다.
     * @details 4 바이트 칸 하나로 읽을 수 없는 성분(64 · 16 비트, 구조체)은 `Unknown` 이다. 형식 글(`ShaderVariableInfo::describeType`)은 열거자 이름을 반사로 읽는다.
     */
    ENUM()
    enum class ShaderScalarType : uint8
    {
        Unknown = 0,
        Float,
        Int,
        Uint,
        Bool,
        Count,
    };
} // namespace sw
