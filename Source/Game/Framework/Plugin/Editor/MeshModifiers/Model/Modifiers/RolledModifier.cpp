/**
 * @file RolledModifier.cpp
 * @brief 주축의 시작 위치 위쪽을 반경 r 의 원통에 두루마리처럼 말아 올리는 모디파이어입니다. 말리는 길이 = 회전수 · 2πr 이고 그 너머는 끝 접선을 따라 곧게 이어집니다.
 * @details 시작 위치 아래는 그대로다. 말리는 쪽은 주축을 도는 각(도)으로 정한다. 회전수 0 이거나 반경 0 이면 항등이다.
 *          한 바퀴를 넘으면 겹이 같은 원통에 겹친다(두께로 반경을 줄이지 않는다).
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 두루마리 말기입니다. */
    class RolledModifier final : public MeshModifier
    {
    public:
        RolledModifier()
            : MeshModifier()
            , _radiusParam{
                  addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }
                                .withRange( ModifierRangeKind::Radius )
                                .withLayout( "Roll", "Radius of the roll cylinder (0 = no change)", "m" ) )
        },
            _startParam{ addParam( MeshModifierParamDef{ "Start", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Roll", "Where rolling begins along the main axis (0 = bottom, 1 = top)" ) ) },
            _turnsParam{ addParam( MeshModifierParamDef{ "Turns", MeshModifierParamKind::Float, kFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Roll", "Number of full turns rolled up (0 = no change)" ) ) },
            _directionParam{ addParam( MeshModifierParamDef{ "Direction", MeshModifierParamKind::Float, kDirectionRange, float3{ 0.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Direction ).withLayout( "Roll", "Side the mesh rolls toward, around the main axis", "deg" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Rolls the mesh up around a cylinder like a scroll, starting at a point along the main axis."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32 axis = context._axisIndex;
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applyRolled( MeshModifier::toAxisPoint( point._position, axis ), getFloat( _radiusParam ), getFloat( _startParam ),
                                                                                           getFloat( _turnsParam ), getFloat( _directionParam ), MeshModifier::getAxisLowerBound( context ),
                                                                                           MeshModifier::getAxisLength( context ) ),
                                                axis );
        }

    private:
        uint32 _radiusParam;
        uint32 _startParam;
        uint32 _turnsParam;
        uint32 _directionParam;
    };

    SW_MESH_MODIFIER( RolledModifier, "rolled", "Rolled", "Deform" );
} // namespace sw::editor
