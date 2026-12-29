/**
 * @file StrandHairShape.h
 * @brief 가닥 머리카락의 그룸(가닥의 뿌리와 쉬는 모양)을 절차로 만듭니다. 컴퓨트가 이 쉬는 모양을 기준으로 가닥을 시뮬레이션합니다.
 * @details 언리얼 Groom · 유니티 Demo Team Hair 처럼 가닥은 점의 사슬입니다. 뿌리는 구의 위쪽 캡에 황금각 나선으로 고르게 놓고, 가닥은 법선에서 아래로 처진 곧은 선입니다.
 *          DCC 에서 만든 그룸은 이 모양 대신 `StrandGroomAsset`(`.groom`)의 점을 쓴다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

namespace sw
{
    /** @brief 그룸 하나의 모양입니다(로컬 공간, 원점이 머리 구의 중심). */
    struct SW_API StrandHairShape
    {
        static constexpr uint32 kMaxStrandCount = 16384;
        static constexpr uint32 kMinPointCount  = 2;
        static constexpr uint32 kMaxPointCount  = 32;

        uint32  _strandCount{ 1024 };
        uint32  _pointCount{ 8 };     ///< 가닥 하나의 점 수(뿌리 포함)
        float32 _length{ 0.3f };      ///< 가닥 길이(m)
        float32 _rootRadius{ 0.15f }; ///< 뿌리가 놓이는 구의 반지름(m). 시뮬레이션의 머리 충돌 구이기도 하다
        float32 _capAngle{ 1.2f };    ///< 정수리(+Y)에서 뿌리가 퍼지는 각(라디안)
        float32 _droop{ 0.6f };       ///< 가닥 방향을 법선에서 아래로 처지게 하는 양

        bool operator==( const StrandHairShape& other ) const noexcept
        {
            const bool bSameCount = _strandCount == other._strandCount && _pointCount == other._pointCount;
            const bool bSameSize  = _length == other._length && _rootRadius == other._rootRadius;
            const bool bSameForm  = _capAngle == other._capAngle && _droop == other._droop;
            return bSameCount && bSameSize && bSameForm;
        }
        bool operator!=( const StrandHairShape& other ) const noexcept { return ( *this == other ) == false; }

        /** @brief 값을 버퍼 크기와 셰이더 가정이 깨지지 않는 범위로 자릅니다. */
        void sanitize();
        /** @brief 쉬는 모양의 점을 가닥 순서로 채웁니다(점 수 = 가닥 × 점). xyz 는 로컬 자리, w 는 뿌리 0 에서 끝 1 까지의 비율입니다. `sanitize` 를 거친 값이어야 합니다. */
        void computeRestPoints( vector<float4>& outListPoint ) const;
    };
} // namespace sw
