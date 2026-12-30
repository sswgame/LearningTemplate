#include "pch.h"

#include "Dev/Tools/Reflection/Interface/DevEntryExtension.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Game/Framework/Kits/Genre/Strategy/LaneBattle/Client/LaneBattleViewComponent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kLaneBattleViewField{};
        template <>
        constexpr PrivateField<&LaneBattleViewComponent::_aimSlot> kLaneBattleViewField<struct AimSlot>{};
        template <>
        constexpr PrivateField<&LaneBattleViewComponent::_bCursorAim> kLaneBattleViewField<struct CursorAim>{};
        template <>
        constexpr PrivateField<&LaneBattleViewComponent::_bPreviewShown> kLaneBattleViewField<struct PreviewShown>{};
        template <>
        constexpr PrivateField<&LaneBattleViewComponent::_bShopOpen> kLaneBattleViewField<struct ShopOpen>{};
        template <>
        constexpr PrivateField<&LaneBattleViewComponent::_shopItem> kLaneBattleViewField<struct ShopItem>{};
        template <>
        constexpr PrivateField<&GameModeViewComponent::_hudViewModel> kLaneBattleViewField<struct HUDViewModel>{};
    } // namespace

    /**
     * @struct LaneBattleViewDevEntries
     * @brief `LaneBattleViewComponent` 의 감시 값 가운데 개발 도구만 부르는 것입니다. 게임도 부르는 것은 그 형식에 있다.
     */
    REFLECT()
    struct LaneBattleViewDevEntries final : DevEntryExtension<LaneBattleViewDevEntries, LaneBattleViewComponent>
    {
        REFLECT_BODY();

        FUNCTION( Watch = "LaneBattle.AimSlot", Tooltip = "Cast slot held for the range preview, -1 while none is held" )
        int32 getAimSlot() const { return kLaneBattleViewField<AimSlot>.read( getTarget() ); }
        FUNCTION( Watch = "LaneBattle.CursorAim", Tooltip = "1 while the aim comes from the pointer" )
        int32 getCursorAim() const { return kLaneBattleViewField<CursorAim>.read( getTarget() ); }
        FUNCTION( Watch = "LaneBattle.Preview", Tooltip = "1 while the range preview is drawn on the preview object" )
        int32 getPreviewShown() const { return kLaneBattleViewField<PreviewShown>.read( getTarget() ); }
        FUNCTION( Watch = "LaneBattle.HUD", Tooltip = "1 once the HUD lines are written" )
        int32 getHUDShown() const { return kLaneBattleViewField<HUDViewModel>.read( getTarget() ) != nullptr ? 1 : 0; }
        FUNCTION( Watch = "LaneBattle.ShopOpen", Tooltip = "1 while the shop screen is open" )
        int32 getShopOpen() const { return kLaneBattleViewField<ShopOpen>.read( getTarget() ); }
        FUNCTION( Watch = "LaneBattle.ShopItem", Tooltip = "Catalog index of the item selected on the shop screen" )
        int32 getShopItem() const { return kLaneBattleViewField<ShopItem>.read( getTarget() ); }
    };
} // namespace sw

#include "LaneBattleViewDevEntries.cpp.gen.inl"
