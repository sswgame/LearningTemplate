#include "pch.h"

#include "GameFramework/Kits/Genre/Casual/PartyArena/PartyItemSpawner.h"

#include "Core/Foundation/Constants.h"
#include "Core/Foundation/expected.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Runtime/Foundation/GameData/ConfigRangeUtil.h"
#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"
#include "GameFramework/Runtime/Gameplay/Inventory/ItemCatalog.h"

namespace sw
{
    PartyItemSpawner::PartyItemSpawner()
        : _spawn{}
        , _listInstance{}
        , _eventBuffer{}
        , _settings{}
        , _placementRandom{}
    {
    }

    bool PartyItemSpawner::initialize( const PartyItemSpawnRules& settings, uint32 seed )
    {
        const string rangeError = ConfigRangeUtil::describeRangeErrors( settings );
        if ( rangeError.empty() == false )
        {
            SW_LOG_ERROR_ID( "PartyItemSpawner.PartyItemSpawnerRefusedSettings", "PartyItemSpawner: refused settings - %#", rangeError.c_str() );
            return false;
        }
        _settings = settings;
        _spawn._table.setIntervalPacing( _settings._minIntervalSeconds, _settings._maxIntervalSeconds );
        _spawn._table.setMaxAlive( _settings._maxActive );
        _spawn._director.initialize( &_spawn._table, seed );
        _placementRandom.setSeed( GameRandom::deriveSeed( seed, RandomMix::kGoldenRatio32 ) );
        _listInstance.clear();
        _eventBuffer.clear();
        return true;
    }

    void PartyItemSpawner::addEntry( const hashed_string& itemID, float32 weight )
    {
        SpawnEntryDef entry;
        entry._id     = itemID;
        entry._weight = weight;
        _spawn._table.addEntry( entry );
    }

    void PartyItemSpawner::serializeState( StateIO& io )
    {
        // 놓인 것마다 위치(12) + 이름(4) + 나이(4) + 스폰 번호(4)
        io.list( _listInstance, 24, [&]( PartyItemInstance& instance )
        {
            io.value( instance._position );
            io.value( instance._itemID );
            io.value( instance._age );
            io.value( instance._spawnID );
            io.check( hasItem( instance._itemID ) && 0.0f <= instance._age );
        } );
        io.value( _placementRandom );
        io.value( _spawn._director );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 놓인 것은 감독이 살아 있다고 아는 번호와 같은 차례로 하나씩 맞는다. 어긋나면 줍기 · 만료가 감독에 알리지 못해 자리가 영영 찬다.
        vector<uint32> listAliveID;
        _spawn._director.collectAliveSpawnIDs( listAliveID );
        io.check( listAliveID.size() == _listInstance.size() );
        for ( size_t index = 0; index < _listInstance.size() && io.isOk(); ++index )
        {
            io.check( _listInstance[index]._spawnID == listAliveID[index] );
        }
        _eventBuffer.clear();
    }

    void PartyItemSpawner::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( deltaTime <= 0.0f )
            return;
        // 1) 수명. 치운 것은 감독에 알려 동시 상한의 자리를 돌려준다.
        size_t writeIndex = 0;
        for ( size_t readIndex = 0; readIndex < _listInstance.size(); ++readIndex )
        {
            PartyItemInstance& instance = _listInstance[readIndex];
            instance._age += deltaTime;
            const float32 lifetime = _settings._lifetimeSeconds.toSecondsFloat32();
            const bool    bExpired = lifetime > 0.0f && instance._age >= lifetime;
            if ( bExpired )
            {
                PartyItemEvent event;
                event._kind     = PartyItemEvent::Kind::Expired;
                event._position = instance._position;
                event._itemID   = instance._itemID;
                event._spawnID  = instance._spawnID;
                _eventBuffer.push( event );
                (void)_spawn._director.notifyDespawned( instance._spawnID );
                continue;
            }
            _listInstance[writeIndex++] = instance;
        }
        _listInstance.resize( writeIndex );

        // 2) 새로 놓기: 간격 · 종류 · 상한은 감독이 정한다(감독의 Despawned 알림은 스포너가 이미 안다).
        (void)_spawn._director.update( deltaTime );
        for ( const SpawnEvent& event : _spawn._director.takeEvents() )
        {
            if ( event._kind == SpawnEvent::Kind::Spawned )
                place( event );
        }
    }

    void PartyItemSpawner::place( const SpawnEvent& spawned )
    {
        // 원판 안에 고르게 놓으려고 반지름에 제곱근을 쓴다.
        const float32     radius = _settings._spawnRadius * MathUtil::sqrt( _placementRandom.nextFloat() );
        const float32     angle  = _placementRandom.nextRange( 0.0f, 2.0f * MathUtil::kPi );
        PartyItemInstance instance;
        instance._itemID   = spawned._entryID;
        instance._spawnID  = spawned._spawnID;
        instance._position = float3{ _settings._center._x + MathUtil::sin( angle ) * radius, _settings._center._y + _settings._height,
                                     _settings._center._z + MathUtil::cos( angle ) * radius };
        _listInstance.push_back( instance );

        PartyItemEvent event;
        event._kind     = PartyItemEvent::Kind::Spawned;
        event._position = instance._position;
        event._itemID   = instance._itemID;
        event._spawnID  = instance._spawnID;
        _eventBuffer.push( event );
    }

    bool PartyItemSpawner::tryPickUp( const float3& position, float32 radius, PartyItemInstance& outItem )
    {
        int32   bestIndex  = constant::invalid_index::kInt32;
        float32 bestDistSq = radius * radius;
        for ( size_t index = 0; index < _listInstance.size(); ++index )
        {
            const float32 distSq = float3::getDistanceSquared( position, _listInstance[index]._position );
            if ( distSq <= bestDistSq )
            {
                bestDistSq = distSq;
                bestIndex  = static_cast<int32>( index );
            }
        }
        if ( bestIndex < 0 )
            return false;
        outItem = _listInstance[static_cast<size_t>( bestIndex )];
        _listInstance.erase( _listInstance.begin() + bestIndex );
        (void)_spawn._director.notifyDespawned( outItem._spawnID );
        return true;
    }

    void PartyItemSpawner::pollEvents( vector<PartyItemEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }

    uint32 PartyItemSpawner::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 루트 속성은 `PartyItemSpawnRules` 스키마다(기본값 = 초기값, 범위 = PROPERTY). 가운데(`_center`)는 게임이 정한다.
        // 틀리면 파일을 읽지 않는다 — 규칙은 기본값인 채 아이템만 읽혀 성공으로 보이지 않게 한다.
        auto [settings, bSettingsRead] = root.readProperties<PartyItemSpawnRules>( context );
        if ( bSettingsRead == false )
            return 0;
        settings._center                       = _settings._center;
        _settings                              = settings;
        using Element                          = XMLCatalogElement<PartyItemSpawner>;
        static constexpr Element kArrElement[] = {
            Element::of<&PartyItemSpawner::loadSpawn>( "Spawn" ),
        };
        return XMLCatalogReadResult::readInDocumentOrder( *this, root, context, kArrElement )._loadedCount;
    }

    bool PartyItemSpawner::loadSpawn( const XMLNode& node, ValidationContext& context )
    {
        auto [spawn, bSpawnRead] = XMLFields::readProperties<PartyItemSpawnEntry>( node, context );
        if ( bSpawnRead == false )
            return false; // 오류는 readProperties 가 남겼고, 그 줄만 빠진다
        if ( hasItem( spawn._itemID.key() ) )
        {
            context.addError( "PartyItemSpawner.DuplicateSpawn", "<Spawn item=\"%#\"> is written twice - the later line is skipped", spawn._itemID.c_str() );
            return false;
        }
        addEntry( spawn._itemID.key(), spawn._weight );
        return true;
    }
} // namespace sw

namespace sw
{
    SW_ITEM_FRAGMENT( PartyItem, PartyItemFragment );

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<PartyItemSpawner>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( PartyItemSpawner, PartyItemSpawner, SW_KIT_API, PartyItemSpawner::kAssetType.withLoader( AssetTypeLoader::of<PartyItemSpawner>( MemoryTag::Game ) ) );
} // namespace sw
