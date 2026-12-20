#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Object/GameObject/GameObjectManagerResolve.inl"
#include "Engine/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/Object/GameObject/Tick/TickContext.h"

#include "Game/Framework/Runtime/Base/GameData/ConfigRangeUtil.h"
#include "Game/Framework/Runtime/Base/Save/StatefulComponentRegistrar.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"

#include "Foundation/Reflection/TypeFqn.h"

namespace sw
{
    namespace
    {
        /** @brief 가방을 모든 게임의 상태 스냅샷에 싣습니다(게임마다 올리지 않는다 — 형제 `PlayerStateComponent` 와 같다). */
        const StatefulComponentRegistrar<InventoryComponent> s_inventoryStateRegistration{ "InventoryComponent" };
    } // namespace

    InventoryComponent::InventoryComponent()
        : _catalog{}
        , _restore{}
        , _itemReceiverPort{}
        , _slotCount{ 0 }
    {
    }

    InventoryComponent::~InventoryComponent() = default;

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

    void InventoryComponent::onTick( TickContext& context )
    {
        Component::onTick( context );
        if ( _catalog.isStale() )
        {
            context.deferPostTickOnComponent( *this, []( InventoryComponent& bag )
            { bag.relinkCatalog(); } );
        }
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

    ItemGrantResult InventoryComponent::ItemReceiverPort::receiveItem( const hashed_string& item, int32 count )
    {
        // 열리기 전 가방은 없어서 자리가 없다.
        optional<Inventory>& bag = getPortOwner<InventoryComponent>( *this, offsetof( InventoryComponent, _itemReceiverPort ) )._inventory;
        return addItemToBag( bag.has_value() ? &*bag : nullptr, item, count );
    }

    ItemGrantResult InventoryComponent::ItemReceiverPort::receiveStack( const InventorySlot& stack )
    {
        optional<Inventory>& bag = getPortOwner<InventoryComponent>( *this, offsetof( InventoryComponent, _itemReceiverPort ) )._inventory;
        return addStackToBag( bag.has_value() ? &*bag : nullptr, stack );
    }
} // namespace sw
