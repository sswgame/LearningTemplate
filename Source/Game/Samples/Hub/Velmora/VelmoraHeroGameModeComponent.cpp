#include "pch.h"

#include "Game/Samples/Hub/Velmora/VelmoraHeroGameModeComponent.h"

#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/UI/Interface/ISubtitleSink.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureCampaign.h"
#include "Game/Framework/Kits/Genre/Action/ActionAdventure/Component/AdventureGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/GameState/GameStateComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/Combat/ExplosiveBarrelComponent.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Samples/Hub/Velmora/VelmoraEncounterGameModeComponent.h"

namespace sw
{
    namespace
    {
        struct VelmoraHeroGameModeComponentInternal
        {
            static const hashed_string& getGoldID()
            {
                static const hashed_string kGold{ AdventureCampaign::kRewardGold };
                return kGold;
            }
            // `BarkState` 는 다른 모듈(DLL)이 내보내는 클래스라 그 멤버의 주소는 상수식이 아니다.
            static inline const utf8* const kArrBarkEvent[] = { BarkState::kEnemyAlertEvent, BarkState::kEnemyBodyEvent, BarkState::kEnemyCallEvent, BarkState::kEnragedEvent, BarkState::kFinisherEvent,
                                                                BarkState::kAssistEvent, BarkState::kPerfectCatchEvent, BarkState::kPuzzleSolvedEvent, BarkState::kCollectibleEvent };

            static float3 makeHandPosition( const float2& player, float32 jumpHeight ) { return float3{ player._x, kHandHeight + jumpHeight, player._y }; }

            static constexpr float32  kHandHeight     = 1.0f;
            static constexpr float32  kBarrelRadius   = 0.6f;
            static constexpr float32  kBarrelDamage   = 100.0f;
            static constexpr uint32   kBarrelID       = 0xFFFF;
            static constexpr float32  kPickupRange    = 1.0f;
            static constexpr float32  kBenchRange     = 2.5f;
            static constexpr float32  kLeverRange     = 6.0f;
            static constexpr float32  kWalkSpeed      = 6.5f;
            static constexpr float32  kFollowGap      = 1.5f;
            static constexpr float32  kArriveRange    = 0.2f;
            static constexpr float32  kFallSpeed      = 6.0f;
            static constexpr float32  kFinisherDamage = 100000.0f; ///< 처형은 남은 체력과 방어를 넘는다
            static constexpr Duration kAirborneGrace  = Duration::fromMilliseconds( 100 );
            static constexpr Duration kFinisherShot   = Duration::fromMilliseconds( 1200 );

            static void walk( float2& inoutPosition, const float2& goal, float32 step )
            {
                const float2  offset   = goal - inoutPosition;
                const float32 distance = offset.getLength();
                if ( distance <= MathUtil::kLooseEpsilon )
                    return;
                inoutPosition = distance <= step ? goal : inoutPosition + offset * ( step / distance );
            }
        };
    } // namespace

    VelmoraHeroGameModeComponent::VelmoraHeroGameModeComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _awakeCount{ 0 }
        , _pRecipes{}
        , _pHitHaptic{}
        , _pMetalHaptic{}
        , _pWoodHaptic{}
        , _pBarkLines{}
        , _pCrafter{}
        , _weapon{}
        , _barkState{}
        , _listenMode{}
        , _gadget{}
        , _command{}
        , _bFightSeen{ SW_FALSE }
        , _bLeverOrdered{ SW_FALSE }
        , _listEnemy{}
        , _listHeardPosition{}
        , _lineID{}
    {
    }

    VelmoraHeroGameModeComponent::~VelmoraHeroGameModeComponent() = default;

    bool VelmoraHeroGameModeComponent::startGame()
    {
        const AdventureGameModeComponent* const        pDirector  = getOwner().getComponent<AdventureGameModeComponent>();
        const VelmoraEncounterGameModeComponent* const pEncounter = getOwner().getComponent<VelmoraEncounterGameModeComponent>();
        const bool                                     bOpen      = pDirector != nullptr && pDirector->isStarted() && pEncounter != nullptr && pEncounter->isStarted();
        if ( bOpen == false )
        {
            SW_LOG_ERROR_ID( "VelmoraHero.DirectorsNotOpen", "Velmora hero: no started Adventure and Velmora Encounter Game Modes in front of it on this object" );
            return false;
        }
        if ( loadRequired( _barkLines, _pBarkLines ) == false ||
             BarkState::validateEvents( _pBarkLines->getLines(), VelmoraHeroGameModeComponentInternal::kArrBarkEvent, getOwner().getName().c_str() ) == false )
            return false;
        if ( followBoundCatalog( _pRecipes ) == false || loadRequired( _hitHaptic, _pHitHaptic ) == false )
            return false;
        if ( loadRequired( _metalHaptic, _pMetalHaptic ) == false || loadRequired( _woodHaptic, _pWoodHaptic ) == false )
            return false;
        _pCrafter   = make_unique<Crafter>( *_pRecipes );
        _weapon     = ReturningWeapon{};
        _barkState  = BarkState{};
        _listenMode = ListenMode{};
        _gadget     = GadgetSlot{};
        _command    = Command{};
        _listEnemy.clear();
        _listHeardPosition.clear();
        _listNewlyAwake.clear();
        _finisherShot  = Countdown{};
        _upgrading     = Countdown{};
        _lineID        = hashed_string{};
        _awakeCount    = 0;
        _bFightSeen    = SW_FALSE;
        _bLeverOrdered = SW_FALSE;
        return true;
    }

    bool VelmoraHeroGameModeComponent::submitHeroInput( const Command& command )
    {
        if ( isStarted() == false )
            return false;
        _command._bThrow      = _command._bThrow || command._bThrow;
        _command._bRage       = _command._bRage || command._bRage;
        _command._bFinish     = _command._bFinish || command._bFinish;
        _command._bAssist     = _command._bAssist || command._bAssist;
        _command._bSwapGadget = _command._bSwapGadget || command._bSwapGadget;
        _command._bGadget     = _command._bGadget || command._bGadget;
        _command._bCraft      = _command._bCraft || command._bCraft;
        _command._bGadgetHeld = command._bGadgetHeld;
        _command._bListenHeld = command._bListenHeld;
        return true;
    }

    void VelmoraHeroGameModeComponent::updateGame( GameSeconds frameTime )
    {
        const Command command = _command;
        _command              = Command{};
        _command._bGadgetHeld = command._bGadgetHeld;
        _command._bListenHeld = command._bListenHeld;

        AdventureGameModeComponent* const        pDirector  = getOwner().getComponent<AdventureGameModeComponent>();
        VelmoraEncounterGameModeComponent* const pEncounter = getOwner().getComponent<VelmoraEncounterGameModeComponent>();
        const bool                               bBound     = pDirector != nullptr && pEncounter != nullptr;
        if ( bBound == false || _pCrafter == nullptr )
            return;
        const float2 player = pDirector->getPlayerPosition();
        pDirector->setMoveSpeedScale( command._bListenHeld ? _listenModeRules._moveSpeedScale : 1.0f ); // 다음 걸음의 걷기가 쓴다
        _rage.update( frameTime );
        _barkState.advance( frameTime );
        (void)_finisherShot.update( frameTime );

        _listEnemy.clear();
        if ( pEncounter->isFighting() )
            pEncounter->getRoom().collectEnemies( _listEnemy );
        updateAwareness( player, *pEncounter );

        if ( command._bRage && _rage.tryActivate( _rageRules ) )
        {
            speak( BarkState::kEnragedEvent );
            playHaptic( _pMetalHaptic );
        }
        if ( command._bThrow && _upgrading.isActive() == false )
        {
            const float3 hand = VelmoraHeroGameModeComponentInternal::makeHandPosition( player, _height );
            if ( _weapon.getPhase() == ReturningWeaponPhase::Held )
            {
                const ActionCombatRoomEnemy* const pTarget = findNearestEnemy( player );
                const FacingDirection              facing  = pDirector->getFacing();
                float2                             aim{ static_cast<float32>( FacingDirectionInfo::getStepX( facing ) ), static_cast<float32>( FacingDirectionInfo::getStepY( facing ) ) };
                if ( pTarget != nullptr )
                    aim = pTarget->_position - player;
                if ( _weapon.throwFrom( hand, float3::fromHorizontal( aim ) ) )
                    playHaptic( _pWoodHaptic );
            }
            else
            {
                (void)_weapon.recall( _weaponRules, hand ); // 받기 창 밖의 누름은 아무것도 하지 않는다
            }
        }
        updateWeapon( frameTime, *pDirector, *pEncounter );
        if ( command._bAssist )
            assist( player, *pEncounter );
        if ( command._bFinish )
            finishEnemy( player, *pDirector, *pEncounter );
        updateGadget( frameTime, command, player, *pEncounter );
        updateListen( frameTime, player, command._bListenHeld );
        updateCompanion( frameTime, player, *pDirector );
        updatePickups( player, *pDirector );
        if ( command._bCraft )
            craft( player );
        updateBench( frameTime );
    }

    void VelmoraHeroGameModeComponent::updateAwareness( const float2& player, VelmoraEncounterGameModeComponent& encounter )
    {
        if ( encounter.isFighting() == false )
        {
            _bFightSeen = SW_FALSE;
            _awakeCount = 0;
            _listNewlyAwake.clear();
            return;
        }
        const AdventureGameModeComponent* const pDirector     = getOwner().getComponent<AdventureGameModeComponent>();
        const bool                              bDormantStart = pDirector != nullptr && pDirector->getEncounterRegion() == _dormantRegion;
        if ( _bFightSeen == SW_FALSE && bDormantStart )
        {
            for ( ActionCombatRoomEnemy& enemy : _listEnemy )
            {
                encounter.setEnemyDormant( enemy._index, true );
                enemy._bDormant = true;
            }
        }
        _bFightSeen = SW_TRUE;

        const auto wake = [this, &encounter]( ActionCombatRoomEnemy& enemy, const utf8* pEventName )
        {
            encounter.setEnemyDormant( enemy._index, false );
            enemy._bDormant = false;
            _listNewlyAwake.push_back( enemy._index );
            speak( pEventName );
        };
        // 앞 걸음에 알아챈 적이 곁의 동료를 부른다 — 한 걸음에 한 다리씩 번진다.
        const vector<uint32> listCaller = _listNewlyAwake;
        _listNewlyAwake.clear();
        _awakeCount = 0;
        for ( ActionCombatRoomEnemy& enemy : _listEnemy )
        {
            if ( enemy._bAlive == false )
                continue;
            if ( enemy._bDormant )
            {
                bool bCalled = false;
                bool bBody   = false;
                for ( const ActionCombatRoomEnemy& other : _listEnemy )
                {
                    const float32 distanceSquared = float2::getDistanceSquared( enemy._position, other._position );
                    bBody                         = bBody || ( other._bAlive == false && distanceSquared <= _corpseRadius * _corpseRadius );
                    for ( const uint32 caller : listCaller )
                    {
                        bCalled = bCalled || ( other._index == caller && distanceSquared <= _callRadius * _callRadius );
                    }
                }
                if ( float2::isWithinDistance( enemy._position, player, _sightRadius ) )
                {
                    wake( enemy, BarkState::kEnemyAlertEvent );
                }
                else if ( bBody )
                {
                    ++_bodyFoundCount;
                    wake( enemy, BarkState::kEnemyBodyEvent );
                }
                else if ( bCalled )
                {
                    ++_callCount;
                    wake( enemy, BarkState::kEnemyCallEvent );
                }
            }
            if ( enemy._bDormant == false )
                ++_awakeCount;
        }
    }

    bool VelmoraHeroGameModeComponent::hitEnemy( uint32 index, float32 damage, VelmoraEncounterGameModeComponent& encounter )
    {
        const float32 modScale = _modCount > 0 ? _modDamageScale : 1.0f;
        if ( encounter.strikeEnemy( index, damage * modScale * _rage.getDamageScale( _rageRules ) ) == false )
            return false;
        for ( ActionCombatRoomEnemy& enemy : _listEnemy )
        {
            if ( enemy._index == index && enemy._bDormant )
            {
                encounter.setEnemyDormant( index, false );
                enemy._bDormant = false;
                _listNewlyAwake.push_back( index );
            }
        }
        encounter.getRoom().collectEnemies( _listEnemy ); // 쓰러진 적을 같은 걸음의 다음 판정이 본다
        _rage.addHits( _rageRules, 1 );
        playHaptic( _pHitHaptic );
        return true;
    }

    const ActionCombatRoomEnemy* VelmoraHeroGameModeComponent::findNearestEnemy( const float2& from ) const
    {
        const ActionCombatRoomEnemy* pNearest = nullptr;
        for ( const ActionCombatRoomEnemy& enemy : _listEnemy )
        {
            const bool bCloser = enemy._bAlive && ( pNearest == nullptr || float2::getDistanceSquared( from, enemy._position ) < float2::getDistanceSquared( from, pNearest->_position ) );
            if ( bCloser )
                pNearest = &enemy;
        }
        return pNearest;
    }

    void VelmoraHeroGameModeComponent::updateWeapon( GameSeconds frameTime, const AdventureGameModeComponent& director, VelmoraEncounterGameModeComponent& encounter )
    {
        const float2                    player = director.getPlayerPosition();
        const float3                    hand   = VelmoraHeroGameModeComponentInternal::makeHandPosition( player, _height );
        vector<ReturningWeapon::Target> listTarget;
        for ( const ActionCombatRoomEnemy& enemy : _listEnemy )
        {
            if ( enemy._bAlive == false )
                continue;
            const float3 body{ enemy._position._x, VelmoraHeroGameModeComponentInternal::kHandHeight, enemy._position._y };
            listTarget.push_back( ReturningWeapon::Target{ body, enemy._radius, enemy._index } );
        }
        const GameObjectManager* const        pManager   = getOwner().getManager();
        const GameObject* const               pBarrel    = pManager != nullptr && _barrelName.empty() == false ? pManager->findGameObjectByName( _barrelName ) : nullptr;
        const SceneComponent* const           pScene     = pBarrel != nullptr ? pBarrel->getPrimarySceneComponent() : nullptr;
        const ExplosiveBarrelComponent* const pExplosive = pBarrel != nullptr ? pBarrel->getComponent<ExplosiveBarrelComponent>() : nullptr;
        const bool                            bExploded  = pExplosive != nullptr && pExplosive->hasExploded();
        if ( pScene != nullptr && bExploded == false )
        {
            const float3 barrel = pScene->getWorldPosition();
            listTarget.push_back( ReturningWeapon::Target{
                float3{ barrel._x, VelmoraHeroGameModeComponentInternal::kHandHeight, barrel._z },
                VelmoraHeroGameModeComponentInternal::kBarrelRadius,
                VelmoraHeroGameModeComponentInternal::kBarrelID
            } );
        }

        const bool                   bWasCharged = _weapon.isCharged();
        vector<ReturningWeapon::Hit> listHit;
        _weapon.step( _weaponRules, frameTime, hand, listTarget, listHit );
        for ( const ReturningWeapon::Hit& hit : listHit )
        {
            const bool bBarrel = pBarrel != nullptr && hit._targetID == VelmoraHeroGameModeComponentInternal::kBarrelID;
            if ( bBarrel )
            {
                static const hashed_string kDamageSource{ ReturningWeapon::kDamageType };
                GimmickUtil::applyDamage( *pBarrel, &getOwner(), kDamageSource, VelmoraHeroGameModeComponentInternal::kBarrelDamage );
                playHaptic( _pMetalHaptic );
            }
            else if ( hitEnemy( hit._targetID, hit._damage, encounter ) )
            {
                ++_weaponHitCount;
            }
        }
        if ( bWasCharged == false && _weapon.isCharged() )
            speak( BarkState::kPerfectCatchEvent );
    }

    void VelmoraHeroGameModeComponent::assist( const float2& player, VelmoraEncounterGameModeComponent& encounter )
    {
        const ActionCombatRoomEnemy* const pTarget = findNearestEnemy( player );
        if ( pTarget != nullptr && float2::isWithinDistance( player, pTarget->_position, _assistRange ) )
        {
            encounter.holdEnemy( pTarget->_index, _assistStagger );
            encounter.getRoom().collectEnemies( _listEnemy );
            speak( BarkState::kAssistEvent );
            return;
        }
        // 싸울 상대가 없으면 곁의 장치를 맡는다.
        const float32 leverDistance = float2::getDistanceSquared( player, _leverPosition );
        if ( leverDistance <= VelmoraHeroGameModeComponentInternal::kLeverRange * VelmoraHeroGameModeComponentInternal::kLeverRange )
            _bLeverOrdered = SW_TRUE;
    }

    void VelmoraHeroGameModeComponent::finishEnemy( const float2& player, AdventureGameModeComponent& director, VelmoraEncounterGameModeComponent& encounter )
    {
        for ( const ActionCombatRoomEnemy& enemy : _listEnemy )
        {
            const float32 distance = ( enemy._position - player ).getLength();
            if ( enemy._bAlive == false || _finisherRule.canFinish( enemy._healthRatio, enemy._bHeld, distance ) == false )
                continue;
            const uint32 index    = enemy._index;
            const bool   bEnraged = _rage.isActive();
            if ( hitEnemy( index, VelmoraHeroGameModeComponentInternal::kFinisherDamage, encounter ) == false )
                return;
            ++_finisherCount;
            if ( bEnraged )
                director.healPlayer( static_cast<int32>( _finisherRule._enragedHeal ) );
            _finisherShot.start( VelmoraHeroGameModeComponentInternal::kFinisherShot );
            speak( BarkState::kFinisherEvent );
            return;
        }
    }

    void VelmoraHeroGameModeComponent::updateGadget( GameSeconds frameTime, const Command& command, const float2& player, VelmoraEncounterGameModeComponent& encounter )
    {
        if ( command._bSwapGadget )
        {
            _gadgetType = _gadgetType == GadgetType::Jet ? GadgetType::ExtendArm : GadgetType::Jet;
            playHaptic( _pMetalHaptic );
        }
        if ( _gadget.getType() != _gadgetType )
            _gadget.equip( _gadgetType, _gadgetRules ); // 갈아 끼웠거나 저장을 불러온 판이다
        const bool    bGrounded = _height <= 0.0f;
        const float32 lift      = _gadget.updateJet( _gadgetRules, frameTime, command._bGadgetHeld, bGrounded );
        const float32 rise      = lift > 0.0f ? lift : -VelmoraHeroGameModeComponentInternal::kFallSpeed;
        _height                 = MathUtil::max( 0.0f, _height + rise * frameTime.count() );
        if ( _height > 0.0f && encounter.isFighting() )
            encounter.extendPlayerInvulnerable( VelmoraHeroGameModeComponentInternal::kAirborneGrace ); // 떠 있는 동안은 닿지 않는다

        if ( command._bGadget == false )
            return;
        const ActionCombatRoomEnemy* const pTarget = findNearestEnemy( player );
        if ( pTarget == nullptr || _gadget.punch( _gadgetRules, ( pTarget->_position - player ).getLength() ) == false )
            return;
        if ( hitEnemy( pTarget->_index, _gadgetRules._armDamage, encounter ) )
            ++_punchCount;
    }

    void VelmoraHeroGameModeComponent::updateListen( GameSeconds frameTime, const float2& player, bool bHeld )
    {
        vector<ListenMode::Source> listSource;
        for ( const ActionCombatRoomEnemy& enemy : _listEnemy )
        {
            if ( enemy._bAlive == false )
                continue;
            const float32 noiseRadius = enemy._bDormant ? _dormantNoiseRadius : _awakeNoiseRadius;
            listSource.push_back( ListenMode::Source{
                float3{ enemy._position._x, 0.0f, enemy._position._y },
                noiseRadius, enemy._index
            } );
        }
        vector<uint32> listHeard;
        _listenMode.update( _listenModeRules, frameTime, bHeld, float3::fromHorizontal( player ), listSource, listHeard );
        _listHeardPosition.clear();
        for ( const ListenMode::Source& source : listSource )
        {
            for ( const uint32 id : listHeard )
            {
                if ( source._id == id )
                    _listHeardPosition.push_back( float2{ source._position._x, source._position._z } );
            }
        }
    }

    void VelmoraHeroGameModeComponent::updateCompanion( GameSeconds frameTime, const float2& player, AdventureGameModeComponent& director )
    {
        const float32             step   = VelmoraHeroGameModeComponentInternal::kWalkSpeed * frameTime.count();
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        const bool                bLever = _bLeverOrdered == SW_TRUE && pState != nullptr && _leverFlag.isValid() && pState->getFlags().hasFlag( _leverFlag ) == false;
        if ( bLever )
        {
            VelmoraHeroGameModeComponentInternal::walk( _companionPosition, _leverPosition, step );
            if ( ( _companionPosition - _leverPosition ).getLength() > VelmoraHeroGameModeComponentInternal::kArriveRange )
                return;
            pState->getFlags().setFlag( _leverFlag );
            _bLeverOrdered = SW_FALSE;
            director.grantReward( VelmoraHeroGameModeComponentInternal::getGoldID(), _leverGold, _leverFlag.getName() );
            speak( BarkState::kPuzzleSolvedEvent );
            return;
        }
        if ( ( player - _companionPosition ).getLength() > VelmoraHeroGameModeComponentInternal::kFollowGap )
            VelmoraHeroGameModeComponentInternal::walk( _companionPosition, player, step );
    }

    void VelmoraHeroGameModeComponent::updatePickups( const float2& player, AdventureGameModeComponent& director )
    {
        constexpr float32 kRangeSquared = VelmoraHeroGameModeComponentInternal::kPickupRange * VelmoraHeroGameModeComponentInternal::kPickupRange;
        for ( const VelmoraCollectibleDef& item : _listCollectible )
        {
            if ( float2::getDistanceSquared( item._position, player ) > kRangeSquared || _collected.add( item._id ) == false )
                continue;
            speak( BarkState::kCollectibleEvent );
            playHaptic( _pMetalHaptic );
            if ( _collected.getCount() != _listCollectible.size() )
                continue;
            // 마지막 하나를 찾은 때 한 번만 준다(`add` 가 다시 받지 않는다)
            static const hashed_string kSource{ "Collection" };
            director.grantReward( VelmoraHeroGameModeComponentInternal::getGoldID(), _collectionGold, kSource );
        }
    }

    void VelmoraHeroGameModeComponent::craft( const float2& player )
    {
        InventoryComponent* const pBag    = findOnPlayerState<InventoryComponent>();
        const bool                bUsable = pBag != nullptr && pBag->isOpen();
        if ( bUsable == false || _upgrading.isActive() )
            return;
        constexpr float32 kRangeSquared = VelmoraHeroGameModeComponentInternal::kBenchRange * VelmoraHeroGameModeComponentInternal::kBenchRange;
        const bool        bAtBench      = float2::getDistanceSquared( player, _workbenchPosition ) <= kRangeSquared;
        const bool        bModOpen      = bAtBench && _modCount == 0;
        const bool        bModReady     = bModOpen && _weapon.getPhase() == ReturningWeaponPhase::Held;
        if ( bModReady && _pCrafter->evaluate( _modRecipe, pBag->requireInventory(), _workbenchStation, 1 ) == CraftResult::Ok )
        {
            _upgrading.start( _upgradeTime ); // 손질하는 동안 뷰가 무기를 작업대 위에서 돌린다
            return;
        }
        if ( _pCrafter->craft( _fieldRecipe, pBag->requireInventory(), hashed_string{}, 1 ) != CraftResult::Ok )
            return;
        ++_craftCount;
        playHaptic( _pWoodHaptic );
    }

    void VelmoraHeroGameModeComponent::updateBench( GameSeconds frameTime )
    {
        if ( _upgrading.isActive() == false || _upgrading.update( frameTime ) == false )
            return;
        InventoryComponent* const pBag = findOnPlayerState<InventoryComponent>();
        if ( pBag == nullptr || _pCrafter->craft( _modRecipe, pBag->requireInventory(), _workbenchStation, 1 ) != CraftResult::Ok )
            return;
        ++_modCount;
        playHaptic( _pMetalHaptic );
    }

    void VelmoraHeroGameModeComponent::speak( const utf8* pEventName )
    {
        GameplayContext context;
        if ( InventoryComponent* const pBag = findOnPlayerState<InventoryComponent>() )
            PlayerConditions::fillForActions( pBag->getOwner(), findMutableManager(), context ); // 대사 조건은 조종자의 상태로 본다
        const BarkLineDef* const pLine = _barkState.request( _pBarkLines->getLines(), hashed_string{ pEventName }, context );
        if ( pLine == nullptr )
            return;
        _lineID = pLine->_lineID;
        if ( ISubtitleSink* const pSubtitles = GameInstanceSubsystem::findSubsystem<ISubtitleSink>() )
            (void)pSubtitles->postSubtitle( pLine->_speaker.c_str(), pLine->_lineID.c_str(), pLine->_length ); // 읽기 시간 안에 사라져 내릴 일이 없다
    }

    void VelmoraHeroGameModeComponent::playHaptic( const BoundAssetRef<HapticEffectDef>& pEffect )
    {
        InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        GamepadDevice* const  pPad   = pInput != nullptr ? pInput->getGamepad( 0 ) : nullptr;
        if ( pPad != nullptr && pEffect != nullptr )
            (void)pPad->playHaptic( pEffect.snapshot() );
    }

    void VelmoraHeroGameModeComponent::serializeGameState( StateIO& io )
    {
        // 상태는 모두 상태 칸이다(`GameModeComponent::serializeState`). 여기서는 형식 머리만 둔다.
        io.header( kStateFormat );
        if ( io.isOk() )
            io.end();
    }
} // namespace sw
