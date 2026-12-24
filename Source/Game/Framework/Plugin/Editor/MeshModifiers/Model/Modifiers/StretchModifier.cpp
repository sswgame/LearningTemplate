/**
 * @file StretchModifier.cpp
 * @brief 축 방향 길이와 단면 크기를 바꾸는 모디파이어입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 주축으로 늘이거나(양 > 0) 누르는(양 < 0) 모디파이어입니다. 부피 보존 1 이면 단면을 1/√(1+양) 으로 맞춰 부피가 그대로입니다.
     * @details Squeeze(`SqueezeModifier`)와 보존 0 · 1 에서만 같다. 사이 값은 이쪽이 단면 배율을 거듭제곱(a^(-보존/2))으로, Squeeze 가 선형(1 + 보존 · (1/√a - 1))으로 섞는다.
     */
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
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyStretch( context.toAxisPoint( point._position ), getFloat( _amountParam ), getFloat( _volumeParam ) ) );
        }

    private:
        uint32 _amountParam;
        uint32 _volumeParam;
    };

    SW_MESH_MODIFIER( StretchModifier, "stretch", "Stretch", "Deform", SW_MODIFIER_STRETCH );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 기즈모 중심을 기준으로 주축을 누르고 직교 방향을 넓히는 모디파이어입니다. 주축 배율 a = 1 - 양, 직교 배율 = 1 + 보존 · (1/√a - 1)입니다.
     * @details 보존 1 이면 a · (1/√a)² = 1 이라 부피가 그대로다. 양은 0.9 를 넘지 않아 a ≥ 0.1 이다. 양 0 이면 항등이다.
     */
    class SqueezeModifier final : public MeshModifier
    {
    public:
        SqueezeModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSqueezeAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "How much to compress along the main axis (0 = no change, negative stretches)" ) )
        },
            _preserveParam{ addParam( MeshModifierParamDef{ "Volume Preservation", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( nullptr, "How much the sides widen to keep volume (0 = none, 1 = full)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Squashes the mesh along the main axis and widens it sideways, optionally keeping volume."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applySqueeze( context.toAxisPoint( point._position ), getFloat( _amountParam ), getFloat( _preserveParam ) ) );
        }

    private:
        static constexpr MeshModifierParamRange kSqueezeAmountRange{ -2.0f, 0.9f }; ///< 1 이면 단면이 0 이 되므로 그 앞에서 끊는다

    private:
        uint32 _amountParam;
        uint32 _preserveParam;
    };

    SW_MESH_MODIFIER( SqueezeModifier, "squeeze", "Squeeze", "Deform", SW_MODIFIER_SQUEEZE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 주축을 따라 단면을 키우거나 줄이는 모디파이어입니다. 배율 = 1 + 양 · t^곡률(t 는 상자 아래 0 · 위 1)입니다.
     */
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

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyTaper( context.toAxisPoint( point._position ), getFloat( _amountParam ), getFloat( _curveParam ), context.getAxisLowerBound(),
                                                                                    context.getAxisLength() ) );
        }

    private:
        uint32 _amountParam;
        uint32 _curveParam;
    };

    SW_MESH_MODIFIER( TaperModifier, "taper", "Taper", "Deform", SW_MODIFIER_TAPER );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 기즈모 중심에서 크기를 바꾸는 모디파이어입니다. 결과 = 위치 · 균일 배율 · 축별 배율(성분마다)입니다.
     * @details 모디파이어 공간 축(기즈모 회전을 뺀 축)마다 배율이 걸린다. 기본값(1, 1 1 1)은 항등이다.
     */
    class ScaleModifier final : public MeshModifier
    {
    public:
        ScaleModifier()
            : MeshModifier()
            , _uniformParam{
                  addParam( MeshModifierParamDef{ "Uniform", MeshModifierParamKind::Float, kSignedFactorRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Scale applied to all axes (1 = no change)" ) )
        },
            _axisScaleParam{ addParam( MeshModifierParamDef{ "Axis Scale", MeshModifierParamKind::Vector3, kSignedFactorRange, float3{ 1.0f, 1.0f, 1.0f } }.withLayout( nullptr, "Extra scale per modifier-space axis (1 1 1 = no change)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Scales the mesh around the gizmo center, uniformly and per axis."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyScale( MeshModifier::toFreePoint( point._position ), getFloat( _uniformParam ),
                                                                                          MeshModifier::toFreePoint( getVector3( _axisScaleParam ) ) ) );
        }

    private:
        uint32 _uniformParam;
        uint32 _axisScaleParam;
    };

    SW_MESH_MODIFIER( ScaleModifier, "scale", "Scale", "Deform", SW_MODIFIER_SCALE );
} // namespace sw::editor
