/**
 * @file CurveSculptModifier.cpp
 * @brief 주축에서 떨어진 거리를 곡선 높이로 읽어 법선 방향으로 미는 조각 모디파이어입니다.
 * @details r = 수직 평면 거리 / 상자 수직 반폭(큰 쪽), [0,1] 로 자름. 변위 = 세기 × 곡선(r). 기본 곡선이 0 이라 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 곡선 조각입니다. */
    class CurveSculptModifier final : public MeshModifier
    {
    public:
        CurveSculptModifier()
            : MeshModifier()
            , _curveParam{
                  addParam( MeshModifierParamDef{ "Curve", MeshModifierParamKind::Curve, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Sculpt", "Push height by distance from the main axis (0 = axis, 1 = bounds edge)" ) )
        },
            _strengthParam{ addParam( MeshModifierParamDef{ "Strength", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Sculpt", "Multiplier applied to the curve height" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pushes points along their normals by a curve of their distance from the main axis."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32                        axis   = context._axisIndex;
            const shadermath::ModifierAxisPoint size   = MeshModifier::toAxisPoint( context._bounds.getSize(), axis );
            const shadermath::ModifierAxisPoint offset = MeshModifier::toAxisPoint( point._position - context._bounds.getCenter(), axis );
            const float32                       ratio  = shadermath::MeshModifierMath::computeSculptRatio( offset._u, offset._v, size._u, size._v );
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::addScaled( MeshModifier::toAxisPoint( point._position, axis ), MeshModifier::toAxisPoint( point._normal, axis ),
                                                                                         getFloat( _strengthParam ) * evaluateCurve( _curveParam, ratio ) ),
                                                axis );
        }

    private:
        uint32 _curveParam;
        uint32 _strengthParam;
    };

    SW_MESH_MODIFIER( CurveSculptModifier, "curvesculpt", "Curve Sculpt", "Curve" );
} // namespace sw::editor
