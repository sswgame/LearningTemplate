/**
 * @file SimpleModModifier.cpp
 * @brief 축마다 2 차식으로 위치를 바꾸는 단순 변형입니다. 성분 k 마다 p_k += A_k + B_k · p_k + C_k · p_k² 입니다.
 * @details p 는 모디파이어 공간 좌표(기즈모 중심이 원점)다. 세 성분은 서로 독립이다. 계수가 모두 0(기본값)이면 항등이다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 축별 2 차식 변형입니다. */
    class SimpleModModifier final : public MeshModifier
    {
    public:
        SimpleModModifier()
            : MeshModifier()
            , _offsetParam{
                  addParam( MeshModifierParamDef{ "Offset", MeshModifierParamKind::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Constant term per axis (0 = no change)", "m" ) )
        },
            _linearParam{ addParam( MeshModifierParamDef{ "Linear", MeshModifierParamKind::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Linear term per axis, multiplies the coordinate (0 = no change)" ) ) },
            _quadraticParam{ addParam( MeshModifierParamDef{ "Quadratic", MeshModifierParamKind::Vector3, kSignedFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( nullptr, "Quadratic term per axis, multiplies the squared coordinate (0 = no change)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Offsets each axis with a simple quadratic of its own coordinate."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& ) const override
        {
            return MeshModifier::fromAxisPoint( shadermath::MeshModifierMath::applySimpleMod( MeshModifier::toAxisPoint( point._position, 0 ), MeshModifier::toAxisPoint( getVector3( _offsetParam ), 0 ),
                                                                                              MeshModifier::toAxisPoint( getVector3( _linearParam ), 0 ),
                                                                                              MeshModifier::toAxisPoint( getVector3( _quadraticParam ), 0 ) ),
                                                0 );
        }

    private:
        uint32 _offsetParam;
        uint32 _linearParam;
        uint32 _quadraticParam;
    };

    SW_MESH_MODIFIER( SimpleModModifier, "simplemod", "Simple Mod", "Deform" );
} // namespace sw::editor
