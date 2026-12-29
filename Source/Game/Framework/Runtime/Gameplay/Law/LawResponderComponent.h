/**
 * @file LawResponderComponent.h
 * @brief 신고가 들어온 곳으로 걸어가는 보안관 · 경찰입니다(GTA · 레드 데드 2 의 마지막 확인 위치 수색).
 * @details 언제 움직이는지는 게임의 법 규칙이 정한다 — 수배가 있을 때만 마지막으로 알려진 자리를 넘기고, 없으면 제자리로 돌아간다. 목격 · 경보가 없으면 자리가 넘어오지 않는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Math/Math.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class LawResponderComponent
     * @brief 자기 오브젝트의 장면 루트를 땅 위에서 곧게 옮깁니다. 게임 스레드의 틱 밖에서 부릅니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Law Responder", Tooltip = "A lawman who walks to the reported incident and back home" )
    class SW_GAME_API LawResponderComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( LawResponderComponent );

        explicit LawResponderComponent( GameObject& owner );
        ~LawResponderComponent() override = default;

        /**
         * @brief @p seconds 만큼 걷습니다. @p incident 가 담당 구역 안이면 그리로 가 `_standOff` 앞에서 멈추고, 비었거나 구역 밖이면 제자리로 돌아갑니다.
         * @details shortcut: 곧게 걷는다(내비 · 충돌 없음). 벽이 있는 곳에 두면 `NavAgentComponent` 로 올린다.
         */
        void advance( const optional<float3>& incident, float32 seconds );

    private:
        friend struct LawResponderComponentTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 높이를 두고 @p from 에서 @p goal 쪽으로 최대 @p maxDistance 옮긴 자리입니다. @p standOff 안이면 그대로입니다. */
        static float3 computeStep( const float3& from, const float3& goal, float32 maxDistance, float32 standOff );

    private:
        PROPERTY( Category = "Law", DisplayName = "Walk Speed", Min = 0.1, Tooltip = "Walking speed toward the incident" )
        float32 _speed{ 3.0f };
        PROPERTY( Category = "Law", DisplayName = "Jurisdiction", Min = 0.0, Tooltip = "Incidents farther than this from home are ignored", Units = m )
        float32 _jurisdiction{ 40.0f };
        PROPERTY( Category = "Law", DisplayName = "Stand Off", Min = 0.0, Tooltip = "Stops this far from the incident", Units = m )
        float32 _standOff{ 3.0f };
        PROPERTY( RuntimeState )
        float3 _home{}; ///< 처음 움직이기 전에 선 자리(절대 자리 — 원점이 옮겨져도 그대로다)
        PROPERTY( RuntimeState )
        uint8 _bHomeTaken{ SW_FALSE };
        PROPERTY( Transient, ReadOnly, Watch = "Law.Responding", Tooltip = "1 while the LawResponderComponent on target is going to an incident" )
        uint8 _bResponding{ SW_FALSE };
    };
} // namespace sw
