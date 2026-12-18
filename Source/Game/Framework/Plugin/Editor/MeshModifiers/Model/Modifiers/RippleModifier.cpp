/**
 * @file RippleModifier.cpp
 * @brief 기즈모 중심에서 퍼지는 동심원 물결로 주축 방향을 밀어내는 모디파이어입니다.
 * @details 변위 = 진폭 · sin(2π · r / 파장 + 위상 + 속도 · 시간) · exp(-감쇠 · r), r 은 주축에 수직인 평면에서 중심까지의 거리. 진폭이 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 동심원 물결입니다. */
    class RippleModifier final : public MeshModifier
    {
    public:
        RippleModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Ripple", "Ripple height", "m" ) )
        },
            _wavelengthParam{ addParam( MeshModifierParamDef{ "Wavelength", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Ripple", "Distance between rings", "m" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Ripple", "Ring offset", "deg" ) ) },
            _decayParam{ addParam( MeshModifierParamDef{ "Decay", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Falloff", "How fast the rings fade away from the center" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "Phase change per second of preview time", "deg/s" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyWave( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amplitudeParam ), getFloat( _wavelengthParam ),
                                                                                         getFloat( _phaseParam ), getFloat( _decayParam ), getFloat( _speedParam ), context.getTime(), true ),
                                                axis );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _phaseParam;
        uint32 _decayParam;
        uint32 _speedParam;
    };

    SW_MESH_MODIFIER( RippleModifier, "ripple", "Ripple", "Wave" );
} // namespace sw::editor
