/**
 * @file MeshModifierGPUProgram.cpp
 * @brief 모디파이어 스택을 GPU 변형 프로그램으로 바꿉니다 — 기록(종류 · 상자 · 공간 행렬 · 매개변수) 쓰기.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierGPUProgram.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Rendering/Graphics/Mesh/MeshDeformProgram.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierStack.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 종류 번호 SW_MODIFIER_*(GPU 실행기와 한 벌)

namespace sw::editor
{
    namespace
    {
        struct MeshModifierGPUProgramInternal
        {
            /** @brief 프로그램을 쓰는 동안의 상태입니다. 입력 상자는 CPU 적용이 깊이 우선으로 모은 순서(묶음 자신 → 하위)로 하나씩 소비한다. */
            struct Emitter
            {
                const vector<AABB>*            _pListBound{ nullptr };
                const vector<vector<float32>>* _pListWeight{ nullptr };
                vector<float4>*                _pListProgram{ nullptr };
                size_t                         _cursor{ 0 };
                uint32                         _vertexCount{ 0 };
                uint32                         _recordCount{ 0 };
                bool                           _bNeedsUV{ false };
            };

            /**
             * @brief 스택(과 그 안의 묶음)이 GPU 로 옮겨지는지 봅니다. 막는 첫 최상위 번호를 받습니다(하위가 막으면 그 묶음 번호).
             * @param depth 묶음 깊이(최상위 0)입니다. CPU 적용과 같은 상한(`MeshModifier::kGroupDepthLimits`)을 넘으면 옮기지 않는다 - 저를 가리키는 워프는 CPU 도 하위를 걸지 않는다.
             */
            static bool canMakeStack( const MeshModifierStack& stack, int32* pOutBlockingIndex, uint32 depth )
            {
                if ( MeshModifier::kGroupDepthLimits.allowsDepth( depth ) == false )
                    return false;
                if ( stack.isRecomputingNormals() )
                    return false; // 면 법선 재계산은 이웃 정점이 필요하다 - 정점 하나씩 도는 컴퓨트로는 못 한다
                for ( int32 index = 0; index < stack.getModifierCount(); ++index )
                {
                    const MeshModifier* pModifier = stack.findModifier( index );
                    if ( pModifier == nullptr || pModifier->isEnabled() == false )
                        continue;
                    const MeshModifierStack* pChild     = pModifier->getGPUChildStack();
                    bool                     bSupported = pModifier->supportsGPU();
                    if ( pChild != nullptr )
                        bSupported = bSupported && canMakeStack( *pChild, nullptr, depth + 1 ); // 묶음은 기록을 싣지 않는다 - 하위가 모두 옮겨지면 된다
                    else
                        bSupported = bSupported && pModifier->getGPUType().has_value();
                    if ( bSupported == false )
                    {
                        if ( pOutBlockingIndex != nullptr )
                            *pOutBlockingIndex = index;
                        return false;
                    }
                }
                return true;
            }

            /**
             * @brief 스택의 켜진 모디파이어를 기록으로 이어 붙입니다. 묶음은 기록이 없고 하위 스택을 같은 자리에서 잇는다.
             * @param localToLevel 메시 로컬 → 이 단계의 "메시 로컬"(바깥 묶음들의 로컬 → 묶음 행렬의 곱). 최상위는 단위 행렬이다.
             * @details 묶음 G 안의 모디파이어 하나는 CPU 에서 p → p·G → (하위 S) → … → ·G⁻¹ 로 걸리는데, 이웃 두 기록 사이에서 G⁻¹ · G 가 약분되므로
             *          기록의 로컬 → 모디파이어 행렬을 `localToLevel · S` 로 쓰기만 하면 같은 결과다(법선도 같은 행렬의 역전치).
             */
            static bool appendStack( const MeshModifierStack& stack, const MeshModifierEvaluation& evaluation, const float4x4& localToLevel, Emitter& emitter )
            {
                vector<float4>& listProgram = *emitter._pListProgram;
                for ( int32 index = 0; index < stack.getModifierCount(); ++index )
                {
                    const MeshModifier* pModifier = stack.findModifier( index );
                    if ( pModifier == nullptr || pModifier->isEnabled() == false )
                        continue;
                    if ( emitter._cursor >= emitter._pListBound->size() )
                        return false;
                    // MeshModifier::apply 와 같은 행렬 - 공간은 거기 한 곳의 규칙을 그대로 옮긴다
                    const size_t             entry           = emitter._cursor++;
                    const AABB&              bounds          = ( *emitter._pListBound )[entry];
                    const float4x4           levelToModifier = pModifier->computeLocalToModifier( evaluation );
                    const float4x4           modifierToLevel = levelToModifier.inverse();
                    const MeshModifierStack* pChild          = pModifier->getGPUChildStack();
                    if ( pChild != nullptr )
                    {
                        MeshModifierEvaluation childEvaluation = evaluation;
                        childEvaluation._meshToWorld           = modifierToLevel * evaluation._meshToWorld; // 하위 스택에게는 묶음 공간이 메시 로컬이다
                        childEvaluation._groupDepth            = evaluation._groupDepth + 1;                // 깊이는 `canMakeStack` 이 먼저 막았다
                        if ( appendStack( *pChild, childEvaluation, localToLevel * levelToModifier, emitter ) == false )
                            return false;
                        continue;
                    }
                    const size_t recordStart = MeshDeformProgram::appendRecord( listProgram, static_cast<uint32>( pModifier->getGPUType().value() ),
                                                                                MathUtil::min( pModifier->getGizmo()._axisIndex, 2u ), bounds, localToLevel * levelToModifier );

                    const size_t paramStart = listProgram.size();
                    (void)pModifier->packGPUParams( listProgram );
                    // 외부 입력은 매개변수 뒤에 인라인으로 싣는다 - CPU `apply` 가 만드는 것과 같은 문맥(상자 · 주축 · 월드 ↔ 모디파이어 행렬)에서 얻는다
                    MeshModifierContext context = pModifier->makeContext( evaluation, modifierToLevel, emitter._vertexCount );
                    context._bounds             = bounds;
                    if ( pModifier->packGPUInputs( context, listProgram ) == false )
                        return false;
                    emitter._bNeedsUV = emitter._bNeedsUV || pModifier->needsGPUVertexUV();
                    // 이 모디파이어에 들어오는 정점별 선택 가중치 - 기록 길이에 포함해 뒤에 싣고, 상자 최대 float4 의 w 에 기록 시작부터의 거리를 둔다(0 = 가중치 없음, 모두 1)
                    if ( emitter._pListWeight != nullptr && entry < emitter._pListWeight->size() )
                    {
                        const vector<float32>& listWeight = ( *emitter._pListWeight )[entry];
                        if ( listWeight.empty() == false && listWeight.size() == emitter._vertexCount )
                        {
                            listProgram[recordStart + 2]._w = static_cast<float32>( listProgram.size() - recordStart );
                            MeshModifier::packFloats( listWeight.data(), listWeight.size(), listProgram );
                        }
                    }
                    listProgram[recordStart]._y = static_cast<float32>( listProgram.size() - paramStart );
                    ++emitter._recordCount;
                }
                return true;
            }
        };
    } // namespace

    uint32 MeshModifierGPUProgram::getTypeCount()
    {
        return SW_MODIFIER_PAINT + 1u; // 번호는 0 부터 이어지고 Paint 가 마지막이다(셰이더 switch 와 등록 인자가 같은 번호를 쓴다)
    }

    bool MeshModifierGPUProgram::canMake( const MeshModifierStack& stack, int32* pOutBlockingIndex )
    {
        if ( pOutBlockingIndex != nullptr )
            *pOutBlockingIndex = constant::InvalidIndex::kInt32;
        return MeshModifierGPUProgramInternal::canMakeStack( stack, pOutBlockingIndex, 0 );
    }

    bool MeshModifierGPUProgram::tryMake( const MeshModifierStack& stack, const MeshModifierEvaluation& evaluation, const vector<AABB>& listInputBounds,
                                          const vector<vector<float32>>* pListInputWeight, uint32 vertexCount, const vector<float2>* pListUV, vector<float4>& outListProgram )
    {
        outListProgram.clear();
        if ( canMake( stack ) == false )
            return false;

        outListProgram.push_back( float4{ 0.0f, evaluation._time, 0.0f, 0.0f } );
        MeshModifierGPUProgramInternal::Emitter emitter{};
        emitter._pListBound   = &listInputBounds;
        emitter._pListWeight  = pListInputWeight;
        emitter._pListProgram = &outListProgram;
        emitter._vertexCount  = vertexCount;
        const float4x4 identity{};
        // 입력 상자는 켜진 모디파이어(묶음 포함)마다 하나씩 깊이 우선으로 모였다 - 다 소비해야 스택과 상자가 같은 것이다
        if ( MeshModifierGPUProgramInternal::appendStack( stack, evaluation, identity, emitter ) == false || emitter._cursor != listInputBounds.size() )
        {
            outListProgram.clear();
            return false;
        }
        outListProgram[0]._x = static_cast<float32>( emitter._recordCount );
        if ( emitter._bNeedsUV )
        {
            // 정점 UV 표 - 프로그램 맨 끝, float4 하나에 UV 둘. 머리 z 가 표의 시작(프로그램 시작 기준 float4 번호)이고 w 가 정점 수다.
            // 셰이더는 풀 안의 메시 정점 번호(칸 표 y 의 구간 시작을 뺀 값)로 읽는다.
            if ( pListUV == nullptr || pListUV->empty() )
            {
                outListProgram.clear();
                return false;
            }
            outListProgram[0]._z = static_cast<float32>( outListProgram.size() );
            outListProgram[0]._w = static_cast<float32>( pListUV->size() );
            for ( size_t vertex = 0; vertex < pListUV->size(); vertex += 2 )
            {
                const float2& first  = ( *pListUV )[vertex];
                const float2& second = vertex + 1 < pListUV->size() ? ( *pListUV )[vertex + 1] : first;
                outListProgram.push_back( float4{ first._x, first._y, second._x, second._y } );
            }
        }
        return true;
    }
} // namespace sw::editor
