/**
 * @file WaveModifier.cpp
 * @brief 다음 축(주축 + 1)을 따라 흐르는 사인 물결로 주축 방향을 밀어내는 모디파이어입니다.
 * @details 변위 = 진폭 · sin(2π · u / 파장 + 위상 + 속도 · 시간) · exp(-감쇠 · |u|). 진폭이 0 이면 항등이다. 속도가 있으면 시간에 따라 흐른다(Waving 의 자리).
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 직선 물결입니다. */
    class WaveModifier final : public MeshModifier
    {
    public:
        WaveModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Wave", "Wave height", "m" ) )
        },
            _wavelengthParam{ addParam( MeshModifierParamDef{ "Wavelength", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Wave", "Distance between crests", "m" ) ) },
            _phaseParam{ addParam( MeshModifierParamDef{ "Phase", MeshModifierParamKind::Float, kAngleRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Wave", "Wave offset", "deg" ) ) },
            _decayParam{ addParam( MeshModifierParamDef{ "Decay", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Falloff", "How fast the wave fades with distance" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "Phase change per second of preview time", "deg/s" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyWave( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amplitudeParam ), getFloat( _wavelengthParam ),
                                                                                         getFloat( _phaseParam ), getFloat( _decayParam ), getFloat( _speedParam ), context.getTime(), false ),
                                                axis );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _wavelengthParam;
        uint32 _phaseParam;
        uint32 _decayParam;
        uint32 _speedParam;
    };

    SW_MESH_MODIFIER( WaveModifier, "wave", "Wave", "Wave" );
} // namespace sw::editor
