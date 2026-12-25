#include "pch.h"

#include "Game/Samples/Hub/Online/HubServerBagComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"

namespace sw
{
    namespace
    {
        struct HubServerBagComponentInternal
        {
            /** @brief 로그인해 지갑까지 받은 경제 클라이언트입니다. 아니면 nullptr 입니다 — 빈 캐시를 비추면 저장해 둔 서버 장비가 사라진다. */
            static const EconomyClient* findLoadedEconomy()
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                if ( pAccount == nullptr || pAccount->isLoggedIn() == false )
                    return nullptr;
                const EconomyClient* const pEconomy = pSession->find<EconomyClient>();
                return pEconomy != nullptr && pEconomy->getMonthPaid().has_value() ? pEconomy : nullptr;
            }
        };
    } // namespace

    HubServerBagComponent::HubServerBagComponent( GameObject& owner )
        : Component{ owner }
        , _mirroredRevision{ 0 }
        , _mirroredBagRevision{ 0 }
    {
        setCanEverTick( true );
    }

    HubServerBagComponent::~HubServerBagComponent() = default;

    void HubServerBagComponent::onTick( TickContext& context )
    {
        // 가방은 형제 컴포넌트가 쓰는 것이라 틱 뒤에 만진다
        context.deferPostTickOnComponent( *this, []( HubServerBagComponent& self, GameObjectManager& )
        { self.mirror(); } );
    }

    const Inventory* HubServerBagComponent::findBag() const
    {
        const CharacterEquipmentComponent* const pCharacter = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pCharacter != nullptr )
            return pCharacter->isStarted() ? &pCharacter->requireBag() : nullptr;
        const InventoryComponent* const pInventory = getOwner().getComponent<InventoryComponent>();
        return pInventory != nullptr && pInventory->isOpen() ? &pInventory->requireInventory() : nullptr;
    }

    int32 HubServerBagComponent::countServerItems( const hashed_string& itemID ) const
    {
        const Inventory* const pBag = findBag();
        if ( pBag == nullptr )
            return 0;
        int32 count = 0;
        for ( int32 slot = 0; slot < pBag->getSlotCount(); ++slot )
        {
            const InventorySlot& held = pBag->getSlot( slot );
            count += held.isServerItem() && held._itemID == itemID ? 1 : 0;
        }
        return count;
    }

    void HubServerBagComponent::mirror()
    {
        const EconomyClient* const pEconomy = HubServerBagComponentInternal::findLoadedEconomy();
        const Inventory* const     pBag     = findBag();
        if ( pEconomy == nullptr || pBag == nullptr )
            return;
        if ( pEconomy->getRevision() == _mirroredRevision && pBag->getRevision() == _mirroredBagRevision )
            return;
        // 가방에 못 넣은 개체는 원장에 남아 있다 — 자리가 나면 가방 판이 바뀌어 다시 넣는다
        CharacterEquipmentComponent* const pCharacter = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pCharacter == nullptr )
        {
            (void)pEconomy->applyLedgerEquipment( getOwner().getComponent<InventoryComponent>()->requireInventory(), nullptr ); // `findBag` 이 열린 가방임을 봤다
        }
        else
        {
            const bool bMirrored = pCharacter->mirrorServerItems( [pEconomy]( Inventory& bag, Equipment& equipment )
            { (void)pEconomy->applyLedgerEquipment( bag, &equipment ); } );
            if ( bMirrored == false )
                return;
        }
        _mirroredRevision    = pEconomy->getRevision();
        _mirroredBagRevision = pBag->getRevision();
    }
} // namespace sw
