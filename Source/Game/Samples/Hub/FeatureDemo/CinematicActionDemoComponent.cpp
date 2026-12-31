#include "pch.h"

#include "Game/Samples/Hub/FeatureDemo/CinematicActionDemoComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/TagID.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Platform/Input/Device/GamepadDevice.h"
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
#include "Game/Framework/Runtime/Gameplay/Quest/PlayerConditions.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/StealthCorpseComponent.h"
#include "Game/Framework/Runtime/Gameplay/Stealth/StealthObserverComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct CinematicActionDemoComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "FDCA" };
            static constexpr float32         kEnemyRadius      = 0.6f;
            static constexpr float32         kBarrelDamage     = 100.0f;
            static constexpr float32         kWalkSpeed        = 4.0f;
            static constexpr float32         kFollowDistance   = 2.0f;
            static constexpr float32         kArriveDistance   = 0.3f;
            static constexpr float32         kPickupDistance   = 1.0f;
            static constexpr float32         kFallSpeed        = 6.0f;
            static constexpr float32         kBreathRadius     = 3.0f;
            static constexpr float32         kUpgradeSpinSpeed = 6.0f;
            static constexpr float3          kHeardColor{ 0.4f, 0.9f, 1.0f };
            // `BarkState` 는 다른 모듈(DLL)이 내보내는 클래스라 그 멤버의 주소는 상수식이 아니다.
            static inline const utf8* const kArrBarkEvent[] = { BarkState::kEnemyAlertEvent, BarkState::kEnemyBodyEvent, BarkState::kEnragedEvent, BarkState::kFinisherEvent, BarkState::kAssistEvent,
                                                                BarkState::kPerfectCatchEvent, BarkState::kPuzzleSolvedEvent, BarkState::kCollectibleEvent };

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
        , _bGroundRead{ SW_FALSE }
        , _bBagFilled{ SW_FALSE }
        , _pRecipes{}
        , _pBarkLines{}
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
    {
    }

    CinematicActionDemoComponent::~CinematicActionDemoComponent() = default;

    bool CinematicActionDemoComponent::startGame()
    {
        if ( loadRequired( _barkLines, _pBarkLines ) == false ||
             BarkState::validateEvents( _pBarkLines->getLines(), CinematicActionDemoComponentInternal::kArrBarkEvent, getOwner().getName().c_str() ) == false )
            return false;
        if ( loadRequired( _recipePath, _pRecipes ) == false )
            return false;
        _listHaptic.clear();
        for ( const CinematicSurfaceHaptic& entry : _listSurfaceHaptic )
        {
            BoundAssetRef<HapticEffectDef> pEffect;
            if ( loadRequired( entry._effect, pEffect ) == false )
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
        _bListenHeld    = false;
        _bJetHeld       = false;
        _bPuzzleOrdered = false;
        return true;
    }

    float3 CinematicActionDemoComponent::readPosition( const GameObject* pObject )
    {
        const SceneComponent* pScene = pObject != nullptr ? pObject->getPrimarySceneComponent() : nullptr;
        return pScene != nullptr ? pScene->getWorldPosition() : float3{};
    }

    void CinematicActionDemoComponent::updateGame( GameSeconds frameTime )
    {
        GameObject* pPlayer = findByName( _playerName );
        if ( pPlayer == nullptr || _pCrafter == nullptr )
            return;
        stockBag();
        updateJet( frameTime, *pPlayer );
        const float3 position = readPosition( pPlayer );
        _rage.update( frameTime );
        _bEnraged = _rage.isActive();
        _barkState.advance( frameTime );
        updateWeapon( frameTime, position + float3{ 0.0f, kHandHeight, 0.0f } );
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

    void CinematicActionDemoComponent::updateWeapon( GameSeconds frameTime, const float3& hand )
    {
        vector<ReturningWeapon::Target> listTarget;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            if ( _listHealth[index] <= 0.0f )
                continue;
            ReturningWeapon::Target target;
            target._position = readPosition( findByName( _listEnemyName[index] ) ) + float3{ 0.0f, kHandHeight, 0.0f };
            target._radius   = CinematicActionDemoComponentInternal::kEnemyRadius;
            target._id       = static_cast<uint32>( index );
            listTarget.push_back( target );
        }
        const GameObject* pBarrel = findByName( _barrelName );
        if ( pBarrel != nullptr )
        {
            ReturningWeapon::Target target;
            target._position = readPosition( pBarrel ) + float3{ 0.0f, kHandHeight, 0.0f };
            target._radius   = CinematicActionDemoComponentInternal::kEnemyRadius;
            target._id       = static_cast<uint32>( _listEnemyName.size() );
            listTarget.push_back( target );
        }

        const bool                   bWasCharged = _weapon.isCharged();
        vector<ReturningWeapon::Hit> listHit;
        _weapon.step( _weaponRules, frameTime, hand, listTarget, listHit );
        for ( const ReturningWeapon::Hit& hit : listHit )
        {
            const float32 modScale = _modCount > 0 ? _modDamageScale : 1.0f;
            if ( hit._targetID >= _listEnemyName.size() )
            {
                if ( pBarrel != nullptr )
                {
                    static const hashed_string kDamageSource{ ReturningWeapon::kDamageType };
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
            speak( BarkState::kPerfectCatchEvent );
        }

        _weaponPhase = hashed_string{ EnumNameCache::getEnumName( _weapon.getPhase() ) };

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

    void CinematicActionDemoComponent::showFinisherCamera( bool bFinisher )
    {
        GameObject*              pCamera   = findByName( _cameraName );
        CameraDirectorComponent* pDirector = pCamera != nullptr ? pCamera->getComponent<CameraDirectorComponent>() : nullptr;
        if ( pDirector != nullptr )
            (void)pDirector->activatePreset( bFinisher ? _finisherPreset : _followPreset );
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
                speak( BarkState::kEnemyAlertEvent );
            _listAlerted[index]                 = bAlerted ? SW_TRUE : SW_FALSE;
            const StealthCorpseComponent* pBody = pEnemy->getComponent<StealthCorpseComponent>();
            const bool                    bSeen = pBody != nullptr && pBody->isFound();
            if ( bSeen && _listBodySeen[index] == SW_FALSE )
                speak( BarkState::kEnemyBodyEvent );
            _listBodySeen[index] = bSeen ? SW_TRUE : SW_FALSE;
        }
    }

    void CinematicActionDemoComponent::updateListen( GameSeconds frameTime, const float3& listener )
    {
        vector<ListenMode::Source> listSource;
        for ( size_t index = 0; index < _listEnemyName.size(); ++index )
        {
            const GameObject*                pEnemy  = findByName( _listEnemyName[index] );
            const AIStimulusSourceComponent* pSource = pEnemy != nullptr ? pEnemy->getComponent<AIStimulusSourceComponent>() : nullptr;
            if ( pSource == nullptr || _listHealth[index] <= 0.0f )
                continue;
            ListenMode::Source source;
            source._position    = readPosition( pEnemy );
            source._noiseRadius = pSource->getNoiseRadius();
            source._id          = static_cast<uint32>( index );
            listSource.push_back( source );
        }
        const bool     bWasFocused = _listenMode.isFocused();
        vector<uint32> listHeard;
        _listenMode.update( _listenModeRules, frameTime, _bListenHeld, listener, listSource, listHeard );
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
        const float3      from           = readPosition( pCompanion );
        const bool        bPuzzlePending = _bPuzzleOrdered && _bPuzzleSolved == false;
        if ( bPuzzlePending && pLever != nullptr )
        {
            const float3 lever = readPosition( pLever );
            CinematicActionDemoComponentInternal::walk( *pCompanion, lever, step );
            if ( float3::getDistance( from, lever ) > CinematicActionDemoComponentInternal::kArriveDistance )
                return;
            _bPuzzleSolved = true;
            speak( BarkState::kPuzzleSolvedEvent );
            return;
        }
        if ( float3::getDistance( from, playerPosition ) > CinematicActionDemoComponentInternal::kFollowDistance )
            CinematicActionDemoComponentInternal::walk( *pCompanion, playerPosition, step );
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
        const float32 lift      = _gadget.updateJet( _gadgetRules, frameTime, _bJetHeld, bGrounded );
        if ( lift <= 0.0f && bGrounded )
            return;
        const float32 rise = lift > 0.0f ? lift : -CinematicActionDemoComponentInternal::kFallSpeed;
        position._y        = MathUtil::max( _groundHeight, position._y + rise * frameTime.count() );
        pScene->setWorldPosition( position );
    }

    void CinematicActionDemoComponent::updatePickups( const float3& playerPosition )
    {
        for ( const hashed_string& name : _listCollectibleName )
        {
            GameObject* pItem = findByName( name );
            const bool  bNear = pItem != nullptr && float3::getDistance( readPosition( pItem ), playerPosition ) <= CinematicActionDemoComponentInternal::kPickupDistance;
            if ( bNear == false || _collected.add( name ) == false )
                continue;
            pItem->setActive( false );
            speak( BarkState::kCollectibleEvent );
            touch( "metal" );
        }
        _collectedCount = static_cast<int32>( _collected.getCount() );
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
            pScene->setWorldPosition( readPosition( pBench ) + float3{ 0.0f, kHandHeight, 0.0f } );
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
        GameplayContext context;
        if ( GameObject* const pPlayer = findByName( _playerName ) )
            PlayerConditions::fillForActions( *pPlayer, findMutableManager(), context );
        const BarkLineDef* pLine = _barkState.request( _pBarkLines->getLines(), hashed_string{ pEventName }, context );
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
            InputSubsystem* pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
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
