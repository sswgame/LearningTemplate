#include "pch.h"

#include "GameFramework/Kits/Genre/Action/ActionAdventure/AdventureDungeonCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Foundation/Constants.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/Condition/GameFlags.h"
#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"
#include "GameFramework/Runtime/Foundation/Subsystem/GameSubsystems.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemStackList.h"
#include "GameFramework/Runtime/World/Land/AreaGraph.h"

namespace sw
{
    namespace
    {
        struct AdventureDungeonInternal
        {
            static const hashed_string& getSmallKeyName()
            {
                static const hashed_string name( "SmallKey" );
                return name;
            }
            static const hashed_string& getBossKeyName()
            {
                static const hashed_string name( "BossKey" );
                return name;
            }
            static const hashed_string& getMapName()
            {
                static const hashed_string name( "Map" );
                return name;
            }
            static const hashed_string& getCompassName()
            {
                static const hashed_string name( "Compass" );
                return name;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const LockDef* AdventureDungeonDef::findDoor( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&LockDef::_id>( _listDoor, id );
    }

    const AdventureTreasureDef* AdventureDungeonDef::findTreasure( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&AdventureTreasureDef::_id>( _listTreasure, id );
    }

    uint32 AdventureDungeonCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 던전을 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<AdventureDungeonCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AdventureDungeonCatalog::loadDungeon>( "Dungeon" ),
        };
        const XMLCatalogReadResult result = XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement );
        return result._loadedCount;
    }

    bool AdventureDungeonCatalog::loadDungeon( const XMLNode& dungeonNode, ValidationContext& context )
    {
        AdventureDungeonDef dungeon;
        bool                bValid   = XMLFields::readProperties( dungeonNode, dungeon, context );
        const auto          readDoor = [&]( const XMLNode& node, LockDef& outDoor )
        {
            const bool bDoorRead = outDoor.loadFromXML( node, context );
            // 던전의 열쇠는 가방이 아니라 던전마다 세는 수(`AdventureDungeonProgress`)라 다른 아이템은 열 수단이 없다.
            const bool bDungeonKey = outDoor.needsKey() == false || outDoor._keyItem == AdventureDungeonInternal::getSmallKeyName() || outDoor._keyItem == AdventureDungeonInternal::getBossKeyName();
            if ( bDungeonKey == false )
            {
                context.addError( "AdventureDungeon.DoorKeyNotDungeonKey", "door '%#' key=\"%#\" must be SmallKey or BossKey", outDoor._id.c_str(), outDoor._keyItem.c_str() );
                return false;
            }
            if ( outDoor.isDial() )
            {
                context.addError( "AdventureDungeon.DoorHasCode", "door '%#' has code=\"...\" but dungeons have no dial", outDoor._id.c_str() );
                return false;
            }
            return bDoorRead;
        };
        bValid                    = GameDataXML::readChildrenInto( dungeonNode, "Lock", dungeon._listDoor, readDoor ) && bValid;
        bValid                    = GameDataXML::readChildrenInto( dungeonNode, "Treasure", context, dungeon._listTreasure ) && bValid;
        const XMLNode circuitNode = dungeonNode.findChild( "Gimmick" );
        if ( circuitNode )
        {
            // 회로 검증(겹친 노드 id · 모르는 종류 · 배선 · 매개변수)은 회로가 맡는다. 실행할 때 같은 기본 레지스트리로 짓는다(`AdventureDungeonState::initialize`).
            const bool bCircuitRead = dungeon._circuit.loadFromXML( circuitNode, context );
            bValid                  = bCircuitRead && Gimmick::validate( dungeon._circuit, game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), context ) && bValid;
            if ( circuitNode.findNextSibling( "Gimmick" ) )
            {
                context.addError( "AdventureDungeon.SecondCircuit", "<Dungeon id=\"%#\"> has a second <Gimmick> - put every device in one circuit", dungeon._id.c_str() );
                bValid = false;
            }
        }
        // 같은 id 의 문 · 상자는 뒤의 것에 영영 닿지 못한다.
        const LockDef*              pDuplicateDoor     = VectorUtil::findDuplicateBy<&LockDef::_id>( dungeon._listDoor );
        const AdventureTreasureDef* pDuplicateTreasure = VectorUtil::findDuplicateBy<&AdventureTreasureDef::_id>( dungeon._listTreasure );
        const hashed_string         duplicate          = pDuplicateDoor != nullptr ? pDuplicateDoor->_id : ( pDuplicateTreasure != nullptr ? pDuplicateTreasure->_id : hashed_string{} );
        if ( duplicate.empty() == false )
        {
            context.addError( "AdventureDungeon.DuplicateId", "<Dungeon id=\"%#\"> uses id '%#' twice", dungeon._id.c_str(), duplicate.c_str() );
            bValid = false;
        }
        if ( bValid == false )
        {
            context.addError( "AdventureDungeon.DungeonIdErrorsNot", "<Dungeon id=\"%#\"> has errors - not added", dungeon._id.c_str() );
            return false;
        }
        (void)add( dungeon );
        return true;
    }

    AdventureDungeonState::AdventureDungeonState()
        : _pCatalog{ nullptr }
        , _listRuntime{}
        , _eventBuffer{}
    {
    }

    void AdventureDungeonState::initialize( const AdventureDungeonCatalog& catalog )
    {
        _pCatalog = &catalog;
        _listRuntime.clear();
        _listRuntime.resize( catalog.getAll().size() );
        _eventBuffer.clear();
        const GimmickNodeRegistry& registry = game::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry();
        const hashed_string        flagKind( "Flag" );
        for ( size_t index = 0; index < _listRuntime.size(); ++index )
        {
            const GimmickDef& def     = catalog.getAll()[index]._circuit;
            DungeonRuntime&   runtime = _listRuntime[index];
            if ( def.getNodes().empty() )
                continue;
            // 카탈로그를 읽을 때 같은 레지스트리로 검증했다. 여기서 지지 못하면 레지스트리가 바뀐 결함이라 오류로 남기고 그 던전은 장치 없이 돈다.
            ValidationContext context( def.describeSource() );
            if ( runtime._circuit.populate( def, registry, context ) == false )
            {
                (void)context.report();
                continue;
            }
            Gimmick& circuit = runtime._circuit;
            for ( int32 node = 0; node < circuit.getNodeCount(); ++node )
            {
                const string* pFlag = circuit.getKind( node )._name == flagKind ? circuit.readParamText( node, "flag" ) : nullptr;
                if ( pFlag != nullptr )
                    runtime._listFlag.push_back( FlagBinding{ node, hashed_string( *pFlag ) } );
            }
        }
    }

    AdventureDungeonState::DungeonRuntime* AdventureDungeonState::findRuntime( const hashed_string& dungeonID, const AdventureDungeonDef** ppOutDef )
    {
        if ( _pCatalog == nullptr )
            return nullptr;
        const optional<int32> found = _pCatalog->findIndex( dungeonID );
        if ( found.has_value() == false || static_cast<size_t>( *found ) >= _listRuntime.size() )
            return nullptr;
        const int32 index = *found;
        if ( ppOutDef != nullptr )
            *ppOutDef = &_pCatalog->getAll()[static_cast<size_t>( index )];
        return &_listRuntime[static_cast<size_t>( index )];
    }

    bool AdventureDungeonState::addSmallKey( const hashed_string& dungeonID, int32 count )
    {
        DungeonRuntime* pRuntime = findRuntime( dungeonID, nullptr );
        if ( pRuntime == nullptr || count <= 0 )
            return false;
        pRuntime->_progress._smallKeyCount += count;
        return true;
    }

    AdventureDoorResult AdventureDungeonState::openDoor( const hashed_string& dungeonID, const hashed_string& doorID, GameFlags& flags )
    {
        const AdventureDungeonDef* pDungeon = nullptr;
        DungeonRuntime*            pRuntime = findRuntime( dungeonID, &pDungeon );
        const LockDef*             pDoor    = pDungeon != nullptr ? pDungeon->findDoor( doorID ) : nullptr;
        if ( pRuntime == nullptr || pDoor == nullptr )
            return AdventureDoorResult::UnknownDoor;
        if ( flags.hasFlag( pDoor->_flag ) )
            return AdventureDoorResult::AlreadyOpen;
        if ( pDoor->isConditionMet( flags ) == false )
            return AdventureDoorResult::ConditionNotMet;
        // 읽기(`loadDungeon`)가 열쇠를 SmallKey · BossKey 로 묶었다.
        AdventureDungeonProgress& progress = pRuntime->_progress;
        if ( pDoor->_keyItem == AdventureDungeonInternal::getSmallKeyName() )
        {
            if ( progress._smallKeyCount <= 0 )
                return AdventureDoorResult::NeedSmallKey;
            if ( pDoor->_bConsumeKey )
            {
                --progress._smallKeyCount;
                ++progress._smallKeyUsedCount;
            }
        }
        else if ( pDoor->_keyItem == AdventureDungeonInternal::getBossKeyName() )
        {
            if ( progress._bBossKey == SW_FALSE )
                return AdventureDoorResult::NeedBossKey;
            if ( pDoor->_bConsumeKey )
                progress._bBossKey = SW_FALSE;
        }
        flags.setFlag( pDoor->_flag, 1 );
        pushEvent( AdventureDungeonEventKind::DoorOpened, dungeonID, doorID );
        return AdventureDoorResult::Opened;
    }

    bool AdventureDungeonState::openTreasure( const hashed_string& dungeonID, const hashed_string& treasureID, GameFlags& flags, ItemStackList& outReward )
    {
        const AdventureDungeonDef*  pDungeon             = nullptr;
        DungeonRuntime*             pRuntime             = findRuntime( dungeonID, &pDungeon );
        const AdventureTreasureDef* pTreasure            = pDungeon != nullptr ? pDungeon->findTreasure( treasureID ) : nullptr;
        const bool                  bTreasureUnavailable = pRuntime == nullptr || pTreasure == nullptr || flags.hasFlag( pTreasure->_flag );
        if ( bTreasureUnavailable )
            return false;
        flags.setFlag( pTreasure->_flag, 1 );
        AdventureDungeonProgress& progress = pRuntime->_progress;
        const hashed_string&      item     = pTreasure->_item;
        if ( item == AdventureDungeonInternal::getSmallKeyName() )
            progress._smallKeyCount += pTreasure->_count;
        else if ( item == AdventureDungeonInternal::getBossKeyName() )
            progress._bBossKey = SW_TRUE;
        else if ( item == AdventureDungeonInternal::getMapName() )
            progress._bMap = SW_TRUE;
        else if ( item == AdventureDungeonInternal::getCompassName() )
            progress._bCompass = SW_TRUE;
        else
            outReward.addItem( item, pTreasure->_count );
        pushEvent( AdventureDungeonEventKind::TreasureOpened, dungeonID, treasureID, item, pTreasure->_count );
        return true;
    }

    int32 AdventureDungeonState::revealMap( const hashed_string& dungeonID, AreaGraph& areaGraph ) const
    {
        const AdventureDungeonProgress* pProgress       = findProgress( dungeonID );
        const AdventureDungeonDef*      pDungeon        = _pCatalog != nullptr ? _pCatalog->find( dungeonID ) : nullptr;
        const bool                      bMapUnavailable = pProgress == nullptr || pDungeon == nullptr || pProgress->_bMap == SW_FALSE;
        if ( bMapUnavailable )
            return 0;
        return areaGraph.discoverRegion( pDungeon->_region );
    }

    void AdventureDungeonState::collectCompassMarker( const hashed_string& dungeonID, const GameFlags& flags,
                                                      vector<const AdventureTreasureDef*>& outListTreasure ) const
    {
        outListTreasure.clear();
        const AdventureDungeonProgress* pProgress           = findProgress( dungeonID );
        const AdventureDungeonDef*      pDungeon            = _pCatalog != nullptr ? _pCatalog->find( dungeonID ) : nullptr;
        const bool                      bCompassUnavailable = pProgress == nullptr || pDungeon == nullptr || pProgress->_bCompass == SW_FALSE;
        if ( bCompassUnavailable )
            return;
        for ( const AdventureTreasureDef& treasure : pDungeon->_listTreasure )
        {
            if ( flags.hasFlag( treasure._flag ) == false )
                outListTreasure.push_back( &treasure );
        }
    }

    Gimmick* AdventureDungeonState::findTriggerCircuit( const hashed_string& dungeonID, const hashed_string& nodeID, int32& outNode )
    {
        DungeonRuntime* pRuntime = findRuntime( dungeonID, nullptr );
        if ( pRuntime == nullptr )
            return nullptr;
        Gimmick&              circuit = pRuntime->_circuit;
        const optional<int32> node    = circuit.findNode( nodeID );
        if ( node.has_value() == false || circuit.getKind( *node )._category != GimmickNodeCategory::Trigger )
            return nullptr;
        outNode = *node;
        return &circuit;
    }

    bool AdventureDungeonState::addTriggerImpulse( const hashed_string& dungeonID, const hashed_string& nodeID, float32 amount )
    {
        int32    node     = 0;
        Gimmick* pCircuit = findTriggerCircuit( dungeonID, nodeID, node );
        if ( pCircuit != nullptr )
            pCircuit->addTriggerImpulse( node, amount );
        return pCircuit != nullptr;
    }

    bool AdventureDungeonState::setTriggerValue( const hashed_string& dungeonID, const hashed_string& nodeID, float32 value )
    {
        int32    node     = 0;
        Gimmick* pCircuit = findTriggerCircuit( dungeonID, nodeID, node );
        if ( pCircuit != nullptr )
            pCircuit->setTriggerValue( node, value );
        return pCircuit != nullptr;
    }

    void AdventureDungeonState::update( GameSeconds frameTime, GameFlags& flags )
    {
        if ( _pCatalog == nullptr )
            return;
        for ( size_t dungeonIndex = 0; dungeonIndex < _listRuntime.size(); ++dungeonIndex )
        {
            DungeonRuntime& runtime   = _listRuntime[dungeonIndex];
            Gimmick&        circuit   = runtime._circuit;
            const int32     stepCount = circuit.consumeTime( frameTime );
            for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
            {
                circuit.step();
                // 플래그를 스텝 끝의 출력 수준에 맞춘다. 세이브에서 따로 돌아온 플래그와 회로가 어긋나도 다음 스텝에 다시 맞는다.
                for ( const FlagBinding& binding : runtime._listFlag )
                {
                    const bool bOn = circuit.getOutput( binding._node, 0 );
                    if ( flags.hasFlag( binding._flag ) == bOn )
                        continue;
                    flags.setFlag( binding._flag, bOn ? 1 : 0 );
                    pushEvent( bOn ? AdventureDungeonEventKind::DeviceActivated : AdventureDungeonEventKind::DeviceDeactivated, _pCatalog->getAll()[dungeonIndex]._id,
                               circuit.getNodeID( binding._node ) );
                }
            }
        }
    }

    void AdventureDungeonState::pollEvents( vector<AdventureDungeonEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    const AdventureDungeonProgress* AdventureDungeonState::findProgress( const hashed_string& dungeonID ) const
    {
        if ( _pCatalog == nullptr )
            return nullptr;
        const optional<int32> index = _pCatalog->findIndex( dungeonID );
        return index.has_value() && static_cast<size_t>( *index ) < _listRuntime.size() ? &_listRuntime[static_cast<size_t>( *index )]._progress : nullptr;
    }

    const Gimmick* AdventureDungeonState::findCircuit( const hashed_string& dungeonID ) const
    {
        if ( _pCatalog == nullptr )
            return nullptr;
        const optional<int32> index = _pCatalog->findIndex( dungeonID );
        return index.has_value() && static_cast<size_t>( *index ) < _listRuntime.size() ? &_listRuntime[static_cast<size_t>( *index )]._circuit : nullptr;
    }

    void AdventureDungeonState::pushEvent( AdventureDungeonEventKind type, const hashed_string& dungeonID, const hashed_string& id, const hashed_string& item,
                                           int32 count )
    {
        AdventureDungeonEvent event;
        event._type    = type;
        event._dungeon = dungeonID;
        event._id      = id;
        event._item    = item;
        event._count   = count;
        _eventBuffer.push( event );
    }

    void AdventureDungeonState::serializeState( StateIO& io )
    {
        if ( io.check( _pCatalog != nullptr ) == false )
            return;
        uint32 dungeonCount = static_cast<uint32>( _listRuntime.size() );
        // 던전마다 id(4) + 진행(11) + 회로(스텝 번호 · 누적 시간 · 노드 수 4 바이트씩) 바이트 이상
        io.count( 27, dungeonCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            // 저장되지 않은 던전은 `initialize` 직후의 새 상태로 남는다
            for ( DungeonRuntime& runtime : _listRuntime )
            {
                runtime._progress = AdventureDungeonProgress{};
                runtime._circuit.resetToInitial();
            }
            _eventBuffer.clear();
        }
        for ( uint32 entry = 0; entry < dungeonCount; ++entry )
        {
            hashed_string dungeonID = io.isWriting() && _pCatalog != nullptr ? _pCatalog->getAll()[entry]._id : hashed_string{};
            io.value( dungeonID );
            const optional<int32> dungeonIndex = io.isReading() ? _pCatalog->findIndex( dungeonID ) : optional<int32>{ static_cast<int32>( entry ) };
            if ( io.check( dungeonIndex.has_value() && static_cast<size_t>( *dungeonIndex ) < _listRuntime.size() ) == false )
                return;
            DungeonRuntime&           runtime  = _listRuntime[static_cast<size_t>( *dungeonIndex )];
            AdventureDungeonProgress& progress = runtime._progress;
            io.value( progress._smallKeyCount );
            io.value( progress._smallKeyUsedCount );
            io.flag( progress._bBossKey );
            io.flag( progress._bMap );
            io.flag( progress._bCompass );
            if ( io.check( 0 <= progress._smallKeyCount && 0 <= progress._smallKeyUsedCount ) == false )
                return;
            io.value( runtime._circuit ); // 노드 id 로 짝짓는다 — 종류가 바뀐 노드는 거절한다
        }
    }

} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AdventureDungeonCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureDungeonCatalog, AdventureDungeonCatalog, SW_KIT_API, AdventureDungeonCatalog::kAssetType.withLoader( AssetTypeLoader::of<AdventureDungeonCatalog>( MemoryTag::Game ) ) );
} // namespace sw
