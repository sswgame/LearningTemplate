/**
 * @file CollisionDeformModifier.cpp
 * @brief 정적 충돌 도형(구 · 상자 · 평면) 목록 안으로 파고든 정점을 도형 겉면 밖으로 밀어내는 모디파이어입니다.
 * @details 실행 중 물리 충돌체를 따라가는 대신, 에디터 베이크용으로 도형을 매개변수 목록에 적는다. 도형은 모디파이어 공간(기즈모 기준) 좌표다.
 *          항목 하나 = 종류(0 구 · 1 상자 · 2 평면) · 중심 xyz · 크기 xyz(구는 x 가 반지름, 상자는 반 크기, 평면은 법선 방향).
 *          `Margin` 만큼 겉면을 부풀려 그 밖으로 밀고, `Softness` 는 밀어내는 양을 줄인다(0 = 겉면까지, 1 = 거의 그대로).
 *          목록이 비면 항등이다. 도형은 목록 순서대로 한 번씩 건다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    namespace
    {
        constexpr uint32 kCollisionDeformStride = 7;
    } // namespace

    /** @brief 정적 충돌 도형으로 정점을 밀어냅니다. */
    class CollisionDeformModifier final : public MeshModifier
    {
    public:
        /** @brief Colliders 표의 열 — 종류 · 중심 xyz · 크기 xyz(stride 7). */
        static constexpr MeshModifierListColumn kArrColumn[] = {
            { "Type", MeshModifierListColumnKind::Combo, "Sphere\0Box\0Plane\0" },
            { "Center", MeshModifierListColumnKind::Vector3 },
            { "Size", MeshModifierListColumnKind::Vector3 },
        };

        CollisionDeformModifier()
            : MeshModifier()
            , _collidersParam{
                  addParam( MeshModifierParamDef{ "Colliders", MeshModifierParamKind::NumberList, kPositionRange, float3{ 0.0f, 0.0f, 0.0f },
                                                 kCollisionDeformStride,
                                                 "type(0 sphere 1 box 2 plane) cx cy cz sx sy sz" }
                                .withColumns( kArrColumn )
                                .withLayout( "Colliders", "Static collider shapes in modifier space (sphere uses size x as radius)" ) )
        },
            _marginParam{ addParam( MeshModifierParamDef{ "Margin", MeshModifierParamKind::Float, kFactorRange, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Response", "Extra distance kept outside each collider surface", "m" ) ) },
            _softnessParam{ addParam( MeshModifierParamDef{ "Softness", MeshModifierParamKind::Float, { 0.0f, 1.0f }, float3{ 0.0f, 0.0f, 0.0f } }.withLayout( "Response", "Reduces the push-out (0 = to the surface, 1 = almost none)" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Pushes vertices inside static sphere, box or plane colliders back out to the surface."; }

        bool supportsGPU() const override { return true; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            (void)context;
            const vector<float32>& listNumber = getNumberList( _collidersParam );
            using shadermath::MeshModifierMath;
            using shadermath::ModifierAxisPoint;
            const size_t      count    = listNumber.size() / kCollisionDeformStride;
            const float32     margin   = getFloat( _marginParam );
            const float32     keep     = MathUtil::saturate( 1.0f - getFloat( _softnessParam ) );
            ModifierAxisPoint position = toAxisPoint( point._position, 0 );
            for ( size_t index = 0; index < count; ++index )
            {
                const float32*          pItem = listNumber.data() + index * kCollisionDeformStride;
                const int32             kind  = MathUtil::clamp( MathUtil::roundToInt<int32>( pItem[0] ), 0, 2 );
                const float3            center{ pItem[1], pItem[2], pItem[3] };
                const float3            size{ pItem[4], pItem[5], pItem[6] };
                const float3            current    = fromAxisPoint( position, 0 );
                const ModifierAxisPoint centerAxis = toAxisPoint( center, 0 );
                ModifierAxisPoint       target     = position;
                if ( kind == 0 )
                {
                    // 거리 · 단위 방향은 벡터 형식이 언어마다 달라 따로 재고, 밀어내는 식만 공유한다
                    const float3 offset = current - center;
                    target              = MeshModifierMath::pushOutOfSphere( position, centerAxis, toAxisPoint( offset.normalizeOr( float3::UnitY, MathUtil::kEpsilon ), 0 ),
                                                                             offset.getLength(), MathUtil::abs( size._x ) + margin );
                }
                else if ( kind == 1 )
                {
                    const float3 halfSize{ MathUtil::abs( size._x ) + margin, MathUtil::abs( size._y ) + margin, MathUtil::abs( size._z ) + margin };
                    target = MeshModifierMath::pushOutOfBox( position, centerAxis, toAxisPoint( halfSize, 0 ) );
                }
                else
                {
                    const float3 normal = size.normalizeOr( float3::UnitY, MathUtil::kEpsilon );
                    target              = MeshModifierMath::pushOutOfPlane( position, toAxisPoint( normal, 0 ), ( current - center ).dot( normal ), margin );
                }
                position = MeshModifierMath::blendCollision( position, target, keep );
            }
            return fromAxisPoint( position, 0 );
        }

    private:
        uint32 _collidersParam;
        uint32 _marginParam;
        uint32 _softnessParam;
    };

    SW_MESH_MODIFIER( CollisionDeformModifier, "collisiondeform", "Collision Deform", "Data" );
} // namespace sw::editor
