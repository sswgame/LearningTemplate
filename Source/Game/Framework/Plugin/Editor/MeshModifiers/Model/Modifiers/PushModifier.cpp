/**
 * @file PushModifier.cpp
 * @brief 법선 방향으로 밀어내는(Inflate) 모디파이어입니다. 음수는 안으로 줄입니다. 양이 0 이면 항등입니다.
 */
#include "pch.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 법선 밀기입니다. */
    class PushModifier final : public MeshModifier
    {
    public:
        PushModifier()
            : MeshModifier()
            , _amountParam{
                  addParam( MeshModifierParamDef{ "Amount", MeshModifierParamKind::Float, kSignedAmountRange, float3{ 0.0f, 0.0f, 0.0f } }
                                .withLayout( nullptr, "Distance along the normal (0 = no change, negative shrinks)", "m" ) )
        }
        {
        }

        const utf8* getDescription() const override { return "Pushes vertices along their normals to inflate or shrink the mesh."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            (void)context;
            return MeshModifier::fromAxisPoint(
                shadermath::MeshModifierMath::addScaled( MeshModifier::toAxisPoint( point._position, 0 ), MeshModifier::toAxisPoint( point._normal, 0 ), getFloat( _amountParam ) ), 0 );
        }

    private:
        uint32 _amountParam;
    };

    SW_MESH_MODIFIER( PushModifier, "push", "Push", "Surface" );
} // namespace sw::editor
