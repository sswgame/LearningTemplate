/**
 * @file TaperModifier.cpp
 * @brief 주축을 따라 단면을 키우거나 줄이는 모디파이어입니다. 배율 = 1 + 양 · t^곡률(t 는 상자 아래 0 · 위 1)입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 주축 테이퍼입니다. */
    class TaperModifier final : public MeshModifier
    {
    public:
        TaperModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kGrowthRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Taper", "Scale change at the top of the main axis (0 = none)" ) )
        },
            _curveParam{ addParam( MeshModifierParamDef{ "Curve", MeshModifierParamKind::Float, kExponentRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Taper", "Profile exponent; 1 is linear, larger bends the taper" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyTaper( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amountParam ), getFloat( _curveParam ),
                                                                                          MeshModifier::getAxisLowerBound( context ), MeshModifier::getAxisLength( context ) ),
                                                axis );
        }

    private:
        uint32 _amountParam;
        uint32 _curveParam;
    };

    SW_MESH_MODIFIER( TaperModifier, "taper", "Taper", "Deform" );
} // namespace sw::editor
