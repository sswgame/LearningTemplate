/**
 * @file RadialSkewModifier.cpp
 * @brief 주축에서 바깥쪽으로 높이에 비례해 기울이는 모디파이어입니다. 축까지 거리 += tan(각) · (높이 - 상자 아래)입니다.
 * @details 상자 아래 면은 그대로이고 위로 갈수록 원뿔처럼 벌어진다(음수 각은 오므린다). 거리는 0 아래로 내려가지 않는다. 각 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 방사형 기울임입니다. */
    class RadialSkewModifier final : public MeshModifier
    {
    public:
        RadialSkewModifier()
            : MeshModifier()
            , _angleParam{
                  addParam( MeshModifierParamDef{ "Angle", MeshModifierParamKind::Float, { -85.0f, 85.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Outward lean of the sides (0 = no change, negative narrows toward the top)", "deg" ) )
        }
        {
        }

        const utf8* getDescription() const override { return "Flares the mesh outward from the main axis in proportion to height, like a cone."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis   = context._axisIndex;
            float3       radial = point._position;
            MeshModifier::setComponent( radial, axis, 0.0f );
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyRadialSkew( MeshModifier::toAxisPoint( point._position, axis ), radial.getLength(), getFloat( _angleParam ),
                                                                                               MeshModifier::getAxisLowerBound( context ) ),
                                                axis );
        }

    private:
        uint32 _angleParam;
    };

    SW_MESH_MODIFIER( RadialSkewModifier, "radialskew", "Radial Skew", "Deform" );
} // namespace sw::editor
