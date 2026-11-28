/**
 * @file CompareOp.h
 * @brief 값 비교 연산(`CompareOp`)과 그 계산(`CompareOpInfo`)입니다. 조건식 · 애니메이션 전이 · 행동 트리 블랙보드 조건 · 사용자 설정 조건이 같은 값을 쓴다.
 * @details 리플렉션 열거라 Engine/Foundation 에 둔다(Core 에는 ENUM() 이 없다). GPU 깊이 · 스텐실 비교(`CompareFunc`)는 API 값과 1:1 로 묶여 따로 둔다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

#include <cmath>

namespace sw
{
    /** @brief 두 값의 비교입니다. 리플렉션 열거(애니메이션 그래프 XML "op" 가 이름으로 적는다)입니다. */
    ENUM()
    enum class CompareOp : uint8
    {
        Equal = 0,
        NotEqual,
        Less,
        LessEqual,
        Greater,
        GreaterEqual,
    };

    /** @brief `CompareOp` 의 계산입니다. */
    struct CompareOpInfo
    {
        /**
         * @brief @p lhs @p op @p rhs 가 참인지 봅니다. 한쪽이 NaN(값 없음)이면 어떤 비교도 거짓입니다(있는지는 따로 묻는다).
         * @param equalTolerance 같다고 볼 거리입니다. 0 이면 정확히 같아야 합니다.
         */
        static bool evaluate( CompareOp op, float64 lhs, float64 rhs, float64 equalTolerance = 0.0 )
        {
            if ( std::isnan( lhs ) || std::isnan( rhs ) )
                return false;
            const float64 distance = lhs > rhs ? lhs - rhs : rhs - lhs;
            const bool    bEqual   = lhs == rhs || distance < equalTolerance;
            switch ( op )
            {
                case CompareOp::Equal:
                    return bEqual;
                case CompareOp::NotEqual:
                    return bEqual == false;
                case CompareOp::Less:
                    return lhs < rhs;
                case CompareOp::LessEqual:
                    return lhs <= rhs;
                case CompareOp::Greater:
                    return lhs > rhs;
                case CompareOp::GreaterEqual:
                    return lhs >= rhs;
            }
            return false;
        }
    };
} // namespace sw
