/**
 * @file CurveSculptModifier.cpp
 * @brief 주축에서 떨어진 거리를 곡선 높이로 읽어 법선 방향으로 미는 조각 모디파이어입니다.
 * @details r = 수직 평면 거리 / 상자 수직 반폭(큰 쪽), [0,1] 로 자름. 변위 = 세기 × 곡선(r). 기본 곡선이 0 이라 항등이다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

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
            const uint32 axis    = context._axisIndex;
            const uint32 axisU   = ( axis + 1 ) % 3;
            const uint32 axisV   = ( axis + 2 ) % 3;
            const float3 size    = context._bounds.getSize();
            const float3 center  = context._bounds.getCenter();
            float32      radius  = 0.5f * MathUtil::max( MeshModifier::getComponent( size, axisU ), MeshModifier::getComponent( size, axisV ) );
            radius               = radius > MathUtil::kEpsilon ? radius : 1.0f;
            const float32 coordU = MeshModifier::getComponent( point._position, axisU ) - MeshModifier::getComponent( center, axisU );
            const float32 coordV = MeshModifier::getComponent( point._position, axisV ) - MeshModifier::getComponent( center, axisV );
            const float32 ratio  = MathUtil::saturate( MathUtil::sqrt( coordU * coordU + coordV * coordV ) / radius );
            const float32 height = getFloat( _strengthParam ) * evaluateCurve( _curveParam, ratio );
            return point._position + point._normal * height;
        }

    private:
        uint32 _curveParam;
        uint32 _strengthParam;
    };

    SW_MESH_MODIFIER( CurveSculptModifier, "curvesculpt", "Curve Sculpt", "Curve" );
} // namespace sw::editor
