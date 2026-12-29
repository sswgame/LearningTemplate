#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionAdventure/AdventureDungeonCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemStackList.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct AdventureDungeonCatalogInternal
        {
            static constexpr uint32 kMinDungeonStateBytes = 27; ///< 던전 하나가 적어도 차지하는 바이트 — id(4) + 진행(11) + 회로(스텝 번호 · 누적 시간 · 노드 수 4 바이트씩)
            /** @brief 이름 전부를 한 번에 intern 해 두는 표입니다(`hashed_string` 은 intern 표 번호라 constexpr 이 못 된다. 초기화 가드는 `get` 하나). */
            struct Names
            {
                hashed_string _smallKey{ "SmallKey" };
                hashed_string _bossKey{ "BossKey" };
                hashed_string _map{ "Map" };
                hashed_string _compass{ "Compass" };
                hashed_string _deviceType{ "Interaction" }; ///< `<Device>` 가 회로에 넣는 노드 종류(사용 하나가 `OnUsed` 오름 하나)

                static const Names& get()
                {
                    static const Names s_names{};
                    return s_names;
                }
            };
        };
    } // namespace

    const LockDef* AdventureDungeonDef::findDoor( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&LockDef::_id>( _listDoor, id );
    }

    const AdventureTreasureDef* AdventureDungeonDef::findTreasure( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&AdventureTreasureDef::_id>( _listTreasure, id );
    }

    XMLElementReadResult AdventureDungeonCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 던전을 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<AdventureDungeonCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&AdventureDungeonCatalog::loadDungeon>( "Dungeon" ),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool AdventureDungeonCatalog::loadDungeon( const XMLNode& dungeonNode, ValidationContext& context )
    {
        auto [dungeon, bValid] = XMLFields::readProperties<AdventureDungeonDef>( dungeonNode, context );
        const auto readDoor    = [&]( const XMLNode& node, LockDef& outDoor )
        {
            const bool bDoorRead = outDoor.load( node, context );
            // 던전의 열쇠는 가방이 아니라 던전마다 세는 수(`AdventureDungeonProgress`)라 다른 아이템은 열 수단이 없다.
            const AdventureDungeonCatalogInternal::Names& names       = AdventureDungeonCatalogInternal::Names::get();
            const bool                                    bDungeonKey = outDoor.needsKey() == false || outDoor._keyItem == names._smallKey || outDoor._keyItem == names._bossKey;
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
        bValid                    = GameDataXML::readChildrenInto( dungeonNode, "Device", context, dungeon._listDevice ) && bValid;
        const XMLNode circuitNode = dungeonNode.findChild( "Gimmick" );
        if ( circuitNode )
        {
            // 회로 검증(겹친 노드 id · 모르는 종류 · 배선 · 매개변수)은 회로가 맡는다. 실행할 때 같은 기본 레지스트리로 짓는다(`AdventureDungeonState` 생성자).
            // 장치는 검증 앞에 같은 id 의 트리거 노드로 들어간다 — 회로의 노드나 다른 장치와 겹친 id 는 회로 검증이 거절한다.
            const bool bCircuitRead = dungeon._circuit.load( circuitNode, context );
            for ( const AdventureDevicePlacement& device : dungeon._listDevice )
            {
                (void)dungeon._circuit.addNode( device._id, AdventureDungeonCatalogInternal::Names::get()._deviceType );
            }
            bValid = bCircuitRead && Gimmick::validate( dungeon._circuit, GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry(), context ) && bValid;
            if ( circuitNode.findNextSibling( "Gimmick" ) )
            {
                context.addError( "AdventureDungeon.SecondCircuit", "<Dungeon id=\"%#\"> has a second <Gimmick> - put every device in one circuit", dungeon._id.c_str() );
                bValid = false;
            }
        }
        else if ( dungeon._listDevice.empty() == false )
        {
            // 배선이 없는 장치는 써도 아무 일이 없다.
            context.addError( "AdventureDungeon.DeviceWithoutCircuit", "<Dungeon id=\"%#\"> 에 <Device> 가 있는데 <Gimmick> 이 없습니다 - 장치는 회로의 <Wire from=\"장치 id.OnUsed\"> 로 잇습니다", dungeon._id.c_str() );
            bValid = false;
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
        return GameDataXML::addUnique( dungeon, context, *this );
    }

    AdventureDungeonState::AdventureDungeonState( const AdventureDungeonCatalog& catalog )
        : _pCatalog{ &catalog }
        , _listRuntime{}
        , _eventBuffer{}
    {
        _listRuntime.resize( catalog.getAll().size() );
        const GimmickNodeRegistry& registry = GameInstanceSubsystem::getSubsystem<GimmickNodeRegistrySubsystem>().getRegistry();
        for ( size_t index = 0; index < _listRuntime.size(); ++index )
        {
            const GimmickDef& def     = catalog.getAll()[index]._circuit;
            DungeonState&     runtime = _listRuntime[index];
            if ( def.getNodes().empty() )
                continue;
            // 카탈로그를 읽을 때 같은 레지스트리로 검증했다. 여기서 지지 못하면 레지스트리가 바뀐 결함이라 오류로 남기고 그 던전은 장치 없이 돈다.
            ValidationContext context( def.describeSource() );
            if ( runtime._circuit.populate( def, registry, context ) == false )
            {
                (void)context.report();
                continue;
            }
            optional<vector<GimmickFlagBinding>> listFlag = GimmickFlagBinding::collect( runtime._circuit, context );
            if ( listFlag.has_value() )
            {
                runtime._listFlag = std::move( *listFlag );
                continue;
            }
            (void)context.report();   // 까닭은 collect 가 노드마다 적었다
            runtime._circuit.clear(); // 쓰지 못하는 플래그를 반쯤 묶은 장치로 돌지 않는다(위 populate 실패와 같다)
        }
    }

    const AdventureDungeonState::DungeonState* AdventureDungeonState::findRuntime( const hashed_string& dungeonID, const AdventureDungeonDef** ppOutDef ) const
    {
        const optional<int32> found = _pCatalog->findIndex( dungeonID );
        if ( found.has_value() == false || static_cast<size_t>( *found ) >= _listRuntime.size() )
            return nullptr;
        const size_t index = static_cast<size_t>( *found );
        if ( ppOutDef != nullptr )
            *ppOutDef = &_pCatalog->getAt( index );
        return &_listRuntime[index];
    }

    AdventureDungeonState::DungeonState* AdventureDungeonState::findRuntime( const hashed_string& dungeonID, const AdventureDungeonDef** ppOutDef )
    {
        return const_cast<DungeonState*>( static_cast<const AdventureDungeonState*>( this )->findRuntime( dungeonID, ppOutDef ) );
    }

    bool AdventureDungeonState::addSmallKey( const hashed_string& dungeonID, int32 count )
    {
        DungeonState* pRuntime = findRuntime( dungeonID, nullptr );
        if ( pRuntime == nullptr || count <= 0 )
            return false;
        pRuntime->_progress._smallKeyCount += count;
        return true;
    }

    AdventureDoorResult AdventureDungeonState::openDoor( const hashed_string& dungeonID, const hashed_string& doorID, GameFlags& flags )
    {
        const AdventureDungeonDef* pDungeon = nullptr;
        DungeonState*              pRuntime = findRuntime( dungeonID, &pDungeon );
        const LockDef*             pDoor    = pDungeon != nullptr ? pDungeon->findDoor( doorID ) : nullptr;
        if ( pRuntime == nullptr || pDoor == nullptr )
            return AdventureDoorResult::UnknownDoor;
        if ( flags.hasFlag( pDoor->_flag ) )
            return AdventureDoorResult::AlreadyOpen;
        if ( pDoor->isConditionMet( flags ) == false )
            return AdventureDoorResult::ConditionNotMet;
        // 읽기(`loadDungeon`)가 열쇠를 SmallKey · BossKey 로 묶었다.
        AdventureDungeonProgress&                     progress = pRuntime->_progress;
        const AdventureDungeonCatalogInternal::Names& names    = AdventureDungeonCatalogInternal::Names::get();
        if ( pDoor->_keyItem == names._smallKey )
        {
            if ( progress._smallKeyCount <= 0 )
                return AdventureDoorResult::NeedSmallKey;
            if ( pDoor->_bConsumeKey )
            {
                --progress._smallKeyCount;
                ++progress._smallKeyUsedCount;
            }
        }
        else if ( pDoor->_keyItem == names._bossKey )
        {
            if ( progress._bBossKey == SW_FALSE )
                return AdventureDoorResult::NeedBossKey;
            if ( pDoor->_bConsumeKey )
                progress._bBossKey = SW_FALSE;
        }
        flags.setFlag( pDoor->_flag, 1 );
        pushEvent( AdventureDungeonEventType::DoorOpened, dungeonID, doorID );
        return AdventureDoorResult::Opened;
    }

    bool AdventureDungeonState::openTreasure( const hashed_string& dungeonID, const hashed_string& treasureID, GameFlags& flags, ItemStackList& outReward )
    {
        const AdventureDungeonDef*  pDungeon             = nullptr;
        DungeonState*               pRuntime             = findRuntime( dungeonID, &pDungeon );
        const AdventureTreasureDef* pTreasure            = pDungeon != nullptr ? pDungeon->findTreasure( treasureID ) : nullptr;
        const bool                  bTreasureUnavailable = pRuntime == nullptr || pTreasure == nullptr || flags.hasFlag( pTreasure->_flag );
        if ( bTreasureUnavailable )
            return false;
        flags.setFlag( pTreasure->_flag, 1 );
        AdventureDungeonProgress&                     progress = pRuntime->_progress;
        const hashed_string&                          item     = pTreasure->_item;
        const AdventureDungeonCatalogInternal::Names& names    = AdventureDungeonCatalogInternal::Names::get();
        if ( item == names._smallKey )
            progress._smallKeyCount += pTreasure->_count;
        else if ( item == names._bossKey )
            progress._bBossKey = SW_TRUE;
        else if ( item == names._map )
            progress._bMap = SW_TRUE;
        else if ( item == names._compass )
            progress._bCompass = SW_TRUE;
        else
            outReward.addItem( item, pTreasure->_count );
        pushEvent( AdventureDungeonEventType::TreasureOpened, dungeonID, treasureID, item, pTreasure->_count );
        return true;
    }

    int32 AdventureDungeonState::revealMap( const hashed_string& dungeonID, AreaGraph& areaGraph ) const
    {
        const AdventureDungeonDef* pDungeon        = nullptr;
        const DungeonState*        pRuntime        = findRuntime( dungeonID, &pDungeon );
        const bool                 bMapUnavailable = pRuntime == nullptr || pRuntime->_progress._bMap == SW_FALSE;
        if ( bMapUnavailable )
            return 0;
        return areaGraph.discoverRegion( pDungeon->_region );
    }

    void AdventureDungeonState::collectCompassMarker( const hashed_string& dungeonID, const GameFlags& flags,
                                                      vector<const AdventureTreasureDef*>& outListTreasure ) const
    {
        outListTreasure.clear();
        const AdventureDungeonDef* pDungeon            = nullptr;
        const DungeonState*        pRuntime            = findRuntime( dungeonID, &pDungeon );
        const bool                 bCompassUnavailable = pRuntime == nullptr || pRuntime->_progress._bCompass == SW_FALSE;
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
        DungeonState* pRuntime = findRuntime( dungeonID, nullptr );
        if ( pRuntime == nullptr )
            return nullptr;
        Gimmick&              circuit = pRuntime->_circuit;
        const optional<int32> node    = circuit.findNode( nodeID );
        if ( node.has_value() == false || circuit.getType( *node )._category != GimmickNodeCategory::Trigger )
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

    AdventureDeviceUse AdventureDungeonState::useDevice( const hashed_string& dungeonID, const float2& position, float32 reach, const GameFlags& flags )
    {
        AdventureDeviceUse         use;
        const AdventureDungeonDef* pDungeon = nullptr;
        if ( findRuntime( dungeonID, &pDungeon ) == nullptr )
            return use;
        float32 nearestSquared = reach * reach;
        for ( const AdventureDevicePlacement& device : pDungeon->_listDevice )
        {
            const float32 distanceSquared = float2::getDistanceSquared( device._position, position );
            if ( distanceSquared > nearestSquared )
                continue;
            nearestSquared = distanceSquared;
            use._pDevice   = &device;
        }
        if ( use._pDevice == nullptr )
            return use;
        const bool bHasTool = use._pDevice->_toolFlag.isValid() == false || flags.hasFlag( use._pDevice->_toolFlag );
        use._bUsed          = bHasTool && addTriggerImpulse( dungeonID, use._pDevice->_id ); // 장치 노드는 읽을 때 회로에 넣었다 — 회로를 짓지 못한 던전이면 거짓이다
        return use;
    }

    void AdventureDungeonState::update( GameSeconds frameTime, GameFlags& flags )
    {
        for ( size_t dungeonIndex = 0; dungeonIndex < _listRuntime.size(); ++dungeonIndex )
        {
            DungeonState& runtime   = _listRuntime[dungeonIndex];
            Gimmick&      circuit   = runtime._circuit;
            const int32   stepCount = circuit.consumeTime( frameTime );
            for ( int32 stepIndex = 0; stepIndex < stepCount; ++stepIndex )
            {
                circuit.step();
                // 플래그를 스텝 끝의 출력 수준에 맞춘다. 세이브에서 따로 돌아온 플래그와 회로가 어긋나도 다음 스텝에 다시 맞는다.
                for ( const GimmickFlagBinding& binding : runtime._listFlag )
                {
                    if ( binding.apply( circuit, flags ) == false )
                        continue;
                    const bool bOn = circuit.getOutput( binding._node, 0 );
                    pushEvent( bOn ? AdventureDungeonEventType::DeviceActivated : AdventureDungeonEventType::DeviceDeactivated, _pCatalog->getAll()[dungeonIndex]._id,
                               circuit.getNodeID( binding._node ) );
                }
            }
        }
    }

    void AdventureDungeonState::pollEvents( vector<AdventureDungeonEvent>& outListEvent )
    {
        _eventBuffer.takeAll( outListEvent );
    }

    const AdventureDungeonProgress* AdventureDungeonState::findProgress( const hashed_string& dungeonID ) const
    {
        const DungeonState* pRuntime = findRuntime( dungeonID, nullptr );
        return pRuntime != nullptr ? &pRuntime->_progress : nullptr;
    }

    const Gimmick* AdventureDungeonState::findCircuit( const hashed_string& dungeonID ) const
    {
        const DungeonState* pRuntime = findRuntime( dungeonID, nullptr );
        return pRuntime != nullptr ? &pRuntime->_circuit : nullptr;
    }

    void AdventureDungeonState::pushEvent( AdventureDungeonEventType type, const hashed_string& dungeonID, const hashed_string& id, const hashed_string& item,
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
        uint32 dungeonCount = static_cast<uint32>( _listRuntime.size() );
        // 던전마다 id(4) + 진행(11) + 회로(스텝 번호 · 누적 시간 · 노드 수 4 바이트씩) 바이트 이상
        io.serializeCount( AdventureDungeonCatalogInternal::kMinDungeonStateBytes, dungeonCount );
        if ( io.isOk() == false )
            return;
        if ( io.isReading() )
        {
            // 저장되지 않은 던전은 생성 직후의 새 상태로 남는다
            for ( DungeonState& runtime : _listRuntime )
            {
                runtime._progress = AdventureDungeonProgress{};
                runtime._circuit.resetToInitial();
            }
            _eventBuffer.clear();
        }
        for ( uint32 entry = 0; entry < dungeonCount; ++entry )
        {
            hashed_string dungeonID = io.isWriting() ? _pCatalog->getAll()[entry]._id : hashed_string{};
            io.value( dungeonID );
            const optional<int32> dungeonIndex = io.isReading() ? _pCatalog->findIndex( dungeonID ) : optional<int32>{ static_cast<int32>( entry ) };
            if ( io.validate( dungeonIndex.has_value() && static_cast<size_t>( *dungeonIndex ) < _listRuntime.size() ) == false )
                return;
            DungeonState&             runtime  = _listRuntime[static_cast<size_t>( *dungeonIndex )];
            AdventureDungeonProgress& progress = runtime._progress;
            io.value( progress._smallKeyCount );
            io.value( progress._smallKeyUsedCount );
            io.flag( progress._bBossKey );
            io.flag( progress._bMap );
            io.flag( progress._bCompass );
            if ( io.validate( 0 <= progress._smallKeyCount && 0 <= progress._smallKeyUsedCount ) == false )
                return;
            io.value( runtime._circuit ); // 노드 id 로 짝짓는다 — 종류가 바뀐 노드는 거절한다
        }
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AdventureDungeonCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( AdventureDungeonCatalog, AdventureDungeonCatalog, SW_KIT_API, AdventureDungeonCatalog::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<AdventureDungeonCatalog>( MemoryTag::Game ) ) );
} // namespace sw
