/**
 * @file BezierAttractorModifier.cpp
 * @brief 3차 베지어 곡선(제어점 넷, 모디파이어 공간)으로 반경 안의 정점을 끌어당기는 모디파이어입니다.
 * @details 곡선을 kModifierBezierSegmentCount 개 선분으로 나눠 가장 가까운 점 q 를 찾고, 거리 d 가 반경보다 작으면
 *          w = 세기 × (1 - d / 반경)^감쇠 만큼 q 쪽으로 섞는다. 세기 기본값 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 베지어 끌개입니다. */
    class BezierAttractorModifier final : public MeshModifier
    {
    public:
        BezierAttractorModifier()
            : MeshModifier()
            , _point0Param{
                  addParam( MeshModifierParamDef{ "Point 0", MeshModifierParamKind::Vector3, kPositionRange, float3{ 0.0f, -1.0f, 0.0f } }
                                .withLayout( "Curve", "Start point of the Bezier curve" ) )
        },
            _point1Param{ addParam( MeshModifierParamDef{ "Point 1", MeshModifierParamKind::Vector3, kPositionRange, float3{ 1.0f, -0.33f, 0.0f } }.withLayout( "Curve", "First control point of the Bezier curve" ) ) },
            _point2Param{ addParam( MeshModifierParamDef{ "Point 2", MeshModifierParamKind::Vector3, kPositionRange, float3{ -1.0f, 0.33f, 0.0f } }.withLayout( "Curve", "Second control point of the Bezier curve" ) ) },
            _point3Param{ addParam( MeshModifierParamDef{ "Point 3", MeshModifierParamKind::Vector3, kPositionRange, float3{ 0.0f, 1.0f, 0.0f } }.withLayout( "Curve", "End point of the Bezier curve" ) ) },
            _strengthParam{ addParam( MeshModifierParamDef{ "Strength", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Attraction", "How far points are pulled toward the curve (1 = onto it)" ) ) },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kWavelengthRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( "Attraction", "Distance from the curve within which points are attracted", "m" ) ) },
            _falloffParam{ addParam( MeshModifierParamDef{ "Falloff", MeshModifierParamKind::Float, { 0.01f, 10.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Attraction", "Exponent shaping how the pull fades with distance" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pulls points within a radius toward a cubic Bezier curve."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            const shadermath::ModifierAxisPoint position = MeshModifier::toAxisPoint( point._position, 0 );
            const shadermath::ModifierAxisPoint closest  = shadermath::MeshModifierMath::findClosestOnBezier(
                position, MeshModifier::toAxisPoint( getVector3( _point0Param ), 0 ), MeshModifier::toAxisPoint( getVector3( _point1Param ), 0 ),
                MeshModifier::toAxisPoint( getVector3( _point2Param ), 0 ), MeshModifier::toAxisPoint( getVector3( _point3Param ), 0 ) );
            const float32 distance = ( MeshModifier::fromAxisPoint( closest, 0 ) - point._position ).getLength();
            return MeshModifier::fromAxisPoint(
                shadermath::MeshModifierMath::applyAttractor( position, closest, distance, getFloat( _strengthParam ), getFloat( _radiusParam ), getFloat( _falloffParam ) ), 0 );
        }

    private:
        uint32 _point0Param;
        uint32 _point1Param;
        uint32 _point2Param;
        uint32 _point3Param;
        uint32 _strengthParam;
        uint32 _radiusParam;
        uint32 _falloffParam;
    };

    SW_MESH_MODIFIER( BezierAttractorModifier, "bezierattractor", "Bezier Attractor", "Curve" );
} // namespace sw::editor
