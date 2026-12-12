#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/CraftingDemoComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Scene/SceneSubsystem.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Character/Control/ControlSystem.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/IItemReceiver.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct CraftingDemoComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "FDCR" };
        };
    } // namespace

    CraftingDemoComponent::CraftingDemoComponent()
        : _pRecipes{}
        , _crafter{}
        , _commandReceiverPort{}
    {
    }

    CraftingDemoComponent::~CraftingDemoComponent() = default;

    bool CraftingDemoComponent::startGame()
    {
        if ( acquireRequired( _recipePath, _pRecipes ) == false )
            return false;
        _crafter.initialize( *_pRecipes );
        _level = _startLevel;
        return true;
    }

    CharacterEquipmentComponent* CraftingDemoComponent::findCharacter() const
    {
        GameObject*                  pObject    = engine::findActiveObject( _characterName );
        CharacterEquipmentComponent* pCharacter = pObject != nullptr ? pObject->getComponent<CharacterEquipmentComponent>() : nullptr;
        return pCharacter != nullptr && pCharacter->isStarted() ? pCharacter : nullptr;
    }

    optional<CraftResult> CraftingDemoComponent::submitCommand( const InventoryCommand& command )
    {
        GameObject* const pOwner = getOwner();
        BitWriter         bytes;
        const bool        bNoTarget = pOwner == nullptr || findCharacter() == nullptr;
        if ( bNoTarget || command.write( bytes ) == false )
            return nullopt;
        optional<CraftResult> result = nullopt;
        (void)ControlSystem::acceptCommand( *pOwner, bytes, [this, &command, &result]( const AcceptedGameCommand& accepted )
        { result = runCommand( command, accepted ); } );
        return result;
    }

    optional<CraftResult> CraftingDemoComponent::runCommand( const InventoryCommand& command, const AcceptedGameCommand& accepted )
    {
        CharacterEquipmentComponent* pCharacter = findCharacter();
        Inventory*                   pBag       = pCharacter != nullptr ? pCharacter->getMutableBag( accepted ) : nullptr;
        if ( pBag == nullptr )
            return nullopt;
        optional<CraftResult> result         = nullopt;
        const bool            bCancelCommand = command._kind == InventoryCommandKind::CancelCraft && command._fromSlot >= 0;
        if ( command._kind == InventoryCommandKind::Craft )
        {
            const CraftResult enqueued = _crafter.enqueue( command._itemID, *pBag, _station, _level, command._count );
            _lastResult                = hashed_string( getEnumName( enqueued ) );
            result                     = enqueued;
        }
        else if ( bCancelCommand && _crafter.cancel( static_cast<size_t>( command._fromSlot ), *pBag ) )
        {
            result = CraftResult::Ok;
        }
        _queueCount = static_cast<int32>( _crafter.getQueue().size() );
        return result;
    }

    optional<CraftResult> CraftingDemoComponent::enqueue( const hashed_string& recipeID, int32 count )
    {
        InventoryCommand command{};
        command._kind   = InventoryCommandKind::Craft;
        command._itemID = recipeID;
        command._count  = count;
        return submitCommand( command );
    }

    bool CraftingDemoComponent::cancel( int32 index )
    {
        InventoryCommand command{};
        command._kind     = InventoryCommandKind::CancelCraft;
        command._fromSlot = index;
        return submitCommand( command ).has_value();
    }

    void CraftingDemoComponent::CommandReceiverPort::receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted )
    {
        CraftingDemoComponent& owner = getPortOwner<CraftingDemoComponent>( *this, offsetof( CraftingDemoComponent, _commandReceiverPort ) );
        InventoryCommand       command{};
        if ( command.read( reader ) == false || owner.runCommand( command, accepted ).has_value() == false )
            SW_LOG_ERROR_ID( "CraftingDemo.RecordedCommandSkipped", "A recorded crafting command could not be replayed (broken bytes, no started character '%#', or the cancel failed)", owner._characterName.c_str() );
    }

    void CraftingDemoComponent::updateGame( GameSeconds frameTime )
    {
        const float32                deltaTime  = frameTime.count();
        CharacterEquipmentComponent* pCharacter = findCharacter();
        IItemReceiver*               pReceiver  = pCharacter != nullptr ? pCharacter->getOwner()->findInterface<IItemReceiver>() : nullptr;
        if ( pReceiver == nullptr )
            return;
        vector<hashed_string> listFinished;
        _crafter.update( deltaTime, pCharacter->getBag(), *pReceiver, listFinished );
        _finishedCount += static_cast<int32>( listFinished.size() );
        _queueCount = static_cast<int32>( _crafter.getQueue().size() );
    }

    void CraftingDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( CraftingDemoComponentInternal::kStateFormat );
        (void)io.valueInitialized( _crafter, [this]( Crafter& crafter )
        {
            if ( _pRecipes == nullptr )
                return false; // 조합표 없이 연 상태는 읽지 않는다
            crafter.initialize( *_pRecipes );
            return true;
        } ); // 실패는 아카이브에 남는다
    }
} // namespace sw
