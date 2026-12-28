/**
 * @file MeltModifier.cpp
 * @brief 주축 아래로 녹아내리는 모디파이어입니다. 높이를 상자 바닥 쪽으로 누르고, 바닥에 가까울수록 단면을 퍼뜨립니다.
 * @details h' = 바닥 + (h - 바닥) · (1 - 양), 단면 배율 = 1 + 퍼짐 · 양 · (1 - t). 양이 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 녹아내리기입니다. */
    class MeltModifier final : public MeshModifier
    {
    public:
        MeltModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Melt", "How far the mesh has melted (0 = solid, 1 = flat)" ) )
        },
            _spreadParam{ addParam( MeshModifierParamDef{ "Spread", MeshModifierParamType::Float, kFactorRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Melt", "How far melted vertices spread outward" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyMelt( context.toAxisPoint( point._position ), getFloat( _amountParam ), getFloat( _spreadParam ), context.getAxisLowerBound(),
                                                                                   context.getAxisLength() ) );
        }

    private:
        uint32 _amountParam;
        uint32 _spreadParam;
    };

    SW_GAME_MESH_MODIFIER( MeltModifier, "melt", "Melt", "Deform", SW_MODIFIER_MELT );
} // namespace sw::editor
