/**
 * @file MeshModifierGPUProgram.h
 * @brief 모디파이어 스택을 GPU 모프 컴퓨트가 실행할 프로그램(float4 목록)으로 바꿉니다. ImGui · 씬 · RHI 를 모릅니다.
 * @details 실행기는 엔진 셰이더 `Content/engine/resource/shaders/mesh/mesh_modifier.hlsli` 이고 프로그램 모양은 그 머리 주석이 기준이다.
 *          프로그램은 `Mesh::setGPUDeformProgram` 으로 미리보기 메시에 걸리고 모프 풀이 프레임마다 정점에 건다(`mesh_morph.hlsl`).
 *          CPU 스택이 기준이다 — GPU 가 다시 계산하지 못하는 값(모디파이어마다의 입력 상자 · 공간 행렬 · 기준 오브젝트)은 CPU 가 구해 싣는다.
 *          입력 상자는 같은 평가로 CPU 스택을 한 번 건 결과(`MeshModifierEvaluation::_pListInputBounds`)를 받는다.
 *
 *          GPU 로 옮기는 조건: 켜진 모디파이어가 모두 `supportsGPU()` 이고 등록이 종류 번호(`MeshModifier::getGPUType`)를 주었으며, 스택이 법선 재계산을 고르지 않았다.
 *          하나라도 어기면 `tryMake` 가 false 이고 미리보기는 CPU 경로만 쓴다. 정점 가중치(Paint 가 만든 것)는 기록마다 표로 싣는다(`pListInputWeight`).
 *          묶음 모디파이어(Deformable · World Warp)는 기록을 따로 싣지 않고 하위 스택의 기록을 같은 자리에 이어 붙인다(`MeshModifier::getGPUChildStack`) -
 *          입력 상자는 CPU 적용이 묶음 자신 다음 하위 순서로 모은 것을 그대로 소비한다.
 *          외부 입력(스플라인 표본 · 텍스처 격자 · 격자 제어점 · 단순 도형 표)은 새 GPU 버퍼가 아니라 기록의 매개변수 뒤에 인라인으로 싣는다(`MeshModifier::packGPUInputs`,
 *          수 목록은 기본 배치가 고정 매개변수 뒤에 싣는다). 정점 UV 는 프로그램 끝의 표다(텍스처 모디파이어가 있을 때만).
 *          새 점 단위 모디파이어를 GPU 로 옮기려면 셰이더의 `SW_MODIFIER_*` 번호와 함수를 더하고 모디파이어 등록(`SW_GAME_MESH_MODIFIER`)의 마지막 인자에 그 번호를 준다(번호는 mesh_modifier_math.hlsli 한 곳이고, 번호마다 등록이 하나인지는 단위 테스트가 본다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw::editor
{
    class MeshModifierStack;

    /** @brief 모디파이어 스택 → GPU 변형 프로그램 변환입니다. */
    REFLECT( DevReflect )
    struct MeshModifierGPUProgram
    {
        REFLECT_BODY( DevReflect );
        /** @brief 머리 float4 수입니다(x = 모디파이어 수, y = 시간, z = UV 표 시작 float4 번호 · 없으면 0, w = UV 표의 정점 수). */
        static constexpr uint32 kHeaderFloat4Count = 1;

        /**
         * @brief 스택이 GPU 로 옮길 수 있으면 true 입니다(`tryMake` 의 조건 중 상자와 무관한 부분).
         * @param pOutBlockingIndex 막는 첫 모디파이어 번호를 받습니다(선택, 막는 것이 스택 설정이면 -1).
         */
        [[nodiscard]] static bool canMake( const MeshModifierStack& stack, int32* pOutBlockingIndex = nullptr );
        /**
         * @brief 프로그램을 만듭니다. 옮길 수 없거나 상자 수가 켜진 모디파이어 수와 다르면 false 이고 @p outListProgram 은 비웁니다.
         * @param evaluation      CPU 적용과 같은 평가(메시 → 월드 · 외부 입력 · 시간)입니다.
         * @param listInputBounds 같은 평가로 CPU 스택을 건 동안 모은 입력 상자(`_pListInputBounds`)입니다.
         * @param pListInputWeight 같은 평가로 모은 모디파이어별 입력 가중치(`_pListInputWeight`)입니다. 비어 있지 않은 기록은 정점별 가중치 표를 싣고 셰이더가 그 세기로 섞는다. nullptr 이면 모두 1 입니다.
         * @param vertexCount     메시 정점 수입니다(정점 단위 입력 - 포인트 캐시 - 가 길이를 맞춘다).
         * @param pListUV         메시 정점의 UV(정점 순서)입니다. 텍스처를 읽는 모디파이어(`needsGPUVertexUV`)가 있을 때만 쓰고, 그때 없거나 비면 false 입니다.
         */
        [[nodiscard]] static bool tryMake( const MeshModifierStack& stack, const MeshModifierEvaluation& evaluation, const vector<AABB>& listInputBounds,
                                           const vector<vector<float32>>* pListInputWeight, uint32 vertexCount, const vector<float2>* pListUV, vector<float4>& outListProgram );

    private:
        /** @brief 셰이더 종류 번호의 수입니다. 번호는 `MeshModifier::getGPUType`(등록이 정한다)가 0 부터 이어 하나씩 쓴다. */
        FUNCTION( TestCallable )
        static uint32 getTypeCount();
    };
} // namespace sw::editor
