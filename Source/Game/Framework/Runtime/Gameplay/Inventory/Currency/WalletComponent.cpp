#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/Currency/WalletComponent.h"

#include "Engine/World/Object/Component/ComponentStateCodec.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"

#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    /** @brief 지갑을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
    SW_COMPONENT_STATE_CODEC( WalletComponent )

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

    WalletComponent* WalletComponent::findForObject( const GameObjectManager* pManager, const GameObject& object )
    {
        GameObject* const pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, object ) : nullptr;
        WalletComponent*  pWallet     = pController != nullptr ? pController->getComponent<WalletComponent>() : nullptr;
        if ( pWallet == nullptr )
            pWallet = object.getComponent<WalletComponent>();
        if ( pWallet != nullptr )
            return pWallet;
        // 조종자(퀘스트 보상의 주인)에 지갑이 없으면 쥔 폰의 것이다 — 가방(`IItemCollector::findBagObject`)과 같은 길
        const GameObject* const pPawnObject = PawnComponent::findPawnObject( object );
        return pPawnObject != nullptr ? pPawnObject->getComponent<WalletComponent>() : nullptr;
    }
} // namespace sw
