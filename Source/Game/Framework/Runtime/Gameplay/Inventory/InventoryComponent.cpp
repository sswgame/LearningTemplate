#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

#include "Core/Base/BuildConfig.h"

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
        setCanEverTick( build::kShipping == false );
    }

    InventoryComponent::~InventoryComponent() = default;

    GameStateInitResult InventoryComponent::initialize( const ItemCatalog& itemCatalog, const InventoryDesc& settings )
    {
        if ( _restore.isOpen() )
            return GameStateInitResult::AlreadyInitialized; // 앞 디렉터가 연 가방을 다시 비우지 않는다
        if ( ConfigRangeUtil::acceptRanges( settings, "InventoryComponent" ) == false )
            return GameStateInitResult::Refused;
        if ( _inventory.initialize( itemCatalog, settings._slotCount ) == false )
            return GameStateInitResult::Refused;
        _catalog.bindLive( itemCatalog );
        _slotCount = settings._slotCount;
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
        {
            const bool bOpened = _inventory.initialize( catalog, _slotCount );
            SW_ASSERT( bOpened ); // 처음 열 때 받아들인 슬롯 수다
        } );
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
        const bool bNothingToWrite = io.isWriting() && ( _restore.writeHeldBytes( io ) || _restore.isOpen() == false );
        if ( bNothingToWrite )
            return; // 들고 있던 바이트를 썼거나 아직 열지 않았다(빈 판을 실으면 다음 열기가 새 판 대신 복원이 되어 시작값을 건너뛴다)
        io.reflected( *this );
        io.end();
    }

    ItemGrantResult InventoryComponent::ItemReceiverPort::receiveItem( const hashed_string& item, int32 count )
    {
        // 열리기 전 가방은 슬롯이 없어 자리가 없다.
        return grantToBag( &getPortOwner<InventoryComponent>( *this, offsetof( InventoryComponent, _itemReceiverPort ) )._inventory, item, count );
    }

    ItemGrantResult InventoryComponent::ItemReceiverPort::receiveStack( const InventorySlot& stack )
    {
        return grantStackToBag( &getPortOwner<InventoryComponent>( *this, offsetof( InventoryComponent, _itemReceiverPort ) )._inventory, stack );
    }
} // namespace sw
