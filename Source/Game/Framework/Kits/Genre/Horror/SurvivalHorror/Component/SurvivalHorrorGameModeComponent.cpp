#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/Component/SurvivalHorrorGameModeComponent.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"
#include "Game/Framework/Runtime/Base/GameMode/GameSound.h"
#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Base/Save/SaveGameSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    namespace
    {
        struct SurvivalHorrorGameModeComponentInternal
        {
            static constexpr StateFormatDesc kStateFormat{ "SHGM" };
        };
    } // namespace

    SurvivalHorrorGameModeComponent::SurvivalHorrorGameModeComponent( GameObject& owner )
        : MatchGameModeComponent{ owner }
        , _pCatalog{}
        , _pGraphAsset{}
        , _pItemCatalog{}
        , _graph{}
        , _flags{}
        , _bag{}
        , _itemBox{}
        , _session{}
        , _encounter{}
        , _listEvent{}
    {
        constexpr uint32 kKitDefaultSeed = 3; // 씬이 `_seed` 를 적으면 그 값이다
        setSeed( kKitDefaultSeed );
    }

    SurvivalHorrorGameModeComponent::~SurvivalHorrorGameModeComponent() = default;

    bool SurvivalHorrorGameModeComponent::initializeSession()
    {
        _session.reset();
        _graph = *_pGraphAsset;
        _graph.resetState();
        _flags.clear();
        _itemBox.emplace( *_pItemCatalog, _boxSlotCount ); // 세션은 위에서 비워 빌린 주소가 없다. 슬롯 수의 범위는 `PROPERTY( Min )` 가 거른다
        optional<SurvivalHorrorSession> made = SurvivalHorrorSession::make( *_pCatalog, _graph, _stage._startArea, _flags, _bag, *_itemBox );
        if ( made.has_value() == false )
            return false;
        _session.emplace( std::move( *made ) );
        return true;
    }

    struct SurvivalHorrorGameModeComponent::SpotOps
    {
        SurvivalHorrorMapLayout::SpotCheckFunction _pHasID; ///< 자리가 가리키는 id 가 카탈로그에 있는지(타자기 · 상자는 id 가 없다)
        void ( *_pUse )( SurvivalHorrorGameModeComponent& self, size_t spotIndex );

        static bool hasNoID( const SurvivalHorrorCatalog&, const ItemCatalog&, const SurvivalHorrorInteractionPoint& ) { return true; }
        static bool hasItem( const SurvivalHorrorCatalog&, const ItemCatalog& items, const SurvivalHorrorInteractionPoint& spot ) { return items.find( spot._item ) != nullptr; }
        static bool hasDocument( const SurvivalHorrorCatalog& catalog, const ItemCatalog&, const SurvivalHorrorInteractionPoint& spot ) { return catalog.findDocument( spot._id ) != nullptr; }
        /** @brief 걸음 `_answer` 는 걸음 회로의 버튼 노드 id 다 — 없으면 누를 때마다 Unknown 이라 풀 수 없는 퍼즐이 된다. */
        static bool hasSequenceStep( const SurvivalHorrorCatalog& catalog, const ItemCatalog&, const SurvivalHorrorInteractionPoint& spot )
        {
            const SurvivalHorrorSequenceDef* pSequence = catalog.findSequence( spot._id );
            return pSequence != nullptr && pSequence->_circuit.findNode( spot._answer ) != nullptr;
        }
        static bool hasDialLock( const SurvivalHorrorCatalog& catalog, const ItemCatalog&, const SurvivalHorrorInteractionPoint& spot )
        {
            const LockDef* pLock = catalog.findLock( spot._id );
            return pLock != nullptr && pLock->isDial();
        }
        static bool hasDeduction( const SurvivalHorrorCatalog& catalog, const ItemCatalog&, const SurvivalHorrorInteractionPoint& spot ) { return catalog.findDeduction( spot._id ) != nullptr; }
        static bool hasMonster( const SurvivalHorrorCatalog& catalog, const ItemCatalog&, const SurvivalHorrorInteractionPoint& spot ) { return catalog.findMonster( spot._id ) != nullptr; }

        static void usePickup( SurvivalHorrorGameModeComponent& self, size_t spotIndex )
        {
            const SurvivalHorrorInteractionPoint& spot = self._stage._listSpot[spotIndex];
            if ( self.requireSession().pickUp( spot._item.key(), spot._count ) == false )
                return;
            self._listUsedSpot[spotIndex] = SW_TRUE;
            self.getSoundQueue().queueEvent( self._pickupSound );
        }
        static void useDocument( SurvivalHorrorGameModeComponent& self, size_t spotIndex )
        {
            (void)self.requireSession().readDocument( self._stage._listSpot[spotIndex]._id ); // 이미 읽은 문서는 아무 일도 없다
        }
        static void useSequenceStep( SurvivalHorrorGameModeComponent& self, size_t spotIndex )
        {
            const SurvivalHorrorInteractionPoint& spot = self._stage._listSpot[spotIndex];
            (void)self.requireSession().pressSequenceStep( spot._id, spot._answer );
        }
        static void useDialLock( SurvivalHorrorGameModeComponent& self, size_t spotIndex )
        {
            const SurvivalHorrorInteractionPoint& spot       = self._stage._listSpot[spotIndex];
            const LockDef* const                  pLock      = self._pCatalog->findLock( spot._id );
            const bool                            bDialLock  = pLock != nullptr && pLock->isDial();
            const bool                            bCodeKnown = spot._clue.empty() || self.requireSession().hasClue( spot._clue );
            if ( bDialLock && bCodeKnown )
                (void)self.requireSession().enterDialCode( spot._id, pLock->_listDigit ); // 단서가 번호를 알려 준다
        }
        static void useDeduction( SurvivalHorrorGameModeComponent& self, size_t spotIndex ) { self.submitDeduction( self._stage._listSpot[spotIndex] ); }
        static void useSavePoint( SurvivalHorrorGameModeComponent& self, size_t )
        {
            // 저장이 막힌 때에는 저장 아이템을 쓰지 않는다
            SaveGameSubsystem* const pSave = GameInstanceSubsystem::findSubsystem<SaveGameSubsystem>();
            if ( pSave == nullptr || pSave->isSaveBlocked() )
                return;
            // shortcut: 디스크 쓰기는 비동기라 그 실패(`SaveGameSavedEvent`)는 저장 아이템을 돌려주지 않는다. 쓰기 실패를 플레이어에게 알리는 화면을 만들 때 함께 돌려준다.
            const SurvivalHorrorSaveResult result = self.requireSession().trySave( SW_DELEGATE_LAMBDA( SurvivalHorrorSession::WriteSaveFunction, [pSave]()
            { return pSave->save(); } ) );
            if ( result == SurvivalHorrorSaveResult::WriteFailed )
                SW_LOG_ERROR_ID( "SurvivalHorror.SaveFailed", "[SurvivalHorror] 세이브 슬롯에 쓰지 못해 저장 아이템을 되돌립니다" );
        }
        static void useBox( SurvivalHorrorGameModeComponent& self, size_t ) { self.useItemBox(); }
        static void useMonster( SurvivalHorrorGameModeComponent& self, size_t spotIndex ) { self.startEncounter( spotIndex ); }

        static const SpotOps& get( SurvivalHorrorInteractionPointType type )
        {
            static constexpr auto kArrRow = EnumArray<SurvivalHorrorInteractionPointType, SpotOps>::makeKeyed( {
                {      SurvivalHorrorInteractionPointType::Pickup,               { &hasItem, &usePickup }},
                {    SurvivalHorrorInteractionPointType::Document,         { &hasDocument, &useDocument }},
                {SurvivalHorrorInteractionPointType::SequenceStep, { &hasSequenceStep, &useSequenceStep }},
                {    SurvivalHorrorInteractionPointType::DialLock,         { &hasDialLock, &useDialLock }},
                {   SurvivalHorrorInteractionPointType::Deduction,       { &hasDeduction, &useDeduction }},
                {   SurvivalHorrorInteractionPointType::SavePoint,            { &hasNoID, &useSavePoint }},
                {     SurvivalHorrorInteractionPointType::ItemBox,                  { &hasNoID, &useBox }},
                {     SurvivalHorrorInteractionPointType::Monster,           { &hasMonster, &useMonster }},
            } );
            return kArrRow[type];
        }
    };

    bool SurvivalHorrorGameModeComponent::startGame()
    {
        const bool bCatalogsBound = followBoundCatalog( _pCatalog ) && followBoundCatalog( _pItemCatalog );
        if ( bCatalogsBound == false || loadRequired( _areaGraph, _pGraphAsset ) == false )
            return false;
        if ( _stage.validate( *_pCatalog, *_pItemCatalog, *_pGraphAsset, []( const SurvivalHorrorCatalog& catalog, const ItemCatalog& items, const SurvivalHorrorInteractionPoint& spot )
        { return SpotOps::get( spot._type )._pHasID( catalog, items, spot ); } ) == false ||
             initializeSession() == false )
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
        const AreaDef* const pArea = _graph.findArea( requireSession().getCurrentArea() );
        return pArea != nullptr && _stage.isDarkArea( *pArea );
    }

    float32 SurvivalHorrorGameModeComponent::getHealthRatio() const
    {
        return DepletionUtil::ratio( requireSession().getHealth(), _pCatalog->getRules()._maxHealth ); // 세션이 있으면 카탈로그가 묶여 있다
    }

    int32 SurvivalHorrorGameModeComponent::countMonsters() const
    {
        int32 count = 0;
        for ( size_t spot = 0; spot < _stage._listSpot.size(); ++spot )
        {
            count += _stage._listSpot[spot]._type == SurvivalHorrorInteractionPointType::Monster && isSpotUsed( spot ) == false ? 1 : 0;
        }
        return count;
    }

    int32 SurvivalHorrorGameModeComponent::countBoxItems() const
    {
        int32 count = 0;
        for ( int32 slot = 0; _itemBox.has_value() && slot < _itemBox->getSlotCount(); ++slot )
        {
            count += _itemBox->getSlot( slot ).isEmpty() ? 0 : 1;
        }
        return count;
    }

    bool SurvivalHorrorGameModeComponent::hurtPlayer( float32 health, float32 sanity )
    {
        const bool bNegative = health < 0.0f || sanity < 0.0f;
        if ( isAcceptingInput() == false || bNegative )
            return false;
        requireSession().applyDamage( health ); // 다했는지는 다음 걸음의 `settle` 이 본다
        requireSession().loseSanity( sanity, hashed_string( "survivalhorror.hurt" ) );
        return true;
    }

    void SurvivalHorrorGameModeComponent::witnessMonsters()
    {
        for ( size_t spot = 0; spot < _stage._listSpot.size(); ++spot )
        {
            const SurvivalHorrorInteractionPoint& place        = _stage._listSpot[spot];
            const bool                            bMonsterHere = place._type == SurvivalHorrorInteractionPointType::Monster && place._area == requireSession().getCurrentArea();
            if ( bMonsterHere && isSpotUsed( spot ) == false )
                (void)requireSession().witnessMonster( place._id ); // 깎인 양은 이벤트로 온다
        }
    }

    void SurvivalHorrorGameModeComponent::movePlayer( const float2& delta )
    {
        const AreaGraph::WalkResult walk = _graph.walk( requireSession().getCurrentArea(), _playerPosition, delta, _flags );
        _playerPosition                  = walk._position;
        const LockDef* pBlockedLock      = walk._pBlocked != nullptr ? _pCatalog->findLock( walk._pBlocked->_type ) : nullptr;
        if ( pBlockedLock != nullptr && pBlockedLock->needsKey() )
            (void)requireSession().useKey( walk._pBlocked->_type ); // 연결의 종류가 자물쇠 id 다 — 열쇠가 없으면 그대로 막힌다
        if ( walk._pEntered != nullptr && requireSession().tryMoveTo( walk._pEntered->_id ) )
            witnessMonsters();
    }

    void SurvivalHorrorGameModeComponent::use()
    {
        size_t  nearest = _stage._listSpot.size();
        float32 best    = _useRadius;
        for ( size_t spot = 0; spot < _stage._listSpot.size(); ++spot )
        {
            const SurvivalHorrorInteractionPoint& place       = _stage._listSpot[spot];
            const float32                         distance    = ( place._position - _playerPosition ).getLength();
            const bool                            bUsableHere = place._area == requireSession().getCurrentArea() && isSpotUsed( spot ) == false;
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
        SpotOps::get( _stage._listSpot[spotIndex]._type )._pUse( *this, spotIndex );
    }

    void SurvivalHorrorGameModeComponent::useItemBox()
    {
        // shortcut: 버튼 하나라 물건을 고르지 못한다(모두 넣기 · 모두 꺼내기). 상자 화면을 만들면 고른 묶음만 옮긴다.
        SurvivalHorrorSession& session  = requireSession(); // 세션이 있으면 상자도 있다(`initializeSession`)
        bool                   bStored  = false;
        const vector<GridItem> listItem = _bag.getItems(); // 넣으면 가방의 목록이 바뀐다
        for ( const GridItem& item : listItem )
        {
            const SurvivalHorrorItemFragment* const pUse = _pItemCatalog->findFragment<SurvivalHorrorItemFragment>( item._itemID );
            if ( pUse != nullptr && pUse->_type == SurvivalHorrorItemType::Key )
                continue;                                              // 열쇠는 상자에 넣지 않는다(가방에 든 것은 모두 아이템 카탈로그에 있다 — 모양 조회가 모르는 id 를 받지 않는다)
            if ( session.storeInBox( item._instanceID, item._count ) ) // 상자에 자리가 없는 묶음은 거절한다
                bStored = true;
        }
        if ( bStored )
            return;
        for ( int32 slot = 0; slot < _itemBox->getSlotCount(); ++slot )
        {
            const InventorySlot& stored = _itemBox->getSlot( slot );
            if ( stored.isEmpty() )
                continue;
            const hashed_string itemID = stored._itemID;
            (void)session.takeFromBox( itemID, _itemBox->getItemCount( itemID ) ); // 가방이 차면 남은 것은 상자에 있다
        }
    }

    void SurvivalHorrorGameModeComponent::submitDeduction( const SurvivalHorrorInteractionPoint& spot )
    {
        const SurvivalHorrorDeductionDef* const pDeduction = _pCatalog->findDeduction( spot._id );
        if ( pDeduction == nullptr )
            return;
        for ( const ClueLink& link : pDeduction->_listRequiredLink )
        {
            if ( requireSession().isLinked( link._first, link._second ) == false )
                (void)requireSession().linkClues( link._first, link._second ); // 없는 단서면 거절한다
        }
        (void)requireSession().submitDeduction( spot._id, spot._answer );
    }

    void SurvivalHorrorGameModeComponent::heal()
    {
        vector<uint32> listInstance;
        for ( const GridItem& item : _bag.getItems() )
        {
            listInstance.push_back( item._instanceID );
        }
        // 섞기가 먼저다. 재료(약초)도 회복 아이템이라 쓰기를 먼저 하면 섞을 일이 없다.
        for ( const uint32 firstID : listInstance )
        {
            for ( const uint32 secondID : listInstance )
            {
                if ( requireSession().combineItems( firstID, secondID ) )
                    return;
            }
        }
        for ( const uint32 instanceID : listInstance )
        {
            if ( requireSession().tryUseItem( instanceID ) )
            {
                getSoundQueue().queueEvent( _healSound );
                return;
            }
        }
    }

    vector<SurvivalHorrorInvestigator> SurvivalHorrorGameModeComponent::makeInvestigators() const
    {
        SurvivalHorrorInvestigator investigator = _investigator;
        investigator._strength += _aimStrength;
        return vector<SurvivalHorrorInvestigator>{ investigator };
    }

    void SurvivalHorrorGameModeComponent::startEncounter( size_t spotIndex )
    {
        const SurvivalHorrorMonsterDef* const pMonster = _pCatalog->findMonster( _stage._listSpot[spotIndex]._id );
        if ( pMonster == nullptr )
            return;
        // 탄약은 전투가 열린 뒤에 쓴다. 먼저 쓰면 전투가 거절될 때마다 한 발씩 사라진다.
        _bArmed = _ammoItem.empty() == false && requireSession().getInventory().hasItem( _ammoItem.key() ) ? SW_TRUE : SW_FALSE;
        // 겁먹은 손은 조준이 흔들려 탄약이 더하는 힘이 준다(배율은 1 이상이라 0 으로 나누지 않는다).
        _aimStrength = _bArmed == SW_TRUE ? MathUtil::roundToInt<int32>( static_cast<float32>( _ammoStrength ) / requireSession().computeAimSwayScale() ) : 0;
        // 자리마다 씨앗을 갈라 쓴다. 판 씨앗을 그대로 주면 모든 전투가 같은 주사위 차례를 되풀이한다.
        if ( _encounter.initialize( *pMonster, makeInvestigators(), DeterministicRandom32::deriveSeed( getSeed(), static_cast<uint32>( spotIndex ) ) ) == false )
        {
            _bArmed      = SW_FALSE;
            _aimStrength = 0;
            return; // 조사자 값이 범위 밖이면 전투가 이유를 남겼다
        }
        if ( _bArmed == SW_TRUE )
            (void)requireSession().getInventory().removeItem( _ammoItem.key(), 1 ); // 위의 hasItem 이 확인했다
        _encounterSpot = static_cast<int32>( spotIndex );
        _turn.start( _turnDuration );
        getSoundQueue().queueEvent( _bArmed == SW_TRUE ? _shotSound : _fightSound );
        SW_LOG_INFO_ID( "SurvivalHorror.FightStarted", "[SurvivalHorror] fight with '%#' (%#)", pMonster->_id.c_str(), _bArmed == SW_TRUE ? "armed" : "unarmed" );
    }

    void SurvivalHorrorGameModeComponent::updateEncounter( GameSeconds frameTime )
    {
        if ( _turn.updateRepeat( frameTime, _turnDuration, true ) == false )
            return;
        const SurvivalHorrorEncounter::TurnResult turn = _encounter.playNextTurn();
        requireSession().applyDamage( static_cast<float32>( turn._healthLoss ) * _damagePerPoint );
        if ( turn._healthLoss > 0 )
            getSoundQueue().queueEvent( _hurtSound );
        if ( turn._sanityLoss > 0 )
            requireSession().loseSanity( static_cast<float32>( turn._sanityLoss ) * _damagePerPoint, _stage._listSpot[static_cast<size_t>( _encounterSpot )]._id );
        if ( _encounter.getState() == MatchResult::Ongoing )
            return;
        const bool bVictory = _encounter.getState() == MatchResult::Win;
        if ( bVictory )
            _listUsedSpot[static_cast<size_t>( _encounterSpot )] = SW_TRUE;
        else
            requireSession().applyDamage( requireSession().getHealth() ); // 쓰러졌다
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
            if ( command._move.getLength() > MathUtil::kEpsilon )
                movePlayer( command._move * ( _moveSpeed * deltaTime ) ); // 이동 축은 입력이 길이 1 이하로 양자화해 넘긴다(`GameModeInput`)
            if ( command._bUseTriggered == SW_TRUE )
                use();
            if ( command._bHealTriggered == SW_TRUE )
                heal();
        }
        if ( command._bLightTriggered == SW_TRUE && requireSession().trySetFlashlight( requireSession().isFlashlightOn() == false ) ) // 배터리가 없으면 켜지지 않는다
            getSoundQueue().queueEvent( _flashlightSound );
        requireSession().update( frameTime, isInDarkness() );
        settle();
    }

    void SurvivalHorrorGameModeComponent::settle()
    {
        using Type = SurvivalHorrorEvent::Type;
        _listEvent.clear();
        requireSession().pollEvents( _listEvent );
        for ( const SurvivalHorrorEvent& event : _listEvent )
        {
            getSoundQueue().queueEvent( _arrEventSound[event._type] );
            if ( event._type == Type::DoorUnlocked )
                SW_LOG_INFO_ID( "SurvivalHorror.DoorUnlocked", "[SurvivalHorror] unlocked '%#'", event._id.c_str() );
            else if ( event._type == Type::PuzzleSolved || event._type == Type::DeductionSolved )
                SW_LOG_INFO_ID( "SurvivalHorror.PuzzleSolved", "[SurvivalHorror] solved '%#'", event._id.c_str() );
            else if ( event._type == Type::DocumentRead )
                SW_LOG_INFO_ID( "SurvivalHorror.DocumentRead", "[SurvivalHorror] read '%#'", event._id.c_str() );
            else if ( event._type == Type::Saved )
                SW_LOG_INFO_ID( "SurvivalHorror.Saved", "[SurvivalHorror] save point used %# times", event._value );
        }
        // 정신력이 다해도 진다(암네시아 · 초자연 전투의 조사자와 같은 규칙). 없으면 어둠이 정신력을 깎는 것이 뜻을 잃는다.
        const bool bLost = requireSession().isDead() || getSanity() <= 0.0f;
        if ( bLost == false && requireSession().getCurrentArea() != _stage._goalArea )
            return;
        finishMatch( bLost ? MatchResult::Lose : MatchResult::Win );
        SW_LOG_INFO_ID( "SurvivalHorror.Ended", "[SurvivalHorror] %# - health %#, sanity %#", bLost ? "lost" : "got out", getHealth(), getSanity() );
    }

    bool SurvivalHorrorGameModeComponent::tryGetCameraFocus( GameObjectHandle& outFocusObject, float3& outFocusPosition ) const
    {
        return tryMakeCameraFocus( getPlayerPosition()._value, outFocusObject, outFocusPosition );
    }

    void SurvivalHorrorGameModeComponent::serializeGameState( StateIO& io )
    {
        using Internal = SurvivalHorrorGameModeComponentInternal;
        io.header( Internal::kStateFormat );
        if ( io.isOk() == false )
            return;
        // 세션은 그래프 · 깃발 · 가방 · 상자를 빌린다 — 지역 사본에 읽으면 빌린 주소가 사본을 가리킨다. 새로 연 세션에 바로 읽는다(거절되면 베이스가 앞 상태로 되돌린다).
        if ( io.validate( isStarted() ) == false ) // 카탈로그 · 방 그래프는 `startGame` 이 묶는다
            return;
        if ( io.isReading() && initializeSession() == false )
        {
            SW_LOG_ERROR_ID( "SurvivalHorror.StateNeedsCatalog", "Survival horror game mode: the session refused to open for the state read" );
            io.fail();
            return;
        }
        if ( io.validateFilled( _session ) == false )
            return;
        io.value( _flags );
        io.value( _bag );
        io.value( *_itemBox ); // 세션이 있으면 상자도 있다(`initializeSession`)
        AreaGraph::Progress progress = _graph.captureProgress();
        progress.serializeLists( io );
        io.value( *_session ); // 자리 · 전투 자리 · 쓴 자리 · 차례 시계 · 결과는 상태 칸이다(`GameModeComponent::serializeState`)
        // 칸 사이 검사 — 쓴 자리는 씬 데이터의 자리마다 하나이고(연 판은 `startGame` 이 맞춘다) 0 · 1 이다.
        if ( io.validate( isStarted() == false || _listUsedSpot.size() == _stage._listSpot.size() ) == false )
            return;
        for ( const uint8 bUsed : _listUsedSpot )
        {
            io.validate( bUsed <= SW_TRUE );
        }
        if ( io.validate( _bArmed == SW_TRUE || _aimStrength == 0 ) == false ) // 탄약을 쓰지 않은 전투에는 탄약의 힘이 없다(씬 데이터가 바뀌어도 읽히도록 상한은 보지 않는다)
            return;
        if ( isFighting() )
        {
            // 전투는 같은 괴물 · 조사자로 연 뒤에 읽는다(키트 계약).
            const bool                            bKnownSpot = static_cast<size_t>( _encounterSpot ) < _stage._listSpot.size();
            const SurvivalHorrorMonsterDef* const pMonster   = bKnownSpot ? _pCatalog->findMonster( _stage._listSpot[static_cast<size_t>( _encounterSpot )]._id ) : nullptr;
            const bool                            bOpened    = pMonster != nullptr && ( io.isWriting() || _encounter.initialize( *pMonster, makeInvestigators(), DeterministicRandom32::deriveSeed( getSeed(), static_cast<uint32>( _encounterSpot ) ) ) );
            if ( io.validate( bOpened ) == false )
                return;
            io.value( _encounter );
        }
        io.validate( _graph.findArea( requireSession().getCurrentArea() ) != nullptr );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        _graph.restoreProgress( progress );
    }
} // namespace sw
