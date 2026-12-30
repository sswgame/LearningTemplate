#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidRun.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"
#include "Core/Time/Duration.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/RecipeCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Survival/VisionConeComponent.h"

namespace sw
{
    void ExtractionRaidBody::takeHit( const ExtractionRaidRules& rules, const ExtractionRaidHit& hit, bool bBleed )
    {
        (void)_health.applyDamage( hit._damage );
        const bool bPierced = bBleed && hit._bBlocked == false;
        if ( bPierced == false || _health.isAlive() == false )
            return;
        if ( _bleedCount == 0 )
            _bleedTick.start( rules._bleedInterval ); // 첫 틱은 한 간격 뒤다
        _bleedCount = MathUtil::min( _bleedCount + 1, rules._maxBleedCount );
    }

    void ExtractionRaidBody::updateBleed( const ExtractionRaidRules& rules, GameSeconds frameTime )
    {
        if ( _bleedCount <= 0 || _health.isAlive() == false )
            return;
        if ( _bleedTick.updateRepeat( frameTime, rules._bleedInterval, true ) )
            (void)_health.applyDamage( rules._bleedDamage * static_cast<float32>( _bleedCount ) );
    }

    void ExtractionRaidBody::stopBleed()
    {
        _bleedCount = 0;
        _bleedTick.clear();
    }

    ExtractionRaidRun::ExtractionRaidRun( const ExtractionRaidCatalog& catalog, ExtractionRaidStash&& stash )
        : _pCatalog{ &catalog }
        , _stash{ std::move( stash ) }
    {
    }

    optional<ExtractionRaidRun> ExtractionRaidRun::make( const ExtractionRaidCatalog& catalog, ExtractionRaidStash&& stash, uint32 seed, const ExtractionRaidCounter& counter )
    {
        if ( seed == 0 )
        {
            SW_LOG_ERROR_ID( "ExtractionRaid.SeedZero", "[ExtractionRaid] 씨앗이 0 이라 판을 열지 않습니다" );
            return nullopt;
        }
        // 아이템 정의는 보관함이 쥔 아이템 카탈로그 하나다.
        const ItemCatalog& items = stash.getBag().getCatalog();
        if ( catalog.validateItems( items ) == false || catalog.validateCounter( counter, items ) == false )
            return nullopt;
        ExtractionRaidRun          run{ catalog, std::move( stash ) };
        const ExtractionRaidRules& rules = catalog.getRules();
        run._counter                     = counter;
        if ( counter._pShops != nullptr )
        {
            run._shops.emplace( *counter._pShops, run._stash.getBag().getCatalog() );
            if ( run._shops->findRuntime( rules._shop ) == nullptr )
                return nullopt; // 되파는 값보다 싸게 파는 가게는 열리지 않는다(까닭은 `ShopManager` 가 남겼다)
            for ( const ShopStockDef& stock : counter._pShops->find( rules._shop )->_listStock )
            {
                run._listOffer.push_back( Offer{ stock._itemID.key(), ExtractionRaidOfferType::Buy } );
            }
        }
        if ( counter._pRecipes != nullptr )
        {
            for ( const RecipeDef& recipe : counter._pRecipes->getAll() )
            {
                run._listOffer.push_back( Offer{ recipe._id, ExtractionRaidOfferType::Craft } );
            }
        }
        if ( counter._pQuests != nullptr )
        {
            for ( const QuestDef& quest : counter._pQuests->getAll() )
            {
                run._listOffer.push_back( Offer{ quest._id, ExtractionRaidOfferType::Quest } );
            }
        }
        if ( run._player._health.initialize( HealthRules::fromMaxHealth( rules._playerHealth ) ) == false )
            return nullopt;
        for ( const ExtractionRaidBotDef& def : catalog.getBots() )
        {
            ExtractionRaidBotState bot;
            if ( bot._body._health.initialize( HealthRules::fromMaxHealth( def._health ) ) == false )
                return nullopt;
            bot._position = float2{ def._x, def._z };
            bot._facing   = float2{ def._facingX, def._facingZ }.normalizedOr( bot._facing, MathUtil::kEpsilon );
            bot._lootLeft = def._loot.empty() ? 0 : def._lootCount;
            run._listBot.push_back( bot );
        }
        for ( const ExtractionRaidCrateDef& crate : catalog.getCrateDefs() )
        {
            run._listCrateLeft.push_back( crate._count );
        }
        for ( const ItemStackParams& supply : catalog.getSupplies() )
        {
            (void)run._stash.supply( supply._item.key(), supply._count ); // 보관함이 차 있으면 덜 채운다
        }
        run._random   = DeterministicRandom32( seed );
        run._position = float2{ catalog.getBase()._x, catalog.getBase()._z };
        return optional<ExtractionRaidRun>{ std::move( run ) };
    }

    void ExtractionRaidRun::update( GameSeconds frameTime, const ExtractionRaidCommand& command )
    {
        if ( _phase == ExtractionRaidPhase::Settled )
            return;
        const float2 move = command._move.clampedToLength( 1.0f );
        if ( move.getLengthSquared() > MathUtil::kEpsilon )
        {
            _facing = move.normalized();
            walk( move * ( _pCatalog->getRules()._playerSpeed * frameTime.count() ) );
        }
        if ( command._bEquip )
            (void)tryEquip(); // 가방과 장비 칸 사이라 기지 · 출격을 가리지 않는다. 바뀐 것이 없으면 그대로다
        if ( _phase == ExtractionRaidPhase::Raid )
        {
            updateRaid( frameTime, command );
            return;
        }
        updateBase( command );
        if ( isInBase() == false )
            deploy();
    }

    void ExtractionRaidRun::walk( const float2& step )
    {
        const float2 arrAttempt[] = {
            step,
            float2{step._x,    0.0f},
            float2{   0.0f, step._y}
        };
        for ( const float2& attempt : arrAttempt )
        {
            if ( _pCatalog->isBlocked( _position, _position + attempt ) == false )
            {
                _position += attempt;
                return;
            }
        }
    }

    void ExtractionRaidRun::facePlayer( const float2& direction )
    {
        _facing = direction.normalizedOr( _facing, MathUtil::kEpsilon );
    }

    void ExtractionRaidRun::hurtPlayer( float32 damage )
    {
        (void)_player._health.applyDamage( damage );
    }

    void ExtractionRaidRun::setRaidClock( Duration remaining )
    {
        if ( _phase == ExtractionRaidPhase::Raid )
            _raidClock.start( remaining );
    }

    bool ExtractionRaidRun::isInBase() const
    {
        const ExtractionRaidBaseDef& base = _pCatalog->getBase();
        return float2::isWithinDistance( _position, float2{ base._x, base._z }, base._radius );
    }

    bool ExtractionRaidRun::isInExit() const
    {
        for ( const ExtractionRaidExitDef& exit : _pCatalog->getExits() )
        {
            if ( float2::isWithinDistance( _position, float2{ exit._x, exit._z }, exit._radius ) )
                return true;
        }
        return false;
    }

    bool ExtractionRaidRun::isInSight( const float2& eye, const float2& facing, const float2& target, float32 range, Radians halfAngle, float32 nearRadius )
    {
        return VisionConeComponent::isVisible( float3::fromHorizontal( eye ), float3::fromHorizontal( facing ), float3::fromHorizontal( target ), range, halfAngle, nearRadius );
    }

    bool ExtractionRaidRun::isBotVisible( size_t index ) const
    {
        const ExtractionRaidRules& rules  = _pCatalog->getRules();
        const float2&              target = _listBot[index]._position;
        return isInSight( _position, _facing, target, rules._visionRange, rules._visionHalfAngle, rules._visionNearRadius ) && _pCatalog->isBlocked( _position, target ) == false;
    }

    int32 ExtractionRaidRun::countVisibleBots() const
    {
        int32 count = 0;
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            if ( _listBot[index]._body._health.isAlive() && isBotVisible( index ) )
                ++count;
        }
        return count;
    }

    int32 ExtractionRaidRun::countLivingBots() const
    {
        int32 count = 0;
        for ( const ExtractionRaidBotState& bot : _listBot )
        {
            count += bot._body._health.isAlive() ? 1 : 0;
        }
        return count;
    }

    int32 ExtractionRaidRun::computeArmorTier() const
    {
        int32 tier = 0;
        for ( const EquipmentSlot& worn : _stash.getEquipment().getSlots() )
        {
            const bool                         bWorn  = worn._item.isEmpty() == false && worn._bSuppressed == SW_FALSE;
            const ExtractionRaidArmorFragment* pArmor = bWorn ? getItems().findFragment<ExtractionRaidArmorFragment>( worn._item._itemID ) : nullptr;
            if ( pArmor != nullptr )
                tier = MathUtil::max( tier, pArmor->_tier );
        }
        return tier;
    }

    const ExtractionRaidWeaponFragment* ExtractionRaidRun::findWornWeapon() const
    {
        for ( const EquipmentSlot& worn : _stash.getEquipment().getSlots() )
        {
            const bool                                bWorn   = worn._item.isEmpty() == false && worn._bSuppressed == SW_FALSE;
            const ExtractionRaidWeaponFragment* const pWeapon = bWorn ? getItems().findFragment<ExtractionRaidWeaponFragment>( worn._item._itemID ) : nullptr;
            if ( pWeapon != nullptr )
                return pWeapon;
        }
        return nullptr;
    }

    int32 ExtractionRaidRun::computeWeaponTier() const
    {
        const ExtractionRaidWeaponFragment* const pWeapon = findWornWeapon();
        return pWeapon != nullptr ? pWeapon->_tier : 0;
    }

    optional<int32> ExtractionRaidRun::findBetterGearSlot() const
    {
        const Inventory& bag      = _stash.getBag();
        int32            bestTier = computeArmorTier();
        optional<int32>  best;
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot&               piece  = bag.getSlot( slot );
            const ExtractionRaidArmorFragment* pArmor = piece.isEmpty() ? nullptr : getItems().findFragment<ExtractionRaidArmorFragment>( piece._itemID );
            if ( pArmor != nullptr && pArmor->_tier > bestTier )
            {
                bestTier = pArmor->_tier;
                best     = slot;
            }
        }
        if ( best.has_value() )
            return best;
        bestTier = computeWeaponTier();
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot&                piece   = bag.getSlot( slot );
            const ExtractionRaidWeaponFragment* pWeapon = piece.isEmpty() ? nullptr : getItems().findFragment<ExtractionRaidWeaponFragment>( piece._itemID );
            if ( pWeapon != nullptr && pWeapon->_tier > bestTier )
            {
                bestTier = pWeapon->_tier;
                best     = slot;
            }
        }
        return best;
    }

    bool ExtractionRaidRun::tryEquip()
    {
        const optional<int32> better = findBetterGearSlot();
        return better.has_value() ? _stash.equip( *better ) : _stash.unequip();
    }

    const ItemDef* ExtractionRaidRun::findLoadedAmmo() const
    {
        const Inventory&                  bag       = _stash.getBag();
        const ItemDef*                    pBestItem = nullptr;
        const ExtractionRaidAmmoFragment* pBest     = nullptr;
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot&                    piece = bag.getSlot( slot );
            const ItemDef* const                    pItem = piece.isEmpty() ? nullptr : getItems().find( piece._itemID );
            const ExtractionRaidAmmoFragment* const pAmmo = pItem != nullptr ? pItem->findFragment<ExtractionRaidAmmoFragment>() : nullptr;
            if ( pAmmo == nullptr )
                continue;
            if ( pBest == nullptr || pAmmo->_penetration > pBest->_penetration )
            {
                pBestItem = pItem;
                pBest     = pAmmo;
            }
        }
        return pBestItem;
    }

    void ExtractionRaidRun::moveCursor()
    {
        const Inventory& tab       = _stash.getVaultTab();
        const int32      slotCount = tab.getSlotCount();
        const int32      total     = slotCount + static_cast<int32>( _listOffer.size() );
        for ( int32 step = 1; step <= total; ++step )
        {
            const int32 next = ( _cursor + step ) % total;
            if ( next >= slotCount || tab.findFilledSlot( next ) != nullptr )
            {
                _cursor = next;
                return;
            }
        }
    }

    const ExtractionRaidRun::Offer* ExtractionRaidRun::findSelectedOffer() const
    {
        const int32 index = _cursor - _stash.getVaultTab().getSlotCount();
        return VectorUtil::findAt( _listOffer, index );
    }

    void ExtractionRaidRun::trade( const Offer& offer )
    {
        // 거래는 다 되거나 아무것도 바뀌지 않는다. 안 된 것은 HUD 의 값(돈 · 보관함)이 그대로라 드러난다.
        switch ( offer._type )
        {
            case ExtractionRaidOfferType::Buy:
            {
                (void)_stash.buy( *_shops, getShopID(), offer._id );
                break;
            }
            case ExtractionRaidOfferType::Craft:
            {
                (void)_stash.craft( *_counter._pRecipes, offer._id );
                break;
            }
            case ExtractionRaidOfferType::Quest:
            {
                (void)_stash.useQuest( offer._id );
                break;
            }
            case ExtractionRaidOfferType::Count:
            {
                break;
            }
        }
    }

    const hashed_string& ExtractionRaidRun::getShopID() const
    {
        return _pCatalog->getRules()._shop;
    }

    int64 ExtractionRaidRun::computeMoney() const
    {
        return _shops.has_value() ? _stash.getWallet().getBalance( _shops->getCurrency( getShopID() ) ) : 0;
    }

    int32 ExtractionRaidRun::countCompletedQuests() const
    {
        const QuestLog& quests = _stash.getQuests();
        int32           count  = 0;
        for ( const QuestDef& quest : quests.getCatalog().getAll() )
        {
            count += quests.getStatus( quest._id ) == QuestStatus::Completed ? 1 : 0;
        }
        return count;
    }

    void ExtractionRaidRun::storeLastBagSlot()
    {
        const Inventory& bag = _stash.getBag();
        for ( int32 slot = bag.getSlotCount() - 1; slot >= 0; --slot )
        {
            const InventorySlot* pPiece = bag.findFilledSlot( slot );
            if ( pPiece != nullptr )
            {
                (void)_stash.store( slot, pPiece->_count ); // 보관함이 차 있으면 가방에 남는다
                return;
            }
        }
    }

    void ExtractionRaidRun::updateBase( const ExtractionRaidCommand& command )
    {
        if ( command._bCursor )
            moveCursor();
        if ( command._bInteract )
        {
            const Offer* const         pOffer = findSelectedOffer();
            const InventorySlot* const pPiece = _stash.getVaultTab().findFilledSlot( _cursor );
            if ( pOffer != nullptr )
                trade( *pOffer );
            else if ( pPiece != nullptr )
                (void)_stash.take( _cursor, pPiece->_count ); // 가방이 차 있으면 보관함에 남는다
        }
        if ( command._bSell && _shops.has_value() )
            (void)_stash.sell( *_shops, getShopID(), _cursor ); // 거래 줄의 커서에는 보관함 칸이 없어 팔 것이 없다
        if ( command._bStore )
            storeLastBagSlot();
    }

    void ExtractionRaidRun::deploy()
    {
        _stash.deploy();
        _phase = ExtractionRaidPhase::Raid;
        _raidClock.start( _pCatalog->getRules()._raidTime );
    }

    void ExtractionRaidRun::settle( ExtractionRaidResult result )
    {
        _result     = result;
        _settlement = _stash.settle( result == ExtractionRaidResult::Extracted );
        _phase      = ExtractionRaidPhase::Settled;
        _extractHold.clear();
    }

    optional<size_t> ExtractionRaidRun::findTarget() const
    {
        const ExtractionRaidWeaponFragment* const pWeapon             = findWornWeapon();
        const float32                             range               = pWeapon != nullptr ? pWeapon->_fireRange : _pCatalog->getRules()._fireRange;
        float32                                   bestDistanceSquared = range * range;
        optional<size_t>                          best;
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            const ExtractionRaidBotState& bot             = _listBot[index];
            const float32                 distanceSquared = float2::getDistanceSquared( _position, bot._position );
            const bool                    bSeen           = bot._body._health.isAlive() && isBotVisible( index );
            if ( bSeen && distanceSquared <= bestDistanceSquared )
            {
                bestDistanceSquared = distanceSquared;
                best                = index;
            }
        }
        return best;
    }

    bool ExtractionRaidRun::tryFire()
    {
        const ItemDef* const   pItem  = findLoadedAmmo();
        const optional<size_t> target = findTarget();
        const bool             bReady = _fire.isActive() == false && pItem != nullptr;
        // 보이지 않는 것은 겨눌 수 없다 — 등 뒤의 봇에는 탄을 쓰지 않는다.
        if ( bReady == false || target.has_value() == false )
            return false;
        if ( _stash.consume( pItem->_id, 1 ) == false )
            return false;
        const ExtractionRaidAmmoFragment&         ammo    = *pItem->findFragment<ExtractionRaidAmmoFragment>();
        const ExtractionRaidRules&                rules   = _pCatalog->getRules();
        const ExtractionRaidWeaponFragment* const pWeapon = findWornWeapon();
        _fire.start( pWeapon != nullptr ? pWeapon->_fireInterval : rules._fireInterval );
        ++_shotCount;
        ExtractionRaidBotState& bot = _listBot[*target];
        const ExtractionRaidHit hit = ammo.computeHit( rules, _pCatalog->getBots()[*target]._armorTier );
        if ( hit._bBlocked )
            ++_blockedCount;
        bot._body.takeHit( rules, hit, _random.nextChance( ammo._bleedChance ) );
        bot._body._health.discardEvents();
        bot._bAlerted = true;
        if ( bot._body._health.isAlive() == false ) // 겨눈 것은 산 봇뿐이라 이번에 쓰러졌다
            _stash.notifyKill( _pCatalog->getBots()[*target]._id );
        return true;
    }

    bool ExtractionRaidRun::tryLoot()
    {
        const float32 reach = _pCatalog->getRules()._interactRange;
        for ( size_t index = 0; index < _listCrateLeft.size(); ++index )
        {
            const ExtractionRaidCrateDef& crate    = _pCatalog->getCrateDefs()[index];
            const bool                    bInReach = float2::isWithinDistance( _position, float2{ crate._x, crate._z }, reach );
            if ( bInReach && _listCrateLeft[index] > 0 )
            {
                const int32 taken = _stash.loot( crate._item.key(), _listCrateLeft[index] );
                _listCrateLeft[index] -= taken;
                return taken > 0;
            }
        }
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            ExtractionRaidBotState& bot      = _listBot[index];
            const bool              bInReach = float2::isWithinDistance( _position, bot._position, reach );
            const bool              bCorpse  = bot._body._health.isAlive() == false && bot._lootLeft > 0;
            if ( bInReach && bCorpse )
            {
                const int32 taken = _stash.loot( _pCatalog->getBots()[index]._loot.key(), bot._lootLeft );
                bot._lootLeft -= taken;
                return taken > 0;
            }
        }
        return false;
    }

    const ItemDef* ExtractionRaidRun::findCarriedHeal() const
    {
        const Inventory& bag = _stash.getBag();
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot& piece = bag.getSlot( slot );
            const ItemDef* const pItem = piece.isEmpty() ? nullptr : getItems().find( piece._itemID );
            if ( pItem != nullptr && pItem->findFragment<ExtractionRaidHealFragment>() != nullptr )
                return pItem;
        }
        return nullptr;
    }

    bool ExtractionRaidRun::tryHeal()
    {
        const ItemDef* const pItem = findCarriedHeal();
        if ( pItem == nullptr || _stash.consume( pItem->_id, 1 ) == false )
            return false;
        const ExtractionRaidHealFragment& heal = *pItem->findFragment<ExtractionRaidHealFragment>();
        (void)_player._health.heal( heal._amount );
        if ( heal._bStopsBleed )
            _player.stopBleed();
        return true;
    }

    void ExtractionRaidRun::updateBots( GameSeconds frameTime )
    {
        const ExtractionRaidRules& rules       = _pCatalog->getRules();
        const bool                 bPlayerSafe = isInBase();
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            ExtractionRaidBotState& bot       = _listBot[index];
            const bool              bStanding = bot._body._health.isAlive();
            bot._body.updateBleed( rules, frameTime );
            bot._body._health.discardEvents();
            if ( bStanding && bot._body._health.isAlive() == false ) // 봇의 출혈은 플레이어의 탄뿐이다
                _stash.notifyKill( _pCatalog->getBots()[index]._id );
            if ( bot._body._health.isAlive() == false || _bPacified == SW_TRUE )
                continue;
            const ExtractionRaidBotDef& def = _pCatalog->getBots()[index];
            (void)bot._fire.update( frameTime ); // 끝났는지는 아래 isActive 로 본다
            // 기지 안이나 벽 뒤의 플레이어는 보이지 않고, 쫓던 봇도 놓친다. 그래서 봇은 플레이어까지 곧은 길이 트였을 때만 걷고 쏜다(벽을 지나지 않는다).
            if ( bPlayerSafe || _pCatalog->isBlocked( bot._position, _position ) )
                bot._bAlerted = false;
            else if ( isInSight( bot._position, bot._facing, _position, def._sightRange, def._sightHalfAngle, def._hearRadius ) )
                bot._bAlerted = true;
            if ( bot._bAlerted == false )
                continue;
            bot._facing = ( _position - bot._position ).normalizedOr( bot._facing, MathUtil::kEpsilon );
            if ( float2::isWithinDistance( bot._position, _position, def._fireRange ) == false )
            {
                bot._position = float2::moveToward( bot._position, _position, def._speed * frameTime.count() );
                continue;
            }
            if ( bot._fire.isActive() )
                continue;
            bot._fire.start( def._fireInterval );
            if ( _random.nextChance( def._accuracy ) == false )
                continue;
            const ExtractionRaidAmmoFragment& ammo = *getItems().findFragment<ExtractionRaidAmmoFragment>( def._ammo.key() ); // 있는지는 `validateItems` 가 보았다
            _player.takeHit( rules, ammo.computeHit( rules, computeArmorTier() ), _random.nextChance( ammo._bleedChance ) );
        }
    }

    void ExtractionRaidRun::updateExtraction( GameSeconds frameTime )
    {
        if ( isInExit() == false )
        {
            _extractHold.clear(); // 나가면 처음부터 다시 버틴다
            return;
        }
        if ( _extractHold.isActive() == false )
        {
            _extractHold.start( _pCatalog->getRules()._extractTime );
            return;
        }
        if ( _extractHold.update( frameTime ) )
            settle( ExtractionRaidResult::Extracted );
    }

    void ExtractionRaidRun::updateRaid( GameSeconds frameTime, const ExtractionRaidCommand& command )
    {
        (void)_fire.update( frameTime ); // 끝났는지는 `tryFire` 의 isActive 로 본다
        if ( command._bHeal )
            (void)tryHeal();
        if ( command._bInteract )
            (void)tryLoot();
        if ( command._bFire )
            (void)tryFire();
        updateBots( frameTime );
        _player.updateBleed( _pCatalog->getRules(), frameTime );
        _player._health.discardEvents();
        if ( _player._health.isAlive() == false )
        {
            settle( ExtractionRaidResult::Downed );
            return;
        }
        updateExtraction( frameTime );
        if ( _phase == ExtractionRaidPhase::Raid && _raidClock.update( frameTime ) )
            settle( ExtractionRaidResult::Expired );
    }

    bool ExtractionRaidRun::isWorthPacking( int32 stashSlot ) const
    {
        const InventorySlot* const pPiece = _stash.getVaultTab().findFilledSlot( stashSlot );
        if ( pPiece == nullptr )
            return false;
        const ItemDef* const pItem = getItems().find( pPiece->_itemID );
        if ( pItem == nullptr )
            return false;
        const bool bGear   = pItem->findFragment<ExtractionRaidArmorFragment>() != nullptr || pItem->findFragment<ExtractionRaidWeaponFragment>() != nullptr;
        const bool bUsable = bGear || pItem->findFragment<ExtractionRaidAmmoFragment>() != nullptr || pItem->findFragment<ExtractionRaidHealFragment>() != nullptr;
        return bUsable && _stash.getBag().hasRoomFor( pItem->_id, pPiece->_count );
    }

    float2 ExtractionRaidRun::findWaypoint( const float2& goal ) const
    {
        if ( _pCatalog->isBlocked( _position, goal ) == false )
            return goal;
        // 마디 0 은 목표, 나머지는 벽 모서리에서 벽에 닿지 않을 만큼 나간 점이다.
        vector<float2> listNode;
        listNode.push_back( goal );
        for ( const ExtractionRaidWallDef& wall : _pCatalog->getWallDefs() )
        {
            wall.appendCorners( MathUtil::kCoarseEpsilon, listNode );
        }
        // 목표에서 거꾸로 센 남은 길이(다익스트라). 목표에 닿지 않는 마디는 `kMaxFloat` 로 남는다.
        const size_t    nodeCount = listNode.size();
        vector<float32> listRemaining;
        vector<uint8>   listSettled;
        listRemaining.assign( nodeCount, MathUtil::kMaxFloat );
        listSettled.assign( nodeCount, SW_FALSE );
        listRemaining[0] = 0.0f;
        for ( size_t round = 0; round < nodeCount; ++round )
        {
            optional<size_t> nearest;
            for ( size_t node = 0; node < nodeCount; ++node )
            {
                const bool bCloser = listSettled[node] == SW_FALSE && ( nearest.has_value() == false || listRemaining[node] < listRemaining[*nearest] );
                if ( bCloser )
                    nearest = node;
            }
            if ( nearest.has_value() == false || listRemaining[*nearest] >= MathUtil::kMaxFloat )
                break;
            listSettled[*nearest] = SW_TRUE;
            for ( size_t node = 0; node < nodeCount; ++node )
            {
                if ( listSettled[node] == SW_TRUE || _pCatalog->isBlocked( listNode[*nearest], listNode[node] ) )
                    continue;
                listRemaining[node] = MathUtil::min( listRemaining[node], listRemaining[*nearest] + float2::getDistance( listNode[*nearest], listNode[node] ) );
            }
        }
        // 곧게 닿는 마디 가운데 남은 길이가 가장 짧은 것으로 간다. 그 마디에 서면 길의 다음 마디가 보이므로 남은 길이는 줄기만 한다.
        size_t  best          = 0;
        float32 bestRemaining = MathUtil::kMaxFloat;
        for ( size_t node = 1; node < nodeCount; ++node )
        {
            const bool bBetter = listRemaining[node] < bestRemaining && _pCatalog->isBlocked( _position, listNode[node] ) == false;
            if ( bBetter )
            {
                best          = node;
                bestRemaining = listRemaining[node];
            }
        }
        return listNode[best];
    }

    ExtractionRaidCommand ExtractionRaidRun::makeBotCommand( GameSeconds frameTime ) const
    {
        ExtractionRaidCommand command;
        if ( _phase == ExtractionRaidPhase::Settled )
            return command;
        const ExtractionRaidRules& rules = _pCatalog->getRules();
        command._bEquip                  = findBetterGearSlot().has_value(); // 꺼냈거나 주운 장비는 다음 걸음에 낀다. 나은 것이 없을 때 누르면 벗으므로 누르지 않는다
        if ( _phase == ExtractionRaidPhase::Base )
        {
            // 고른 칸이 꺼낼 것이면 꺼내고, 다른 칸에 있으면 커서를 넘긴다(커서는 찬 칸을 차례로 돌아 그 칸에 닿는다). 다 꺼냈으면 아래에서 걸어 나선다.
            bool bPacking = false;
            for ( int32 slot = 0; slot < _stash.getVaultTab().getSlotCount() && bPacking == false; ++slot )
            {
                bPacking = isWorthPacking( slot );
            }
            if ( bPacking )
            {
                command._bInteract = isWorthPacking( _cursor );
                command._bCursor   = command._bInteract == false;
                return command;
            }
        }
        else
        {
            const ItemDef* const                    pItem = findCarriedHeal();
            const ExtractionRaidHealFragment* const pHeal = pItem != nullptr ? pItem->findFragment<ExtractionRaidHealFragment>() : nullptr;
            if ( pHeal != nullptr )
            {
                // 피를 멎게 할 수 있으면 바로, 체력은 치료량이 다 들어갈 만큼 깎였을 때 쓴다(넘치게 쓰지 않는다).
                const bool bStopsBleed = pHeal->_bStopsBleed && _player._bleedCount > 0;
                const bool bHealFits   = pHeal->_amount > 0.0f && rules._playerHealth - _player._health.getHealth() >= pHeal->_amount;
                command._bHeal         = bStopsBleed || bHealFits;
            }
            command._bFire     = findTarget().has_value();
            command._bInteract = true; // 곁에 뒤질 것이 없으면 아무 일도 없다
            if ( isInExit() )
                return command; // 탈출구 안에서는 서서 버틴다
        }
        const ExtractionRaidExitDef* pNearest = nullptr;
        for ( const ExtractionRaidExitDef& exit : _pCatalog->getExits() )
        {
            const bool bNearer = pNearest == nullptr || float2::getDistanceSquared( _position, float2{ exit._x, exit._z } ) < float2::getDistanceSquared( _position, float2{ pNearest->_x, pNearest->_z } );
            if ( bNearer )
                pNearest = &exit;
        }
        if ( pNearest == nullptr ) // 카탈로그는 탈출구 없는 파일을 읽지 않는다
            return command;
        const float2  toWaypoint = findWaypoint( float2{ pNearest->_x, pNearest->_z } ) - _position;
        const float32 stride     = rules._playerSpeed * frameTime.count();
        command._move            = toWaypoint * ( 1.0f / MathUtil::max( toWaypoint.getLength(), stride ) );
        return command;
    }

    void ExtractionRaidRun::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 몸 · 봇 · 상자 · 난수 · 정산 · 자리 · 시계 · 단계
        io.value( _stash );
        if ( _shops.has_value() )
            io.value( *_shops ); // 가게가 있는지는 카탈로그가 정해 쓸 때와 읽을 때 같다
        if ( io.isReading() == false || io.isOk() == false )
            return;
        const int32 cursorCount = _stash.getVaultTab().getSlotCount() + static_cast<int32>( _listOffer.size() );
        if ( io.validate( _cursor < cursorCount ) == false )
            return;
        // 봇 · 상자는 카탈로그의 같은 번호를 본다. 수가 다르면 다른 데이터의 상태다.
        const vector<ExtractionRaidBotDef>& listBotDef = _pCatalog->getBots();
        const bool                          bSameShape = _listBot.size() == listBotDef.size() && _listCrateLeft.size() == _pCatalog->getCrateDefs().size();
        if ( io.validate( bSameShape ) == false )
            return;
        // 체력 설정은 상태 칸이 아니다. 목록을 읽으며 새로 만든 봇에는 설정이 없어 카탈로그의 것을 다시 건다.
        if ( io.validate( _player._health.replaceSettings( HealthRules::fromMaxHealth( _pCatalog->getRules()._playerHealth ) ) ) == false )
            return;
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            if ( io.validate( _listBot[index]._body._health.replaceSettings( HealthRules::fromMaxHealth( listBotDef[index]._health ) ) ) == false )
                return;
        }
        (void)io.validate( _position.isFinite() && _facing.isFinite() );
    }
} // namespace sw
