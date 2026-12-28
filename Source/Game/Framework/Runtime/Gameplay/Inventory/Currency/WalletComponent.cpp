#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    namespace
    {
        /** @brief 지갑을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentAutoRegister<WalletComponent> s_walletStateRegistration{ "WalletComponent" };
    } // namespace

    WalletComponent::WalletComponent( GameObject& owner )
        : Component{ owner }
        , _restore{}
    {
        (void)_restore.open( *this ); // 카탈로그가 없어 늘 열려 있다 — 들고 있던 바이트가 없으니 새 판이다
    }

    WalletComponent::~WalletComponent() = default;

    void WalletComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return;
        io.reflected( *this );
        io.end();
    }

    WalletComponent* WalletComponent::findForObject( const GameObjectManager* pManager, GameObject& object )
    {
        GameObject* const      pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, object ) : nullptr;
        WalletComponent* const pWallet     = pController != nullptr ? pController->getComponent<WalletComponent>() : nullptr;
        return pWallet != nullptr ? pWallet : object.getComponent<WalletComponent>();
    }

    optional<int64> WalletComponent::findSoleDefaultBalance() const
    {
        // 반사 감시 값은 번호가 가장 작은 지갑을 고른다. 플레이어가 둘이면 그 하나를 조용히 읽지 않게 씬의 열린 지갑을 다시 찾는다.
        const WalletComponent* const pWallet = PlayerComponentUtil::findOpen<WalletComponent>( findManager() );
        if ( pWallet == nullptr )
            return nullopt;
        return pWallet->getWallet().getBalance( pWallet->getCurrency() );
    }
} // namespace sw
