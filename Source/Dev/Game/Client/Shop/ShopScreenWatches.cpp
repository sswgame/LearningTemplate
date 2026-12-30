/**
 * @file ShopScreenWatches.cpp
 * @brief `ShopScreen` 의 자동화 감시 값입니다. 개발 전용 모듈(GameFrameworkDev)이라 배포에는 없다.
 */
#include "pch.h"

#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistry.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/Text/Localization/TextFormatter.h"
#include "Engine/UI/Screen/UIScreenStack.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/Widget/TextWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"

#include "Game/Framework/Client/Shop/ShopScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

#include "Foundation/Reflection/HasStaticType.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        template <typename TName>
        constexpr UnboundPrivateField kShopScreenWatchesField{};
        template <>
        constexpr PrivateField<&ShopScreen::_finishedCount> kShopScreenWatchesField<struct FinishedCount>{};
        template <>
        constexpr PrivateField<&ShopScreen::_lastReceipt> kShopScreenWatchesField<struct LastReceipt>{};
        template <>
        constexpr PrivateField<&ShopScreen::_bBusy> kShopScreenWatchesField<struct Busy>{};

        struct ShopScreenWatchesInternal
        {
            /** @brief 맨 위의 상점 화면입니다(닫는 중 제외). 없으면 @p outValue 에 까닭을 적고 nullptr 입니다. */
            static const ShopScreen* findTopShop( AutomationWatchValue& outValue )
            {
                const UISubsystem* const pUI   = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                const ShopScreen* const  pShop = pUI != nullptr ? pUI->getScreenStack().findTopOpenScreen<ShopScreen>() : nullptr;
                if ( pShop == nullptr )
                    outValue.setText( "no shop screen is open" );
                return pShop;
            }

            /** @brief 감시 값 `Shop.PurchaseCount` 입니다. 열린 상점 화면에서 끝난 구매 수(성공 · 실패 모두)입니다. */
            [[nodiscard]] static bool tryGetPurchaseCount( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const ShopScreen* pShop = findTopShop( outValue );
                if ( pShop == nullptr )
                    return false;
                outValue.setNumber( kShopScreenWatchesField<FinishedCount>.read( *pShop ) );
                return true;
            }

            /** @brief 감시 값 `Shop.LastStatus` 입니다. 마지막 구매 결과 이름(`ShopPurchaseStatus`)이고, 아직 없으면 `none` 입니다. */
            [[nodiscard]] static bool tryGetLastStatus( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const ShopScreen* pShop = findTopShop( outValue );
                if ( pShop == nullptr )
                    return false;
                if ( kShopScreenWatchesField<FinishedCount>.read( *pShop ) == 0 )
                    outValue.setText( "none" );
                else
                    outValue.setEnum( kShopScreenWatchesField<LastReceipt>.read( *pShop )._status );
                return true;
            }

            /** @brief 감시 값 `Shop.Busy` 입니다. 구매 확인 · 답을 기다리는 동안 1 입니다. */
            [[nodiscard]] static bool tryGetBusy( const AutomationWatchQuery& /*query*/, AutomationWatchValue& outValue )
            {
                const ShopScreen* pShop = findTopShop( outValue );
                if ( pShop == nullptr )
                    return false;
                outValue.setNumber( kShopScreenWatchesField<Busy>.read( *pShop ) );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_QUERY_WATCH( shopPurchaseCount, "Shop.PurchaseCount", "Finished purchases (succeeded or failed) of the open shop screen", &ShopScreenWatchesInternal::tryGetPurchaseCount, false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( shopLastStatus, "Shop.LastStatus", "Status name of the last purchase of the open shop screen (ShopPurchaseStatus); none before the first", &ShopScreenWatchesInternal::tryGetLastStatus,
                               false, false, Simulation );
    SW_AUTOMATION_QUERY_WATCH( shopBusy, "Shop.Busy", "1 while the open shop screen waits for a purchase confirmation or answer", &ShopScreenWatchesInternal::tryGetBusy, false, false, Simulation );
} // namespace sw
