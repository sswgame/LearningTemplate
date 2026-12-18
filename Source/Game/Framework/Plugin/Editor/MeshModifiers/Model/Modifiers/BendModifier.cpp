/**
 * @file BendModifier.cpp
 * @brief 주축을 따라 휘게 하는 모디파이어입니다. 휘는 방향은 주축을 도는 각으로 정하고, 범위 밖은 끝의 접선을 따라 곧게 이어집니다.
 * @details 반지름 r = L / θ 인 원호에 주축 좌표를 감는다(L = 상자의 주축 길이, θ = 전체 휨 각). 각이 0 이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 주축 휘기입니다. */
    class BendModifier final : public MeshModifier
    {
    public:
        BendModifier()
            : MeshModifier()
            , _angleParam{
                  addParam( MeshModifierParamDef{ "Angle", MeshModifierParamKind::Float, { -1080.0f, 1080.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Bend", "Total bend angle along the main axis", "deg" ) )
        },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamKind::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Direction ).withLayout( "Bend", "Direction the bend leans toward, around the main axis", "deg" ) ) },
            _lowerParam{ addParam( MeshModifierParamDef{ "Lower Limit", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::LowerLimit ).withLayout( "Limits", "Start of the bent range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( MeshModifierParamDef{ "Upper Limit", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::UpperLimit ).withLayout( "Limits", "End of the bent range along the main axis (1 = top)" ) ) }
        {
        }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyBend( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _angleParam ), getFloat( _directionParam ),
                                                                                         getFloat( _lowerParam ), getFloat( _upperParam ), MeshModifier::getAxisLowerBound( context ),
                                                                                         MeshModifier::getAxisLength( context ) ),
                                                axis );
        }

    private:
        uint32 _angleParam;
        uint32 _directionParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( BendModifier, "bend", "Bend", "Deform" );
} // namespace sw::editor
