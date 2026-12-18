/**
 * @file SinusCurveModifier.cpp
 * @brief 주축을 따라 사인 곡선으로 휘게 하는 모디파이어입니다. 옆 밀림 = 진폭 · sin(2π · 주기 수 · t + 위상), t 는 주축 위 비율입니다.
 * @details 밀리는 방향은 주축을 도는 각(도)이다. 진폭 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 사인 곡선 휘기입니다. */
    class SinusCurveModifier final : public MeshModifier
    {
    public:
        SinusCurveModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Sideways offset at the peaks (0 = no change)", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamKind::Float, { 0.0f, 20.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Number of sine periods over the mesh height" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Offset of the curve along the main axis", "deg" ) ) },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamKind::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Direction ).withLayout( "Shape", "Direction of the sideways offset, around the main axis", "deg" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Bends the mesh sideways along a sine curve that follows the main axis."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applySinusCurve( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amplitudeParam ),
                                                                                               getFloat( _frequencyParam ), getFloat( _phaseParam ), getFloat( _directionParam ),
                                                                                               MeshModifier::getAxisLowerBound( context ), MeshModifier::getAxisLength( context ) ),
                                                axis );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _frequencyParam;
        uint32 _phaseParam;
        uint32 _directionParam;
    };

    SW_MESH_MODIFIER( SinusCurveModifier, "sinuscurve", "Sinus Curve", "Deform" );
} // namespace sw::editor
