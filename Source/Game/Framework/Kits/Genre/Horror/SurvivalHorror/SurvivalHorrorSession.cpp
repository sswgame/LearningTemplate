#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorSession.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/DepletingValue.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeFqn.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        struct SurvivalHorrorSessionInternal
        {
            /// @brief 순서 퍼즐 하나의 상태 바이트 최소 크기입니다. id(4) + 회로(스텝 번호 · 누적 시간 · 노드 수 4 바이트씩)
            static constexpr uint32 kSequenceStateMinBytes = 16;

            static RegenGaugeRules makeSanitySettings( const SurvivalHorrorRules& rules )
            {
                RegenGaugeRules settings;
                settings._max               = rules._maxSanity;
                settings._regenRate         = rules._sanityRegen;
                settings._regenDelaySeconds = rules._sanityRegenDelaySeconds;
                settings._drainPerSecond    = rules._darknessDrain;
                return settings;
            }

            static RegenGaugeRules makeBatterySettings( const SurvivalHorrorRules& rules )
            {
                RegenGaugeRules settings;
                settings._max               = rules._maxBattery;
                settings._regenRate         = 0.0f;
                settings._regenDelaySeconds = Duration::zero();
                settings._drainPerSecond    = rules._batteryDrain;
                return settings;
            }

            static void serializeSet( StateIO& io, unordered_set<hashed_string>& uniqueName )
            {
                vector<hashed_string> listName( uniqueName.begin(), uniqueName.end() );
                VectorUtil::sort( listName, HashedStringLexicalLess{} );
                uint32 nameCount = static_cast<uint32>( listName.size() );
                io.count( 4, nameCount );
                if ( io.isOk() == false )
                    return;
                if ( io.isReading() )
                    uniqueName.clear();
                for ( uint32 index = 0; index < nameCount; ++index )
                {
                    hashed_string name = io.isWriting() ? listName[index] : hashed_string{};
                    io.value( name );
                    if ( io.isReading() == false )
                        continue;
                    if ( io.isOk() == false || io.check( uniqueName.insert( name ).second ) == false )
                        return;
                }
            }

            static void serializeMap( StateIO& io, unordered_map<hashed_string, int32>& mapNameToCount )
            {
                vector<hashed_string> listName;
                listName.reserve( mapNameToCount.size() );
                for ( const auto& [name, count] : mapNameToCount )
                {
                    listName.push_back( name );
                }
                VectorUtil::sort( listName, HashedStringLexicalLess{} );
                uint32 nameCount = static_cast<uint32>( listName.size() );
                // 이름(4) + 수(4)
                io.count( 8, nameCount );
                if ( io.isOk() == false )
                    return;
                if ( io.isReading() )
                    mapNameToCount.clear();
                for ( uint32 index = 0; index < nameCount; ++index )
                {
                    hashed_string name  = io.isWriting() ? listName[index] : hashed_string{};
                    int32         value = io.isWriting() ? mapNameToCount.find( name )->second : 0;
                    io.value( name );
                    io.value( value );
                    if ( io.isReading() == false )
                        continue;
                    if ( io.isOk() == false || io.check( mapNameToCount.emplace( name, value ).second ) == false )
                        return;
                }
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    SurvivalHorrorSession::SurvivalHorrorSession()
        : _uniqueSeenMonster{}
        , _uniqueReadDocument{}
        , _uniqueClue{}
        , _uniqueSolvedPuzzle{}
        , _mapDialAttempt{}
        , _listSequence{}
        , _eventBuffer{}
        , _pCatalog{ nullptr }
        , _pInventory{ nullptr }
        , _pItemBox{ nullptr }
        , _pFlags{ nullptr }
        , _pAreaGraph{ nullptr }
    {
    }

    bool SurvivalHorrorSession::initialize( const SurvivalHorrorCatalog& catalog, AreaGraph& areaGraph, const hashed_string& startArea, GameFlags& flags,
                                            GridInventory& inventory, Inventory& itemBox )
    {
        // 없는 방에서 시작하면 어느 길도 지날 수 없어 판이 멈춘다.
        if ( startArea.empty() == false && areaGraph.findArea( startArea ) == nullptr )
        {
            SW_LOG_ERROR_ID( "SurvivalHorrorSession.UnknownStartArea", "SurvivalHorrorSession: refused - start area '%#' is not on the graph", startArea.c_str() );
            return false;
        }
        // 아이템 정의는 상자가 쥔 게임의 아이템 카탈로그 하나다(가방 모양 · 쓰임 · 겹침 수).
        const ItemCatalog* pItems = itemBox.getCatalog();
        if ( pItems == nullptr )
        {
            SW_LOG_ERROR_ID( "SurvivalHorrorSession.ItemBoxNotInitialized", "SurvivalHorrorSession: refused - the item box has no item catalog" );
            return false;
        }
        if ( catalog.validateItems( *pItems ) == false )
            return false;
        const SurvivalHorrorRules& rules = catalog.getRules();
        // 따로 만들어 둘 다 받아들여질 때만 바꾼다 — 하나라도 거절되면 상태는 그대로다.
        RegenGauge sanity;
        RegenGauge battery;
        if ( sanity.initialize( SurvivalHorrorSessionInternal::makeSanitySettings( rules ) ) == false || battery.initialize( SurvivalHorrorSessionInternal::makeBatterySettings( rules ) ) == false )
            return false;
        if ( inventory.initialize( pItems->makeShapeLookup(), rules._gridWidth, rules._gridHeight ) == false )
            return false;
        // 카탈로그를 읽을 때 같은 기본 레지스트리로 검증했다. 여기서 지지 못하면 레지스트리가 바뀐 결함이라 판을 열지 않는다.
        const GimmickNodeRegistry& registry = game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry();
        const hashed_string        orderKind( "Sequence" );
        vector<SequenceState>      listSequence( catalog.getSequenceDefs().size() );
        for ( size_t index = 0; index < listSequence.size(); ++index )
        {
            const GimmickDef& def     = catalog.getSequenceDefs()[index]._circuit;
            SequenceState&    runtime = listSequence[index];
            ValidationContext context( def.describeSource() );
            if ( runtime._circuit.populate( def, registry, context ) == false )
            {
                (void)context.report();
                return false;
            }
            for ( int32 node = 0; node < runtime._circuit.getNodeCount(); ++node )
            {
                if ( runtime._circuit.getKind( node )._name == orderKind )
                    runtime._orderNode = node;
            }
            // 누름마다 읽는 결과 포트는 여기서 번호로 한 번 푼다. 못 풀면 위와 같은 레지스트리 결함이다.
            const optional<int32> donePort = runtime._circuit.resolveOutput( runtime._orderNode, hashed_string( "Done" ) );
            const optional<int32> stepPort = runtime._circuit.resolveOutput( runtime._orderNode, hashed_string( "OnStep" ) );
            if ( donePort.has_value() == false || stepPort.has_value() == false )
            {
                SW_LOG_ERROR_ID( "SurvivalHorrorSession.SequencePortMissing", "%#: the Sequence node has no Done/OnStep output", def.describeSource() );
                return false;
            }
            runtime._donePort                             = *donePort;
            runtime._stepPort                             = *stepPort;
            optional<vector<GimmickFlagBinding>> listFlag = GimmickFlagBinding::collect( runtime._circuit, context );
            if ( listFlag.has_value() == false )
            {
                (void)context.report(); // 까닭은 collect 가 노드마다 적었다
                return false;
            }
            runtime._listFlag = std::move( *listFlag );
        }
        _pCatalog   = &catalog;
        _pAreaGraph = &areaGraph;
        _pInventory = &inventory;
        _pItemBox   = &itemBox;
        _pFlags     = &flags;
        _sanity     = sanity;
        _battery    = battery;
        _uniqueSeenMonster.clear();
        _uniqueReadDocument.clear();
        _uniqueClue.clear();
        _uniqueSolvedPuzzle.clear();
        _mapDialAttempt.clear();
        _listSequence = std::move( listSequence );
        _listClueLink.clear();
        _eventBuffer.clear();
        _health              = rules._maxHealth;
        _saveCount           = 0;
        _wrongDeductionCount = 0;
        _bFlashlightOn       = SW_FALSE;
        _bHallucinating      = SW_FALSE;
        _currentArea         = startArea;
        if ( startArea.empty() == false )
            (void)_pAreaGraph->enterArea( startArea );
        return true;
    }

    void SurvivalHorrorSession::update( GameSeconds frameTime, bool bInDarkness )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        if ( _bFlashlightOn == SW_TRUE && _battery.drain( deltaTime ) == false )
        {
            _bFlashlightOn = SW_FALSE;
            pushEvent( SurvivalHorrorEvent::Kind::FlashlightDied, hashed_string() );
        }
        // 어둠은 매 프레임 조금씩 깎이므로 이벤트를 내지 않는다(환각 시작과 끝만 알린다).
        // 회복은 밝은 곳에서만 돈다. 회복 지연이 걸음보다 짧으면 어둠 속에서도 찼다.
        if ( bInDarkness && _bFlashlightOn == SW_FALSE )
            (void)_sanity.drain( deltaTime ); // 0 에 붙어 있어도 계속 깎는 중이므로 회복 지연이 다시 센다
        else
            _sanity.update( frameTime );
        _battery.update( frameTime );
        refreshHallucination();
    }

    bool SurvivalHorrorSession::storeInBox( uint32 instanceID, int32 count )
    {
        const GridItem* pItem               = _pInventory->findInstance( instanceID );
        const bool      bInvalidMoveRequest = pItem == nullptr || count <= 0 || pItem->_count < count;
        if ( bInvalidMoveRequest )
            return false;
        const hashed_string itemID = pItem->_itemID;
        if ( _pItemBox->hasRoomFor( itemID, count ) == false )
            return false;
        const int32 taken = _pInventory->takeFromInstance( instanceID, count );
        const int32 added = _pItemBox->addItem( itemID, taken );
        return taken == count && added == taken;
    }

    int32 SurvivalHorrorSession::takeFromBox( const hashed_string& itemID, int32 count )
    {
        const int32 wanted = MathUtil::min( count, _pItemBox->getItemCount( itemID ) );
        if ( wanted <= 0 )
            return 0;
        const int32 added = _pInventory->addItem( itemID, wanted );
        if ( added > 0 )
            (void)_pItemBox->consumeItem( itemID, added ); // added 는 상자에 있던 수 이하이므로 항상 빠진다. 격자 가방은 개체 상태가 없고(id · 개수 — 바이오하자드 상자 · 가방과 같다), 상자에는 가방에서 온 것만 든다
        return added;
    }

    bool SurvivalHorrorSession::combineItems( uint32 firstInstanceID, uint32 secondInstanceID )
    {
        if ( _pCatalog == nullptr )
            return false;
        const GridItem* pFirst  = _pInventory->findInstance( firstInstanceID );
        const GridItem* pSecond = _pInventory->findInstance( secondInstanceID );
        if ( pFirst == nullptr || pSecond == nullptr )
            return false;
        if ( firstInstanceID == secondInstanceID && pFirst->_count < 2 )
            return false;
        const RecipeDef* pRecipe = _pCatalog->findCombine( pFirst->_itemID, pSecond->_itemID );
        if ( pRecipe == nullptr || pRecipe->_outputs.isEmpty() )
            return false;

        const GridInventory before = *_pInventory;
        (void)_pInventory->takeFromInstance( firstInstanceID, 1 );
        (void)_pInventory->takeFromInstance( secondInstanceID, 1 );
        vector<hashed_string> listOutput;
        pRecipe->_outputs.getItemIDs( listOutput );
        bool bAllFit = true;
        for ( const hashed_string& outputID : listOutput )
        {
            const int32 wanted = pRecipe->_outputs.getItemCount( outputID );
            if ( _pInventory->addItem( outputID, wanted ) < wanted )
                bAllFit = false;
        }
        if ( bAllFit == false )
        {
            // 결과가 다 들어가지 않으면 없던 일로 한다. 재료를 다시 넣지 않고 가방을 통째로 되돌린다 — 작은 재료가 먼저 큰 재료의 자리에 들어가 큰 재료를 잃었다.
            *_pInventory = before;
            return false;
        }
        for ( const hashed_string& outputID : listOutput )
        {
            pushEvent( SurvivalHorrorEvent::Kind::Combined, outputID, static_cast<float32>( pRecipe->_outputs.getItemCount( outputID ) ) );
        }
        return true;
    }

    bool SurvivalHorrorSession::tryConsumeAmmo( const hashed_string& ammoItemID, int32 count )
    {
        return _pInventory->removeItem( ammoItemID, count );
    }

    bool SurvivalHorrorSession::tryUseItem( uint32 instanceID )
    {
        const GridItem* pItem = _pInventory->findInstance( instanceID );
        // 죽은 뒤에 약을 먹어 되살아나지 않는다.
        const bool bItemKnown = pItem != nullptr && _pCatalog != nullptr;
        if ( bItemKnown == false || isDead() )
            return false;
        const SurvivalHorrorItemFragment* pDef      = _pItemBox->getCatalog()->findFragment<SurvivalHorrorItemFragment>( pItem->_itemID );
        const bool                        bNoEffect = pDef != nullptr && pDef->_healAmount <= 0.0f && pDef->_sanityAmount <= 0.0f && pDef->_batteryAmount <= 0.0f;
        if ( pDef == nullptr || bNoEffect )
            return false;
        const float32 maxHealth = _pCatalog->getRules()._maxHealth;
        _health                 = MathUtil::min( maxHealth, _health + pDef->_healAmount );
        if ( pDef->_sanityAmount > 0.0f )
            _sanity.restore( pDef->_sanityAmount );
        if ( pDef->_batteryAmount > 0.0f )
            _battery.restore( pDef->_batteryAmount );
        (void)_pInventory->takeFromInstance( instanceID, 1 );
        refreshHallucination();
        return true;
    }

    void SurvivalHorrorSession::applyDamage( float32 amount )
    {
        DepletingValue::take( _health, amount );
    }

    SurvivalHorrorSaveResult SurvivalHorrorSession::trySave()
    {
        const SurvivalHorrorRules rules = _pCatalog != nullptr ? _pCatalog->getRules() : SurvivalHorrorRules{};
        if ( rules._saveMode == SurvivalHorrorSaveMode::Limited && _saveCount >= rules._maxSaves )
            return SurvivalHorrorSaveResult::NoSavesLeft;
        if ( rules._saveMode == SurvivalHorrorSaveMode::InkRibbon )
        {
            // 가방에서 처음 찾은 SaveItem 하나를 쓴다(놓은 순서이므로 결정적이다).
            uint32 ribbonInstance = GridInventory::kNoInstance;
            for ( const GridItem& item : _pInventory->getItems() )
            {
                const SurvivalHorrorItemFragment* pDef = _pItemBox->getCatalog()->findFragment<SurvivalHorrorItemFragment>( item._itemID );
                if ( pDef != nullptr && pDef->_kind == SurvivalHorrorItemKind::SaveItem )
                {
                    ribbonInstance = item._instanceID;
                    break;
                }
            }
            if ( ribbonInstance == GridInventory::kNoInstance )
                return SurvivalHorrorSaveResult::NoSaveItem;
            (void)_pInventory->takeFromInstance( ribbonInstance, 1 );
        }
        ++_saveCount;
        pushEvent( SurvivalHorrorEvent::Kind::Saved, hashed_string(), static_cast<float32>( _saveCount ) );
        return SurvivalHorrorSaveResult::Ok;
    }

    bool SurvivalHorrorSession::trySetFlashlight( bool bOn )
    {
        if ( bOn && _battery.getValue() <= 0.0f )
            return false;
        _bFlashlightOn = bOn ? SW_TRUE : SW_FALSE;
        return true;
    }

    float32 SurvivalHorrorSession::witnessMonster( const hashed_string& monsterID )
    {
        const SurvivalHorrorMonsterDef* pMonster = _pCatalog != nullptr ? _pCatalog->findMonster( monsterID ) : nullptr;
        if ( pMonster == nullptr )
            return 0.0f;
        const bool    bFirstSight = _uniqueSeenMonster.insert( monsterID ).second;
        const float32 loss        = bFirstSight ? pMonster->_sanityLoss : pMonster->_sanityLoss * _pCatalog->getRules()._repeatSightingScale;
        const float32 before      = _sanity.getValue();
        loseSanity( loss, monsterID );
        return before - _sanity.getValue();
    }

    void SurvivalHorrorSession::loseSanity( float32 amount, const hashed_string& cause )
    {
        const float32 lost = _sanity.reduce( amount );
        if ( lost <= 0.0f )
            return;
        pushEvent( SurvivalHorrorEvent::Kind::SanityLost, cause, lost );
        refreshHallucination();
    }

    float32 SurvivalHorrorSession::computeAimSwayScale() const
    {
        const float32 maxSway = _pCatalog != nullptr ? _pCatalog->getRules()._maxAimSway : 0.0f;
        return 1.0f + ( 1.0f - MathUtil::saturate( _sanity.getRatio() ) ) * maxSway;
    }

    SurvivalHorrorPuzzleResult SurvivalHorrorSession::useKey( const hashed_string& lockID )
    {
        const LockDef* pLock = _pCatalog != nullptr ? _pCatalog->findLock( lockID ) : nullptr;
        if ( pLock == nullptr || pLock->needsKey() == false )
            return SurvivalHorrorPuzzleResult::Unknown;
        if ( _uniqueSolvedPuzzle.count( lockID ) > 0 )
            return SurvivalHorrorPuzzleResult::AlreadySolved;
        if ( pLock->isConditionMet( *_pFlags ) == false )
            return SurvivalHorrorPuzzleResult::ConditionNotMet;
        if ( _pInventory->hasItem( pLock->_keyItem ) == false )
            return SurvivalHorrorPuzzleResult::MissingItem;
        if ( pLock->_bConsumeKey )
            (void)_pInventory->removeItem( pLock->_keyItem, 1 ); // 열쇠는 위의 hasItem 이 확인했다
        (void)markSolved( lockID, pLock->_flag );
        pushEvent( SurvivalHorrorEvent::Kind::DoorUnlocked, lockID );
        return SurvivalHorrorPuzzleResult::Solved;
    }

    SurvivalHorrorPuzzleResult SurvivalHorrorSession::enterDialCode( const hashed_string& lockID, const vector<int32>& listDigit )
    {
        const LockDef* pLock = _pCatalog != nullptr ? _pCatalog->findLock( lockID ) : nullptr;
        if ( pLock == nullptr || pLock->isDial() == false )
            return SurvivalHorrorPuzzleResult::Unknown;
        if ( _uniqueSolvedPuzzle.count( lockID ) > 0 )
            return SurvivalHorrorPuzzleResult::AlreadySolved;
        if ( pLock->isConditionMet( *_pFlags ) == false )
            return SurvivalHorrorPuzzleResult::ConditionNotMet;
        // 틀렸을 때만 칸을 만든다 — 시도하지 않은 자물쇠와 맞힌 자물쇠의 바이트가 같아야 한다.
        const auto  attemptIter = _mapDialAttempt.find( lockID );
        const int32 wrongCount  = attemptIter != _mapDialAttempt.end() ? attemptIter->second : 0;
        if ( pLock->_maxAttempts > 0 && wrongCount >= pLock->_maxAttempts )
            return SurvivalHorrorPuzzleResult::LockedOut;
        if ( listDigit != pLock->_listDigit )
        {
            _mapDialAttempt[lockID] = wrongCount + 1;
            return pLock->_maxAttempts > 0 && wrongCount + 1 >= pLock->_maxAttempts ? SurvivalHorrorPuzzleResult::LockedOut : SurvivalHorrorPuzzleResult::Wrong;
        }
        (void)markSolved( lockID, pLock->_flag );
        pushEvent( SurvivalHorrorEvent::Kind::PuzzleSolved, lockID );
        return SurvivalHorrorPuzzleResult::Solved;
    }

    SurvivalHorrorPuzzleResult SurvivalHorrorSession::pressSequenceStep( const hashed_string& puzzleID, const hashed_string& step )
    {
        const optional<int32> index = _pCatalog != nullptr ? _pCatalog->findSequenceIndex( puzzleID ) : nullopt;
        if ( index.has_value() == false )
            return SurvivalHorrorPuzzleResult::Unknown;
        SequenceState&        runtime = _listSequence[static_cast<size_t>( *index )];
        Gimmick&              circuit = runtime._circuit;
        const optional<int32> button  = circuit.findNode( step );
        if ( button.has_value() == false || circuit.getKind( *button )._category != GimmickNodeCategory::Trigger )
            return SurvivalHorrorPuzzleResult::Unknown;
        if ( _uniqueSolvedPuzzle.count( puzzleID ) > 0 )
            return SurvivalHorrorPuzzleResult::AlreadySolved;
        // 이벤트 구동 평가다. 누름 하나가 스텝 하나라 결과를 입력 직후 읽는다(언리얼 Blueprint 이벤트 · 소스 엔진 logic_case 의 InValue 자리).
        // 이어서 충격이 빠진 스텝을 한 번 더 돌려 OnUsed 를 내린다. 그래야 같은 버튼을 다시 눌러도 오름으로 잡힌다(PLC 의 한 주사 펄스).
        circuit.addTriggerImpulse( *button, 1.0f );
        circuit.step();
        const bool bDone = circuit.getOutput( runtime._orderNode, runtime._donePort );
        const bool bStep = circuit.getOutput( runtime._orderNode, runtime._stepPort );
        circuit.step();
        // 틀리면 회로 전체를 처음 상태로 돌린다. 누른 내력 · 스텝 수가 남지 않아 진행이 같은 세션은 같은 상태 바이트를 쓴다.
        const bool bWrong = bDone == false && bStep == false;
        if ( bWrong )
            circuit.resetToInitial();
        for ( const GimmickFlagBinding& binding : runtime._listFlag )
        {
            (void)binding.apply( circuit, *_pFlags );
        }
        if ( bWrong )
        {
            loseSanity( _pCatalog->getSequenceDefs()[static_cast<size_t>( *index )]._mistakeSanity, puzzleID );
            return SurvivalHorrorPuzzleResult::Wrong;
        }
        if ( bDone == false )
            return SurvivalHorrorPuzzleResult::Progress;
        (void)markSolved( puzzleID, FlagName{} ); // 풀린 플래그는 회로의 Flag 노드가 위에서 썼다
        pushEvent( SurvivalHorrorEvent::Kind::PuzzleSolved, puzzleID );
        return SurvivalHorrorPuzzleResult::Solved;
    }

    const Gimmick* SurvivalHorrorSession::findSequenceCircuit( const hashed_string& puzzleID ) const
    {
        const optional<int32> index = _pCatalog != nullptr ? _pCatalog->findSequenceIndex( puzzleID ) : nullopt;
        return index.has_value() && static_cast<size_t>( *index ) < _listSequence.size() ? &_listSequence[static_cast<size_t>( *index )]._circuit : nullptr;
    }

    void SurvivalHorrorSession::serializeSequenceStates( StateIO& io )
    {
        uint32 sequenceCount = static_cast<uint32>( _listSequence.size() );
        io.count( SurvivalHorrorSessionInternal::kSequenceStateMinBytes, sequenceCount );
        if ( io.isOk() == false )
            return;
        vector<uint8> listRead;
        if ( io.isReading() )
        {
            for ( SequenceState& runtime : _listSequence )
            {
                runtime._circuit.resetToInitial();
            }
            listRead.assign( _listSequence.size(), SW_FALSE );
        }
        for ( uint32 entry = 0; entry < sequenceCount; ++entry )
        {
            hashed_string puzzleID = io.isWriting() ? _pCatalog->getSequenceDefs()[entry]._id : hashed_string{};
            io.value( puzzleID );
            const optional<int32> index = io.isReading() ? _pCatalog->findSequenceIndex( puzzleID ) : optional<int32>{ static_cast<int32>( entry ) };
            if ( io.check( index.has_value() && static_cast<size_t>( *index ) < _listSequence.size() ) == false )
                return;
            const size_t slot = static_cast<size_t>( *index );
            if ( io.isReading() )
            {
                if ( io.check( listRead[slot] == SW_FALSE ) == false )
                    return;
                listRead[slot] = SW_TRUE;
            }
            io.value( _listSequence[slot]._circuit ); // 노드 id 로 짝짓는다 — 종류가 바뀐 노드는 거절한다
        }
    }

    bool SurvivalHorrorSession::tryMoveTo( const hashed_string& areaID )
    {
        if ( _pAreaGraph == nullptr || _pAreaGraph->canTraverse( _currentArea, areaID, *_pFlags ) == false )
            return false;
        (void)_pAreaGraph->enterArea( areaID );
        _currentArea = areaID;
        pushEvent( SurvivalHorrorEvent::Kind::AreaEntered, areaID );
        return true;
    }

    bool SurvivalHorrorSession::readDocument( const hashed_string& documentID )
    {
        const SurvivalHorrorDocumentDef* pDocument = _pCatalog != nullptr ? _pCatalog->findDocument( documentID ) : nullptr;
        if ( pDocument == nullptr || _uniqueReadDocument.insert( documentID ).second == false )
            return false;
        pushEvent( SurvivalHorrorEvent::Kind::DocumentRead, documentID );
        for ( const hashed_string& clueID : pDocument->_listClue )
        {
            addClue( clueID );
        }
        return true;
    }

    void SurvivalHorrorSession::addClue( const hashed_string& clueID )
    {
        if ( clueID.empty() == false && _uniqueClue.insert( clueID ).second )
            pushEvent( SurvivalHorrorEvent::Kind::ClueGained, clueID );
    }

    bool SurvivalHorrorSession::hasClue( const hashed_string& clueID ) const
    {
        return _uniqueClue.count( clueID ) > 0;
    }

    bool SurvivalHorrorSession::linkClues( const hashed_string& firstClue, const hashed_string& secondClue )
    {
        const bool bCannotLinkClues = firstClue == secondClue || hasClue( firstClue ) == false || hasClue( secondClue ) == false || isLinked( firstClue, secondClue );
        if ( bCannotLinkClues )
            return false;
        SurvivalHorrorClueLink link;
        link._first  = firstClue;
        link._second = secondClue;
        _listClueLink.push_back( link );
        return true;
    }

    bool SurvivalHorrorSession::unlinkClues( const hashed_string& firstClue, const hashed_string& secondClue )
    {
        for ( size_t linkIndex = 0; linkIndex < _listClueLink.size(); ++linkIndex )
        {
            if ( _listClueLink[linkIndex].isSame( firstClue, secondClue ) )
            {
                _listClueLink.erase( _listClueLink.begin() + static_cast<ptrdiff_t>( linkIndex ) );
                return true;
            }
        }
        return false;
    }

    bool SurvivalHorrorSession::isLinked( const hashed_string& firstClue, const hashed_string& secondClue ) const
    {
        return VectorUtil::containsIf( _listClueLink, [&]( const SurvivalHorrorClueLink& link )
        { return link.isSame( firstClue, secondClue ); } );
    }

    SurvivalHorrorPuzzleResult SurvivalHorrorSession::submitDeduction( const hashed_string& deductionID, const hashed_string& answer )
    {
        const SurvivalHorrorDeductionDef* pDeduction = _pCatalog != nullptr ? _pCatalog->findDeduction( deductionID ) : nullptr;
        if ( pDeduction == nullptr )
            return SurvivalHorrorPuzzleResult::Unknown;
        if ( _uniqueSolvedPuzzle.count( deductionID ) > 0 )
            return SurvivalHorrorPuzzleResult::AlreadySolved;
        for ( const SurvivalHorrorClueLink& required : pDeduction->_listRequiredLink )
        {
            if ( hasClue( required._first ) == false || hasClue( required._second ) == false )
                return SurvivalHorrorPuzzleResult::MissingItem;
        }
        bool bCorrect = answer == pDeduction->_answer;
        for ( const SurvivalHorrorClueLink& required : pDeduction->_listRequiredLink )
        {
            if ( bCorrect && isLinked( required._first, required._second ) == false )
                bCorrect = false;
        }
        if ( bCorrect == false )
        {
            ++_wrongDeductionCount;
            loseSanity( pDeduction->_wrongSanity, deductionID );
            if ( _pCatalog->getRules()._bClearLinksOnWrong )
                _listClueLink.clear();
            pushEvent( SurvivalHorrorEvent::Kind::DeductionFailed, deductionID );
            return SurvivalHorrorPuzzleResult::Wrong;
        }
        (void)markSolved( deductionID, pDeduction->_flag );
        pushEvent( SurvivalHorrorEvent::Kind::DeductionSolved, deductionID );
        return SurvivalHorrorPuzzleResult::Solved;
    }

    void SurvivalHorrorSession::pollEvents( vector<SurvivalHorrorEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    void SurvivalHorrorSession::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        io.reflected( *this ); // 단서 연결 · 지금 구역 · 체력 · 저장 수 · 틀린 추리 수 · 손전등 · 환각 · 정신력 · 배터리
        // 리플렉션 밖 값: 해시 집합 · 맵(리플렉션 시퀀스가 아니다)과 순서 퍼즐 회로
        SurvivalHorrorSessionInternal::serializeSet( io, _uniqueSeenMonster );
        SurvivalHorrorSessionInternal::serializeSet( io, _uniqueReadDocument );
        SurvivalHorrorSessionInternal::serializeSet( io, _uniqueClue );
        SurvivalHorrorSessionInternal::serializeSet( io, _uniqueSolvedPuzzle );
        SurvivalHorrorSessionInternal::serializeMap( io, _mapDialAttempt );
        serializeSequenceStates( io );
        if ( io.isReading() && io.isOk() )
        {
            io.check( isStateConsistent() );
            _eventBuffer.clear();
        }
    }

    bool SurvivalHorrorSession::isStateConsistent() const
    {
        const SurvivalHorrorRules& rules          = _pCatalog->getRules();
        const bool                 bLimitedOver   = rules._saveMode == SurvivalHorrorSaveMode::Limited && _saveCount > rules._maxSaves;
        const bool                 bCountsInvalid = _health < 0.0f || _health > rules._maxHealth || _saveCount < 0 || _wrongDeductionCount < 0 || bLimitedOver;
        if ( bCountsInvalid )
            return false;
        for ( const hashed_string& monsterID : _uniqueSeenMonster )
        {
            if ( _pCatalog->findMonster( monsterID ) == nullptr )
                return false;
        }
        for ( const hashed_string& documentID : _uniqueReadDocument )
        {
            if ( _pCatalog->findDocument( documentID ) == nullptr )
                return false;
        }
        for ( const hashed_string& puzzleID : _uniqueSolvedPuzzle )
        {
            const bool bKnownPuzzle = _pCatalog->findLock( puzzleID ) != nullptr || _pCatalog->findSequence( puzzleID ) != nullptr || _pCatalog->findDeduction( puzzleID ) != nullptr;
            if ( bKnownPuzzle == false )
                return false;
        }
        for ( const auto& [lockID, wrongCount] : _mapDialAttempt )
        {
            const LockDef* pLock           = _pCatalog->findLock( lockID );
            const bool     bInvalidAttempt = pLock == nullptr || pLock->isDial() == false || wrongCount < 0 || ( pLock->_maxAttempts > 0 && wrongCount > pLock->_maxAttempts );
            if ( bInvalidAttempt )
                return false;
        }
        // 보드의 규칙(`linkClues`)과 같다. 가진 단서끼리이고, 자기 자신과 겹침은 없다.
        for ( size_t linkIndex = 0; linkIndex < _listClueLink.size(); ++linkIndex )
        {
            const SurvivalHorrorClueLink& link     = _listClueLink[linkIndex];
            bool                          bInvalid = link._first == link._second || hasClue( link._first ) == false || hasClue( link._second ) == false;
            for ( size_t earlier = 0; earlier < linkIndex; ++earlier )
            {
                bInvalid = bInvalid || _listClueLink[earlier].isSame( link._first, link._second );
            }
            if ( bInvalid )
                return false;
        }
        return _currentArea.empty() || _pAreaGraph->findArea( _currentArea ) != nullptr;
    }

    void SurvivalHorrorSession::pushEvent( SurvivalHorrorEvent::Kind kind, const hashed_string& id, float32 value )
    {
        SurvivalHorrorEvent event;
        event._kind  = kind;
        event._id    = id;
        event._value = value;
        _eventBuffer.push( event );
    }

    void SurvivalHorrorSession::refreshHallucination()
    {
        const float32 threshold = _pCatalog != nullptr ? _pCatalog->getRules()._hallucinationThreshold : 0.0f;
        const bool    bNow      = _sanity.getRatio() < threshold;
        if ( bNow == ( _bHallucinating == SW_TRUE ) )
            return;
        _bHallucinating = bNow ? SW_TRUE : SW_FALSE;
        pushEvent( bNow ? SurvivalHorrorEvent::Kind::HallucinationStarted : SurvivalHorrorEvent::Kind::HallucinationEnded, hashed_string() );
    }

    bool SurvivalHorrorSession::markSolved( const hashed_string& puzzleID, const FlagName& flag )
    {
        if ( flag.isValid() )
            _pFlags->setFlag( flag, 1 );
        return _uniqueSolvedPuzzle.insert( puzzleID ).second;
    }
} // namespace sw
