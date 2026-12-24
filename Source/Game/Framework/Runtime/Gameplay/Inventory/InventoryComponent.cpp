#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Pawn/PawnComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 가방을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentRegistrar<InventoryComponent> s_inventoryStateRegistration{ "InventoryComponent" };
    } // namespace

    InventoryComponent::InventoryComponent( GameObject& owner )
        : Component{ owner }
        , _catalog{}
        , _restore{}
        , _slotCount{ 0 }
    {
    }

    InventoryComponent::~InventoryComponent() = default;

    InventoryComponent* InventoryComponent::findForUser( const GameObject& user )
    {
        InventoryComponent* pOwn = user.getComponent<InventoryComponent>();
        if ( pOwn != nullptr )
            return pOwn;
        const GameObjectManager* pManager    = user.getManager();
        const GameObject*        pController = pManager != nullptr ? PawnComponent::findControllerObject( *pManager, user ) : nullptr;
        return pController != nullptr ? pController->getComponent<InventoryComponent>() : nullptr;
    }

    DestroyUndo InventoryComponent::makeTakeBack( const InventorySlot& stack )
    {
        return IItemCollector::makeBagTakeBack( getOwner().getHandle(), stack, []( GameObject& bagObject, const hashed_string& itemID, int32 count )
        {
            InventoryComponent* const pBag = bagObject.getComponent<InventoryComponent>();
            return pBag != nullptr && pBag->isOpen() && pBag->requireInventory().consumeItem( itemID, count );
        } );
    }

    bool InventoryComponent::payFromUser( const GameObject& user, const hashed_string& itemID, int32 count )
    {
        if ( count <= 0 )
            return true;
        InventoryComponent* const pBag = findForUser( user ); // 실제 플레이어의 가방은 조종자에 있다
        return pBag != nullptr && pBag->isOpen() && pBag->requireInventory().consumeItem( itemID, count );
    }

    GameStateInitResult InventoryComponent::initialize( const ItemCatalog& itemCatalog, const InventoryDesc& settings )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized; // 앞 디렉터가 연 가방을 다시 비우지 않는다
        if ( ConfigRangeUtil::acceptRanges( settings, "InventoryComponent" ) == false )
            return GameStateInitResult::Refused;
        _catalog.bindLive( itemCatalog );
        _slotCount = settings._slotCount;
        _inventory.emplace( itemCatalog, _slotCount );
        return _restore.open( *this );
    }

    GameStateInitResult InventoryComponent::initializeLike( const InventoryComponent& leader )
    {
        const ItemCatalog* const pCatalog = leader._catalog.findBound();
        if ( pCatalog == nullptr )
            return GameStateInitResult::Refused;
        InventoryDesc settings;
        settings._slotCount = leader._slotCount;
        return initialize( *pCatalog, settings );
    }

    void InventoryComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        _catalog.deferRelinkWhenStale<&InventoryComponent::relinkCatalog>( context, *this );
    }

    void InventoryComponent::relinkCatalog()
    {
        _restore.relinkCatalog( *this, _catalog, [this]( const ItemCatalog& catalog )
        { _inventory.emplace( catalog, _slotCount ); } );
    }

    optional<Inventory> InventoryComponent::makeInventory() const
    {
        const ItemCatalog* const pBound = _catalog.findBound();
        if ( pBound == nullptr )
            return nullopt;
        return Inventory{ *pBound, _slotCount };
    }

    void InventoryComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _openSlotCount <= 0 )
            return;
        const ItemCatalog* const pItemCatalog = game::findSubsystem<const ItemCatalog>();
        InventoryDesc            settings;
        settings._slotCount = _openSlotCount;
        if ( pItemCatalog == nullptr )
        {
            SW_LOG_ERROR_ID( "InventoryComponent.NoItemCatalog", "InventoryComponent: cannot open %# slot(s) at begin play - gamesettings must declare <RequiredData kind=\"items\">", _openSlotCount );
            return;
        }
        (void)initialize( *pItemCatalog, settings ); // 거절되면 initialize 가 까닭을 남긴다
    }

    void InventoryComponent::serializeState( StateIO& io )
    {
        if ( _restore.writeBeforeOpen( io ) )
            return;
        io.reflected( *this );
        if ( io.valueMade( _inventory, [this]()
        { return makeInventory(); } ) == false )
            return;
        io.end();
    }
} // namespace sw
