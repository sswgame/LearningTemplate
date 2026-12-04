/**
 * @file InventoryScreenWatches.cpp
 * @brief 인벤토리 화면(`InventoryScreen`)의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/Automation/AutomationWatchRegistry.h"

#include "Engine/Input/Map/InputMap.h"
#include "Engine/Localization/LocalizedText.h"
#include "Engine/Object/Component/SceneComponent.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/UI/Menu/QuantityDialogScreen.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widgets/ButtonWidget.h"
#include "Engine/UI/Widgets/TextWidget.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Client/Inventory/InventorySlotWidget.h"
#include "Game/Framework/Runtime/Foundation/GameData/StatBlock.h"
#include "Game/Framework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/PickupComponent.h"

#include "Foundation/Reflection/HasStaticType.h"
#include "Foundation/Reflection/TypeRegistry.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct InventoryScreenWatchInternal
        {
            static const InventoryScreen* findTopInventory( AutomationWatchValue& outValue )
            {
                const UISubsystem* pUI = game::findSubsystem<UISubsystem>();
                if ( pUI != nullptr )
                {
                    const vector<unique_ptr<UIScreen>>& listScreen = pUI->getScreens();
                    for ( auto iter = listScreen.rbegin(); iter != listScreen.rend(); ++iter )
                    {
                        const InventoryScreen* pScreen = castTo<InventoryScreen>( iter->get() );
                        if ( pScreen != nullptr && pScreen->isClosing() == false )
                            return pScreen;
                    }
                }
                outValue.setText( "no inventory screen is open" );
                return nullptr;
            }

            /** @brief 감시 값 `Inventory.HeldSlot` — 집은 칸 번호(없으면 -1)입니다. */
            [[nodiscard]] static bool tryGetHeldSlot( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pScreen->getHeldSlot() ) );
                return true;
            }

            /** @brief 감시 값 `Inventory.MenuSlot` — 동작 메뉴가 열린 칸 번호(닫혔으면 -1)입니다. */
            [[nodiscard]] static bool tryGetMenuSlot( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pScreen->getMenuSlot() ) );
                return true;
            }

            /** @brief 감시 값 `Inventory.LastResult` — 마지막 명령 결과 이름(`InventoryCommandResult`)이고, 명령 전이면 `none` 입니다. */
            [[nodiscard]] static bool tryGetLastResult( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                if ( pScreen->getCommandCount().get() == 0 )
                    outValue.setText( "none" );
                else
                    outValue.setEnum( pScreen->getLastResult() );
                return true;
            }

            /** @brief 감시 값 `Inventory.CommandCount` — 화면이 낸 명령 수입니다(성공 · 실패 모두). */
            [[nodiscard]] static bool tryGetCommandCount( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setNumber( static_cast<float64>( pScreen->getCommandCount().get() ) );
                return true;
            }

            /** @brief 감시 값 `Inventory.Filter` — 거르는 분류이고, 모두면 `all` 입니다. */
            [[nodiscard]] static bool tryGetFilter( const AutomationWatchQuery& query, AutomationWatchValue& outValue )
            {
                (void)query;
                const InventoryScreen* pScreen = findTopInventory( outValue );
                if ( pScreen == nullptr )
                    return false;
                outValue.setText( pScreen->getFilter().empty() ? "all" : pScreen->getFilter().c_str() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( inventoryHeldSlot, "Inventory.HeldSlot", "Bag slot the open inventory screen holds (picked, waiting for a place); -1 without one",
                               &InventoryScreenWatchInternal::tryGetHeldSlot, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryMenuSlot, "Inventory.MenuSlot", "Bag slot whose action menu the open inventory screen shows; -1 when closed", &InventoryScreenWatchInternal::tryGetMenuSlot, false,
                               false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryLastResult, "Inventory.LastResult", "Result name of the last command of the open inventory screen (InventoryCommandResult); none before the first",
                               &InventoryScreenWatchInternal::tryGetLastResult, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryCommandCount, "Inventory.CommandCount", "Commands the open inventory screen ran (succeeded or failed)", &InventoryScreenWatchInternal::tryGetCommandCount, false,
                               false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( inventoryFilter, "Inventory.Filter", "Item category the open inventory screen filters by; all when none", &InventoryScreenWatchInternal::tryGetFilter, false, false, Simulation );
} // namespace sw
