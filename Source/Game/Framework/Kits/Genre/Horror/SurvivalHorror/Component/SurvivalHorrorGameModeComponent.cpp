#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/Component/SurvivalHorrorGameModeComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Base/FormatDesc.h"
#include "Engine/Object/GameObject/GameObjectManager.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Presentation/GameSound.h"

namespace sw
{
    namespace
    {
        struct SurvivalHorrorGameModeComponentInternal
        {
            static constexpr FormatDesc kStateFormat{ "SHGM" };
        };
    } // namespace

    SurvivalHorrorGameModeComponent::SurvivalHorrorGameModeComponent()
        : _pCatalog{}
        , _pGraphAsset{}
        , _pItemCatalog{}
        , _graph{}
        , _flags{}
        , _bag{}
        , _itemBox{}
        , _session{}
        , _encounter{}
        , _command{}
        , _listEvent{}
    {
    }

    SurvivalHorrorGameModeComponent::~SurvivalHorrorGameModeComponent() = default;

    bool SurvivalHorrorGameModeComponent::initializeSession()
    {
        _graph = *_pGraphAsset;
        _graph.resetState();
        _flags.clear();
        return _itemBox.initialize( *_pItemCatalog, _boxSlotCount ) && _session.initialize( *_pCatalog, _graph, _stage._startArea, _flags, _bag, _itemBox );
    }

    bool SurvivalHorrorGameModeComponent::startGame()
    {
        const bool bCatalogsBound = acquireBoundCatalog( _pCatalog ) && acquireBoundCatalog( _pItemCatalog );
        if ( bCatalogsBound == false || acquireRequired( _areaGraph, _pGraphAsset ) == false )
            return false;
        if ( _stage.validate( *_pCatalog, *_pItemCatalog, *_pGraphAsset ) == false || initializeSession() == false )
            return false;
        _command = SurvivalHorrorCommand{};
        _listUsedSpot.assign( _stage._listSpot.size(), SW_FALSE );
        _playerPosition = _graph.findArea( _stage._startArea )->getCenter(); // 있는 방인지는 `validate` 가 보았다
        _turn.clear();
        witnessMonsters();
        return true;
    }

    void SurvivalHorrorGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "SurvivalHorror.Started", "[SurvivalHorror] started in '%#' - find the way to '%#'", _stage._startArea.c_str(), _stage._goalArea.c_str() );
    }

    bool SurvivalHorrorGameModeComponent::submitPlayerInput( const SurvivalHorrorCommand& command )
    {
        if ( isAcceptingInput() == false )
            return false;
        _command._move = command._move;
        if ( command._bUseTriggered == SW_TRUE )
            _command._bUseTriggered = SW_TRUE;
        if ( command._bLightTriggered == SW_TRUE )
            _command._bLightTriggered = SW_TRUE;
        if ( command._bHealTriggered == SW_TRUE )
            _command._bHealTriggered = SW_TRUE;
        return true;
    }

    bool SurvivalHorrorGameModeComponent::isInDarkness() const
    {
        const AreaDef* const pArea = _graph.findArea( _session.getCurrentArea() );
        return pArea != nullptr && _stage.isDarkArea( *pArea );
    }

    float32 SurvivalHorrorGameModeComponent::getHealthRatio() const
    {
        return _pCatalog != nullptr ? DepletingValue::ratio( _session.getHealth(), _pCatalog->getRules()._maxHealth ) : 0.0f;
    }

    int32 SurvivalHorrorGameModeComponent::countMonsters() const
    {
        int32 count = 0;
        for ( size_t spot = 0; spot < _stage._listSpot.size(); ++spot )
        {
            count += _stage._listSpot[spot]._kind == SurvivalHorrorSpotKind::Monster && isSpotUsed( spot ) == false ? 1 : 0;
        }
        return count;
    }

    void SurvivalHorrorGameModeComponent::witnessMonsters()
    {
        for ( size_t spot = 0; spot < _stage._listSpot.size(); ++spot )
        {
            const SurvivalHorrorSpot& place        = _stage._listSpot[spot];
            const bool                bMonsterHere = place._kind == SurvivalHorrorSpotKind::Monster && place._area == _session.getCurrentArea();
            if ( bMonsterHere && isSpotUsed( spot ) == false )
                (void)_session.witnessMonster( place._id ); // 깎인 양은 이벤트로 온다
        }
    }

    void SurvivalHorrorGameModeComponent::movePlayer( const float2& delta )
    {
        const AreaWalk walk         = _graph.walk( _session.getCurrentArea(), _playerPosition, delta, _flags );
        _playerPosition             = walk._position;
        const LockDef* pBlockedLock = walk._pBlocked != nullptr ? _pCatalog->findLock( walk._pBlocked->_kind ) : nullptr;
        if ( pBlockedLock != nullptr && pBlockedLock->needsKey() )
            (void)_session.useKey( walk._pBlocked->_kind ); // 연결의 종류가 자물쇠 id 다 — 열쇠가 없으면 그대로 막힌다
        if ( walk._pEntered != nullptr && _session.tryMoveTo( walk._pEntered->_id ) )
            witnessMonsters();
    }

    void SurvivalHorrorGameModeComponent::use()
    {
        size_t  nearest = _stage._listSpot.size();
        float32 best    = _useRadius;
        for ( size_t spot = 0; spot < _stage._listSpot.size(); ++spot )
        {
            const SurvivalHorrorSpot& place       = _stage._listSpot[spot];
            const float32             distance    = ( place._position - _playerPosition ).getLength();
            const bool                bUsableHere = place._area == _session.getCurrentArea() && isSpotUsed( spot ) == false;
            if ( bUsableHere == false || distance > best )
                continue;
            best    = distance;
            nearest = spot;
        }
        if ( nearest < _stage._listSpot.size() )
            useSpot( nearest );
    }

    void SurvivalHorrorGameModeComponent::useSpot( size_t spotIndex )
    {
        const SurvivalHorrorSpot& spot = _stage._listSpot[spotIndex];
        switch ( spot._kind )
        {
            case SurvivalHorrorSpotKind::Pickup:
            {
                // 다 들어가야 줍는다. 일부만 넣고 자리를 쓰면 넘친 만큼이 사라진다(가방을 통째로 되돌리는 것은 `combineItems` 와 같다).
                GridInventory&      bag    = _session.getInventory();
                const GridInventory before = bag;
                if ( bag.addItem( spot._item.key(), spot._count ) < spot._count )
                {
                    bag = before;
                    break;
                }
                _listUsedSpot[spotIndex] = SW_TRUE;
                getSoundQueue().queueEvent( _pickupSound );
                break;
            }
            case SurvivalHorrorSpotKind::Document:
            {
                (void)_session.readDocument( spot._id ); // 이미 읽은 문서는 아무 일도 없다
                break;
            }
            case SurvivalHorrorSpotKind::SequenceStep:
            {
                (void)_session.pressSequenceStep( spot._id, spot._answer );
                break;
            }
            case SurvivalHorrorSpotKind::DialLock:
            {
                const LockDef* const pLock      = _pCatalog->findLock( spot._id );
                const bool           bDialLock  = pLock != nullptr && pLock->isDial();
                const bool           bCodeKnown = spot._clue.empty() || _session.hasClue( spot._clue );
                if ( bDialLock && bCodeKnown )
                    (void)_session.enterDialCode( spot._id, pLock->_listDigit ); // 단서가 번호를 알려 준다
                break;
            }
            case SurvivalHorrorSpotKind::Deduction:
            {
                submitDeduction( spot );
                break;
            }
            case SurvivalHorrorSpotKind::SavePoint:
            {
                (void)_session.trySave(); // 되면 Saved 이벤트가 온다
                break;
            }
            case SurvivalHorrorSpotKind::ItemBox:
            {
                useItemBox();
                break;
            }
            case SurvivalHorrorSpotKind::Monster:
            {
                startEncounter( spotIndex );
                break;
            }
            case SurvivalHorrorSpotKind::Count:
            {
                break;
            }
        }
    }

    void SurvivalHorrorGameModeComponent::useItemBox()
    {
        for ( int32 slot = 0; slot < _itemBox.getSlotCount(); ++slot )
        {
            const InventorySlot& stored = _itemBox.getSlot( slot );
            if ( stored.isEmpty() )
                continue;
            const hashed_string itemID = stored._itemID;
            (void)_session.takeFromBox( itemID, stored._count ); // 가방이 차면 남은 것은 상자에 있다
            return;
        }
        for ( const GridItem& item : _bag.getItems() )
        {
            const SurvivalHorrorItemFragment* const pUse = _pItemCatalog->findFragment<SurvivalHorrorItemFragment>( item._itemID );
            if ( pUse != nullptr && pUse->_kind == SurvivalHorrorItemKind::Key )
                continue; // 열쇠는 상자에 넣지 않는다(가방에 든 것은 모두 아이템 카탈로그에 있다 — 모양 조회가 모르는 id 를 받지 않는다)
            const uint32 instanceID = item._instanceID;
            const int32  count      = item._count;
            (void)_session.storeInBox( instanceID, count ); // 상자가 차면 거절한다
            return;
        }
    }

    void SurvivalHorrorGameModeComponent::submitDeduction( const SurvivalHorrorSpot& spot )
    {
        const SurvivalHorrorDeductionDef* const pDeduction = _pCatalog->findDeduction( spot._id );
        if ( pDeduction == nullptr )
            return;
        for ( const SurvivalHorrorClueLink& link : pDeduction->_listRequiredLink )
        {
            if ( _session.isLinked( link._first, link._second ) == false )
                (void)_session.linkClues( link._first, link._second ); // 없는 단서면 거절한다
        }
        (void)_session.submitDeduction( spot._id, spot._answer );
    }

    void SurvivalHorrorGameModeComponent::heal()
    {
        vector<uint32> listInstance;
        for ( const GridItem& item : _bag.getItems() )
        {
            listInstance.push_back( item._instanceID );
        }
        for ( const uint32 instanceID : listInstance )
        {
            if ( _session.tryUseItem( instanceID ) )
            {
                getSoundQueue().queueEvent( _healSound );
                return;
            }
        }
        for ( const uint32 firstID : listInstance )
        {
            for ( const uint32 secondID : listInstance )
            {
                if ( _session.combineItems( firstID, secondID ) )
                    return;
            }
        }
    }

    vector<SurvivalHorrorInvestigator> SurvivalHorrorGameModeComponent::makeInvestigators() const
    {
        SurvivalHorrorInvestigator investigator = _investigator;
        if ( _bArmed == SW_TRUE )
            investigator._strength += _ammoStrength;
        return vector<SurvivalHorrorInvestigator>{ investigator };
    }

    void SurvivalHorrorGameModeComponent::startEncounter( size_t spotIndex )
    {
        const SurvivalHorrorMonsterDef* const pMonster = _pCatalog->findMonster( _stage._listSpot[spotIndex]._id );
        if ( pMonster == nullptr )
            return;
        // 탄약은 전투가 열린 뒤에 쓴다. 먼저 쓰면 전투가 거절될 때마다 한 발씩 사라진다.
        _bArmed = _ammoItem.empty() == false && _session.getInventory().hasItem( _ammoItem.key() ) ? SW_TRUE : SW_FALSE;
        if ( _encounter.initialize( *pMonster, makeInvestigators(), _seed ) == false )
        {
            _bArmed = SW_FALSE;
            return; // 조사자 값이 범위 밖이면 전투가 이유를 남겼다
        }
        if ( _bArmed == SW_TRUE )
            (void)_session.tryConsumeAmmo( _ammoItem.key(), 1 ); // 위의 hasItem 이 확인했다
        _encounterSpot = static_cast<int32>( spotIndex );
        _turn.start( _turnDuration );
        getSoundQueue().queueEvent( _bArmed == SW_TRUE ? _shotSound : _fightSound );
        SW_LOG_INFO_ID( "SurvivalHorror.FightStarted", "[SurvivalHorror] fight with '%#' (%#)", pMonster->_id.c_str(), _bArmed == SW_TRUE ? "armed" : "unarmed" );
    }

    void SurvivalHorrorGameModeComponent::updateEncounter( GameSeconds frameTime )
    {
        if ( _turn.update( frameTime ) == false )
            return;
        _turn.restart( _turnDuration );
        const SurvivalHorrorTurnResult turn = _encounter.playNextTurn();
        _session.applyDamage( static_cast<float32>( turn._healthLoss ) * _damagePerPoint );
        if ( turn._healthLoss > 0 )
            getSoundQueue().queueEvent( _hurtSound );
        if ( turn._sanityLoss > 0 )
            _session.loseSanity( static_cast<float32>( turn._sanityLoss ) * _damagePerPoint, _stage._listSpot[static_cast<size_t>( _encounterSpot )]._id );
        if ( _encounter.getState() == MatchResult::Ongoing )
            return;
        const bool bVictory = _encounter.getState() == MatchResult::Win;
        if ( bVictory )
            _listUsedSpot[static_cast<size_t>( _encounterSpot )] = SW_TRUE;
        else
            _session.applyDamage( _session.getHealth() ); // 쓰러졌다
        SW_LOG_INFO_ID( "SurvivalHorror.FightEnded", "[SurvivalHorror] fight %# in %# turns", bVictory ? "won" : "lost", _encounter.getTurnCount() );
        _encounterSpot = constant::invalid_index::kInt32;
        _bArmed        = SW_FALSE;
    }

    void SurvivalHorrorGameModeComponent::updateMatch( GameSeconds frameTime )
    {
        const float32               deltaTime = frameTime.count();
        const SurvivalHorrorCommand command   = _command;
        _command                              = SurvivalHorrorCommand{}; // 쓴 명령이다(이동은 클라이언트가 다음 프레임에 다시 넣는다)
        if ( isFighting() )
        {
            updateEncounter( frameTime );
        }
        else
        {
            const float32 moveLength = command._move.getLength();
            if ( moveLength > MathUtil::kEpsilon )
                movePlayer( command._move * ( _moveSpeed * deltaTime / MathUtil::max( 1.0f, moveLength ) ) );
            if ( command._bUseTriggered == SW_TRUE )
                use();
            if ( command._bHealTriggered == SW_TRUE )
                heal();
        }
        if ( command._bLightTriggered == SW_TRUE && _session.trySetFlashlight( _session.isFlashlightOn() == false ) ) // 배터리가 없으면 켜지지 않는다
            getSoundQueue().queueEvent( _flashlightSound );
        _session.update( frameTime, isInDarkness() );
        settle();
    }

    void SurvivalHorrorGameModeComponent::settle()
    {
        using Kind = SurvivalHorrorEvent::Kind;
        _listEvent.clear();
        _session.pollEvents( _listEvent );
        for ( const SurvivalHorrorEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._kind] );
            if ( event._kind == Kind::DoorUnlocked )
                SW_LOG_INFO_ID( "SurvivalHorror.DoorUnlocked", "[SurvivalHorror] unlocked '%#'", event._id.c_str() );
            else if ( event._kind == Kind::PuzzleSolved )
                SW_LOG_INFO_ID( "SurvivalHorror.PuzzleSolved", "[SurvivalHorror] solved '%#'", event._id.c_str() );
            else if ( event._kind == Kind::DocumentRead )
                SW_LOG_INFO_ID( "SurvivalHorror.DocumentRead", "[SurvivalHorror] read '%#'", event._id.c_str() );
            else if ( event._kind == Kind::Saved )
                SW_LOG_INFO_ID( "SurvivalHorror.Saved", "[SurvivalHorror] save point used %# times", event._value );
        }
        const bool bLost = _session.isDead();
        if ( bLost == false && _session.getCurrentArea() != _stage._goalArea )
            return;
        finishMatch( bLost ? MatchResult::Lose : MatchResult::Win );
        getSoundQueue().queueEvent( bLost ? _lostSound : _wonSound );
        SW_LOG_INFO_ID( "SurvivalHorror.Ended", "[SurvivalHorror] %# - health %#, sanity %#", bLost ? "died" : "got out", getHealth(), getSanity() );
    }

    void SurvivalHorrorGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        if ( getMatchResult() == MatchResult::Win )
            addMoneyResult( outListValue, _winReward );
    }

    bool SurvivalHorrorGameModeComponent::readCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        outFocusObject   = GameObjectHandle{};
        outFocusPosition = getPlayerPosition()._value;
        if ( const GameObjectManager* const pManager = getObjectManager() )
            outFocusPosition = pManager->getWorldOrigin().toLocal( getPlayerPosition() );
        return isStarted();
    }

    void SurvivalHorrorGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = SurvivalHorrorGameModeComponentInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 세션은 그래프 · 깃발 · 가방 · 상자를 빌린다 — 지역 사본에 읽으면 빌린 주소가 사본을 가리킨다. 새로 연 세션에 바로 읽는다(거절되면 베이스가 앞 상태로 되돌린다).
        const bool bBound         = _pCatalog != nullptr && _pGraphAsset != nullptr && _pItemCatalog != nullptr;
        const bool bRestoreFailed = io.isReading() && ( bBound == false || initializeSession() == false );
        if ( bRestoreFailed )
        {
            SW_LOG_ERROR_ID( "SurvivalHorror.StateNeedsCatalog", "Survival horror game mode: state read before the catalog and the area graph are bound - refused" );
            io.fail();
            return;
        }
        io.value( _flags );
        io.value( _bag );
        io.value( _itemBox );
        vector<hashed_string> listVisited;
        vector<hashed_string> listDiscovered;
        _graph.fillVisitedAreas( listVisited );
        _graph.fillDiscoveredAreas( listDiscovered );
        io.list( listVisited );
        io.list( listDiscovered );
        io.value( _session ); // 자리 · 전투 자리 · 쓴 자리 · 차례 시계 · 결과는 상태 칸이다(`GameModeComponent::serializeState`)
        // 칸 사이 검사 — 쓴 자리는 씬 데이터의 자리마다 하나이고(연 판은 `startGame` 이 맞춘다) 0 · 1 이다.
        if ( io.check( isStarted() == false || _listUsedSpot.size() == _stage._listSpot.size() ) == false )
            return;
        for ( const uint8 bUsed : _listUsedSpot )
        {
            io.check( bUsed <= SW_TRUE );
        }
        if ( isFighting() )
        {
            // 전투는 같은 괴물 · 조사자로 연 뒤에 읽는다(키트 계약).
            const bool                            bKnownSpot = static_cast<size_t>( _encounterSpot ) < _stage._listSpot.size();
            const SurvivalHorrorMonsterDef* const pMonster   = bKnownSpot ? _pCatalog->findMonster( _stage._listSpot[static_cast<size_t>( _encounterSpot )]._id ) : nullptr;
            const bool                            bOpened    = pMonster != nullptr && ( io.isWriting() || _encounter.initialize( *pMonster, makeInvestigators(), _seed ) );
            if ( io.check( bOpened ) == false )
                return;
            io.value( _encounter );
        }
        io.check( _graph.findArea( _session.getCurrentArea() ) != nullptr );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        _graph.restoreState( listVisited, listDiscovered );
    }
} // namespace sw
