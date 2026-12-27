#include "pch.h"

#include "Game/Samples/Hub/Online/HubServerBagComponent.h"

#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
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
            static EconomyClient* findLoadedEconomy()
            {
                OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
                const AccountClient* const    pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                if ( pAccount == nullptr || pAccount->isLoggedIn() == false )
                    return nullptr;
                EconomyClient* const pEconomy = pSession->find<EconomyClient>();
                return pEconomy != nullptr && pEconomy->getMonthPaid().has_value() ? pEconomy : nullptr;
            }

            /** @brief 가방에서 닳은 만큼을 경제 클라이언트에 쌓고 원장 상태를 비춥니다. 순서가 바뀌면 방금 닳은 내구도가 되살아난다. */
            static void mirrorBag( EconomyClient& economy, Inventory& bag, Equipment* pEquipment )
            {
                for ( const InventoryServerWear& wear : bag.takeServerWear() )
                {
                    economy.reportWear( wear._instanceID, wear._wear );
                }
                (void)economy.applyLedgerEquipment( bag, pEquipment );
            }
        };
    } // namespace

    HubServerBagComponent::HubServerBagComponent( GameObject& owner )
        : Component{ owner }
        , _wearReport{}
        , _mirroredRevision{ 0 }
        , _mirroredBagRevision{ 0 }
    {
        setCanEverTick( true );
    }

    HubServerBagComponent::~HubServerBagComponent() = default;

    void HubServerBagComponent::onTick( TickContext& context )
    {
        (void)_wearReport.update( context.getDeltaTime() );
        // 가방은 형제 컴포넌트가 쓰는 것이라 틱 뒤에 만진다
        context.deferPostTickOnComponent( *this, []( HubServerBagComponent& self, GameObjectManager& )
        {
            self.mirror();
            self.reportWear();
        } );
    }

    void HubServerBagComponent::onEndPlay()
    {
        EconomyClient* const pEconomy = HubServerBagComponentInternal::findLoadedEconomy();
        if ( pEconomy != nullptr )
            (void)pEconomy->flushWear();
        Component::onEndPlay();
    }

    void HubServerBagComponent::reportWear()
    {
        if ( _wearReport.isActive() )
            return;
        EconomyClient* const pEconomy = HubServerBagComponentInternal::findLoadedEconomy();
        if ( pEconomy != nullptr && pEconomy->flushWear() )
            _wearReport.start( _wearReportInterval );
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
        EconomyClient* const   pEconomy = HubServerBagComponentInternal::findLoadedEconomy();
        const Inventory* const pBag     = findBag();
        if ( pEconomy == nullptr || pBag == nullptr )
            return;
        if ( pEconomy->getRevision() == _mirroredRevision && pBag->getRevision() == _mirroredBagRevision )
            return;
        // 가방에 못 넣은 개체는 원장에 남아 있다 — 자리가 나면 가방 판이 바뀌어 다시 넣는다
        CharacterEquipmentComponent* const pCharacter = getOwner().getComponent<CharacterEquipmentComponent>();
        if ( pCharacter == nullptr )
        {
            HubServerBagComponentInternal::mirrorBag( *pEconomy, getOwner().getComponent<InventoryComponent>()->requireInventory(), nullptr ); // `findBag` 이 열린 가방임을 봤다
        }
        else
        {
            const bool bMirrored = pCharacter->mirrorServerItems( [pEconomy]( Inventory& bag, Equipment& equipment )
            { HubServerBagComponentInternal::mirrorBag( *pEconomy, bag, &equipment ); } );
            if ( bMirrored == false )
                return;
        }
        _mirroredRevision    = pEconomy->getRevision();
        _mirroredBagRevision = pBag->getRevision();
    }
} // namespace sw
