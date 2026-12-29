/**
 * @file OnlineShopDevCommands.cpp
 * @brief Hub 의 온라인 상점 화면을 여는 개발 명령(`hub.online.shop`)입니다. 화면은 공용 상점 화면(`ShopScreen`), 공급자는 흐름이 든 경제 키트 공급자(`EconomyShopPurchaseProvider`)다.
 * @details 클라이언트 개발 전용 소스다(Client/Dev/ — 전용 서버와 배포 구성은 짓지 않는다). 같은 화면을 오프라인 시연(Empty `InventoryShopDemoComponent`)은 가게 공급자로 연다. 공급자만 갈아 끼운다.
 *          시나리오: `dev/game/automation/shooter_3d/shooter_3d_online_shop.scenario.xml`.
 */
#include "pch.h"

#include "Dev/Engine/System/Console/DevCommandRegistrySubsystem.h"

#include "Engine/UI/UISubsystem.h"

#include "Game/Framework/Client/Shop/ShopScreen.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyShopPurchaseProvider.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

namespace sw
{
    namespace
    {
        struct OnlineShopDevCommandsInternal
        {
            /** @brief `hub.online.shop` — 세션의 경제 클라이언트로 상점 화면을 연다. 로그인 뒤에 쓴다(구매는 세션 요청이다). */
            static DevCommandResult runOpenShop( const vector<string>& /*listArgument*/ )
            {
                OnlineSessionSubsystem* pSession = GameInstanceSubsystem::findSubsystem<OnlineSessionSubsystem>();
                HubOnlineFlow*          pFlow    = GameInstanceSubsystem::findSubsystem<HubOnlineFlow>();
                UISubsystem*            pUI      = GameInstanceSubsystem::findSubsystem<UISubsystem>();
                const bool              bHasGame = pSession != nullptr && pFlow != nullptr && pUI != nullptr;
                if ( bHasGame == false )
                    return DevCommandFailure::make( "hub.online.shop: no Hub game instance with UI" );
                EconomyShopPurchaseProvider* pProvider = pFlow->findShopProvider( *pSession );
                if ( pProvider == nullptr )
                    return DevCommandFailure::make( "hub.online.shop: no offer catalog" );
                const DataPath& shopDocument = pSession->getGameSettings()._onlineShopDocument;
                if ( shopDocument.isSet() == false )
                    return DevCommandFailure::make( "hub.online.shop: GameSettings onlineShopDocument is empty" );
                const UIScreenHandle handle = ShopScreen::open( *pUI, shopDocument.get(), *pProvider );
                if ( ( handle != kInvalidUIScreenHandle ) == false )
                    return DevCommandFailure::make( "hub.online.shop: the shop document did not open" );
                return DevCommandReply::ok( "hub.online.shop: opened" );
            }
        };
    } // namespace

    SW_DEV_COMMAND( HubOnlineShop, "hub.online.shop", "hub.online.shop", "Open the online shop screen (economy kit purchases through the session)", &OnlineShopDevCommandsInternal::runOpenShop );
} // namespace sw
