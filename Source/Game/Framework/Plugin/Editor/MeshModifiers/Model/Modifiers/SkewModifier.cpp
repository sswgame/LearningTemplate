/**
 * @file SkewModifier.cpp
 * @brief 주축 위치에 비례해 주축에 수직인 방향으로 미는 모디파이어입니다(전단). 밀림 = 양 · s, s 는 범위 안 비율(범위 아래 0 · 위 1)입니다.
 * @details 방향은 주축을 도는 각(도)이다. 범위 폭이 0 이면 범위 아래 0 · 위 1 로 계단이 된다. 양 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 축 기울임(전단)입니다. */
    class SkewModifier final : public MeshModifier
    {
    public:
        SkewModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Skew", "Sideways shift at the top of the main axis", "m" ) )
        },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamKind::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Direction ).withLayout( "Skew", "Direction of the shift around the main axis", "deg" ) ) },
            _lowerParam{ addParam( MeshModifierParamDef{ "Lower Limit", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::LowerLimit ).withLayout( "Limits", "Start of the skewed range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( MeshModifierParamDef{ "Upper Limit", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::UpperLimit ).withLayout( "Limits", "End of the skewed range along the main axis (1 = top)" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applySkew( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _amountParam ), getFloat( _directionParam ),
                                                                                         getFloat( _lowerParam ), getFloat( _upperParam ), MeshModifier::getAxisLowerBound( context ),
                                                                                         MeshModifier::getAxisLength( context ) ),
                                                axis );
        }

    private:
        uint32 _amountParam;
        uint32 _directionParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( SkewModifier, "skew", "Skew", "Deform" );
} // namespace sw::editor
