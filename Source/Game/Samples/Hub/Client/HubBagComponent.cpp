#include "pch.h"

#include "Game/Samples/Hub/Client/HubBagComponent.h"

#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Client/Inventory/InventoryScreen.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Samples/Hub/Network/HubPawnReplicationComponent.h"

namespace sw
{
    HubBagComponent::HubBagComponent( GameObject& owner )
        : Component{ owner }
        , _screen{}
    {
        setCanEverTick( true );
    }

    HubBagComponent::~HubBagComponent() = default;

    void HubBagComponent::onEndPlay()
    {
        _screen.reset();
        Component::onEndPlay();
    }

    void HubBagComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( findRemoteBag() == nullptr && _screen.isHeld() == false )
            return;
        // 화면을 여는 일은 병렬 틱 밖(틱 뒤)에서 한다.
        context.deferPostTickOnComponent( *this, []( HubBagComponent& component, GameObjectManager& )
        { component.updateBag(); } );
    }

    void HubBagComponent::updateBag()
    {
        if ( findRemoteBag() == nullptr )
        {
            _screen.reset(); // 접속이 끊겼다. 남은 화면의 명령은 갈 곳이 없다
            return;
        }
        const InputSubsystem* const pInput = game::findSubsystem<InputSubsystem>();
        if ( pInput == nullptr )
            return;
        if ( pInput->getInputMap().wasActionTriggered( _openAction ) )
            (void)openInventory();
        if ( pInput->getInputMap().wasActionTriggered( _pickUpAction ) )
            (void)pickUpNearest();
    }

    bool HubBagComponent::openInventory()
    {
        UISubsystem* const                 pUI  = game::findSubsystem<UISubsystem>();
        CharacterEquipmentComponent* const pBag = findRemoteBag();
        const bool                         bCan = pUI != nullptr && pBag != nullptr;
        if ( bCan == false || isInventoryOpen() )
            return false;
        _screen = UIOwnedScreen( *pUI, InventoryScreen::open( *pUI, _inventoryDocument.path(), *pBag ) );
        return _screen.isHeld();
    }

    bool HubBagComponent::pickUpNearest()
    {
        CharacterEquipmentComponent* const       pBag   = findRemoteBag();
        const HubPawnReplicationComponent* const pPawns = getOwner().getComponent<HubPawnReplicationComponent>();
        const string* const                      pName  = pBag != nullptr && pPawns != nullptr ? pPawns->findNearestPickupName() : nullptr;
        if ( pName == nullptr )
            return false;
        (void)pBag->pickUpItem( *pName ); // 답은 서버가 보내 화면의 상태 줄과 가방에 적힌다
        return true;
    }

    CharacterEquipmentComponent* HubBagComponent::findRemoteBag() const
    {
        CharacterEquipmentComponent* const pBag = getOwner().getComponent<CharacterEquipmentComponent>();
        return pBag != nullptr && pBag->isStarted() && pBag->isRemote() ? pBag : nullptr;
    }
} // namespace sw
