/**
 * @file NoiseModifier.cpp
 * @brief 결정적 값 노이즈로 정점을 미는 모디파이어(메뉴 Noise)입니다.
 */
#include "pch.h"

#include "Core/Math/Noise.h"
#include "Core/Math/VectorMath.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/common/hash.hlsli"             // GPU 판(mesh_modifier.hlsli)이 쓰는 값 노이즈 축 이동
#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    namespace
    {
        /** @brief 축마다 다른 3D 값 노이즈 셋(각 -1..1)입니다. y · z 성분은 표본 점을 정해진 거리만큼 옮겨 x 성분과 상관이 없게 한다. */
        float3 sampleVector3D( const float3& point, uint32 seed )
        {
            return float3{ Noise::sampleValue3D( point, seed ), Noise::sampleValue3D( point + float3{ Noise::kVectorOffsetY, 0.0f, 0.0f }, seed ), Noise::sampleValue3D( point + float3{ 0.0f, 0.0f, Noise::kVectorOffsetZ }, seed ) };
        }
    } // namespace

    // GPU 판과 CPU 판(`Noise::sampleVector3D`)이 같은 표본 점을 써야 미리보기와 굽기가 같은 모양이다. Core 는 셰이더 헤더를 보지 못해 둘을 보는 이 TU 에서 견준다.
    static_assert( shadermath::kValueNoiseVectorOffsetY == Noise::kVectorOffsetY && shadermath::kValueNoiseVectorOffsetZ == Noise::kVectorOffsetZ,
                   "hash.hlsli 의 값 노이즈 축 이동이 Noise 와 다르다" );

    /**
     * @brief 결정적 3D 값 노이즈(정수 격자 해시 + 부드러운 삼선형 보간)로 세 축을 흔드는 모디파이어입니다.
     * @details 같은 시드 · 같은 위치면 어느 기계에서나 같은 값이다(해시는 32 비트 정수 연산만 쓴다). 진폭이 0 이면 항등이다.
     */
    class NoiseModifier final : public MeshModifier
    {
    public:
        NoiseModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamType::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Noise", "Largest displacement", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamType::Float, kFrequencyRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Noise cells per unit length; larger is finer" ) ) },
            _seedParam{ addParam( MeshModifierParamDef{ "Seed", MeshModifierParamType::Int, kSeedRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Random seed; change it for a different pattern" ) ) },
            _strengthParam{ addParam( MeshModifierParamDef{ "Axis Strength", MeshModifierParamType::Vector3, kFactorRange, float3{ 1.0f, 1.0f, 1.0f } }.withLayout( "Noise", "Displacement scale per axis" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamType::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "How fast the noise moves with preview time" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32  seed   = static_cast<uint32>( getInt( _seedParam ) );
            const float32 drift  = getFloat( _speedParam ) * context.getTime();
            const float3  sample = point._position * getFloat( _frequencyParam ) + float3{ drift, drift, drift };
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyNoise( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( sampleVector3D( sample, seed ) ),
                                                                                          MeshModifier::toFreePoint( getVector3( _strengthParam ) ), getFloat( _amplitudeParam ) ) );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _frequencyParam;
        uint32 _seedParam;
        uint32 _strengthParam;
        uint32 _speedParam;
    };

    SW_GAME_MESH_MODIFIER( NoiseModifier, "noise", "Noise", "Noise", SW_MODIFIER_NOISE );

    /**
     * @brief 정점을 법선 방향으로만 결정적 값 노이즈만큼 미는 모디파이어입니다.
     * @details 변위 = 법선 · 진폭 · noise(위치 · 주파수 + 속도 · 시간). 속도가 0 이면 시간과 무관하다. 진폭이 0 이면 항등이다.
     */
    class VertexNoiseModifier final : public MeshModifier
    {
    public:
        VertexNoiseModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamType::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Noise offset strength; 0 leaves the mesh unchanged", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamType::Float, kFrequencyRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Noise features per meter" ) ) },
            _seedParam{ addParam( MeshModifierParamDef{ "Seed", MeshModifierParamType::Int, kSeedRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Random seed for the noise pattern" ) ) },
            _speedParam{ addParam( MeshModifierParamDef{ "Speed", MeshModifierParamType::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Animation", "How fast the noise scrolls over time; 0 is static" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Offsets vertices with smooth noise, optionally animated."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32  seed   = static_cast<uint32>( getInt( _seedParam ) );
            const float32 drift  = getFloat( _speedParam ) * context.getTime();
            const float3  sample = point._position * getFloat( _frequencyParam ) + float3{ drift, drift * 0.5f, drift * kDriftRatioZ };
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyVertNoise( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( point._normal ),
                                                                                              Noise::sampleValue3D( sample, seed ), getFloat( _amplitudeParam ) ) );
        }

    private:
        static constexpr float32 kDriftRatioZ = 0.25f; ///< 축마다 흐르는 속도를 달리해 노이즈가 한 방향으로 미끄러져 보이지 않게 한다

    private:
        uint32 _amplitudeParam;
        uint32 _frequencyParam;
        uint32 _seedParam;
        uint32 _speedParam;
    };

    SW_GAME_MESH_MODIFIER( VertexNoiseModifier, "vertnoise", "Vert Noise", "Noise", SW_MODIFIER_VERTEX_NOISE );

    /**
     * @brief 한 축(기본 Z) 방향으로 늘이고 그 축 방향 노이즈를 더하는 모디파이어입니다.
     * @details 축 좌표' = 축 좌표 · (1 + 양) + 노이즈 · noise(위치 · 주파수, 시드). 기즈모 중심(원점)이 늘이기의 고정점이다. 양 · 노이즈가 0 이면 항등이다.
     */
    class ZStretchNoiseModifier final : public MeshModifier
    {
    public:
        ZStretchNoiseModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamType::Float, kStretchAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Stretch along the axis; 0 keeps the original length" ) )
        },
            _noiseParam{ addParam( MeshModifierParamDef{ "Noise", MeshModifierParamType::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Noise strength added to the stretch; 0 disables noise" ) ) },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamType::Float, kFrequencyRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Noise features per meter" ) ) },
            _seedParam{ addParam( MeshModifierParamDef{ "Seed", MeshModifierParamType::Int, kSeedRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Random seed for the noise pattern" ) ) },
            _stretchAxisParam{ addParam( MeshModifierParamDef{ "Stretch Axis", MeshModifierParamType::Axis, { 0.0f, 2.0f }, float3{ 2.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Axis the mesh is stretched along" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Stretches the mesh along an axis with a noisy variation."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& /*context*/ ) const override
        {
            const uint32  axis   = getAxisIndex( _stretchAxisParam );
            const uint32  seed   = static_cast<uint32>( getInt( _seedParam ) );
            const float32 wobble = Noise::sampleValue3D( point._position * getFloat( _frequencyParam ), seed );
            float3        result = point._position;
            MeshModifier::setComponent( result, axis,
                                        shadermath::MeshModifierMath::computeStretchNoiseCoordinate( MeshModifier::getComponent( point._position, axis ), getFloat( _amountParam ),
                                                                                                     getFloat( _noiseParam ), wobble ) );
            return result;
        }

    private:
        static constexpr MeshModifierParamRange kStretchAmountRange{ -0.99f, 100.0f }; ///< -1 이면 길이가 0 이 되므로 그 앞에서 끊는다

    private:
        uint32 _amountParam;
        uint32 _noiseParam;
        uint32 _frequencyParam;
        uint32 _seedParam;
        uint32 _stretchAxisParam;
    };

    SW_GAME_MESH_MODIFIER( ZStretchNoiseModifier, "zstretchnoise", "ZStretch Noise", "Noise", SW_MODIFIER_Z_STRETCH_NOISE );

    /**
     * @brief 결정적 값 노이즈로 표면을 구겨뜨리는 모디파이어입니다.
     * @details 정점마다 노이즈 벡터(세 축) 와 법선 방향 노이즈(한 축)를 구해 `Normal Blend` 비율로 섞고 진폭을 곱해 더한다.
     *          노이즈는 정수 격자 해시 + 부드러운 삼선형 보간이라 같은 시드 · 같은 위치면 어느 기계에서나 같다. 진폭이 0 이면 항등이다.
     */
    class CrumpleModifier final : public MeshModifier
    {
    public:
        CrumpleModifier()
            : MeshModifier()
            , _amplitudeParam{
                  addParam( MeshModifierParamDef{ "Amplitude", MeshModifierParamType::Float, kAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Crumple depth; 0 leaves the mesh unchanged", "m" ) )
        },
            _frequencyParam{ addParam( MeshModifierParamDef{ "Frequency", MeshModifierParamType::Float, kFrequencyRange, float3{ 2.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Number of wrinkles per meter" ) ) },
            _seedParam{ addParam( MeshModifierParamDef{ "Seed", MeshModifierParamType::Int, kSeedRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Noise", "Random seed for the wrinkle pattern" ) ) },
            _normalBlendParam{ addParam( MeshModifierParamDef{ "Normal Blend", MeshModifierParamType::Float, { 0.0f, 1.0f }, float3{ 0.5f, 0.0f, 0.0f } }.withLayout( "Shape", "0 pushes along noise directions, 1 pushes along vertex normals" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Crumples the surface with noise along the normals like crushed paper."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& /*context*/ ) const override
        {
            const uint32 seed        = static_cast<uint32>( getInt( _seedParam ) );
            const float3 noiseVector = sampleVector3D( point._position * getFloat( _frequencyParam ), seed );
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyCrumple( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( point._normal ),
                                                                                            MeshModifier::toFreePoint( noiseVector ), noiseVector._x, getFloat( _amplitudeParam ),
                                                                                            getFloat( _normalBlendParam ) ) );
        }

    private:
        uint32 _amplitudeParam;
        uint32 _frequencyParam;
        uint32 _seedParam;
        uint32 _normalBlendParam;
    };

    SW_GAME_MESH_MODIFIER( CrumpleModifier, "crumple", "Crumple", "Noise", SW_MODIFIER_CRUMPLE );
} // namespace sw::editor
