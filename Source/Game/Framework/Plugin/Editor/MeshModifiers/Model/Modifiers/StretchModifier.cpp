/**
 * @file StretchModifier.cpp
 * @brief 주축으로 늘이거나(양 > 0) 누르는(양 < 0) 모디파이어입니다. 부피 보존 1 이면 단면을 1/√(1+양) 으로 맞춰 부피가 그대로입니다.
 * @details Squeeze(`SqueezeModifier`)와 보존 0 · 1 에서만 같다. 사이 값은 이쪽이 단면 배율을 거듭제곱(a^(-보존/2))으로, Squeeze 가 선형(1 + 보존 · (1/√a - 1))으로 섞는다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 주축 늘이기 · 누르기입니다. */
    class StretchModifier final : public MeshModifier
    {
    public:
        StretchModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, { -0.95f, 10.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Stretch", "Length change along the main axis (0 = none)" ) )
        },
            _volumeParam{ addParam( MeshModifierParamDef{ "Volume Preservation", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Stretch", "How much the cross section shrinks to keep volume" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint(
                shadermath::MeshModifierMath::applyStretch( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amountParam ), getFloat( _volumeParam ) ), axis );
        }

    private:
        uint32 _amountParam;
        uint32 _volumeParam;
    };

    SW_MESH_MODIFIER( StretchModifier, "stretch", "Stretch", "Deform", SW_MODIFIER_STRETCH );
} // namespace sw::editor
