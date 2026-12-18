/**
 * @file CurveDeformModifier.cpp
 * @brief 주축 위 위치를 곡선 두 개(변위 · 단면 배율)로 읽어 정점을 옮기는 모디파이어입니다.
 * @details t = 주축 비율(상자 아래 0 · 위 1, [0,1] 로 자름). 주축에 수직인 두 성분 (u, v) 를 배율 곡선(t) 로 키우고,
 *          수직 평면 안의 방향(방향 각)으로 양 × 변위 곡선(t) 만큼 민다. 기본 변위 곡선 0 · 배율 곡선 1 이면 항등이다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 곡선 변형입니다. */
    class CurveDeformModifier final : public MeshModifier
    {
    public:
        CurveDeformModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withLayout( "Deform", "Overall strength of the curve displacement" ) )
        },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamKind::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Direction ).withLayout( "Deform", "Direction of the displacement, around the main axis", "deg" ) ) },
            _displaceCurveParam{ addParam( MeshModifierParamDef{ "Displace Curve", MeshModifierParamKind::Curve, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Curves", "Sideways displacement along the main axis (0 = bottom, 1 = top)" ) ) },
            _scaleCurveParam{ addParam( MeshModifierParamDef{ "Scale Curve", MeshModifierParamKind::Curve, kFactorRange, float3{ 1.0f, 1.0f, 0.0f } }.withLayout( "Curves", "Cross-section scale along the main axis (0 = bottom, 1 = top)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Displaces and scales the mesh cross-section along its main axis using curves."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32  axis     = context._axisIndex;
            const float32 fraction = MathUtil::saturate( MeshModifier::getAxisFraction( point._position, context ) );
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyCurveDeform( MeshModifier::toAxisPoint( point._position, axis ), evaluateCurve( _scaleCurveParam, fraction ),
                                                                                                getFloat( _amountParam ) * evaluateCurve( _displaceCurveParam, fraction ),
                                                                                                getFloat( _directionParam ) ),
                                                axis );
        }

    private:
        uint32 _amountParam;
        uint32 _directionParam;
        uint32 _displaceCurveParam;
        uint32 _scaleCurveParam;
    };

    SW_MESH_MODIFIER( CurveDeformModifier, "curvedeform", "Curve Deform", "Curve" );
} // namespace sw::editor
