/**
 * @file VertexAnimationModifier.cpp
 * @brief 정점마다 다른 위상의 사인(또는 값 노이즈) 오프셋을 시간에 따라 더하는 단순 정점 애니메이션 모디파이어입니다.
 * @details 오프셋 = `Amplitude`(축마다) × 신호(시간 × `Speed` + 정점 위상). 정점 위상은 정점 번호의 정수 해시로 정해 결정적이고,
 *          `Phase Variation` 이 0 이면 모든 정점이 같이 움직인다. `Noise` 는 사인과 값 노이즈(정점마다 다른 씨앗, 정수 시간 칸 사이 부드러운 보간)를 섞는 비율이다.
 *          축마다 위상을 조금 어긋나게 해 한 직선으로만 흔들리지 않게 한다. 진폭이 0 이면 항등이다.
 */
#include "pch.h"

#include "Core/Hash/RandomMix.h"
#include "Core/Math/Noise.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 정점별 사인 · 노이즈 오프셋 애니메이션입니다. */
    class VertexAnimationModifier final : public MeshModifier
    {
    public:
        static constexpr MeshModifierParamRange kSpeedRange{ 0.0f, 50.0f };
        static constexpr uint32                 kSeedStride = 7919u; ///< 씨앗마다 정점 번호 구간이 겹치지 않게 벌리는 소수

        VertexAnimationModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamType::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Motion", "Per-axis offset amplitude", "m" ) )
        },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamType::Float, kSpeedRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Motion", "Oscillation speed over time" ) ) },
            _phaseVariationParam{ addParam( MeshModifierParamDef{ "Phase Variation", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Variation", "How much each vertex phase differs (0 = all move together)" ) ) },
            _noiseParam{ addParam( MeshModifierParamDef{ "Noise", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Variation", "Blend from sine (0) to smooth value noise (1)" ) ) },
            _seedParam{ addParam( MeshModifierParamDef{ "Seed", MeshModifierParamType::Int, kDistanceRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Variation", "Random seed for per-vertex phase and noise" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Adds a per-vertex sine or noise offset over time with deterministic phase per vertex."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            using shadermath::MeshModifierMath;
            const uint32                  seed  = static_cast<uint32>( getInt( _seedParam ) ) * kSeedStride + point._vertexIndex;
            const float32                 phase = RandomMix::toUnitFloatExclusive( RandomMix::mix32( seed ) ) * getFloat( _phaseVariationParam );
            const float32                 speed = getFloat( _speedParam );
            shadermath::ModifierAxisPoint cycle = MeshModifierMath::makeAxisPoint( 0.0f, 0.0f, 0.0f );
            shadermath::ModifierAxisPoint noise = MeshModifierMath::makeAxisPoint( 0.0f, 0.0f, 0.0f );
            for ( uint32 axis = 0; axis < 3; ++axis )
            {
                // 값 노이즈 커널은 Core(Noise)와 HLSL 에 층이 달라 따로 있고, 주기 · 섞기 식만 공유한다
                const float32 axisCycle = MeshModifierMath::computeVertexAnimCycle( context.getTime(), speed, phase, axis );
                cycle                   = MeshModifierMath::setComponent( cycle, axis, axisCycle );
                noise                   = MeshModifierMath::setComponent( noise, axis, Noise::sampleValue1D( axisCycle, seed * 3u + axis ) );
            }
            return MeshModifier::fromFreePoint( MeshModifierMath::applyVertexAnim( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( getVector3( _amplitudeParam ) ), cycle, noise,
                                                                                   getFloat( _noiseParam ) ) );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _speedParam;
        uint32 _phaseVariationParam;
        uint32 _noiseParam;
        uint32 _seedParam;
    };

    SW_GAME_MESH_MODIFIER( VertexAnimationModifier, "vertexanim", "Vertex Anim", "Animation", SW_MODIFIER_VERTEX_ANIM );
} // namespace sw::editor
