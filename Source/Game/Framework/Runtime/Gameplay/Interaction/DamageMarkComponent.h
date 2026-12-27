/**
 * @file DamageMarkComponent.h
 * @brief 파손 · 흔적이 게임 시간 동안 남는 컴포넌트입니다(깨진 창 · 그을음. GTA · 레드 데드 2 의 흔적).
 * @details 남은 시간(`_hoursLeft`) 하나가 정본입니다. 같은 오브젝트에 `GoodsDisplayComponent` 가 있으면 흔적이 남은 동안 `broken_<n>`, 아니면 `intact_<n>` 메시를 보입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObject;

    /**
     * @class DamageMarkComponent
     * @brief 흔적을 남기고 게임 시간이 지나면 되돌립니다. 게임 스레드의 틱 밖에서 부릅니다.
     */
    REFLECT( Category = "Gameplay", DisplayName = "Trace", Tooltip = "Damage or a mark that stays for some game hours" )
    class SW_GAME_API DamageMarkComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( DamageMarkComponent );

        explicit DamageMarkComponent( GameObject& owner );
        ~DamageMarkComponent() override = default;

        /** @brief 지금 상태의 메시를 보입니다. */
        void onBeginPlay() override;
        /** @brief 되살린 상태의 메시를 다시 보입니다(진열은 저장하지 않는다). */
        void onStateApplied( bool bRestored ) override;

        /** @brief 흔적을 남깁니다(남은 시간을 처음부터 다시 셉니다). */
        void leaveMark();
        /** @brief 게임 시간 @p hours 를 보냅니다. 남은 시간이 다 되면 흔적이 사라집니다. */
        void advanceHours( float32 hours );
        bool isActive() const { return _hoursLeft > 0.0f; }

    private:
        /** @brief 같은 오브젝트의 진열(`GoodsDisplayComponent`)에 지금 상태를 넣습니다. */
        void showState();

    private:
        PROPERTY( Category = "Gameplay", DisplayName = "Lifetime Hours", Min = 0.1, Tooltip = "Game hours the trace stays" )
        float32 _lifetimeHours{ 12.0f };
        PROPERTY( RuntimeState, Watch = "Trace.Hours", Tooltip = "Game hours left of the trace on target (0 = none)" )
        float32 _hoursLeft{ 0.0f };
    };
} // namespace sw
