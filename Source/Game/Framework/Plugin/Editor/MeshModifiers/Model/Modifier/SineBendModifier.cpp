/**
 * @file SineBendModifier.cpp
 * @brief 주축을 따라 사인 곡선으로 휘게 하는 모디파이어입니다. 옆 밀림 = 진폭 · sin(2π · 주기 수 · t + 위상), t 는 주축 위 비율입니다.
 * @details 밀리는 방향은 주축을 도는 각(도)이다. 진폭 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 사인 곡선 휘기입니다. */
    class SineBendModifier final : public MeshModifier
    {
    public:
        static constexpr MeshModifierParamRange kFrequencyRange{ 0.0f, 20.0f }; ///< 메시 높이에 드는 사인 주기 수

        SineBendModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamType::Float, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Sideways offset at the peaks (0 = no change)", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamType::Float, kFrequencyRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Number of sine periods over the mesh height" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamType::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Offset of the curve along the main axis", "deg" ) ) },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamType::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeType::Direction ).withLayout( "Shape", "Direction of the sideways offset, around the main axis", "deg" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Bends the mesh sideways along a sine curve that follows the main axis."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applySinusCurve( context.toAxisPoint( point._position ), getFloat( _amplitudeParam ), getFloat( _frequencyParam ),
                                                                                         getFloat( _phaseParam ), getFloat( _directionParam ), context.getAxisLowerBound(), context.getAxisLength() ) );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _frequencyParam;
        uint32 _phaseParam;
        uint32 _directionParam;
    };

    SW_GAME_MESH_MODIFIER( SineBendModifier, "sinuscurve", "Sinus Curve", "Deform", SW_MODIFIER_SINUS_CURVE );
} // namespace sw::editor
