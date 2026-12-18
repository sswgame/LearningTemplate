#include "pch.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawnProgress.h"

#include "Core/Base/Constants.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

namespace sw
{
    namespace
    {
        struct PartyItemSpawnProgressInternal
        {
            static constexpr uint32 kInstanceBytes = 24; ///< 놓인 것마다 위치(12) + 이름(4) + 나이(4) + 스폰 번호(4)
        };
    } // namespace

    PartyItemSpawnProgress::PartyItemSpawnProgress()
        : _pCatalog{ nullptr }
        , _director{}
        , _listInstance{}
        , _eventBuffer{}
        , _center{}
        , _spawnRadius{ 0.0f }
        , _placementRandom{}
    {
    }

    void PartyItemSpawnProgress::start( const PartyItemSpawner* pCatalog, const float3& center, float32 spawnRadius, uint32 seed )
    {
        _pCatalog    = pCatalog;
        _center      = center;
        _spawnRadius = spawnRadius;
        _director.initialize( pCatalog != nullptr ? &pCatalog->getTable() : nullptr, seed );
        _placementRandom.setSeed( GameRandom::deriveSeed( seed, RandomMix::kGoldenRatio32 ) );
        _listInstance.clear();
        _eventBuffer.clear();
    }

    void PartyItemSpawnProgress::serializeState( StateIO& io )
    {
        io.list( _listInstance, PartyItemSpawnProgressInternal::kInstanceBytes, [&]( PartyItemInstance& instance )
        {
            io.value( instance._position );
            io.value( instance._itemID );
            io.value( instance._age );
            io.value( instance._spawnID );
            io.check( hasItem( instance._itemID ) && 0.0f <= instance._age );
        } );
        io.value( _placementRandom );
        io.value( _director );
        if ( io.isWriting() || io.isOk() == false )
            return;
        // 놓인 것은 감독이 살아 있다고 아는 번호와 같은 차례로 하나씩 맞는다. 어긋나면 줍기 · 만료가 감독에 알리지 못해 자리가 영영 찬다.
        vector<uint32> listAliveID;
        _director.collectAliveSpawnIDs( listAliveID );
        io.check( listAliveID.size() == _listInstance.size() );
        for ( size_t index = 0; index < _listInstance.size() && io.isOk(); ++index )
        {
            io.check( _listInstance[index]._spawnID == listAliveID[index] );
        }
        _eventBuffer.clear();
    }

    void PartyItemSpawnProgress::update( GameSeconds frameTime )
    {
        const float32 deltaTime = frameTime.count();
        if ( _pCatalog == nullptr || deltaTime <= 0.0f )
            return;
        // 1) 수명. 치운 것은 감독에 알려 동시 상한의 자리를 돌려준다.
        const float32 lifetime   = _pCatalog->getSettings()._lifetime.toSecondsFloat32();
        size_t        writeIndex = 0;
        for ( size_t readIndex = 0; readIndex < _listInstance.size(); ++readIndex )
        {
            PartyItemInstance& instance = _listInstance[readIndex];
            instance._age += deltaTime;
            const bool bExpired = lifetime > 0.0f && instance._age >= lifetime;
            if ( bExpired )
            {
                PartyItemEvent event;
                event._kind     = PartyItemEvent::Kind::Expired;
                event._position = instance._position;
                event._itemID   = instance._itemID;
                event._spawnID  = instance._spawnID;
                _eventBuffer.push( event );
                (void)_director.notifyDespawned( instance._spawnID );
                continue;
            }
            _listInstance[writeIndex++] = instance;
        }
        _listInstance.resize( writeIndex );

        // 2) 새로 놓기: 간격 · 종류 · 상한은 감독이 정한다(감독의 Despawned 알림은 진행이 이미 안다).
        (void)_director.update( deltaTime );
        for ( const SpawnEvent& event : _director.takeEvents() )
        {
            if ( event._kind == SpawnEvent::Kind::Spawned )
                place( event );
        }
    }

    void PartyItemSpawnProgress::place( const SpawnEvent& spawned )
    {
        // 원판 안에 고르게 놓으려고 반지름에 제곱근을 쓴다.
        const float32     radius = _spawnRadius * MathUtil::sqrt( _placementRandom.nextFloat() );
        const float32     angle  = _placementRandom.nextRange( 0.0f, 2.0f * MathUtil::kPi );
        const float32     height = _pCatalog->getSettings()._height; // 감독이 낸 것이라 카탈로그가 있다
        PartyItemInstance instance;
        instance._itemID   = spawned._entryID;
        instance._spawnID  = spawned._spawnID;
        instance._position = float3{ _center._x + MathUtil::sin( angle ) * radius, _center._y + height, _center._z + MathUtil::cos( angle ) * radius };
        _listInstance.push_back( instance );

        PartyItemEvent event;
        event._kind     = PartyItemEvent::Kind::Spawned;
        event._position = instance._position;
        event._itemID   = instance._itemID;
        event._spawnID  = instance._spawnID;
        _eventBuffer.push( event );
    }

    bool PartyItemSpawnProgress::tryPickUp( const float3& position, float32 radius, PartyItemInstance& outItem )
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
        (void)_director.notifyDespawned( outItem._spawnID );
        return true;
    }

    void PartyItemSpawnProgress::pollEvents( vector<PartyItemEvent>& outListEvent )
    {
        _eventBuffer.moveAllTo( outListEvent );
    }
} // namespace sw
