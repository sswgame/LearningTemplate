#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Character/CharacterIdentityComponent.h"

#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Component/CharacterEquipmentComponent.h"
#include "Game/Framework/Runtime/Gameplay/Character/ICharacterDebugSubsystem.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Equipment.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    CharacterIdentityComponent::CharacterIdentityComponent( GameObject& owner )
        : Component{ owner }
    {
        setCanEverTick( false );
    }

    void CharacterIdentityComponent::initialize( const CharacterIdentity& identity, vector<CharacterEquipmentDef>&& listEquipment )
    {
        SW_ASSERT( hasBegunPlay() == false );
        _identity             = identity;
        _listPendingEquipment = std::move( listEquipment );
        _pCatalog             = _identity._catalog.load();
        // 저장은 루트의 로컬 배율이 싣는다. 여기서 한 번만 곱하고, 불러온 뒤에는 다시 곱하지 않는다.
        SceneComponent* const pRoot = getOwner().getPrimarySceneComponent();
        if ( pRoot != nullptr )
            pRoot->setLocalScale( pRoot->getLocalScale() * identity._scale );
    }

    void CharacterIdentityComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _pCatalog = _identity._catalog.load(); // 씬 · 세이브에서 읽은 몸은 `initialize` 를 지나지 않는다
        if ( _pCatalog != nullptr && findDefinition() == nullptr )
            SW_LOG_ERROR_ID( "CharacterIdentity.UnknownCharacter", "'%#' 의 캐릭터 '%#' 가 카탈로그 '%#' 에 없다", getOwnerName().c_str(), _identity._characterID.c_str(), _identity._catalog.path().c_str() );
        // 개발 설정(무적)은 배포에는 구현이 없다. 앞선 컴포넌트가 시작한 뒤(마지막에 붙는다)에 건다.
        ICharacterDebugSubsystem* const pDebug = GameInstanceSubsystem::findSubsystem<ICharacterDebugSubsystem>();
        if ( pDebug != nullptr )
            pDebug->applyTo( getOwner(), _identity._characterID.key() );
        if ( _listPendingEquipment.empty() )
            return;
        CharacterEquipmentComponent* const pEquipment = getOwner().getComponent<CharacterEquipmentComponent>();
        const bool                         bRestored  = pEquipment != nullptr && pEquipment->isStarted() && pEquipment->getDeferredStateRestore().isFreshGame() == false;
        if ( bRestored )
        {
            _listPendingEquipment.clear(); // 되살린 장비 상태가 이 개체의 지금 차림이다. 굴린 것을 또 입히면 가방에 한 벌 더 생긴다
            return;
        }
        const auto wear = [this]( Inventory& bag, Equipment& equipment )
        {
            for ( const CharacterEquipmentDef& pending : _listPendingEquipment )
            {
                InventorySlot item;
                item._itemID = pending._item.key();
                item._count  = 1;
                vector<InventorySlot> listRemoved;
                const EquipResult     result = equipment.equip( pending._slot, item, listRemoved );
                if ( result != EquipResult::Ok )
                {
                    SW_LOG_ERROR_ID( "CharacterIdentity.NotWorn", "캐릭터 '%#' 가 칸 '%#' 에 '%#' 를 입지 못했다(%#)", _identity._characterID.c_str(), pending._slot.c_str(), pending._item.c_str(),
                                     EnumNameCache::getEnumName( result ) );
                }
                for ( const InventorySlot& removed : listRemoved )
                {
                    bag.addStackOrOverflow( removed );
                }
            }
        };
        const bool bWorn = pEquipment != nullptr && pEquipment->mirrorServerItems( wear );
        if ( bWorn == false )
        {
            SW_LOG_ERROR_ID( "CharacterIdentity.NoEquipment", "캐릭터 '%#' 의 몸 '%#' 에 시작한 장비 컴포넌트가 없어 굴린 장비를 입지 못했다", _identity._characterID.c_str(), getOwnerName().c_str() );
            return; // 들고 있는 장비를 버리지 않는다 — 저장에 남아 다음 시작이 다시 입힌다
        }
        _listPendingEquipment.clear();
    }
} // namespace sw
