/**
 * @file InventoryScreenWatches.cpp
 * @brief 인벤토리 화면(`InventoryScreen`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Menu/QuantityDialogScreen.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kInventoryScreenWatchesField{};
        template <>
        constexpr PrivateField<&InventoryScreen::_heldSlot> kInventoryScreenWatchesField<struct HeldIndex>{};
        template <>
        constexpr PrivateField<&InventoryScreen::_menuSlot> kInventoryScreenWatchesField<struct MenuIndex>{};
        template <>
        constexpr PrivateField<&InventoryScreen::_lastResult> kInventoryScreenWatchesField<struct LastResult>{};
        template <>
        constexpr PrivateField<&InventoryScreen::_commandCount> kInventoryScreenWatchesField<struct CommandCount>{};
        template <>
        constexpr PrivateField<&InventoryScreen::_filter> kInventoryScreenWatchesField<struct Filter>{};

        struct InventoryScreenWatchesInternal
        {
            static const InventoryScreen* findTopInventory( AutomationWatchValue& outValue )
            {
                const UISubsystem* const     pUI     = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                const InventoryScreen* const pScreen = pUI != nullptr ? pUI->getScreenStack().findTopOpenScreen<InventoryScreen>() : nullptr;
                if ( pScreen == nullptr )
                    outValue.setText( "no inventory screen is open" );
                return pScreen;
            }

            /** @brief 감시 값 `Inventory.HeldSlot` — 집은 칸 번호(없으면 -1)입니다. */
            [[nodiscard]] static bool tryGetHeldSlot( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setNumber( kInventoryScreenWatchesField<HeldIndex>.read( *pScreen ) );
                return true;
            }

            /** @brief 감시 값 `Inventory.MenuSlot` — 동작 메뉴가 열린 칸 번호(닫혔으면 -1)입니다. */
            [[nodiscard]] static bool tryGetMenuSlot( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setNumber( kInventoryScreenWatchesField<MenuIndex>.read( *pScreen ) );
                return true;
            }

            /** @brief 감시 값 `Inventory.LastResult` — 마지막 명령 결과 이름(`InventoryCommandResult`)이고, 명령 전이면 `none` 입니다. */
            [[nodiscard]] static bool tryGetLastResult( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                if ( kInventoryScreenWatchesField<CommandCount>.read( *pScreen ).get() == 0 )
                    outValue.setText( "none" );
                else
                    outValue.setEnum( kInventoryScreenWatchesField<LastResult>.read( *pScreen ) );
                return true;
            }

            /** @brief 감시 값 `Inventory.Filter` — 거르는 분류이고, 모두면 `all` 입니다. */
            [[nodiscard]] static bool tryGetFilter( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setText( kInventoryScreenWatchesField<Filter>.read( *pScreen ).empty() ? "all" : kInventoryScreenWatchesField<Filter>.read( *pScreen ).c_str() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( inventoryHeldSlot, "Inventory.HeldSlot", "Bag slot the open inventory screen holds (picked, waiting for a place); -1 without one",
                               &InventoryScreenWatchesInternal::tryGetHeldSlot, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryMenuSlot, "Inventory.MenuSlot", "Bag slot whose action menu the open inventory screen shows; -1 when closed", &InventoryScreenWatchesInternal::tryGetMenuSlot, false,
                               false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryLastResult, "Inventory.LastResult", "Result name of the last command of the open inventory screen (InventoryCommandResult); none before the first",
                               &InventoryScreenWatchesInternal::tryGetLastResult, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryFilter, "Inventory.Filter", "Item category the open inventory screen filters by; all when none", &InventoryScreenWatchesInternal::tryGetFilter, false, false, Simulation );
} // namespace sw
