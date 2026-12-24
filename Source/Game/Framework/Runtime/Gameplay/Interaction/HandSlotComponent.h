/**
 * @file HandSlotComponent.h
 * @brief 손전등과 무기 중 하나만 드는 손입니다(둠 3). 든 쪽 오브젝트만 켭니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class HandSlotComponent
     * @brief `_flashlight` 와 `_weapon` 오브젝트를 번갈아 켭니다. 꺼 둔 쪽은 틱하지 않아 전지도 닳지 않고 쏘지도 못합니다.
     */
    REFLECT( Category = "Interaction", DisplayName = "Hand Slot", Tooltip = "Holds either the flashlight or the weapon, never both" )
    class SW_GAME_API HandSlotComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit HandSlotComponent( GameObject& owner );
        ~HandSlotComponent() override = default;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 손전등과 무기를 바꿔 듭니다. 게임 스레드, 틱 밖. */
        FUNCTION( DevCommand = "hands.swap", Tooltip = "Swap between flashlight and weapon" )
        void swap();
        FUNCTION( Watch = "Hands.Flashlight", Tooltip = "1 while the target holds the flashlight, 0 while it holds the weapon" )
        bool isHoldingFlashlight() const { return _bFlashlight; }

    private:
        /** @brief 든 쪽만 켭니다. */
        void apply();

    private:
        PROPERTY( Category = "Hand Slot", DisplayName = "Flashlight" )
        GameObjectHandle _flashlight{};
        PROPERTY( Category = "Hand Slot", DisplayName = "Weapon" )
        GameObjectHandle _weapon{};
        PROPERTY( Category = "Input", DisplayName = "Swap Button" )
        hashed_string _swapButton{};
        PROPERTY( RuntimeState, Category = "Hand Slot", DisplayName = "Holding Flashlight", Tooltip = "Runtime" )
        bool _bFlashlight{ false }; // NOLINT(sw-bool-flag): 리플렉션 칸이라 주소를 쓴다
        PROPERTY( Transient )
        optional<int32> _swapIndex;
    };
} // namespace sw
