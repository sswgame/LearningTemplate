#include "pch.h"

#include "Game/Samples/Hub/Velmora/VelmoraEncounterGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureRegionCatalog.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Kits/Genre/Action/ActionBase/MonsterCatalog.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"

namespace sw
{
    namespace
    {
        struct VelmoraEncounterGameModeComponentInternal
        {
            /** @brief 맨손 피해입니다. 룸의 방어 공식은 0 이면 피해를 주지 않으므로(`DamageMath::applyArmor`) 최소 피해가 나게 1 을 싣는다. */
            static constexpr float32 kBareHandDamage = 1.0f;

            /** @brief 지역 표의 배치 줄을 액션 룸의 배치 줄로 옮깁니다(두 키트는 서로의 형식을 모른다). */
            static vector<ActionCombatRoomSpawnDef> makeRoomSpawns( const vector<AdventureSpawnDef>& listSpawn )
            {
                vector<ActionCombatRoomSpawnDef> listRoomSpawn;
                for ( const AdventureSpawnDef& spawn : listSpawn )
                {
                    listRoomSpawn.push_back( ActionCombatRoomSpawnDef{ spawn._monsterID, spawn._position } );
                }
                return listRoomSpawn;
            }

            /** @brief 룸이 이 지역에 있음을 이벤트에 싣는 자리입니다(문 · 클리어 이벤트가 지역 id 를 단다 — 지역마다 존 하나). 돌아갈 지역은 지는 때 정한다. */
            static ActionCombatRoomSite makeSite( const AdventureRegionDef& region )
            {
                return ActionCombatRoomSite{ string( region._id.c_str() ), string( region._id.c_str() ), string{} };
            }

            static ActionCombatRoomLayout makeLayout( const AdventureRegionDef& region )
            {
                ActionCombatRoomLayout layout;
                layout._listHallSpawn = makeRoomSpawns( region._listHallSpawn );
                layout._listBossSpawn = makeRoomSpawns( region._listBossSpawn );
                return layout;
            }

            /** @brief 이번에 휘두를 무기 칸입니다. 산(서버) 무기가 먼저이고, 부서진 서버 무기는 다른 것이 없을 때만 씁니다. */
            static optional<int32> findWeaponSlot( const Inventory& bag, const hashed_string& itemID )
            {
                optional<int32> local;
                optional<int32> broken;
                for ( int32 slot = 0; slot < bag.getSlotCount(); ++slot )
                {
                    const InventorySlot& held = bag.getSlot( slot );
                    if ( held.isEmpty() || held._itemID != itemID )
                        continue;
                    if ( held.isServerItem() && held._durability > 0.0f )
                        return slot;
                    optional<int32>& candidate = held.isServerItem() ? broken : local;
                    if ( candidate.has_value() == false )
                        candidate = slot;
                }
                return local.has_value() ? local : broken;
            }
        };
    } // namespace

    VelmoraEncounterGameModeComponent::VelmoraEncounterGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _room{}
        , _bAttackQueued{ SW_FALSE }
        , _bDashQueued{ SW_FALSE }
        , _bTargetHeld{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    VelmoraEncounterGameModeComponent::~VelmoraEncounterGameModeComponent() = default;

    bool VelmoraEncounterGameModeComponent::validateRegionMonsters( const AdventureRegionCatalog& regions )
    {
        const MonsterCatalog* const pMonsters = GameInstanceSubsystem::findSubsystem<const MonsterCatalog>();
        if ( pMonsters == nullptr )
        {
            SW_LOG_ERROR_ID( "Velmora.NoMonsters", "Velmora: the game has no monster catalog service - the region fights do not open" );
            return false;
        }
        bool bAllFound = true;
        for ( const AdventureRegionDef& region : regions.getAll() )
        {
            for ( const vector<AdventureSpawnDef>* pListSpawn : { &region._listHallSpawn, &region._listBossSpawn } )
            {
                for ( const AdventureSpawnDef& spawn : *pListSpawn )
                {
                    if ( pMonsters->find( spawn._monsterID ) != nullptr )
                        continue;
                    SW_LOG_ERROR_ID( "Velmora.UnknownMonster", "Velmora: region '%#' places monster '%#', which the monster catalog does not have", region._id.c_str(), spawn._monsterID.c_str() );
                    bAllFound = false;
                }
            }
        }
        return bAllFound;
    }

    bool VelmoraEncounterGameModeComponent::startGame()
    {
        // 판(지역 · 몸)은 앞에 붙은 디렉터가 연다 — 열리지 않았으면 여기서 대신 열지 않고 멈춘다.
        AdventureGameModeComponent* const pDirector = getOwner().getComponent<AdventureGameModeComponent>();
        if ( pDirector == nullptr || pDirector->isStarted() == false )
        {
            SW_LOG_ERROR_ID( "Velmora.DirectorNotOpen", "Velmora: the region fights cannot open - no started Adventure Game Mode in front of them on this object" );
            return false;
        }
        const AdventureRegionCatalog* const pRegions = pDirector->findRegions();
        if ( pRegions == nullptr || validateRegionMonsters( *pRegions ) == false )
            return false; // 지역 표는 디렉터가 열린 것으로 이미 있다, 빠진 종은 위에서 알렸다
        const GameObject* const pPlayerState = requirePlayerState();
        if ( pPlayerState == nullptr )
            return false; // 까닭은 베이스가 남겼다
        InventoryComponent* const pBag = PlayerComponentUtil::requireOn<InventoryComponent>( *pPlayerState );
        if ( pBag == nullptr )
            return false;
        // 시작 무기는 새 판에만 준다. 복원한 판에 부서진 무기가 다시 생기지 않게 하기 위해서다.
        if ( pBag->isFreshGame() && pBag->requireInventory().addItem( _weaponItem.key(), 1 ) != 1 )
        {
            SW_LOG_ERROR_ID( "Velmora.WeaponNotGranted", "Velmora: the weapon '%#' did not fit into the player bag - the region fights do not open", _weaponItem.c_str() );
            return false;
        }
        stopEncounter();
        return true;
    }

    void VelmoraEncounterGameModeComponent::applyTargeting( GameSeconds frameTime, AdventureGameModeComponent& director, ActionCombatRoomFrameInput& input )
    {
        const float2 position = director.getPlayerPosition();
        const float2 move     = director.getCommandMove();
        const float3 eye{ position._x, 0.0f, position._y };
        _room.collectLockCandidates( _listLockCandidate );
        const bool   bMoving = move.getLength() > FacingDirectionInfo::kAxisDeadZone;
        const float2 aim     = bMoving ? move : float2{ static_cast<float32>( FacingDirectionInfo::getStepX( input._facing ) ), static_cast<float32>( FacingDirectionInfo::getStepY( input._facing ) ) };
        const bool   bHeld   = _bTargetHeld == SW_TRUE;
        if ( bHeld && _targeting.isHeld() == false )
            (void)_targeting.press( eye, float3::fromHorizontal( aim ), _listLockCandidate ); // 못 잡으면 평행 주목이다
        else if ( bHeld == false && _targeting.isHeld() )
            _targeting.release();

        // 이동 입력을 대상 쪽이 앞인 틀로 옮긴다: x 는 대상을 도는 쪽(오른쪽 +), y 는 대상 쪽(앞 +). 대상이 없으면 월드 축 그대로다.
        float2 relativeMove = move;
        if ( _targeting.hasTarget() )
        {
            const float3  toTarget = _targeting.getTargetPosition() - eye;
            const float2  offset{ toTarget._x, toTarget._z };
            const float32 distance = offset.getLength();
            if ( distance > MathUtil::kEpsilon )
            {
                const float2 front = offset * ( 1.0f / distance );
                relativeMove       = float2{ move._x * front._y - move._y * front._x, move._x * front._x + move._y * front._y };
            }
        }
        const bool bWasInvulnerable = _targeting.isInvulnerable();
        (void)_targeting.update( eye, _listLockCandidate, relativeMove, input._bDashPressed == SW_TRUE, frameTime );
        if ( bWasInvulnerable == false && _targeting.isInvulnerable() )
            _room.extendPlayerInvulnerable( _targetingRules._evadeInvulnerable ); // 회피가 막 시작됐다 — 룸이 이 무적으로 피해를 막는다
        const float3 evade = _targeting.computeEvadeVelocity( eye, float3::fromHorizontal( aim ) ) * frameTime.count();
        if ( evade._x != 0.0f || evade._z != 0.0f )
            director.shovePlayer( float2{ evade._x, evade._z } );
        if ( _targeting.hasTarget() )
        {
            const float3 toTarget = _targeting.getTargetPosition() - eye;
            input._facing         = FacingDirectionInfo::fromOffset( toTarget._x, toTarget._z );
        }
    }

    void VelmoraEncounterGameModeComponent::applyWeaponStrike( GameSeconds frameTime, ActionCombatRoomFrameInput& input )
    {
        if ( _room.willAttackHit( frameTime, input ) == false )
            return; // 허공을 가른 휘두름은 무기가 닳지 않는다
        InventoryComponent* const pBag = findOnPlayerState<InventoryComponent>();
        if ( pBag == nullptr )
        {
            SW_LOG_ERROR_ID( "Velmora.BagGone", "Velmora: the player bag is gone while the game runs - the swing keeps the room rule damage" );
            return; // 시작이 가방을 요구했으므로 있을 수 없는 길이다
        }
        const AdventureGameModeComponent* const pDirector = getOwner().getComponent<AdventureGameModeComponent>();
        if ( pDirector != nullptr && pDirector->getStowedValue() != 0 )
        {
            input._attackDamage = VelmoraEncounterGameModeComponentInternal::kBareHandDamage; // 장비를 넣었다 — 맨손
            return;
        }
        Inventory&            bag  = pBag->requireInventory();
        const optional<int32> slot = VelmoraEncounterGameModeComponentInternal::findWeaponSlot( bag, _weaponItem.key() );
        if ( slot.has_value() == false )
        {
            input._attackDamage = VelmoraEncounterGameModeComponentInternal::kBareHandDamage; // 부서져 가방에 없다 — 맨손
            return;
        }
        AdventureWeaponWear weaponWear;
        weaponWear.setSettings( _weaponWearRules );
        const AdventureStrikeResult strike    = weaponWear.strike( bag, *slot, _room.getSettings()._playerAttackDamage );
        const int32                 fuseBonus = pDirector != nullptr ? pDirector->computeWeaponFuseBonus() : 0;
        input._attackDamage                   = strike._damage + static_cast<float32>( fuseBonus ); // 유물 '합치기' 로 무기에 붙인 재료
        if ( strike._bBroke == SW_TRUE )
            SW_LOG_INFO_ID( "Velmora.WeaponBroke", "[Velmora] the weapon '%#' broke on this swing", _weaponItem.c_str() );
        else if ( strike._bWarning == SW_TRUE )
            SW_LOG_INFO_ID( "Velmora.WeaponWarning", "[Velmora] the weapon '%#' is about to break (durability %#)", _weaponItem.c_str(), strike._durabilityLeft );
    }

    void VelmoraEncounterGameModeComponent::onGameStarted()
    {
        // 판을 열 때(`startGame`) 닫으면 디렉터가 먼저 되돌린 전투까지 지워 키 복원 뒤 첫 걸음이 싸움을 닫는다.
        // 이 판이 새로 열린 때만 닫아, 디렉터만 되돌아온 판에서 게이트가 닫힌 채 남지 않게 한다.
        if ( getDeferredStateRestore().isFreshGame() == false )
            return;
        if ( AdventureGameModeComponent* const pDirector = getOwner().getComponent<AdventureGameModeComponent>() )
            pDirector->cancelEncounter();
    }

    bool VelmoraEncounterGameModeComponent::submitCombatInput( bool bAttackPressed, bool bDashPressed, bool bTargetHeld )
    {
        if ( isStarted() == false )
            return false;
        if ( bAttackPressed )
            _bAttackQueued = SW_TRUE;
        if ( bDashPressed )
            _bDashQueued = SW_TRUE;
        _bTargetHeld = bTargetHeld ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool VelmoraEncounterGameModeComponent::strikeEnemy( uint32 index, float32 damage )
    {
        AdventureGameModeComponent* const pDirector = getOwner().getComponent<AdventureGameModeComponent>();
        ActionCombatRoomFrameResult       result;
        const bool                        bOpen = pDirector != nullptr && isFighting();
        if ( bOpen == false || _room.strikeEnemy( index, damage, result ) == false )
            return false;
        payDrops( result, *pDirector );
        return true;
    }

    optional<float32> VelmoraEncounterGameModeComponent::findWeaponDurability() const
    {
        const GameObject* const         pPlayer = findPlayerState();
        const InventoryComponent* const pBag    = pPlayer != nullptr ? pPlayer->getComponent<InventoryComponent>() : nullptr;
        if ( pBag == nullptr || pBag->isOpen() == false )
            return nullopt;
        const Inventory&      bag  = pBag->requireInventory();
        const optional<int32> slot = bag.findFirstSlot( _weaponItem.key() );
        return slot.has_value() ? bag.getSlot( *slot )._durability : 0.0f;
    }

    bool VelmoraEncounterGameModeComponent::wearWeapon( float32 amount )
    {
        InventoryComponent* const pBag = findOnPlayerState<InventoryComponent>();
        if ( pBag == nullptr || pBag->isOpen() == false )
            return false;
        Inventory&            bag  = pBag->requireInventory();
        const optional<int32> slot = bag.findFirstSlot( _weaponItem.key() );
        if ( slot.has_value() == false )
            return false;
        (void)bag.reduceSlotDurability( *slot, amount ); // 부서졌는지는 감시 값이 0 으로 답한다
        return true;
    }

    void VelmoraEncounterGameModeComponent::stopEncounter()
    {
        _room.clear();
        _bossDelay.clear();
        _targeting.initialize( _targetingRules ); // 규칙은 상태가 아니라 여기서 다시 받는다(상태 읽기 앞에 `startGame` 이 부른다)
        _region        = hashed_string{};
        _phase         = VelmoraPhase::Explore;
        _bAttackQueued = SW_FALSE;
        _bDashQueued   = SW_FALSE;
        _bTargetHeld   = SW_FALSE;
    }

    void VelmoraEncounterGameModeComponent::payDrops( const ActionCombatRoomFrameResult& result, AdventureGameModeComponent& director )
    {
        const MonsterCatalog* const pMonsters = GameInstanceSubsystem::findSubsystem<const MonsterCatalog>();
        if ( pMonsters == nullptr )
            return; // 서비스가 없으면 `startGame` 이 판을 열지 않았다
        for ( const hashed_string& monsterID : result._listDefeatedMonster )
        {
            const MonsterDef* const pMonster = pMonsters->find( monsterID );
            if ( pMonster == nullptr )
                continue;
            SW_LOG_INFO_ID( "Velmora.MonsterDefeated", "[Velmora] '%#' fell (bounty %# gold)", pMonster->_name, pMonster->getDrop( hashed_string( AdventureCampaign::kRewardGold ) ) );
            for ( const MonsterDropDef& drop : pMonster->_listDrop )
            {
                director.grantReward( drop._rewardID, drop._amount, monsterID );
            }
        }
    }

    void VelmoraEncounterGameModeComponent::beginBossWait( AdventureGameModeComponent& director )
    {
        _phase = VelmoraPhase::BossWait;
        _targeting.release(); // 보스 룸은 적 번호를 다시 매긴다 — 홀의 대상 번호가 보스를 가리키지 않게 놓는다
        _bossDelay.start( _bossDelayDuration );
        director.announceBoss();
    }

    void VelmoraEncounterGameModeComponent::startEncounter( const AdventureRegionDef& region, AdventureGameModeComponent& director )
    {
        _region = region._id;
        // 무기가 부서진 채 다음 싸움에 들어서면 대장간에서 새 무기를 받는다(받지 못하면 맨손의 최소 피해로 갇힌다).
        InventoryComponent* const pBag        = findOnPlayerState<InventoryComponent>();
        const bool                bWeaponGone = pBag != nullptr && pBag->requireInventory().hasItem( _weaponItem.key() ) == false;
        if ( bWeaponGone && pBag->requireInventory().addItem( _weaponItem.key(), 1 ) != 1 )
            SW_LOG_ERROR_ID( "Velmora.WeaponNotRegranted", "Velmora: the weapon '%#' could not be given again - the bag is full", _weaponItem.c_str() );
        _room.setSettings( _roomSettings ); // 룸 규칙에는 기본값이 없다 — 씬 데이터가 그대로 들어간다(ActionCombatGameModeComponent 와 같다). 변한 모습의 수치는 걸음이 덮는다
        _room.setSite( VelmoraEncounterGameModeComponentInternal::makeSite( region ) );
        _room.setLayout( VelmoraEncounterGameModeComponentInternal::makeLayout( region ) );
        if ( region._listHallSpawn.empty() )
        {
            beginBossWait( director );
            return;
        }
        _room.startHall();
        _phase = VelmoraPhase::Hall;
        SW_LOG_INFO_ID( "Velmora.HallStarted", "[Velmora] '%#': a fight with %# enemies", region._name, _room.getAliveEnemyCount() );
    }

    void VelmoraEncounterGameModeComponent::updateGame( GameSeconds frameTime )
    {
        ActionCombatRoomFrameInput input; // 시간이 멈춘 프레임은 GameModeComponent::runRules 가 걸렀다
        input._bAttackPressed = _bAttackQueued;
        input._bDashPressed   = _bDashQueued;
        _bAttackQueued        = SW_FALSE;
        _bDashQueued          = SW_FALSE;

        AdventureGameModeComponent* const   pDirector = getOwner().getComponent<AdventureGameModeComponent>();
        const AdventureRegionCatalog* const pRegions  = pDirector != nullptr ? pDirector->findRegions() : nullptr;
        if ( pDirector == nullptr || pRegions == nullptr )
            return;
        if ( _phase == VelmoraPhase::Explore )
        {
            if ( pDirector->getPendingEncounter().empty() )
                return;
            if ( const AdventureRegionDef* const pRegion = pDirector->openEncounter() )
                startEncounter( *pRegion, *pDirector );
        }
        // 디렉터가 전투를 닫았거나(복원) 다시 읽은 표가 그 지역을 잃었으면 싸움을 닫는다.
        const AdventureRegionDef* const pArena = pRegions->find( pDirector->getEncounterRegion() );
        if ( pArena == nullptr )
        {
            pDirector->cancelEncounter();
            stopEncounter();
            return;
        }
        if ( _phase == VelmoraPhase::BossWait )
        {
            if ( _bossDelay.update( frameTime ) )
            {
                _room.startBoss();
                _phase = VelmoraPhase::Boss;
                SW_LOG_INFO_ID( "Velmora.BossStarted", "[Velmora] '%#': the boss fight begins with %# enemies", pArena->_name, _room.getAliveEnemyCount() );
            }
            return;
        }
        input._playerPosition = pDirector->getPlayerPosition();
        input._facing         = pDirector->getFacing();
        // 겹세계의 변한 모습(늑대)은 무기를 쥐지 못해 그 수치를 적은 판에서만 몸의 수치로 싸운다
        const bool bTransformed = pDirector->getShadowWorld().isTransformed() && _transformedRoomSettings.has_value();
        _room.setSettings( bTransformed ? *_transformedRoomSettings : _roomSettings );
        applyTargeting( frameTime, *pDirector, input );
        if ( bTransformed == false )
            applyWeaponStrike( frameTime, input );
        const ActionCombatRoomFrameResult result = _room.update( frameTime, input );
        payDrops( result, *pDirector );
        // 적의 닿은 피해(`MonsterStatsDef::_atk`)는 4분의 1 하트 단위다.
        if ( result._damageToPlayer > 0 && pDirector->applyPlayerDamage( result._damageToPlayer ) )
        {
            ActionCombatRoomSite site = _room.getSite();
            site._returnMapPath       = string( pDirector->getRespawnRegion().c_str() ); // 일어선 지역이 돌아갈 곳이다(디렉터가 이미 옮겼다)
            _room.setSite( site );
            _room.onPlayerDefeated();
            stopEncounter();
            return;
        }
        if ( result._bClearedThisFrame == SW_FALSE )
            return;
        if ( _phase == VelmoraPhase::Hall && pArena->_listBossSpawn.empty() == false )
        {
            beginBossWait( *pDirector );
            SW_LOG_INFO_ID( "Velmora.HallCleared", "[Velmora] '%#': hall cleared, the boss comes in %# s", pArena->_name, _bossDelayDuration.toSeconds() );
            return;
        }
        pDirector->finishEncounter();
        _targeting.release(); // 다음 룸은 적 번호를 다시 매긴다 — 버튼을 누른 채 들어가도 옛 대상 번호를 쥐지 않는다
        _phase = VelmoraPhase::Explore;
        SW_LOG_INFO_ID( "Velmora.RegionCleared", "[Velmora] '%#' cleared%#", pArena->_name, result._bBossDefeated == SW_TRUE ? " - the boss fell" : "" );
    }

    void VelmoraEncounterGameModeComponent::serializeGameState( StateIO& io )
    {
        // 단계 · 보스 지연 · 모인 누름 · 지역은 상태 칸이다(`GameModeComponent::serializeState`, 열거자 밖 단계는 ENUM() 이 거절한다).
        // 룸은 지역 배치로 초기화한 새 룸에 읽는다(ActionCombatGameModeComponent 와 같은 길).
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        const AdventureRegionDef* pRegion = nullptr;
        if ( io.isReading() && _region.empty() == false )
        {
            const AdventureGameModeComponent* const pDirector = getOwner().getComponent<AdventureGameModeComponent>();
            const AdventureRegionCatalog* const     pRegions  = pDirector != nullptr ? pDirector->findRegions() : nullptr;
            if ( io.validate( pRegions != nullptr ) == false )
                return; // 판이 열리지 않은 디렉터에는 읽지 않는다
            pRegion = pRegions->find( _region );
            if ( pRegion == nullptr )
            {
                // 확장 팩을 끈 판: 그 지역의 적 종을 모를 수 있어 룸 구간을 길이로 건너뛰고 싸움을 닫는다. 디렉터도 빠진 지역의 전투를 닫는다.
                SW_LOG_WARNING_ID( "Velmora.EncounterRegionGone", "Velmora: the loaded fight is in region '%#', which is not in the region catalog (expansion off?) - the fight closes",
                                   _region.c_str() );
                io.validate( StateIO::readSection( io.getArchive() ).has_value() );
                io.end();
                if ( io.isOk() )
                    stopEncounter();
                return;
            }
        }
        io.section( kRoomFormat, [this, pRegion]( StateIO& roomIO )
        {
            (void)roomIO.valueInitialized( _room, [this, pRegion]( ActionCombatRoom& room )
            {
                room.setSettings( _roomSettings );
                if ( pRegion != nullptr )
                {
                    room.setSite( VelmoraEncounterGameModeComponentInternal::makeSite( *pRegion ) );
                    room.setLayout( VelmoraEncounterGameModeComponentInternal::makeLayout( *pRegion ) );
                }
                return true;
            } ); // 실패는 구간 입구가 바깥 아카이브로 옮긴다
        } );
        io.end();
    }
} // namespace sw
