/**
 * @file MeshDeformProgram.h
 * @brief GPU 변형 프로그램(`mesh_modifier.hlsli` 머리 주석의 모양)의 기록 하나를 쓰는 곳 — 에디터 스택과 런타임 격자가 함께 씁니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/AABB.h"
#include "Core/Math/Math.h"

namespace sw
{
    /** @struct MeshDeformProgram @brief 변형 프로그램 기록 쓰기입니다. */
    struct SW_API MeshDeformProgram
    {
        /** @brief 자코비안(법선 갱신) 차분 간격의 상자 대각 비율과 하한입니다. */
        static constexpr float32 kJacobianStepRatio = 1e-3f;
        static constexpr float32 kMinJacobianStep   = 1e-5f;

        static float32 computeJacobianStep( const AABB& bounds );
        /**
         * @brief 기록(머리 · 상자 · 공간 행렬 넷)을 붙이고 기록의 시작을 돌려줍니다. 매개변수 길이(머리 y)와 가중치 거리(상자 최대 w)는 0 이며 부른 쪽이 채웁니다.
         * @param localToModifier 메시 로컬 → 모디파이어 공간(행 벡터). 법선 행렬은 여기서 역전치로 만듭니다.
         */
        static size_t appendRecord( vector<float4>& listProgram, uint32 type, uint32 axisIndex, const AABB& bounds, const float4x4& localToModifier );
    };
} // namespace sw
