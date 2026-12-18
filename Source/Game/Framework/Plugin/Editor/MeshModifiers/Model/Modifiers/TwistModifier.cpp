/**
 * @file TwistModifier.cpp
 * @brief 주축을 중심으로 비트는 모디파이어입니다. 회전각 = 각 · (주축 좌표 / 주축 길이)이고 범위 밖은 끝의 각을 그대로 씁니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 주축 비틀기입니다. */
    class TwistModifier final : public MeshModifier
    {
    public:
        TwistModifier()
            : MeshModifier()
            , _angleParam{
                  addParam( MeshModifierParamDef{ "Angle", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Twist", "Total twist angle from bottom to top", "deg" ) )
        },
            _lowerParam{ addParam( MeshModifierParamDef{ "Lower Limit", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::LowerLimit ).withLayout( "Limits", "Start of the twisted range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( MeshModifierParamDef{ "Upper Limit", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::UpperLimit ).withLayout( "Limits", "End of the twisted range along the main axis (1 = top)" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyTwist( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _angleParam ), getFloat( _lowerParam ),
                                                                                          getFloat( _upperParam ), MeshModifier::getAxisLowerBound( context ), MeshModifier::getAxisLength( context ) ),
                                                axis );
        }

    private:
        uint32 _angleParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( TwistModifier, "twist", "Twist", "Deform" );
} // namespace sw::editor
