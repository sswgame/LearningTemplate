/**
 * @file QuadraticDeformModifier.cpp
 * @brief 축마다 2 차식으로 위치를 바꾸는 단순 변형입니다. 성분 k 마다 p_k += A_k + B_k · p_k + C_k · p_k² 입니다.
 * @details p 는 모디파이어 공간 좌표(기즈모 중심이 원점)다. 세 성분은 서로 독립이다. 계수가 모두 0(기본값)이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "shared/mesh/mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 축별 2 차식 변형입니다. */
    class QuadraticDeformModifier final : public MeshModifier
    {
    public:
        QuadraticDeformModifier()
            : MeshModifier()
            , _offsetParam{
                  addParam( MeshModifierParamDef{ "Offset", MeshModifierParamType::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Constant term per axis (0 = no change)", "m" ) )
        },
            _linearParam{ addParam( MeshModifierParamDef{ "Linear", MeshModifierParamType::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Linear term per axis, multiplies the coordinate (0 = no change)" ) ) },
            _quadraticParam{ addParam( MeshModifierParamDef{ "Quadratic", MeshModifierParamType::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Quadratic term per axis, multiplies the squared coordinate (0 = no change)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Offsets each axis with a simple quadratic of its own coordinate."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::applySimpleMod( MeshModifier::toFreePoint( point._position ), MeshModifier::toFreePoint( getVector3( _offsetParam ) ),
                                                                                              MeshModifier::toFreePoint( getVector3( _linearParam ) ),
                                                                                              MeshModifier::toFreePoint( getVector3( _quadraticParam ) ) ) );
        }

    private:
        uint32 _offsetParam;
        uint32 _linearParam;
        uint32 _quadraticParam;
    };

    SW_GAME_MESH_MODIFIER( QuadraticDeformModifier, "simplemod", "Simple Mod", "Deform", SW_MODIFIER_SIMPLE_MOD );
} // namespace sw::editor
