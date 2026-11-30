/**
 * @file CompareOp.h
 * @brief 값 비교 연산(`CompareOp`)과 그 계산(`CompareOpInfo`)입니다. 조건식 · 애니메이션 전이 · 행동 트리 블랙보드 조건과 GPU 깊이 · 스텐실 비교가 같은 열거를 쓴다.
 * @details 리플렉션 열거라 Engine/Foundation 에 둔다(Core 에는 ENUM() 이 없다). 유니티 `UnityEngine.Rendering.CompareFunction` 이 깊이 · 스텐실 · 셰이더 속성에 한 열거인 자리다.
 *          열거자 순서는 Vulkan `VkCompareOp` · D3D `D3D12_COMPARISON_FUNC`(1 부터) 순서다. 백엔드 표는 `makeKeyedEnumTable` 이라 순서가 틀려도 컴파일이 잡는다.
 */
#pragma once
#include "Core/Foundation/TypeAliases.h"

#include "Engine/Reflection/ReflectionEnumMacros.h"

#include <cmath>

namespace sw
{
    /** @brief 두 값의 비교입니다. 리플렉션 열거(애니메이션 그래프 XML "op" · 머티리얼 · 파이프라인 XML 의 깊이 · 스텐실 비교가 이름으로 적는다)입니다. */
    ENUM()
    enum class CompareOp : uint8
    {
        Never,
        Less,
        Equal,
        LessEqual,
        Greater,
        NotEqual,
        GreaterEqual,
        Always,
        Count, ///< 열거자 수(백엔드 변환 표의 크기)
    };

    /** @brief `CompareOp` 의 계산입니다. */
    struct CompareOpInfo
    {
        /**
         * @brief @p lhs @p op @p rhs 가 참인지 봅니다. `Never` 는 늘 거짓, `Always` 는 늘 참입니다(GPU 비교와 같다).
         *        그 밖에는 한쪽이 NaN(값 없음)이면 거짓입니다(있는지는 따로 묻는다).
         * @param equalTolerance 같다고 볼 거리입니다. 0 이면 정확히 같아야 합니다.
         */
        static bool evaluate( CompareOp op, float64 lhs, float64 rhs, float64 equalTolerance = 0.0 )
        {
            if ( op == CompareOp::Always )
                return true;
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
                case CompareOp::Never:
                case CompareOp::Always:
                case CompareOp::Count:
                    break;
            }
            return false;
        }
    };
} // namespace sw
