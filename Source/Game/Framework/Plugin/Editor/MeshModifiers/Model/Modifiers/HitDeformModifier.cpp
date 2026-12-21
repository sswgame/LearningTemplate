/**
 * @file HitDeformModifier.cpp
 * @brief 충돌점 목록(위치 · 방향 · 반경 · 세기 · 감쇠)마다 반경 안 정점을 충돌 방향으로 찌그러뜨리는 모디파이어입니다.
 * @details 실행 중 충돌 이벤트를 받아 쌓는 대신, 베이크용으로 충돌점을 매개변수 목록에 적는다(정적 충돌 적용). 좌표는 모디파이어 공간이다.
 *          항목 하나 = 위치 xyz · 방향 xyz · 반경 · 세기 · 감쇠. 이동 = 방향(단위) × 세기 × (1 - d / 반경)^감쇠지수, 감쇠지수 = 1 + 감쇠.
 *          목록이 비거나 세기가 0 이면 항등이다.
 */
#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifier.h"
#include "Game/Framework/Plugin/Editor/MeshModifiers/Model/Stack/MeshModifierRegistry.h"

#include "mesh_modifier_math.hlsli" // 점 변형 식(GPU mesh_modifier.hlsli 와 한 벌)

namespace sw::editor
{
    /** @brief 충돌점으로 찌그러뜨립니다. */
    class HitDeformModifier final : public MeshModifier
    {
    public:
        /** @brief Hits 표의 열 — 위치 xyz · 방향 xyz · 반경 · 세기 · 감쇠(원소 9 개). */
        static constexpr MeshModifierListColumn kArrColumn[] = {
            { "Position", MeshModifierListColumnKind::Vector3},
            {"Direction", MeshModifierListColumnKind::Vector3},
            {   "Radius",   MeshModifierListColumnKind::Float},
            { "Strength",   MeshModifierListColumnKind::Float},
            {  "Falloff",   MeshModifierListColumnKind::Float},
        };
        static constexpr uint32 kStride = MeshModifierListColumn::computeStride( kArrColumn );

        HitDeformModifier()
            : MeshModifier()
            , _hitsParam{
                  addParam( MeshModifierParamDef{ "Hits", MeshModifierParamKind::NumberList, kPositionRange, float3{ 0.0f, 0.0f, 0.0f }, kStride,
                                                 "x y z dirX dirY dirZ radius strength falloff" }
                                .withColumns( kArrColumn )
                                .withLayout( "Hits", "Static hit points in modifier space that dent nearby vertices" ) )
        },
            _scaleParam{ addParam( MeshModifierParamDef{ "Scale", MeshModifierParamKind::Float, kFactorRange, float3{ 1.0f, 0.0f, 0.0f } }.withLayout( "Response", "Multiplier applied to every hit strength" ) ) }
        {
        }

        const utf8* getDescription() const override { return "Dents vertices within each hit radius along the hit direction (static hit list for baking)."; }

        float3 deformPoint( const MeshModifierPoint& point, const MeshModifierContext& context ) const override
        {
            (void)context;
            const vector<float32>&        listNumber = getNumberList( _hitsParam );
            const size_t                  count      = listNumber.size() / kStride;
            const float32                 scale      = getFloat( _scaleParam );
            shadermath::ModifierAxisPoint offset     = shadermath::MeshModifierMath::makeAxisPoint( 0.0f, 0.0f, 0.0f );
            for ( size_t index = 0; index < count; ++index )
            {
                const float32* pItem = listNumber.data() + index * kStride;
                const float3   center{ pItem[0], pItem[1], pItem[2] };
                const float3   direction = ( float3{ pItem[3], pItem[4], pItem[5] } ).normalizeOr( float3{ 0.0f, -1.0f, 0.0f }, MathUtil::kEpsilon );
                // 거리 · 단위 방향은 벡터 형식이 언어마다 달라 따로 재고, 감쇠 식만 공유한다
                offset = shadermath::MeshModifierMath::addHitOffset( offset, MeshModifier::toFreePoint( direction ), ( point._position - center ).getLength(), pItem[6], pItem[7], pItem[8] );
            }
            return MeshModifier::fromFreePoint( shadermath::MeshModifierMath::addScaled( MeshModifier::toFreePoint( point._position ), offset, scale ) );
        }

    private:
        uint32 _hitsParam;
        uint32 _scaleParam;
    };

    SW_MESH_MODIFIER( HitDeformModifier, "hitdeform", "Hit Deform", "Data", SW_MODIFIER_HITDEFORM );
} // namespace sw::editor
