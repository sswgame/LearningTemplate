#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Inventory/QuickSlotComponent.h"

#include "Core/String/StringBuilder.h"

#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Base/Save/StatefulComponentAutoRegister.h"
#include "Game/Framework/Runtime/Gameplay/Ability/AbilitySystemComponent.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryCommand.h"
#include "Game/Framework/Runtime/Gameplay/Macro/GameMacroComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        const StatefulComponentAutoRegister<QuickSlotComponent> s_quickSlotStateRegistration{ "QuickSlotComponent" };
    } // namespace

    QuickSlotComponent::QuickSlotComponent( GameObject& owner )
        : Component{ owner }
        , _lastResult{ QuickSlotResult::None }
        , _subscriptionTarget{}
    {
        setCanEverTick( false );
    }

    QuickSlotComponent::~QuickSlotComponent() = default;

    void QuickSlotComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        if ( _bar.isEmpty() == false )
            return;
        for ( size_t index = 0; index < _listDefault.size(); ++index )
        {
            if ( _bar.assign( static_cast<int32>( index ), _listDefault[index] ) == false )
            {
                SW_LOG_ERROR_ID( "QuickSlot.TooManyDefaults", "QuickSlotComponent on '%#': more default slots than %#", getOwner().getName().c_str(), QuickSlotBar::kSlotCount );
                break;
            }
        }
    }

    void QuickSlotComponent::serializeState( StateIO& io )
    {
        io.reflected( *this );
        io.end();
    }

    QuickSlotResult QuickSlotComponent::useSlot( int32 local )
    {
        const bool bInPage = 0 <= local && local < QuickSlotBar::kSlotsPerPage;
        _lastResult        = bInPage ? useEntry( _bar.getEntry( _bar.toSlotIndex( local ) ) ) : QuickSlotResult::EmptySlot;
        return _lastResult;
    }

    QuickSlotResult QuickSlotComponent::useEntry( const QuickSlotEntry& entry )
    {
        if ( entry.isEmpty() )
            return QuickSlotResult::EmptySlot;
        switch ( entry._type )
        {
            case QuickSlotType::Item:
            {
                CharacterEquipmentComponent* const pCharacter = getOwner().getComponent<CharacterEquipmentComponent>();
                if ( pCharacter == nullptr || pCharacter->isStarted() == false )
                    return QuickSlotResult::Unavailable;
                const optional<int32> bagSlot = pCharacter->requireBag().findFirstSlot( entry._entryID );
                if ( bagSlot.has_value() == false )
                    return QuickSlotResult::Unavailable;
                // 낄 칸이 있는 아이템은 끼고, 없는 것은 쓴다.
                const hashed_string                    equipSlot = pCharacter->requireEquipment().findSlotFor( entry._entryID );
                const optional<InventoryCommandResult> result    = equipSlot.empty() ? pCharacter->useItem( *bagSlot ) : pCharacter->equipItem( *bagSlot, equipSlot.view() );
                return result.has_value() && *result == InventoryCommandResult::Ok ? QuickSlotResult::Ok : QuickSlotResult::Refused;
            }
            case QuickSlotType::Ability:
            {
                AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
                if ( pAbility == nullptr )
                    return QuickSlotResult::Unavailable;
                const AbilitySpecHandle handle = pAbility->abilities().findHandle( entry._entryID );
                if ( handle.isValid() == false )
                    return QuickSlotResult::Unavailable;
                return pAbility->tryActivateAbility( handle ) == AbilityActivationResult::Activated ? QuickSlotResult::Ok : QuickSlotResult::Refused;
            }
            case QuickSlotType::Macro:
            {
                GameMacroComponent* const pMacro = getOwner().getComponent<GameMacroComponent>();
                if ( pMacro == nullptr || pMacro->findMacro( entry._entryID ) == nullptr )
                    return QuickSlotResult::Unavailable;
                return pMacro->run( entry._entryID ) ? QuickSlotResult::Ok : QuickSlotResult::Refused;
            }
            case QuickSlotType::Empty:
            {
                break;
            }
        }
        return QuickSlotResult::EmptySlot;
    }

    bool QuickSlotComponent::canUseEntry( const QuickSlotEntry& entry ) const
    {
        if ( entry.isEmpty() )
            return false;
        if ( entry._type == QuickSlotType::Item )
        {
            const CharacterEquipmentComponent* const pCharacter = getOwner().getComponent<CharacterEquipmentComponent>();
            return pCharacter != nullptr && pCharacter->isStarted() && pCharacter->requireBag().findFirstSlot( entry._entryID ).has_value();
        }
        if ( entry._type == QuickSlotType::Ability )
        {
            const AbilitySystemComponent* const pAbility = getOwner().getComponent<AbilitySystemComponent>();
            if ( pAbility == nullptr )
                return false;
            const AbilitySpecHandle handle = pAbility->abilities().findHandle( entry._entryID );
            return handle.isValid() && pAbility->canActivateAbility( handle ) == AbilityActivationResult::Activated;
        }
        return false;
    }

    string QuickSlotComponent::describeSlot( int32 local ) const
    {
        const QuickSlotEntry entry = _bar.getEntry( _bar.toSlotIndex( local ) );
        if ( entry.isEmpty() )
            return string( "(empty)" );
        StringBuilder<constant::buffer::kMax128> builder;
        builder.appendFormat( "%#:%#", EnumNameCache::getEnumName( entry._type ), entry._entryID.c_str() );
        return builder.toString();
    }

    string QuickSlotComponent::describeLastResult() const
    {
        return string( EnumNameCache::getEnumName( _lastResult ) );
    }
} // namespace sw
