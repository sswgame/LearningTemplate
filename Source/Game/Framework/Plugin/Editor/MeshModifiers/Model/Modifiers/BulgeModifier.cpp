/**
 * @file BulgeModifier.cpp
 * @brief 국소 영역을 부풀리는 모디파이어입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 주축을 따라 범위 가운데를 볼록하게 키우는 모디파이어입니다. 단면 배율 = 1 + 양 · (1 - |2s - 1|^곡률), s 는 범위 안 비율입니다.
     * @details 범위 밖과 범위 양 끝은 배율 1 이라 이음매가 없다. 양이 0 이거나 범위 폭이 0 이면 항등이다.
     */
    class BulgeModifier final : public MeshModifier
    {
    public:
        BulgeModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kGrowthRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Shape", "Extra cross-section scale at the middle of the range (0 = no change, negative pinches)" ) )
        },
            _curvatureParam{ addParam( MeshModifierParamDef{ "Curvature", MeshModifierParamKind::Float, kExponentRange, float3{ 2.0f, 0.0f, 0.0f } }.withLayout( "Shape", "Sharpness of the bulge profile (higher = flatter top)" ) ) },
            _lowerParam{ addParam( makeLimitParam( ModifierRangeKind::LowerLimit, "Start of the bulged range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( makeLimitParam( ModifierRangeKind::UpperLimit, "End of the bulged range along the main axis (1 = top)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Bulges the mesh outward around the middle of a range along the main axis."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyBulge( context.toAxisPoint( point._position ), getFloat( _amountParam ), getFloat( _curvatureParam ), getFloat( _lowerParam ),
                                                                                    getFloat( _upperParam ), context.getAxisLowerBound(), context.getAxisLength() ) );
        }

    private:
        uint32 _amountParam;
        uint32 _curvatureParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( BulgeModifier, "bulge", "Bulge", "Deform", SW_MODIFIER_BULGE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 한 점 둘레를 구 모양으로 부풀리는 모디파이어입니다. 반경 안의 정점을 중심에서 멀어지는 쪽으로 세기 · (1 - (d / r)²)² 만큼 밉니다.
     * @details 세기가 0 이거나 반경이 0 이면 항등이다. 중심과 겹친 정점은 방향이 없어 그대로 둔다.
     */
    class BubbleModifier final : public MeshModifier
    {
    public:
        BubbleModifier()
            : MeshModifier()
            , _strengthParam{
                  addParam( MeshModifierParamDef{ "Strength", MeshModifierParamKind::Float, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Bubble", "Push along the normal; negative pulls in", "m" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( "Bubble", "Radius of the affected sphere", "m" ) ) },
            _centerParam{ addParam( MeshModifierParamDef{ "Center", MeshModifierParamKind::Vector3, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Center ).withLayout( "Bubble", "Center of the bubble in modifier space", "m" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            const float3& center = getVector3( _centerParam );
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyBubble( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( center ),
                                                                                           ( point._position - center ).getLength(), getFloat( _strengthParam ), getFloat( _radiusParam ) ) );
        }

    private:
        uint32 _strengthParam;
        uint32 _radiusParam;
        uint32 _centerParam;
    };

    SW_MESH_MODIFIER( BubbleModifier, "bubble", "Bubble", "Deform", SW_MODIFIER_BUBBLE );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 주축 방향으로 국소 혹을 솟게 하는 모디파이어입니다. 높이 · exp(-(d / 반경)²), d 는 주축에 수직인 평면에서 중심까지 거리입니다.
     * @details 높이가 0 이거나 반경이 0 이면 항등이다. 중심의 주축 성분은 쓰지 않는다.
     */
    class HumpModifier final : public MeshModifier
    {
    public:
        HumpModifier()
            : MeshModifier()
            , _heightParam{
                  addParam( MeshModifierParamDef{ "Height", MeshModifierParamKind::Float, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Hump", "Hump height; negative makes a dent", "m" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( "Hump", "Radius of the hump", "m" ) ) },
            _centerParam{ addParam( MeshModifierParamDef{ "Center", MeshModifierParamKind::Vector3, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Center ).withLayout( "Hump", "Center of the hump in modifier space", "m" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const float32 distance = context.getRadialDistance( point._position - getVector3( _centerParam ) );
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyHump( context.toAxisPoint( point._position ), distance, getFloat( _heightParam ), getFloat( _radiusParam ) ) );
        }

    private:
        uint32 _heightParam;
        uint32 _radiusParam;
        uint32 _centerParam;
    };

    SW_MESH_MODIFIER( HumpModifier, "hump", "Hump", "Deform", SW_MODIFIER_HUMP );
} // namespace sw::editor
