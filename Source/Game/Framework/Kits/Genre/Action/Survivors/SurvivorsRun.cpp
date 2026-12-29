#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/Survivors/SurvivorsRun.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Gameplay/Progression/RunAccountProgress.h"

namespace sw
{
    namespace
    {
        struct SurvivorsRunInternal
        {
            // 판이 읽는 선택지 능력치(`RunUpgradeCatalog` 의 `<Stats>`)의 이름입니다. 그 밖의 이름을 적은 카탈로그로는 판을 열지 않는다.
            static constexpr utf8        kDamageStat[]      = "damage"; ///< 여기부터 넷은 무기 하나의 값
            static constexpr utf8        kCooldownStat[]    = "cooldown";
            static constexpr utf8        kRangeStat[]       = "range";
            static constexpr utf8        kCountStat[]       = "count";
            static constexpr utf8        kMightStat[]       = "might"; ///< 모든 무기의 피해 배율에 더한다
            static constexpr utf8        kHasteStat[]       = "haste";
            static constexpr utf8        kMaxHPStat[]       = "maxHP";
            static constexpr utf8        kSpeedStat[]       = "speed";
            static constexpr utf8        kMagnetStat[]      = "magnet";
            static constexpr utf8        kGoldBonusStat[]   = "greed";
            static constexpr utf8        kEnemyHealthStat[] = "enemyHealth";
            static constexpr utf8        kEnemySpeedStat[]  = "enemySpeed";
            static constexpr utf8        kEnemyDamageStat[] = "enemyDamage";
            static constexpr utf8        kSpawnRateStat[]   = "spawnRate";
            static constexpr const utf8* kArrStatName[]     = { kDamageStat, kCooldownStat, kRangeStat, kCountStat, kMightStat, kHasteStat, kMaxHPStat, kSpeedStat, kMagnetStat, kGoldBonusStat, kEnemyHealthStat, kEnemySpeedStat, kEnemyDamageStat, kSpawnRateStat };

            static constexpr const utf8* kStart            = "start";    ///< 준비의 시작 자리
            static constexpr const utf8* kContinue         = "continue"; ///< 죽음 · 승리 뒤의 한 자리
            static constexpr const utf8* kRefund           = "refund";   ///< 준비의 영구 강화 환불 자리
            static constexpr const utf8* kHorde            = "Horde";
            static constexpr const utf8* kElite            = "Elite";
            static constexpr const utf8* kShrine           = "Shrine";
            static constexpr const utf8* kChaos            = "Chaos";
            static constexpr const utf8* kBoss             = "Boss";
            static constexpr const utf8* kArea             = "area"; ///< 무기 행동 — 범위 안 모두
            static constexpr float32     kMinCooldownScale = 0.1f;   ///< 가속이 줄일 수 있는 재장전의 바닥
            static constexpr float32     kHordeWeight      = 4.0f;
            static constexpr float32     kChoiceWeight     = 2.0f;
            static constexpr int32       kLastFloor        = -1; ///< 음수 층 번호는 끝에서 센다

            static RunNodeRule makeNodeRule( const utf8* pType, float32 weight )
            {
                RunNodeRule rule;
                rule._type   = hashed_string( pType );
                rule._weight = weight;
                return rule;
            }
        };
    } // namespace

    bool SurvivorsRun::initialize( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, uint32 seed )
    {
        if ( catalog.find( rules._startWeaponID ) == nullptr )
        {
            SW_LOG_ERROR_ID( "Survivors.StartWeaponMissing", "Survivors: the catalog has no start weapon '%#'", rules._startWeaponID.c_str() );
            return false;
        }
        if ( catalog.validateStatNames( SurvivorsRunInternal::kArrStatName ) == false )
            return false;
        *this   = SurvivorsRun{};
        _random = DeterministicRandom32{ seed };
        makePrepareChoices( catalog );
        return true;
    }

    bool SurvivorsRun::choose( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, int32 slot )
    {
        const bool bInRow = 0 <= slot && slot < static_cast<int32>( _listChoice.size() );
        if ( bInRow == false )
            return false;
        const hashed_string id = _listChoice[static_cast<size_t>( slot )];
        switch ( _phase )
        {
            case SurvivorsPhase::Prepare:
            {
                if ( slot == kStartSlot )
                    return startRun( catalog, rules );
                if ( id == hashed_string( SurvivorsRunInternal::kRefund ) )
                {
                    if ( _permanent.refund( catalog, _gold ) == false )
                        return false;
                    makePrepareChoices( catalog );
                    return true;
                }
                const RunUpgradeDef* pDef = catalog.find( id );
                if ( pDef == nullptr )
                    return false;
                if ( pDef->_type == RunUpgradeType::Keepsake )
                {
                    if ( _bondBuild.getRank( id ) == 0 && _bondBuild.take( catalog, id ) == false )
                        return false;
                    _keepsakeID = id;
                    return true;
                }
                if ( pDef->_type == RunUpgradeType::Condition )
                    return _conditions.cycle( catalog, id );         // 최대 랭크에서 다시 고르면 끈다
                if ( _permanent.buy( catalog, id, _gold ) == false ) // 영구 강화는 금화를 낸다
                    return false;
                makePrepareChoices( catalog ); // 처음 사면 환불 자리가 생긴다
                return true;
            }
            case SurvivorsPhase::LevelUp:
            {
                if ( _build.take( catalog, id, &_permanent ) == false )
                    return false;
                computeStats( catalog, rules );
                --_pendingLevelCount;
                if ( _pendingLevelCount > 0 )
                    rollLevelChoices( catalog );
                if ( _pendingLevelCount <= 0 )
                {
                    _listChoice.clear();
                    _phase = SurvivorsPhase::Playing;
                }
                return true;
            }
            case SurvivorsPhase::Path:
            {
                vector<int32> listNode;
                _map.collectChoices( listNode );
                if ( slot >= static_cast<int32>( listNode.size() ) )
                    return false;
                enterNode( catalog, rules, listNode[static_cast<size_t>( slot )] );
                return true;
            }
            case SurvivorsPhase::Fallen:
            case SurvivorsPhase::Victory:
            {
                _phase = SurvivorsPhase::Prepare;
                makePrepareChoices( catalog );
                return true;
            }
            case SurvivorsPhase::Playing:
            {
                return false;
            }
        }
        return false;
    }

    bool SurvivorsRun::reroll( const RunUpgradeCatalog& catalog )
    {
        if ( _phase != SurvivorsPhase::LevelUp || _rerollLeft <= 0 )
            return false;
        --_rerollLeft;
        rollLevelChoices( catalog );
        return true;
    }

    bool SurvivorsRun::banish( const RunUpgradeCatalog& catalog, int32 slot )
    {
        const bool bInRow = 0 <= slot && slot < static_cast<int32>( _listChoice.size() );
        if ( _phase != SurvivorsPhase::LevelUp || _banishLeft <= 0 )
            return false;
        if ( bInRow == false )
            return false;
        --_banishLeft;
        _build.banish( _listChoice[static_cast<size_t>( slot )] );
        rollLevelChoices( catalog );
        return true;
    }

    int32 SurvivorsRun::getFloor() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_floor : RunMap::kStart;
    }

    hashed_string SurvivorsRun::getNodeType() const
    {
        const RunNode* pNode = _map.findNode( _map.getCurrent() );
        return pNode != nullptr ? pNode->_type : hashed_string{};
    }

    bool SurvivorsRun::takeUpgrade( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, const hashed_string& id, int32 rankCount )
    {
        if ( _phase != SurvivorsPhase::Playing )
            return false;
        bool bTaken = rankCount > 0;
        for ( int32 rank = 0; rank < rankCount && bTaken; ++rank )
        {
            bTaken = _build.take( catalog, id, &_permanent );
        }
        computeStats( catalog, rules );
        return bTaken;
    }

    bool SurvivorsRun::skipSegment( const SurvivorsRules& rules )
    {
        if ( _phase != SurvivorsPhase::Playing )
            return false;
        _segmentElapsed = rules._segmentTime;
        return true;
    }

    bool SurvivorsRun::hurtPlayer( float32 damage )
    {
        if ( _phase != SurvivorsPhase::Playing )
            return false;
        (void)DepletionUtil::take( _playerHP, damage ); // 다음 걸음이 0 을 보고 판을 끝낸다
        return true;
    }

    void SurvivorsRun::makePrepareChoices( const RunUpgradeCatalog& catalog )
    {
        _listChoice.clear();
        _listChoice.push_back( hashed_string( SurvivorsRunInternal::kStart ) );
        for ( const RunUpgradeType type : { RunUpgradeType::Keepsake, RunUpgradeType::Condition, RunUpgradeType::Permanent } )
        {
            for ( const RunUpgradeDef& def : catalog.getAll() )
            {
                if ( def._type == type )
                    _listChoice.push_back( def._id );
            }
        }
        if ( _permanent._listRank.empty() == false )
            _listChoice.push_back( hashed_string( SurvivorsRunInternal::kRefund ) );
    }

    bool SurvivorsRun::startRun( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules )
    {
        // 지도를 먼저 긋는다. 긋지 못하면 준비 단계의 선택지와 값이 그대로 남는다
        const vector<RunNodeRule> listNodeRule = { SurvivorsRunInternal::makeNodeRule( SurvivorsRunInternal::kHorde, SurvivorsRunInternal::kHordeWeight ),
                                                   SurvivorsRunInternal::makeNodeRule( SurvivorsRunInternal::kElite, SurvivorsRunInternal::kChoiceWeight ),
                                                   SurvivorsRunInternal::makeNodeRule( SurvivorsRunInternal::kShrine, SurvivorsRunInternal::kChoiceWeight ),
                                                   SurvivorsRunInternal::makeNodeRule( SurvivorsRunInternal::kChaos, SurvivorsRunInternal::kChoiceWeight ) };
        // 첫 층은 무리, 마지막 층(-1)은 보스. 층이 하나면 뒤의 보스가 이긴다.
        const vector<RunForcedFloorDef> listForced = {
            RunForcedFloorDef{hashed_string( SurvivorsRunInternal::kHorde ),                                0},
            RunForcedFloorDef{ hashed_string( SurvivorsRunInternal::kBoss ), SurvivorsRunInternal::kLastFloor}
        };
        const RunMapRules mapRules = RunMapRules::make( rules._floorCount, rules._columnCount, rules._pathCount, listNodeRule, listForced );
        if ( _map.generate( mapRules, static_cast<uint32>( _random.nextInt( 1, MathUtil::kMaxInt32 ) ) ) == false )
            return false; // 까닭은 `generate` 가 남겼다

        _build = _conditions;
        if ( _keepsakeID.empty() == false )
        {
            SkillRank keepsake;
            keepsake._id   = _keepsakeID;
            keepsake._rank = getKeepsakeRank();
            _build._listRank.push_back( keepsake );
        }
        (void)_build.take( catalog, rules._startWeaponID ); // 초기화가 카탈로그에 있음을 봤다
        _listEnemy.clear();
        _listGem.clear();
        _listWeaponTimer.clear();
        _listChoice.clear();
        _level             = LevelProgress{};
        _playerPosition    = float2{};
        _wound             = 0.0f;
        _playerHP          = 0.0f;
        _playerMaxHP       = 0.0f;
        _stepRemainder     = 0.0f;
        _runElapsed        = 0.0f;
        _spawnRemainder    = 0.0f;
        _killCount         = 0;
        _pendingLevelCount = 0;
        _rerollLeft        = rules._rerollCount;
        _banishLeft        = rules._banishCount;
        computeStats( catalog, rules );
        _playerHP = _playerMaxHP;

        vector<int32> listNode;
        _map.collectChoices( listNode ); // 그은 지도의 첫 층에는 길이 지나간 노드가 하나 이상 있다
        enterNode( catalog, rules, listNode.front() );
        return true;
    }

    void SurvivorsRun::enterNode( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, int32 nodeIndex )
    {
        if ( _map.moveTo( nodeIndex ) == false )
            return;
        const hashed_string type = _map.findNode( nodeIndex )->_type;
        _phase                   = SurvivorsPhase::Playing;
        _listChoice.clear();
        _segmentElapsed    = 0.0f;
        _segmentSpawnScale = type == hashed_string( SurvivorsRunInternal::kHorde ) ? rules._hordeScale : 1.0f;
        if ( type == hashed_string( SurvivorsRunInternal::kShrine ) )
        {
            _wound = 0.0f;
            computeStats( catalog, rules );
            _playerHP = _playerMaxHP;
        }
        if ( type == hashed_string( SurvivorsRunInternal::kChaos ) )
        {
            // 저주가 붙은 축복 하나를 바로 받는다.
            vector<hashed_string> listPick;
            _build.roll( catalog, RunBuild::makeMask( RunUpgradeType::Boon ), static_cast<int32>( catalog.getCount() ), _random, listPick, &_permanent );
            for ( const hashed_string& id : listPick )
            {
                if ( catalog.find( id )->_curseRooms > 0 && _build.take( catalog, id, &_permanent ) )
                    break;
            }
            computeStats( catalog, rules );
        }
        const bool bElite = type == hashed_string( SurvivorsRunInternal::kElite ) || type == hashed_string( SurvivorsRunInternal::kBoss );
        if ( bElite )
        {
            for ( int32 index = 0; index < rules._eliteCount; ++index )
            {
                const float32 angle = MathUtil::kTwoPi * static_cast<float32>( index ) / static_cast<float32>( rules._eliteCount );
                (void)spawnEnemy( rules, float2{ _playerPosition._x + MathUtil::cos( angle ) * rules._spawnRadius, _playerPosition._y + MathUtil::sin( angle ) * rules._spawnRadius }, true );
            }
        }
    }

    bool SurvivorsRun::spawnEnemy( const SurvivorsRules& rules, const float2& position, bool bElite )
    {
        if ( getEnemyCount() >= rules._maxEnemyCount )
            return false;
        SurvivorsEnemy enemy;
        enemy._position = position;
        enemy._bElite   = bElite;
        enemy._hp       = rules._enemyHP * ( 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kEnemyHealthStat ) ) ) * ( bElite ? rules._eliteScale : 1.0f );
        _listEnemy.push_back( enemy );
        return true;
    }

    void SurvivorsRun::computeStats( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules )
    {
        _stats.clear();
        _permanent.computeStats( catalog, _stats );
        _build.computeStats( catalog, _stats );
        const float32 maxHP = MathUtil::max( 1.0f, rules._playerHP + _stats.getValue( hashed_string( SurvivorsRunInternal::kMaxHPStat ) ) - _wound );
        DepletionUtil::setMaximum( _playerHP, _playerMaxHP, maxHP );
    }

    void SurvivorsRun::update( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, float32 deltaSeconds, const float2& move )
    {
        if ( _phase != SurvivorsPhase::Playing )
            return;
        _stepRemainder += deltaSeconds;
        // 반올림으로 걸음이 하나 밀리지 않게 반 걸음의 여유를 둔다.
        while ( _stepRemainder >= kStepSeconds * 0.5f && _phase == SurvivorsPhase::Playing )
        {
            _stepRemainder -= kStepSeconds;
            step( catalog, rules, move );
        }
    }

    void SurvivorsRun::step( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules, const float2& move )
    {
        const float32 speed = rules._playerSpeed * ( 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kSpeedStat ) ) );
        const float32 limit = rules._arenaHalfExtent;
        _playerPosition._x  = MathUtil::clamp( _playerPosition._x + move._x * speed * kStepSeconds, -limit, limit );
        _playerPosition._y  = MathUtil::clamp( _playerPosition._y + move._y * speed * kStepSeconds, -limit, limit );
        _segmentElapsed += kStepSeconds;
        _runElapsed += kStepSeconds;

        spawnWave( rules );
        moveEnemies( rules );
        attack( catalog );
        removeDeadEnemies( rules );
        collectGems( rules );

        if ( _playerHP <= 0.0f )
        {
            fall( catalog, rules );
            return;
        }
        if ( _segmentElapsed >= rules._segmentTime )
        {
            endSegment( catalog, rules );
            return;
        }
        if ( _pendingLevelCount > 0 )
        {
            rollLevelChoices( catalog );
            if ( _pendingLevelCount > 0 )
                _phase = SurvivorsPhase::LevelUp;
        }
    }

    void SurvivorsRun::spawnWave( const SurvivorsRules& rules )
    {
        const float32 rate = ( rules._spawnPerSecond + rules._spawnGrowthPerSecond * _runElapsed ) * _segmentSpawnScale * ( 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kSpawnRateStat ) ) );
        _spawnRemainder += rate * kStepSeconds;
        while ( _spawnRemainder >= 1.0f )
        {
            _spawnRemainder -= 1.0f;
            const float32 angle = _random.nextRange( 0.0f, MathUtil::kTwoPi );
            const float2  position{ _playerPosition._x + MathUtil::cos( angle ) * rules._spawnRadius, _playerPosition._y + MathUtil::sin( angle ) * rules._spawnRadius };
            if ( spawnEnemy( rules, position, false ) == false )
                _spawnRemainder = 0.0f; // 가득 찬 동안 밀린 몫은 쌓지 않는다
        }
    }

    void SurvivorsRun::moveEnemies( const SurvivorsRules& rules )
    {
        const float32 speed         = rules._enemySpeed * ( 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kEnemySpeedStat ) ) );
        const float32 contactSquare = rules._contactRadius * rules._contactRadius;
        int32         contactCount  = 0;
        // shortcut: 한 스레드 반복. 적이 만 단위가 되면 자리 갱신을 `EngineThreadAccess::parallelFor` 로 나눈다(쓰는 것은 제 칸뿐).
        for ( SurvivorsEnemy& enemy : _listEnemy )
        {
            enemy._position = float2::moveToward( enemy._position, _playerPosition, speed * kStepSeconds );
            if ( float2::getDistanceSquared( enemy._position, _playerPosition ) <= contactSquare )
                ++contactCount;
        }
        if ( contactCount == 0 )
            return;
        const float32 damage = static_cast<float32>( contactCount ) * rules._enemyDamagePerSecond * ( 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kEnemyDamageStat ) ) ) * kStepSeconds;
        const float32 wound  = damage * rules._woundRatio;
        _wound += wound;
        DepletionUtil::take( _playerHP, damage );
        DepletionUtil::setMaximum( _playerHP, _playerMaxHP, MathUtil::max( 1.0f, _playerMaxHP - wound ) );
    }

    void SurvivorsRun::attack( const RunUpgradeCatalog& catalog )
    {
        const float32           might         = 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kMightStat ) );
        const float32           cooldownScale = MathUtil::max( SurvivorsRunInternal::kMinCooldownScale, 1.0f - _stats.getValue( hashed_string( SurvivorsRunInternal::kHasteStat ) ) );
        vector<SurvivorsEnemy*> listHit; // 이번 걸음의 무기들이 함께 쓴다
        for ( const SkillRank& rank : _build._listRank )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef == nullptr || pDef->_behavior.empty() )
                continue;
            SurvivorsWeaponTimer* pTimer = VectorUtil::findBy<&SurvivorsWeaponTimer::_id>( _listWeaponTimer, rank._id );
            if ( pTimer == nullptr )
            {
                SurvivorsWeaponTimer timer;
                timer._id = rank._id;
                _listWeaponTimer.push_back( timer );
                pTimer = &_listWeaponTimer.back();
            }
            pTimer->_remaining -= kStepSeconds;
            if ( pTimer->_remaining > 0.0f )
                continue;
            StatBlock weapon;
            pDef->addStats( rank._rank, weapon );
            pTimer->_remaining        = weapon.getValue( hashed_string( SurvivorsRunInternal::kCooldownStat ) ) * cooldownScale;
            const float32 damage      = weapon.getValue( hashed_string( SurvivorsRunInternal::kDamageStat ) ) * might;
            const float32 range       = weapon.getValue( hashed_string( SurvivorsRunInternal::kRangeStat ) );
            const float32 rangeSquare = range * range;
            if ( pDef->_behavior == hashed_string( SurvivorsRunInternal::kArea ) )
            {
                for ( SurvivorsEnemy& enemy : _listEnemy )
                {
                    if ( float2::getDistanceSquared( enemy._position, _playerPosition ) <= rangeSquare )
                        (void)DepletionUtil::take( enemy._hp, damage );
                }
                continue;
            }
            // 가까운 적부터 `count` 를 친다. 적을 한 번만 훑으며 가까운 순서의 짧은 줄을 채운다(발사 수만큼 다시 훑지 않는다).
            listHit.clear();
            const size_t count = static_cast<size_t>( MathUtil::max( 0, static_cast<int32>( weapon.getValue( hashed_string( SurvivorsRunInternal::kCountStat ) ) ) ) );
            for ( SurvivorsEnemy& enemy : _listEnemy )
            {
                const float32 distance = float2::getDistanceSquared( enemy._position, _playerPosition );
                if ( enemy._hp <= 0.0f || distance > rangeSquare )
                    continue;
                size_t slot = listHit.size();
                while ( slot > 0 && distance < float2::getDistanceSquared( listHit[slot - 1]->_position, _playerPosition ) )
                {
                    --slot;
                }
                if ( slot >= count )
                    continue;
                if ( listHit.size() == count )
                    listHit.pop_back();
                listHit.insert( listHit.begin() + static_cast<ptrdiff_t>( slot ), &enemy );
            }
            for ( SurvivorsEnemy* pEnemy : listHit )
            {
                (void)DepletionUtil::take( pEnemy->_hp, damage );
            }
        }
    }

    void SurvivorsRun::removeDeadEnemies( const SurvivorsRules& rules )
    {
        for ( size_t index = 0; index < _listEnemy.size(); )
        {
            const SurvivorsEnemy& enemy = _listEnemy[index];
            if ( enemy._hp > 0.0f )
            {
                ++index;
                continue;
            }
            SurvivorsGem gem;
            gem._position = enemy._position;
            gem._xp       = static_cast<int32>( static_cast<float32>( rules._gemXP ) * ( enemy._bElite ? rules._eliteScale : 1.0f ) );
            // 뷰의 인스턴스 자리만큼만 바닥에 둔다. 넘친 경험치는 보석 하나에 얹는다(뱀파이어 서바이버의 붉은 보석)
            if ( getGemCount() < rules._maxEnemyCount )
                _listGem.push_back( gem );
            else
                _listGem.back()._xp += gem._xp;
            ++_killCount;
            VectorUtil::removeAtSwap( _listEnemy, index );
        }
    }

    void SurvivorsRun::collectGems( const SurvivorsRules& rules )
    {
        const float32 magnet       = rules._magnetRadius * ( 1.0f + _stats.getValue( hashed_string( SurvivorsRunInternal::kMagnetStat ) ) );
        const float32 magnetSquare = magnet * magnet;
        const float32 pickupSquare = rules._pickupRadius * rules._pickupRadius;
        int64         gainedXP     = 0;
        for ( size_t index = 0; index < _listGem.size(); )
        {
            SurvivorsGem& gem      = _listGem[index];
            const float32 distance = float2::getDistanceSquared( gem._position, _playerPosition );
            if ( distance <= pickupSquare )
            {
                gainedXP += gem._xp;
                ++_collectedGemCount;
                VectorUtil::removeAtSwap( _listGem, index );
                continue;
            }
            if ( distance <= magnetSquare )
                gem._position = float2::moveToward( gem._position, _playerPosition, rules._gemSpeed * kStepSeconds );
            ++index;
        }
        if ( gainedXP == 0 )
            return;
        // 곡선은 레벨마다 값을 검사하며 만들어 비싸다. 주운 걸음에만 만든다
        ExperienceCurve       curve;
        ExperienceCurveParams params;
        params._base     = rules._xpBase;
        params._linear   = rules._xpLinear;
        params._maxLevel = rules._maxLevel;
        if ( curve.setFormula( params ) )
            _pendingLevelCount += _level.addXP( curve, gainedXP );
    }

    void SurvivorsRun::rollLevelChoices( const RunUpgradeCatalog& catalog )
    {
        const uint32 typeMask = RunBuild::makeMask( RunUpgradeType::Boon ) | RunBuild::makeMask( RunUpgradeType::Weapon ) | RunBuild::makeMask( RunUpgradeType::Passive ) | RunBuild::makeMask( RunUpgradeType::Evolution );
        _build.roll( catalog, typeMask, kLevelChoiceCount, _random, _listChoice, &_permanent );
        if ( _listChoice.empty() == false )
            return;
        _pendingLevelCount = 0; // 더 고를 것이 없으면 레벨만 오른다
        if ( _phase == SurvivorsPhase::LevelUp )
            _phase = SurvivorsPhase::Playing; // 제외로 선택지가 비었다
    }

    void SurvivorsRun::endSegment( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules )
    {
        _build.clearRoom();
        computeStats( catalog, rules );
        _listEnemy.clear();
        _listGem.clear();
        if ( _map.isFinished() )
        {
            settleRun( catalog, rules );
            const int32 heat = getHeat( catalog );
            _gold += rules._heatBountyGold * MathUtil::max( 0, heat - _heatCleared );
            _heatCleared = MathUtil::max( _heatCleared, heat );
            _phase       = SurvivorsPhase::Victory;
            _listChoice.assign( 1, hashed_string( SurvivorsRunInternal::kContinue ) );
            return;
        }
        vector<int32> listNode;
        _map.collectChoices( listNode );
        _listChoice.clear();
        for ( const int32 node : listNode )
        {
            _listChoice.push_back( _map.findNode( node )->_type );
        }
        _phase = SurvivorsPhase::Path;
    }

    void SurvivorsRun::fall( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules )
    {
        ++_deathCount;
        settleRun( catalog, rules );
        _playerHP = 0.0f;
        _phase    = SurvivorsPhase::Fallen;
        _listChoice.assign( 1, hashed_string( SurvivorsRunInternal::kContinue ) );
    }

    void SurvivorsRun::settleRun( const RunUpgradeCatalog& catalog, const SurvivorsRules& rules )
    {
        const float32 bonus    = 1.0f + rules._heatGoldBonus * static_cast<float32>( getHeat( catalog ) ) + _stats.getValue( hashed_string( SurvivorsRunInternal::kGoldBonusStat ) );
        const int32   baseGold = _killCount / rules._killsPerGold; // 처치 수는 온 금화로 먼저 바꾼다(나머지는 버린다)
        _gold += static_cast<int32>( static_cast<float32>( baseGold ) * bonus );
        if ( _keepsakeID.empty() == false )
            (void)_bondBuild.take( catalog, _keepsakeID ); // 최대 랭크면 그대로다
    }

    RunAccountProgress SurvivorsRun::captureProgress() const
    {
        RunAccountProgress progress;
        progress._permanent   = _permanent;
        progress._conditions  = _conditions;
        progress._bondBuild   = _bondBuild;
        progress._keepsakeID  = _keepsakeID;
        progress._gold        = _gold;
        progress._deathCount  = _deathCount;
        progress._heatCleared = _heatCleared;
        return progress;
    }

    void SurvivorsRun::applyProgress( const RunUpgradeCatalog& catalog, const RunAccountProgress& progress )
    {
        _permanent   = progress._permanent;
        _conditions  = progress._conditions;
        _bondBuild   = progress._bondBuild;
        _keepsakeID  = progress._keepsakeID;
        _gold        = progress._gold;
        _deathCount  = progress._deathCount;
        _heatCleared = progress._heatCleared;
        if ( _phase == SurvivorsPhase::Prepare )
            makePrepareChoices( catalog );
    }

    void SurvivorsRun::serializeState( StateIO& io )
    {
        io.reflected( *this );
    }
} // namespace sw
