/**
 * @file RopeLineComponent.h
 * @brief 팽팽한 로프 하나의 그림입니다. 도르래 · 윈치의 로프와 로프 이동(스윙 · 당겨 붙기)의 로프가 이것 하나를 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class RopeLineComponent
     * @brief 로프를 그릴 메시 오브젝트(길이 · 굵기 1 인 상자)에 답니다. 부모가 도르래 관절이면 바퀴 점에서 `_loadIndex` 짐까지, 부모가 캐릭터면 손에서 고정점까지 늘입니다.
     * @details 로프가 없으면(짐 없음 · 로프 방식 아님) 메시를 숨깁니다. 상태가 없고 지금 자리에서 곧바로 나옵니다.
     *          shortcut: 곧은 막대 하나다(팽팽한 로프만 그린다). 처짐 · 지형에 감기가 필요하면 VFX 띠나 케이블 시뮬로 올린다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Rope Line", Tooltip = "Stretches this object's mesh along the parent's rope (pulley joint or character swing)" )
    class SW_GAME_API RopeLineComponent : public Component
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostPhysics;

        explicit RopeLineComponent( GameObject& owner );
        ~RopeLineComponent() override = default;

        void onTick( TickContext& context ) override;

        /** @brief 길이 1(Z 축) · 굵기 1 인 메시를 @p from 에서 @p to 까지 @p thickness 굵기로 놓는 월드 변환입니다. */
        static float4x4 makeLineTransform( const float3& from, const float3& to, float32 thickness );

        /** @brief 지금 그리는 로프의 길이(m)입니다. 로프가 없으면 0 입니다. */
        float32 getLength() const { return _length; }

    private:
        /** @brief 지금 로프의 두 끝으로 메시를 늘입니다(게임 스레드). */
        void place();
        /** @brief 부모가 내는 로프의 두 끝입니다. 로프가 없으면 false 입니다. */
        [[nodiscard]] bool tryFindEnds( float3& outFrom, float3& outTo ) const;

    private:
        PROPERTY( Category = "Rope Line", DisplayName = "Thickness", Units = m, Min = 0.001 )
        float32 _thickness{ 0.05f };
        PROPERTY( Category = "Rope Line", DisplayName = "Load Index", Tooltip = "Pulley only: 0 = load A, 1 = load B" )
        uint32 _loadIndex{ 0 };
        PROPERTY( Transient, ReadOnly, Watch = "Rope.Length", Tooltip = "Length of the drawn rope in m" )
        float32 _length{ 0.0f };
    };
} // namespace sw
