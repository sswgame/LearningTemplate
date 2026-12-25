#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/CinematicActionDemoComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/Devices/GamepadDevice.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Rendering/Renderer/Interface/InstanceHighlight.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/GameObjectManagerResolve.inl"

#include "Game/Framework/Runtime/Base/ContentRule/ContentRulesComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/AI/AIStimulusSourceComponent.h"
#include "Game/Framework/Runtime/Character/Camera/CameraDirectorComponent.h"
#include "Game/Framework/Runtime/Character/Combat/TargetFilter.h"
#include "Game/Framework/Runtime/Gameplay/Gimmick/GimmickUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/InventoryComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthCorpseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/Component/StealthObserverComponent.h"

namespace sw
{
    namespace
    {
        struct CinematicActionDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDCA" };
            static constexpr float32         kHandHeight       = 1.0f;
            static constexpr float32         kEnemyRadius      = 0.6f;
            static constexpr float32         kBarrelDamage     = 100.0f;
            static constexpr float32         kWalkSpeed        = 4.0f;
            static constexpr float32         kFollowDistance   = 2.0f;
            static constexpr float32         kArriveDistance   = 0.3f;
            static constexpr float32         kPickupDistance   = 1.0f;
            static constexpr float32         kBenchDistance    = 2.5f;
            static constexpr float32         kFallSpeed        = 6.0f;
            static constexpr float32         kBreathRadius     = 3.0f;
            static constexpr float32         kUpgradeSpinSpeed = 6.0f;
            static constexpr Duration        kFinisherShotTime = Duration::fromMilliseconds( 1200 );
            static constexpr float3          kHeardColor{ 0.4f, 0.9f, 1.0f };
            static constexpr const utf8*     kArrBarkEvent[] = { ActionBarkEvent::kEnemyAlert, ActionBarkEvent::kEnemyBody, ActionBarkEvent::kEnraged, ActionBarkEvent::kFinisher, ActionBarkEvent::kAssist,
                                                                 ActionBarkEvent::kPerfectCatch, ActionBarkEvent::kPuzzleSolved, ActionBarkEvent::kCollectible };

            static float3 readPosition( const GameObject* pObject )
            {
                const SceneComponent* pScene = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
                return pScene != nullptr ? pScene->getWorldPosition() : float3{};
            }

            static void walk( GameObject& object, const float3& goal, float32 step )
            {
                SceneComponent* pScene = object.getPrimarySceneComponent();
                if ( pScene == nullptr )
                    return;
                const float3  from     = pScene->getWorldPosition();
                const float3  offset   = goal - from;
                const float32 distance = offset.getLength();
                if ( distance <= MathUtil::kLooseEpsilon )
                    return;
                pScene->setWorldPosition( distance <= step ? goal : from + offset * ( step / distance ) );
            }

            static void highlight( GameObject& object, InstanceHighlightStyle style )
            {
                object.forEachComponentOfType<MeshComponent>( [style]( MeshComponent* pMesh )
                { pMesh->setHighlight( style, kHeardColor, 1.0f ); } );
            }
        };
    } // namespace

    CinematicActionDemoComponent::CinematicActionDemoComponent( GameObject& owner )
        : GameModeComponent{ owner }
        , _pRecipes{}
        , _listHaptic{}
        , _pCrafter{}
        , _weapon{}
        , _barkState{}
        , _listenMode{}
        , _gadget{}
        , _microphone{}
        , _breathDetector{}
        , _listHealth{}
        , _listAlerted{}
        , _listBodySeen{}
        , _listStaggered{}
        , _finisherShot{}
        , _upgrading{}
        , _upgradeRecipeID{}
        , _bGroundRead{ SW_FALSE }
        , _bBagFilled{ SW_FALSE }
        , _bListenHeld{ SW_FALSE }
        , _bJetHeld{ SW_FALSE }
        , _bPuzzleOrdered{ SW_FALSE }
    {
    }

    CinematicActionDemoComponent::~CinematicActionDemoComponent() = default;

    bool CinematicActionDemoComponent::startGame()
    {
        if ( BarkState::validateEvents( _listBarkLine, CinematicActionDemoComponentInternal::kArrBarkEvent, getOwner().getName().c_str() ) == false )
            return false;
        if ( acquireRequired( _recipePath, _pRecipes ) == false )
            return false;
        _listHaptic.clear();
        for ( const CinematicSurfaceHaptic& entry : _listSurfaceHaptic )
        {
            BoundAssetRef<HapticEffectDef> pEffect;
            if ( acquireRequired( entry._effect, pEffect ) == false )
                return false;
            _listHaptic.push_back( pEffect );
        }
        _pCrafter   = make_unique<Crafter>( *_pRecipes );
        _weapon     = ReturningWeapon{};
        _barkState  = BarkState{};
        _listenMode = ListenMode{};
        _gadget     = GadgetSlot{};
        _listHealth.assign( _listEnemyName.size(), _enemyHealth );
        _listAlerted.assign( _listEnemyName.size(), SW_FALSE );
        _listBodySeen.assign( _listEnemyName.size(), SW_FALSE );
        _listStaggered.assign( _listEnemyName.size(), SW_FALSE );
        // RuntimeState 가 아닌 진행 값은 여기서 되돌린다(`resetRuntimeState` 가 안 본다)
        _finisherShot    = Countdown{};
        _upgrading       = Countdown{};
        _upgradeRecipeID = hashed_string{};
        _breathDetector  = BreathDetector{};
        _fedBreath       = 0.0f;
        _microphone.close();
        _bGroundRead    = SW_FALSE;
        _bBagFilled     = SW_FALSE;
        _bListenHeld    = SW_FALSE;
        _bJetHeld       = SW_FALSE;
        _bPuzzleOrdered = SW_FALSE;
        return true;
    }

    void CinematicActionDemoComponent::updateGame( GameSeconds frameTime )
    {
        GameObject* pPlayer = findByName( _playerName );
        if ( pPlayer == nullptr || _pCrafter == nullptr )
            return;
        stockBag();
        updateJet( frameTime, *pPlayer );
        const float3 position = CinematicActionDemoComponentInternal::readPosition( pPlayer );
        _rage.update( frameTime );
        _bEnraged = _rage.isActive();
        _barkState.advance( frameTime );
        updateWeapon( frameTime, position + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f } );
        updateEnemies();
        updateListen( frameTime, position );
        updateCompanion( frameTime, position );
        updatePickups( position );
        updateBench( frameTime );
        updateBreath( frameTime, position );
        if ( _finisherShot.update( frameTime ) )
            showFinisherCamera( false );
    }

    void CinematicActionDemoComponent::stockBag()
    {
        if ( _bBagFilled == SW_TRUE )
            return;
        InventoryComponent* pBag = findPlayerBag();
        if ( pBag == nullptr )
            return;
        for ( const hashed_string& itemID : _listStartItem )
        {
            (void)pBag->requireInventory().addItem( itemID, 1 );
        }
        _bBagFilled = SW_TRUE;
    }

    bool CinematicActionDemoComponent::throwAt( const hashed_string& targetName )
    {
        const GameObject* pPlayer = findByName( _playerName );
        const GameObject* pTarget = findByName( targetName );
        if ( pPlayer == nullptr || pTarget == nullptr )
            return false;
        const float3 hand  = CinematicActionDemoComponentInternal::readPosition( pPlayer );
        const float3 goal  = CinematicActionDemoComponentInternal::readPosition( pTarget );
        const float3 aim   = goal - hand;
        const bool   bDone = _weapon.throwFrom( hand + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f }, aim );
        if ( bDone )
            touch( "wood" );
        return bDone;
    }

    bool CinematicActionDemoComponent::recallWeapon()
    {
        const GameObject* pPlayer = findByName( _playerName );
        const float3      hand    = CinematicActionDemoComponentInternal::readPosition( pPlayer ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f };
        return pPlayer != nullptr && _weapon.recall( _weaponRules, hand );
    }

    void CinematicActionDemoComponent::updateWeapon( GameSeconds frameTime, const float3& hand )
    {
        vector<ReturningWeaponTarget> listTarget;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            if ( _listHealth[index] <= 0.0f )
                continue;
            ReturningWeaponTarget target;
            target._position = CinematicActionDemoComponentInternal::readPosition( findByName( _listEnemyName[index] ) ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f };
            target._radius   = CinematicActionDemoComponentInternal::kEnemyRadius;
            target._id       = static_cast<uint32>( index );
            listTarget.push_back( target );
        }
        const GameObject* pBarrel = findByName( _barrelName );
        if ( pBarrel != nullptr )
        {
            ReturningWeaponTarget target;
            target._position = CinematicActionDemoComponentInternal::readPosition( pBarrel ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f };
            target._radius   = CinematicActionDemoComponentInternal::kEnemyRadius;
            target._id       = static_cast<uint32>( _listEnemyName.size() );
            listTarget.push_back( target );
        }

        const bool                 bWasCharged = _weapon.isCharged();
        vector<ReturningWeaponHit> listHit;
        _weapon.step( _weaponRules, frameTime, hand, listTarget, listHit );
        for ( const ReturningWeaponHit& hit : listHit )
        {
            const float32 modScale = _modCount > 0 ? _modDamageScale : 1.0f;
            if ( hit._targetID >= _listEnemyName.size() )
            {
                if ( pBarrel != nullptr )
                {
                    static const hashed_string kDamageSource{ ReturningWeapon::kDamageKind };
                    GimmickUtil::applyDamage( *pBarrel, &getOwner(), kDamageSource, CinematicActionDemoComponentInternal::kBarrelDamage );
                }
                touch( "metal" );
                continue;
            }
            damageEnemy( hit._targetID, hit._damage * modScale * _rage.getDamageScale( _rageRules ) );
            _rage.addHits( _rageRules, 1 );
            touch( "flesh" );
        }
        const bool bCaughtNow = bWasCharged == false && _weapon.isCharged();
        if ( bCaughtNow )
        {
            _bPerfectCatch = true;
            speak( ActionBarkEvent::kPerfectCatch );
        }

        static const utf8* const kArrPhaseName[] = { "Held", "Flying", "Stuck", "Returning" };
        _weaponPhase                             = hashed_string{ kArrPhaseName[static_cast<size_t>( _weapon.getPhase() )] };

        GameObject*     pWeapon = findByName( _weaponName );
        SceneComponent* pScene  = pWeapon != nullptr ? pWeapon->getPrimarySceneComponent() : nullptr;
        if ( pScene != nullptr && _upgrading.isActive() == false )
            pScene->setWorldPosition( _weapon.getPhase() == ReturningWeaponPhase::Held ? hand : _weapon.getPosition() );
    }

    size_t CinematicActionDemoComponent::findLivingEnemy( const hashed_string& enemyName ) const
    {
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const bool bFound = _listEnemyName[index] == enemyName && index < _listHealth.size();
            if ( bFound && _listHealth[index] > 0.0f )
                return index;
        }
        return _listHealth.size();
    }

    void CinematicActionDemoComponent::damageEnemy( size_t index, float32 damage )
    {
        const float32 before = _listHealth[index];
        _listHealth[index]   = MathUtil::max( 0.0f, before - damage );
        if ( before <= 0.0f || _listHealth[index] > 0.0f )
            return;
        ++_downCount;
        GameObject* pEnemy = findByName( _listEnemyName[index] );
        if ( pEnemy != nullptr )
            pEnemy->addTag( TargetFilter::getDeadTag() );
    }

    bool CinematicActionDemoComponent::startRage()
    {
        if ( _rage.tryActivate( _rageRules ) == false )
            return false;
        _bEnraged = true;
        speak( ActionBarkEvent::kEnraged );
        touch( "metal" );
        return true;
    }

    bool CinematicActionDemoComponent::finish( const hashed_string& enemyName )
    {
        const size_t      index   = findLivingEnemy( enemyName );
        const GameObject* pPlayer = findByName( _playerName );
        if ( index >= _listHealth.size() || pPlayer == nullptr )
            return false;
        const float3  enemy    = CinematicActionDemoComponentInternal::readPosition( findByName( enemyName ) );
        const float32 distance = float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pPlayer ), enemy );
        const float32 ratio    = _listHealth[index] / _enemyHealth;
        if ( _finisherRule.canFinish( ratio, _listStaggered[index] == SW_TRUE, distance ) == false )
            return false;
        damageEnemy( index, _enemyHealth );
        ++_finisherCount;
        if ( _rage.isActive() )
            _playerHealth += _finisherRule._enragedHeal;
        speak( ActionBarkEvent::kFinisher );
        touch( "flesh" );
        showFinisherCamera( true );
        _finisherShot.start( CinematicActionDemoComponentInternal::kFinisherShotTime );
        return true;
    }

    void CinematicActionDemoComponent::showFinisherCamera( bool bFinisher )
    {
        GameObject*              pCamera   = findByName( _cameraName );
        CameraDirectorComponent* pDirector = pCamera != nullptr ? pCamera->getComponent<CameraDirectorComponent>() : nullptr;
        if ( pDirector != nullptr )
            (void)pDirector->activatePreset( bFinisher ? _finisherPreset : _followPreset );
    }

    bool CinematicActionDemoComponent::assist( const hashed_string& enemyName )
    {
        const size_t index = findLivingEnemy( enemyName );
        if ( index >= _listHealth.size() )
            return false;
        _listStaggered[index] = SW_TRUE;
        speak( ActionBarkEvent::kAssist );
        return true;
    }

    void CinematicActionDemoComponent::updateEnemies()
    {
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const GameObject* pEnemy = findByName( _listEnemyName[index] );
            if ( pEnemy == nullptr )
                continue;
            const StealthObserverComponent* pObserver = pEnemy->getComponent<StealthObserverComponent>();
            const bool                      bAlerted  = pObserver != nullptr && pObserver->getAwareness()._stage == AwarenessLevel::Alerted;
            if ( bAlerted && _listAlerted[index] == SW_FALSE )
                speak( ActionBarkEvent::kEnemyAlert );
            _listAlerted[index]                 = bAlerted ? SW_TRUE : SW_FALSE;
            const StealthCorpseComponent* pBody = pEnemy->getComponent<StealthCorpseComponent>();
            const bool                    bSeen = pBody != nullptr && pBody->isFound();
            if ( bSeen && _listBodySeen[index] == SW_FALSE )
                speak( ActionBarkEvent::kEnemyBody );
            _listBodySeen[index] = bSeen ? SW_TRUE : SW_FALSE;
        }
    }

    void CinematicActionDemoComponent::updateListen( GameSeconds frameTime, const float3& listener )
    {
        vector<ListenModeSource> listSource;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const GameObject*                pEnemy  = findByName( _listEnemyName[index] );
            const AIStimulusSourceComponent* pSource = pEnemy != nullptr ? pEnemy->getComponent<AIStimulusSourceComponent>() : nullptr;
            if ( pSource == nullptr || _listHealth[index] <= 0.0f )
                continue;
            ListenModeSource source;
            source._position    = CinematicActionDemoComponentInternal::readPosition( pEnemy );
            source._noiseRadius = pSource->getNoiseRadius();
            source._id          = static_cast<uint32>( index );
            listSource.push_back( source );
        }
        const bool     bWasFocused = _listenMode.isFocused();
        vector<uint32> listHeard;
        _listenMode.update( _listenModeRules, frameTime, _bListenHeld == SW_TRUE, listener, listSource, listHeard );
        _heardCount = static_cast<int32>( listHeard.size() );
        // 관찰자의 단계 외곽선과 겹치지 않게 듣는 동안과 끝나는 걸음에만 쓴다
        if ( _listenMode.isFocused() == false && bWasFocused == false )
            return;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            GameObject* pEnemy = findByName( _listEnemyName[index] );
            if ( pEnemy == nullptr )
                continue;
            const bool bHeard = VectorUtil::contains( listHeard, static_cast<uint32>( index ) );
            CinematicActionDemoComponentInternal::highlight( *pEnemy, bHeard ? InstanceHighlightStyle::Outline : InstanceHighlightStyle::None );
        }
    }

    void CinematicActionDemoComponent::updateCompanion( GameSeconds frameTime, const float3& playerPosition )
    {
        GameObject* pCompanion = findByName( _companionName );
        if ( pCompanion == nullptr )
            return;
        const float32     step           = CinematicActionDemoComponentInternal::kWalkSpeed * frameTime.count();
        const GameObject* pLever         = findByName( _leverName );
        const float3      from           = CinematicActionDemoComponentInternal::readPosition( pCompanion );
        const bool        bPuzzlePending = _bPuzzleOrdered == SW_TRUE && _bPuzzleSolved == false;
        if ( bPuzzlePending && pLever != nullptr )
        {
            const float3 lever = CinematicActionDemoComponentInternal::readPosition( pLever );
            CinematicActionDemoComponentInternal::walk( *pCompanion, lever, step );
            if ( float3::getDistance( from, lever ) > CinematicActionDemoComponentInternal::kArriveDistance )
                return;
            _bPuzzleSolved = true;
            speak( ActionBarkEvent::kPuzzleSolved );
            return;
        }
        if ( float3::getDistance( from, playerPosition ) > CinematicActionDemoComponentInternal::kFollowDistance )
            CinematicActionDemoComponentInternal::walk( *pCompanion, playerPosition, step );
    }

    bool CinematicActionDemoComponent::equip( const hashed_string& gadgetName )
    {
        if ( gadgetName == hashed_string{ "jet" } )
            _gadget.equip( GadgetKind::Jet, _gadgetRules );
        else if ( gadgetName == hashed_string{ "arm" } )
            _gadget.equip( GadgetKind::ExtendArm, _gadgetRules );
        else
            return false;
        touch( "metal" );
        return true;
    }

    void CinematicActionDemoComponent::updateJet( GameSeconds frameTime, GameObject& player )
    {
        SceneComponent* pScene = player.getPrimarySceneComponent();
        if ( pScene == nullptr )
            return;
        float3 position = pScene->getWorldPosition();
        if ( _bGroundRead == SW_FALSE )
        {
            _bGroundRead  = SW_TRUE;
            _groundHeight = position._y;
        }
        const bool    bGrounded = position._y <= _groundHeight + MathUtil::kLooseEpsilon;
        const float32 lift      = _gadget.updateJet( _gadgetRules, frameTime, _bJetHeld == SW_TRUE, bGrounded );
        if ( lift <= 0.0f && bGrounded )
            return;
        const float32 rise = lift > 0.0f ? lift : -CinematicActionDemoComponentInternal::kFallSpeed;
        position._y        = MathUtil::max( _groundHeight, position._y + rise * frameTime.count() );
        pScene->setWorldPosition( position );
    }

    bool CinematicActionDemoComponent::punch( const hashed_string& enemyName )
    {
        const size_t      index   = findLivingEnemy( enemyName );
        const GameObject* pPlayer = findByName( _playerName );
        if ( index >= _listHealth.size() || pPlayer == nullptr )
            return false;
        const float32 distance = float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pPlayer ), CinematicActionDemoComponentInternal::readPosition( findByName( enemyName ) ) );
        if ( _gadget.punch( _gadgetRules, distance ) == false )
            return false;
        damageEnemy( index, _gadgetRules._armDamage );
        _rage.addHits( _rageRules, 1 );
        ++_punchCount;
        touch( "flesh" );
        return true;
    }

    void CinematicActionDemoComponent::updatePickups( const float3& playerPosition )
    {
        for ( const hashed_string& name : _listCollectibleName )
        {
            GameObject* pItem = findByName( name );
            const bool  bNear = pItem != nullptr && float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pItem ), playerPosition ) <= CinematicActionDemoComponentInternal::kPickupDistance;
            if ( bNear == false || _collected.add( name ) == false )
                continue;
            pItem->setActive( false );
            speak( ActionBarkEvent::kCollectible );
            touch( "metal" );
        }
        _collectedCount = static_cast<int32>( _collected.getCount() );
    }

    bool CinematicActionDemoComponent::craftField( const hashed_string& recipeID )
    {
        InventoryComponent* pBag   = findPlayerBag();
        const bool          bReady = pBag != nullptr && _pCrafter != nullptr;
        if ( bReady == false || _pCrafter->craft( recipeID, pBag->requireInventory(), hashed_string{}, 1 ) != CraftResult::Ok )
            return false;
        ++_craftCount;
        touch( "wood" );
        return true;
    }

    bool CinematicActionDemoComponent::modifyWeapon( const hashed_string& recipeID )
    {
        const GameObject*   pPlayer = findByName( _playerName );
        InventoryComponent* pBag    = findPlayerBag();
        const GameObject*   pBench  = findByName( _workbenchName );
        const bool          bReady  = pBag != nullptr && pBench != nullptr && _pCrafter != nullptr;
        const bool          bBusy   = _upgrading.isActive() || _weapon.getPhase() != ReturningWeaponPhase::Held;
        if ( bReady == false || bBusy )
            return false;
        const float32 distance = float3::getDistance( CinematicActionDemoComponentInternal::readPosition( pPlayer ), CinematicActionDemoComponentInternal::readPosition( pBench ) );
        const bool    bAtBench = distance <= CinematicActionDemoComponentInternal::kBenchDistance;
        if ( bAtBench == false || _pCrafter->evaluate( recipeID, pBag->requireInventory(), _workbenchStation, 1 ) != CraftResult::Ok )
            return false;
        _upgradeRecipeID = recipeID;
        _upgrading.start( _upgradeTime );
        return true;
    }

    void CinematicActionDemoComponent::updateBench( GameSeconds frameTime )
    {
        if ( _upgrading.isActive() == false )
            return;
        // 손질: 무기를 작업대 위에 올려 돌려 가며 만진다
        GameObject*       pWeapon = findByName( _weaponName );
        SceneComponent*   pScene  = pWeapon != nullptr ? pWeapon->getPrimarySceneComponent() : nullptr;
        const GameObject* pBench  = findByName( _workbenchName );
        if ( pScene != nullptr && pBench != nullptr )
        {
            pScene->setWorldPosition( CinematicActionDemoComponentInternal::readPosition( pBench ) + float3{ 0.0f, CinematicActionDemoComponentInternal::kHandHeight, 0.0f } );
            float3 rotation = pScene->getLocalRotation();
            rotation._y += CinematicActionDemoComponentInternal::kUpgradeSpinSpeed * frameTime.count();
            pScene->setLocalRotation( rotation );
        }
        if ( _upgrading.update( frameTime ) == false )
            return;
        InventoryComponent* pBag = findPlayerBag();
        if ( pBag == nullptr || _pCrafter->craft( _upgradeRecipeID, pBag->requireInventory(), _workbenchStation, 1 ) != CraftResult::Ok )
            return;
        ++_modCount;
        touch( "metal" );
    }

    bool CinematicActionDemoComponent::useMicrophone( float32 on )
    {
        if ( on != 0.0f )
            return canUseMicrophone() && _microphone.open();
        _microphone.close();
        return true;
    }

    bool CinematicActionDemoComponent::canUseMicrophone() const
    {
        return ContentRulesComponent::canUseMicrophone( getOwner().getManager() );
    }

    void CinematicActionDemoComponent::updateBreath( GameSeconds frameTime, const float3& playerPosition )
    {
        // 연 뒤에 동의를 거두거나 연령 제한이 걸리면 닫는다.
        if ( _microphone.isOpen() && canUseMicrophone() == false )
            _microphone.close();
        const float32 level = _fedBreath > 0.0f ? _fedBreath : _microphone.pollLevel();
        if ( _breathDetector.update( _breathRules, frameTime, level ) == false )
            return;
        ++_breathCount;
        _breathPosition                   = playerPosition;
        const GameObjectManager* pManager = getOwner().getManager();
        if ( pManager != nullptr )
        {
            pManager->executeOrDeferPostTickOnComponent( *this, []( CinematicActionDemoComponent& self, GameObjectManager& manager )
            { self.applyBreathWind( manager ); } );
        }
    }

    void CinematicActionDemoComponent::applyBreathWind( GameObjectManager& manager ) const
    {
        GimmickUtil::publishBlast( manager, _breathPosition, CinematicActionDemoComponentInternal::kBreathRadius, _breathWindSpeed );
    }

    void CinematicActionDemoComponent::speak( const utf8* pEventName )
    {
        const BarkLineDef* pLine = _barkState.request( _listBarkLine, hashed_string{ pEventName } );
        if ( pLine == nullptr )
            return;
        _lineID = pLine->_lineID;
        ++_barkCount;
        SW_LOG_INFO_ID( "CinematicDemo.Bark", "%#: %#", pLine->_speaker.c_str(), pLine->_lineID.c_str() );
    }

    void CinematicActionDemoComponent::touch( const utf8* pSurface )
    {
        const hashed_string surface{ pSurface };
        for ( size_t index = 0; index < _listSurfaceHaptic.size() && index < _listHaptic.size(); ++index )
        {
            if ( _listSurfaceHaptic[index]._surface != surface )
                continue;
            _surfaceName           = surface;
            InputSubsystem* pInput = game::findSubsystem<InputSubsystem>();
            GamepadDevice*  pPad   = pInput != nullptr ? pInput->getGamepad( 0 ) : nullptr;
            if ( pPad != nullptr )
                (void)pPad->playHaptic( _listHaptic[index].snapshot() );
            return;
        }
    }

    GameObject* CinematicActionDemoComponent::findByName( const hashed_string& name )
    {
        GameObjectManager* pManager = findMutableManager();
        return pManager != nullptr && name.empty() == false ? pManager->findGameObjectByName( name ) : nullptr;
    }

    InventoryComponent* CinematicActionDemoComponent::findPlayerBag()
    {
        GameObject*         pPlayer = findByName( _playerName );
        InventoryComponent* pBag    = pPlayer != nullptr ? pPlayer->getComponent<InventoryComponent>() : nullptr;
        return pBag != nullptr && pBag->isOpen() ? pBag : nullptr;
    }

    void CinematicActionDemoComponent::serializeGameState( StateIO& io )
    {
        io.header( CinematicActionDemoComponentInternal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // shortcut: 적 체력만 싣고 날던 무기 · 대사 대기 · 손질 중은 다시 연 판의 처음 값이다, 이 시연을 저장 대상으로 올릴 때 규칙 객체마다 상태 코덱을 단다
        for ( float32& health : _listHealth )
        {
            io.value( health );
        }
        io.end();
    }
} // namespace sw
