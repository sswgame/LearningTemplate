#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidRun.h"

#include "Core/Base/Duration.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Radians.h"

#include "Game/Framework/Kits/Genre/Action/ExtractionRaid/ExtractionRaidCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Survival/Component/VisionConeComponent.h"

namespace sw
{
    namespace
    {
        /** @brief 최대 체력만 정한 체력 설정입니다. 실드 · 재생 · 기절이 없는 몸이다(회복은 치료 아이템뿐). */
        HealthRules makeHealthRules( float32 maxHealth )
        {
            HealthRules rules;
            rules._maxHealth = maxHealth;
            return rules;
        }
    } // namespace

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

    optional<ExtractionRaidRun> ExtractionRaidRun::make( const ExtractionRaidCatalog& catalog, ExtractionRaidStash&& stash, uint32 seed )
    {
        if ( seed == 0 )
        {
            SW_LOG_ERROR_ID( "ExtractionRaid.SeedZero", "[ExtractionRaid] 씨앗이 0 이라 판을 열지 않습니다" );
            return nullopt;
        }
        // 아이템 정의는 보관함이 쥔 아이템 카탈로그 하나다.
        if ( catalog.validateItems( stash.getBag().getCatalog() ) == false )
            return nullopt;
        ExtractionRaidRun          run{ catalog, std::move( stash ) };
        const ExtractionRaidRules& rules = catalog.getRules();
        if ( run._player._health.initialize( makeHealthRules( rules._playerHealth ) ) == false )
            return nullopt;
        for ( const ExtractionRaidBotDef& def : catalog.getBots() )
        {
            // 참조 표(`data_catalog_references.xml`)가 카탈로그를 읽을 때 본다. 그 줄이 빠져도 걸음이 널을 따라가지 않게 여기서도 멈춘다.
            if ( catalog.findAmmo( def._ammo ) == nullptr )
            {
                SW_LOG_ERROR_ID( "ExtractionRaid.UnknownBotAmmo", "[ExtractionRaid] 봇 '%#' 의 탄 '%#' 이 <Ammo> 에 없어 판을 열지 않습니다", def._id.c_str(), def._ammo.c_str() );
                return nullopt;
            }
            ExtractionRaidBotState bot;
            if ( bot._body._health.initialize( makeHealthRules( def._health ) ) == false )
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
        for ( const ExtractionRaidSupplyDef& supply : catalog.getSupplies() )
        {
            (void)run._stash.supply( supply._item, supply._count ); // 보관함이 차 있으면 덜 채운다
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
            _position += move * ( _pCatalog->getRules()._playerSpeed * frameTime.count() );
        }
        if ( _phase == ExtractionRaidPhase::Raid )
        {
            updateRaid( frameTime, command );
            return;
        }
        updateBase( command );
        if ( isInBase() == false )
            deploy();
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
        return float2::getDistanceSquared( _position, float2{ base._x, base._z } ) <= base._radius * base._radius;
    }

    bool ExtractionRaidRun::isInExit() const
    {
        for ( const ExtractionRaidExitDef& exit : _pCatalog->getExits() )
        {
            if ( float2::getDistanceSquared( _position, float2{ exit._x, exit._z } ) <= exit._radius * exit._radius )
                return true;
        }
        return false;
    }

    bool ExtractionRaidRun::isInSight( const float2& eye, const float2& facing, const float2& target, float32 range, Radians halfAngle, float32 nearRadius )
    {
        return VisionConeComponent::isVisible( float3{ eye._x, 0.0f, eye._y }, float3{ facing._x, 0.0f, facing._y }, float3{ target._x, 0.0f, target._y }, range, halfAngle, nearRadius );
    }

    bool ExtractionRaidRun::isBotVisible( size_t index ) const
    {
        const ExtractionRaidRules& rules = _pCatalog->getRules();
        return isInSight( _position, _facing, _listBot[index]._position, rules._visionRange, rules._visionHalfAngle, rules._visionNearRadius );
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
        const Inventory& bag  = _stash.getBag();
        int32            tier = 0;
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot&          piece  = bag.getSlot( slot );
            const ExtractionRaidArmorDef* pArmor = piece.isEmpty() ? nullptr : _pCatalog->findArmor( piece._itemID );
            if ( pArmor != nullptr )
                tier = MathUtil::max( tier, pArmor->_tier );
        }
        return tier;
    }

    const ExtractionRaidAmmoDef* ExtractionRaidRun::findLoadedAmmo() const
    {
        const Inventory&             bag   = _stash.getBag();
        const ExtractionRaidAmmoDef* pBest = nullptr;
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot&         piece = bag.getSlot( slot );
            const ExtractionRaidAmmoDef* pAmmo = piece.isEmpty() ? nullptr : _pCatalog->findAmmo( piece._itemID );
            if ( pAmmo == nullptr )
                continue;
            if ( pBest == nullptr || pAmmo->_penetration > pBest->_penetration )
                pBest = pAmmo;
        }
        return pBest;
    }

    void ExtractionRaidRun::moveCursor()
    {
        const Inventory& tab       = _stash.getVaultTab();
        const int32      slotCount = tab.getSlotCount();
        for ( int32 step = 1; step <= slotCount; ++step )
        {
            const int32 slot = ( _cursor + step ) % slotCount;
            if ( tab.findFilledSlot( slot ) != nullptr )
            {
                _cursor = slot;
                return;
            }
        }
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
            const InventorySlot* pPiece = _stash.getVaultTab().findFilledSlot( _cursor );
            if ( pPiece != nullptr )
                (void)_stash.take( _cursor, pPiece->_count ); // 가방이 차 있으면 보관함에 남는다
        }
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
        const float32    range               = _pCatalog->getRules()._fireRange;
        float32          bestDistanceSquared = range * range;
        optional<size_t> best;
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
        const ExtractionRaidAmmoDef* pAmmo  = findLoadedAmmo();
        const optional<size_t>       target = findTarget();
        const bool                   bReady = _fire.isActive() == false && pAmmo != nullptr;
        // 보이지 않는 것은 겨눌 수 없다 — 등 뒤의 봇에는 탄을 쓰지 않는다.
        if ( bReady == false || target.has_value() == false )
            return false;
        if ( _stash.consume( pAmmo->_id, 1 ) == false )
            return false;
        const ExtractionRaidRules& rules = _pCatalog->getRules();
        _fire.start( rules._fireInterval );
        ++_shotCount;
        ExtractionRaidBotState& bot = _listBot[*target];
        const ExtractionRaidHit hit = pAmmo->computeHit( rules, _pCatalog->getBots()[*target]._armorTier );
        if ( hit._bBlocked )
            ++_blockedCount;
        bot._body.takeHit( rules, hit, _random.nextChance( pAmmo->_bleedChance ) );
        bot._body._health.discardEvents();
        bot._bAlerted = true;
        return true;
    }

    bool ExtractionRaidRun::tryLoot()
    {
        const float32 reach = _pCatalog->getRules()._interactRange;
        for ( size_t index = 0; index < _listCrateLeft.size(); ++index )
        {
            const ExtractionRaidCrateDef& crate    = _pCatalog->getCrateDefs()[index];
            const bool                    bInReach = float2::getDistanceSquared( _position, float2{ crate._x, crate._z } ) <= reach * reach;
            if ( bInReach && _listCrateLeft[index] > 0 )
            {
                const int32 taken = _stash.loot( crate._item, _listCrateLeft[index] );
                _listCrateLeft[index] -= taken;
                return taken > 0;
            }
        }
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            ExtractionRaidBotState& bot      = _listBot[index];
            const bool              bInReach = float2::getDistanceSquared( _position, bot._position ) <= reach * reach;
            const bool              bCorpse  = bot._body._health.isAlive() == false && bot._lootLeft > 0;
            if ( bInReach && bCorpse )
            {
                const int32 taken = _stash.loot( _pCatalog->getBots()[index]._loot, bot._lootLeft );
                bot._lootLeft -= taken;
                return taken > 0;
            }
        }
        return false;
    }

    bool ExtractionRaidRun::tryHeal()
    {
        const Inventory& bag = _stash.getBag();
        for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
        {
            const InventorySlot&         piece = bag.getSlot( slot );
            const ExtractionRaidHealDef* pHeal = piece.isEmpty() ? nullptr : _pCatalog->findHeal( piece._itemID );
            if ( pHeal == nullptr )
                continue;
            if ( _stash.consume( pHeal->_id, 1 ) == false )
                return false;
            (void)_player._health.heal( pHeal->_amount );
            if ( pHeal->_bStopsBleed )
                _player.stopBleed();
            return true;
        }
        return false;
    }

    void ExtractionRaidRun::updateBots( GameSeconds frameTime )
    {
        const ExtractionRaidRules& rules       = _pCatalog->getRules();
        const bool                 bPlayerSafe = isInBase();
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            ExtractionRaidBotState& bot = _listBot[index];
            bot._body.updateBleed( rules, frameTime );
            bot._body._health.discardEvents();
            if ( bot._body._health.isAlive() == false || _bPacified == SW_TRUE )
                continue;
            const ExtractionRaidBotDef& def = _pCatalog->getBots()[index];
            (void)bot._fire.update( frameTime ); // 끝났는지는 아래 isActive 로 본다
            // 기지 안의 플레이어는 보이지 않고, 쫓던 봇도 놓친다.
            if ( bPlayerSafe )
                bot._bAlerted = false;
            else if ( isInSight( bot._position, bot._facing, _position, def._sightRange, def._sightHalfAngle, def._hearRadius ) )
                bot._bAlerted = true;
            if ( bot._bAlerted == false )
                continue;
            bot._facing = ( _position - bot._position ).normalizedOr( bot._facing, MathUtil::kEpsilon );
            if ( float2::getDistanceSquared( bot._position, _position ) > def._fireRange * def._fireRange )
            {
                bot._position = float2::moveToward( bot._position, _position, def._speed * frameTime.count() );
                continue;
            }
            if ( bot._fire.isActive() )
                continue;
            bot._fire.start( def._fireInterval );
            if ( _random.nextChance( def._accuracy ) == false )
                continue;
            const ExtractionRaidAmmoDef& ammo = *_pCatalog->findAmmo( def._ammo ); // 있는지는 `make` 가 보았다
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

    void ExtractionRaidRun::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 몸 · 봇 · 상자 · 난수 · 정산 · 자리 · 시계 · 단계
        io.value( _stash );
        if ( io.isReading() == false || io.isOk() == false )
            return;
        // 봇 · 상자는 카탈로그의 같은 번호를 본다. 수가 다르면 다른 데이터의 상태다.
        const vector<ExtractionRaidBotDef>& listBotDef = _pCatalog->getBots();
        const bool                          bSameShape = _listBot.size() == listBotDef.size() && _listCrateLeft.size() == _pCatalog->getCrateDefs().size();
        if ( io.validate( bSameShape ) == false )
            return;
        // 체력 설정은 상태 칸이 아니다. 목록을 읽으며 새로 만든 봇에는 설정이 없어 카탈로그의 것을 다시 건다.
        if ( io.validate( _player._health.replaceSettings( makeHealthRules( _pCatalog->getRules()._playerHealth ) ) ) == false )
            return;
        for ( size_t index = 0; index < _listBot.size(); ++index )
        {
            if ( io.validate( _listBot[index]._body._health.replaceSettings( makeHealthRules( listBotDef[index]._health ) ) ) == false )
                return;
        }
        (void)io.validate( _position.isFinite() && _facing.isFinite() );
    }
} // namespace sw
