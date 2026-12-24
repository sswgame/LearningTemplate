/**
 * @file BendModifier.cpp
 * @brief 메시를 휘고 비틀고 마는 모디파이어입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 주축을 따라 휘게 하는 모디파이어입니다. 휘는 방향은 주축을 도는 각으로 정하고, 범위 밖은 끝의 접선을 따라 곧게 이어집니다.
     * @details 반지름 r = L / θ 인 원호에 주축 좌표를 감는다(L = 상자의 주축 길이, θ = 전체 휨 각). 각이 0 이면 항등이다.
     */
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
            _lowerParam{ addParam( makeLimitParam( ModifierRangeKind::LowerLimit, "Start of the bent range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( makeLimitParam( ModifierRangeKind::UpperLimit, "End of the bent range along the main axis (1 = top)" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyBend( context.toAxisPoint( point._position ), getFloat( _angleParam ), getFloat( _directionParam ), getFloat( _lowerParam ),
                                                                                   getFloat( _upperParam ), context.getAxisLowerBound(), context.getAxisLength() ) );
        }

    private:
        uint32 _angleParam;
        uint32 _directionParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( BendModifier, "bend", "Bend", "Deform", SW_MODIFIER_BEND );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 주축을 중심으로 비트는 모디파이어입니다. 회전각 = 각 · (주축 좌표 / 주축 길이)이고 범위 밖은 끝의 각을 그대로 씁니다.
     */
    class TwistModifier final : public MeshModifier
    {
    public:
        TwistModifier()
            : MeshModifier()
            , _angleParam{
                  addParam( MeshModifierParamDef{ "Angle", MeshModifierParamKind::Float, kMultiTurnRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( "Twist", "Total twist angle from bottom to top", "deg" ) )
        },
            _lowerParam{ addParam( makeLimitParam( ModifierRangeKind::LowerLimit, "Start of the twisted range along the main axis (0 = bottom)" ) ) },
            _upperParam{ addParam( makeLimitParam( ModifierRangeKind::UpperLimit, "End of the twisted range along the main axis (1 = top)" ) ) }
        {
        }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyTwist( context.toAxisPoint( point._position ), getFloat( _angleParam ), getFloat( _lowerParam ), getFloat( _upperParam ),
                                                                                    context.getAxisLowerBound(), context.getAxisLength() ) );
        }

    private:
        uint32 _angleParam;
        uint32 _lowerParam;
        uint32 _upperParam;
    };

    SW_MESH_MODIFIER( TwistModifier, "twist", "Twist", "Deform", SW_MODIFIER_TWIST );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 주축의 시작 위치 위쪽을 반경 r 의 원통에 두루마리처럼 말아 올리는 모디파이어입니다. 말리는 길이 = 회전수 · 2πr 이고 그 너머는 끝 접선을 따라 곧게 이어집니다.
     * @details 시작 위치 아래는 그대로다. 말리는 쪽은 주축을 도는 각(도)으로 정한다. 회전수 0 이거나 반경 0 이면 항등이다.
     *          한 바퀴를 넘으면 겹이 같은 원통에 겹친다(두께로 반경을 줄이지 않는다).
     */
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

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyRolled( context.toAxisPoint( point._position ), getFloat( _radiusParam ), getFloat( _startParam ), getFloat( _turnsParam ),
                                                                                     getFloat( _directionParam ), context.getAxisLowerBound(), context.getAxisLength() ) );
        }

    private:
        uint32 _radiusParam;
        uint32 _startParam;
        uint32 _turnsParam;
        uint32 _directionParam;
    };

    SW_MESH_MODIFIER( RolledModifier, "rolled", "Rolled", "Deform", SW_MODIFIER_ROLLED );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 종이를 넘기듯 한쪽 끝부터 원통에 감아 뒤집는 모디파이어입니다.
     * @details 종이 면의 법선 = 주축(기즈모 축), 넘기는 방향 = `Flip Axis`(주축과 같으면 다음 축). u = 넘기는 축 좌표, h = 주축 좌표.
     *          말림선 c = u 최대 - 진행도 · 폭(상자 기준). u ≤ c 인 점은 그대로, 넘어선 점은 호 길이 s = u - c 만큼 반지름 r 원통에 감긴다:
     *          s ≤ π r 이면 θ = s / r, u' = c + (r - h) sin θ, h' = r - (r - h) cos θ; 넘으면 뒤집혀 평평히 눕는다: u' = c - (s - π r), h' = 2r - h.
     *          진행도 0 이면 말림선이 끝이라 항등, 1 이면 종이 전체가 시작선(u 최소)을 넘어 뒤집힌다.
     */
    class PageFlipModifier final : public MeshModifier
    {
    public:
        PageFlipModifier()
            : MeshModifier()
            , _progressParam{
                  addParam( MeshModifierParamDef{ "Progress", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "How far the page is turned; 0 is flat, 1 is fully turned" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Curl Radius", MeshModifierParamKind::Float, kWavelengthRange, float3{ kDefaultCurlRadius, 0.0f, 0.0f } }.withLayout( nullptr, "Radius of the curl roll", "m" ) ) },
            _flipAxisParam{ addParam( MeshModifierParamDef{ "Flip Axis", MeshModifierParamKind::Axis, { 0.0f, 2.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Axis the page turns across" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Curls the mesh like a page being turned."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const uint32                        liftAxis = context._axisIndex;
            const uint32                        flipAxis = shadermath::MeshModifierMath::selectOtherAxis( getAxisIndex( _flipAxisParam ), liftAxis );
            const shadermath::ModifierPagePoint page     = shadermath::MeshModifierMath::applyPageFlip(
                MeshModifier::getComponent( point._position, flipAxis ), MeshModifier::getComponent( point._position, liftAxis ), getFloat( _progressParam ), getFloat( _radiusParam ),
                MeshModifier::getComponent( context._bounds._min, flipAxis ), MeshModifier::getComponent( context._bounds._max, flipAxis ), context._bounds.isValid() );
            float3 result = point._position;
            MeshModifier::setComponent( result, flipAxis, page._coordinate );
            MeshModifier::setComponent( result, liftAxis, page._height );
            return result;
        }

    private:
        static constexpr float32 kDefaultCurlRadius = 0.25f; ///< 마는 반경의 처음 값(m)

    private:
        uint32 _progressParam;
        uint32 _radiusParam;
        uint32 _flipAxisParam;
    };

    SW_MESH_MODIFIER( PageFlipModifier, "pageflip", "Page Flip", "Deform", SW_MODIFIER_PAGEFLIP );
} // namespace sw::editor
