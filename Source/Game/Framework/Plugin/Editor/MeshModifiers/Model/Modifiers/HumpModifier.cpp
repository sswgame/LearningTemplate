/**
 * @file HumpModifier.cpp
 * @brief 주축 방향으로 국소 혹을 솟게 하는 모디파이어입니다. 높이 · exp(-(d / 반경)²), d 는 주축에 수직인 평면에서 중심까지 거리입니다.
 * @details 높이가 0 이거나 반경이 0 이면 항등이다. 중심의 주축 성분은 쓰지 않는다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 가우시안 혹입니다. */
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
