/**
 * @file SpherifyModifier.cpp
 * @brief 메시를 기본 도형(구 · 원기둥)에 맞춰 감싸는 모디파이어입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /**
     * @brief 정점을 상자 중심의 구면 쪽으로 비율만큼 끌어당기는 모디파이어입니다. 구 반경은 상자의 가장 긴 변의 절반입니다.
     * @details 비율 0 이면 항등이다. 상자가 무효이거나 반경이 0 이면 항등이다. 중심과 겹친 정점은 그대로 둔다.
     */
    class SpherifyModifier final : public MeshModifier
    {
    public:
        SpherifyModifier()
            : MeshModifier()
            , _percentParam{
                  addParam( MeshModifierParamDef{ "Percent", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Blend toward the sphere surface (0 = no change, 1 = fully spherical)" ) )
        }
        {
        }

        const utf8* getDescription() const override { return "Pulls vertices toward a sphere sized from the mesh bounds."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            const float3  size   = context._bounds.getSize();
            const float3  center = context._bounds.getCenter();
            const float32 radius = shadermath::MeshModifierMath::computeSpherifyRadius( size._x, size._y, size._z );
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applySpherify( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( center ),
                                                                                             ( point._position - center ).getLength(), getFloat( _percentParam ), radius,
                                                                                             context._bounds.isValid() ) );
        }

    private:
        uint32 _percentParam;
    };

    SW_MESH_MODIFIER( SpherifyModifier, "spherify", "Spherify", "Deform", SW_MODIFIER_SPHERIFY );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 정점을 주축 중심의 원통면(반경 고정) 쪽으로 비율만큼 끌어당기는 모디파이어입니다. 주축 좌표는 그대로입니다.
     * @details 비율 0 이면 항등, 1 이면 모든 정점이 원통면 위에 놓인다. 축 위의 정점은 방향이 없어 그대로 둔다.
     */
    class CylindrifyModifier final : public MeshModifier
    {
    public:
        CylindrifyModifier()
            : MeshModifier()
            , _percentParam{
                  addParam( MeshModifierParamDef{ "Percent", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Blend toward the cylinder surface (0 = no change, 1 = fully on the cylinder)" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( nullptr, "Radius of the target cylinder", "m" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pulls vertices toward a cylinder around the main axis."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            return context.fromAxisPoint( shadermath::MeshModifierMath::applyRadius( context.toAxisPoint( point._position ), context.getRadialDistance( point._position ), getFloat( _percentParam ),
                                                                                     getFloat( _radiusParam ), true ) );
        }

    private:
        uint32 _percentParam;
        uint32 _radiusParam;
    };

    SW_MESH_MODIFIER( CylindrifyModifier, "cylindrify", "Cylindrify", "Deform", SW_MODIFIER_CYLINDRIFY );
} // namespace sw::editor

namespace sw::editor
{
    /**
     * @brief 정점을 기즈모 중심의 고정 반경 구면 쪽으로 비율만큼 끌어당기는 모디파이어입니다.
     * @details Spherify 는 반경을 메시 상자에서 정하지만 Globe 는 사용자가 준 반경을 쓴다. 비율 0 이면 항등이다. 중심의 정점은 그대로 둔다.
     */
    class GlobeModifier final : public MeshModifier
    {
    public:
        GlobeModifier()
            : MeshModifier()
            , _percentParam{
                  addParam( MeshModifierParamDef{ "Percent", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Blend toward the sphere surface (0 = no change, 1 = fully on the sphere)" ) )
        },
            _radiusParam{ addParam( MeshModifierParamDef{ "Radius", MeshModifierParamKind::Float, kAmountRange, float3{ 1.0f, 0.0f, 0.0f } }.withRange( ModifierRangeKind::Radius ).withLayout( nullptr, "Radius of the target sphere", "m" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pulls vertices toward a sphere of fixed radius around the gizmo center."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applyRadius( MeshModifier::toFreePoint( point._position ), point._position.getLength(), getFloat( _percentParam ),
                                                                                           getFloat( _radiusParam ), false ) );
        }

    private:
        uint32 _percentParam;
        uint32 _radiusParam;
    };

    SW_MESH_MODIFIER( GlobeModifier, "globe", "Globe", "Deform", SW_MODIFIER_GLOBE );
} // namespace sw::editor
