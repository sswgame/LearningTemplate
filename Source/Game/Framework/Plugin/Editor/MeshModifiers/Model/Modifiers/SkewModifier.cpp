/**
 * @file SkewModifier.cpp
 * @brief 메시를 기울이는 모디파이어입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 주축 위치에 비례해 주축에 수직인 방향으로 미는 모디파이어입니다(전단). 밀림 = 양 · s, s 는 범위 안 비율(범위 아래 0 · 위 1)입니다.
     * @details 방향은 주축을 도는 각(도)이다. 범위 폭이 0 이면 범위 아래 0 · 위 1 로 계단이 된다. 양 0 이면 항등이다.
     */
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
            _lowerParam{ addParam( makeLimitParam( ModifierRangeKind::LowerLimit, "Start of the skewed range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( makeLimitParam( ModifierRangeKind::UpperLimit, "End of the skewed range along the main axis (1 = top)" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applySkew( context.toAxisPoint( point._position ), getFloat( _amountParam ), getFloat( _directionParam ), getFloat( _lowerParam ),
                                                                                   getFloat( _upperParam ), context.getAxisLowerBound(), context.getAxisLength() ) );
        }

    private:
        uint32 _amountParam;
        uint32 _directionParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( SkewModifier, "skew", "Skew", "Deform", SW_MODIFIER_SKEW );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 주축에서 바깥쪽으로 높이에 비례해 기울이는 모디파이어입니다. 축까지 거리 += tan(각) · (높이 - 상자 아래)입니다.
     * @details 상자 아래 면은 그대로이고 위로 갈수록 원뿔처럼 벌어진다(음수 각은 오므린다). 거리는 0 아래로 내려가지 않는다. 각 0 이면 항등이다.
     */
    class RadialSkewModifier final : public MeshModifier
    {
    public:
        RadialSkewModifier()
            : MeshModifier()
            , _angleParam{
                  addParam( MeshModifierParamDef{ "Angle", MeshModifierParamKind::Float, kSkewAngleRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Outward lean of the sides (0 = no change, negative narrows toward the top)", "deg" ) )
        }
        {
        }

        const utf8* getDescription() const override { return "Flares the mesh outward from the main axis in proportion to height, like a cone."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyRadialSkew( context.toAxisPoint( point._position ), context.getRadialDistance( point._position ), getFloat( _angleParam ),
                                                                                         context.getAxisLowerBound() ) );
        }

    private:
        static constexpr MeshModifierParamRange kSkewAngleRange{ -85.0f, 85.0f }; ///< 90 도면 기울기가 발산한다(deg)

    private:
        uint32 _angleParam;
    };

    SW_MESH_MODIFIER( RadialSkewModifier, "radialskew", "Radial Skew", "Deform", SW_MODIFIER_RADIALSKEW );
} // namespace sw::editor
