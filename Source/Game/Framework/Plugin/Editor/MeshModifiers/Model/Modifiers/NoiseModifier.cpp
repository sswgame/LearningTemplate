/**
 * @file NoiseModifier.cpp
 * @brief 결정적 3D 값 노이즈(정수 격자 해시 + 부드러운 삼선형 보간)로 세 축을 흔드는 모디파이어입니다.
 * @details 같은 시드 · 같은 위치면 어느 기계에서나 같은 값이다(해시는 32 비트 정수 연산만 쓴다). 진폭이 0 이면 항등이다.
 */
#include "pch.h"

#include "Core/Math/ValueNoise.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "hash.hlsli"               // GPU 판(mesh_modifier.hlsli)이 쓰는 값 노이즈 축 이동
#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    // GPU 판과 CPU 판(`ValueNoise::sampleVector3D`)이 같은 표본 점을 써야 미리보기와 굽기가 같은 모양이다. Core 는 셰이더 헤더를 보지 못해 둘을 보는 이 TU 에서 견준다.
    static_assert( shadermath::kValueNoiseVectorOffsetY == ValueNoise::kVectorOffsetY && shadermath::kValueNoiseVectorOffsetZ == ValueNoise::kVectorOffsetZ,
                   "hash.hlsli 의 값 노이즈 축 이동이 ValueNoise 와 다르다" );

    /** @brief 값 노이즈 흔들기입니다. */
    class NoiseModifier final : public MeshModifier
    {
    public:
        NoiseModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamKind::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Noise", "Largest displacement", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamKind::Float, kFrequencyRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Noise cells per unit length; larger is finer" ) ) },
            _seedParam{ addParam( MeshModifierParamDef{ "Seed", MeshModifierParamKind::Int, kSeedRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Random seed; change it for a different pattern" ) ) },
            _strengthParam{ addParam( MeshModifierParamDef{ "Axis Strength", MeshModifierParamKind::Vector3, kFactorRange, float3{ 1.0f, 1.0f, 1.0f } }.withLayout( "Noise", "Displacement scale per axis" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "How fast the noise moves with preview time" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32  seed   = static_cast<uint32>( getInt( _seedParam ) );
            const float32 drift  = getFloat( _speedParam ) * context.getTime();
            const float3  sample = point._position * getFloat( _frequencyParam ) + float3{ drift, drift, drift };
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyNoise( MeshModifier::toAxisPoint( point._position, 0 ),
                                                                                          MeshModifier::toAxisPoint( ValueNoise::sampleVector3D( sample, seed ), 0 ),
                                                                                          MeshModifier::toAxisPoint( getVector3( _strengthParam ), 0 ), getFloat( _amplitudeParam ) ),
                                                0 );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _frequencyParam;
        uint32 _seedParam;
        uint32 _strengthParam;
        uint32 _speedParam;
    };

    SW_MESH_MODIFIER( NoiseModifier, "noise", "Noise", "Noise" );
} // namespace sw::editor
