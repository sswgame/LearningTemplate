#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelMob.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/Ray.h"
#include "Core/Time/TimeSeconds.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Feature/World/Voxel/VoxelLight.h"
#include "Game/Framework/Kits/Feature/World/Voxel/VoxelWorld.h"
#include "Game/Framework/Runtime/Base/GameData/DepletionUtil.h"

namespace sw
{
    namespace
    {
        struct VoxelMobInternal
        {
            static constexpr int32   kSpawnAttempts = 8;    ///< 한 번 낼 때 자리를 고르는 횟수
            static constexpr float32 kStepProbe     = 0.3f; ///< 몸 앞을 이만큼 더 보고 막혔으면 뛰어넘는다
            static constexpr float32 kStopRatio     = 0.7f; ///< 공격 거리의 이 비율까지 다가간다
            static constexpr float32 kFeetOffset    = 0.01f;
            static constexpr float32 kCellCenter    = 0.5f;

            static bool isOpenToSky( const VoxelWorld& world, const VoxelCoord& cell )
            {
                const VoxelBlockCatalog* const pCatalog = world.getCatalog();
                for ( int32 y = cell._y; y < world.getSizeY(); ++y )
                {
                    if ( pCatalog != nullptr && pCatalog->isOpaque( world.getBlock( cell._x, y, cell._z ) ) )
                        return false;
                }
                return true;
            }
        };
    } // namespace

    VoxelMobManager::VoxelMobManager()
        : _listMob{}
        , _director{}
        , _random{}
        , _dealtDamage{ 0 }
        , _rules{}
        , _pTable{ nullptr }
    {
    }

    void VoxelMobManager::initialize( const SpawnTable& table, const VoxelMobRules& rules, uint32 seed )
    {
        _listMob.clear();
        _dealtDamage = 0;
        _rules       = rules;
        _pTable      = &table;
        _random.setSeed( seed );
        _director.initialize( &table, seed );
    }

    void VoxelMobManager::add( uint32 spawnID, const float3& position )
    {
        VoxelMob mob;
        mob._body.setSettings( _rules._body );
        mob._body.setPosition( position );
        mob._spawnID = spawnID;
        mob._health  = _rules._health;
        _listMob.push_back( mob );
    }

    void VoxelMobManager::removeAt( size_t index )
    {
        (void)_director.notifyDespawned( _listMob[index]._spawnID ); // `add` 로 세운 몹은 감독이 모른다
        _listMob.erase( _listMob.begin() + static_cast<ptrdiff_t>( index ) );
    }

    void VoxelMobManager::removeAll()
    {
        while ( _listMob.empty() == false )
        {
            removeAt( _listMob.size() - 1 );
        }
    }

    bool VoxelMobManager::trySpawn( const VoxelWorld& world, const float3& target, uint8 skyLevel, uint32 spawnID )
    {
        VoxelLight light;
        for ( int32 attempt = 0; attempt < VoxelMobInternal::kSpawnAttempts; ++attempt )
        {
            const float32    angle    = _random.nextRange( 0.0f, MathUtil::kTwoPi );
            const float32    distance = _random.nextRange( _rules._spawnMinDistance, _rules._spawnMaxDistance );
            const float3     offset{ MathUtil::cos( angle ) * distance, 0.0f, MathUtil::sin( angle ) * distance };
            const VoxelCoord column = VoxelCoord::fromPosition( target + offset );
            if ( world.isInside( column._x, 0, column._z ) == false || world.isAwaitingChunk( column._x, column._z ) )
                continue;
            const optional<int32> topY = world.findTopSolidY( column._x, column._z );
            if ( topY.has_value() == false )
                continue;
            const int32 feetY      = *topY + 1;
            const bool  bFeetClear = world.getBlock( column._x, feetY, column._z ) == kVoxelAirBlock;
            const bool  bHeadClear = world.getBlock( column._x, feetY + 1, column._z ) == kVoxelAirBlock;
            if ( bFeetClear == false || bHeadClear == false )
                continue;
            // 하늘이 트인 칸은 하늘빛보다 어둡지 않다. 낮에는 광원 채우기를 돌리지 않고 버린다(낮의 생성 사건마다 시도 수만큼 채우지 않는다)
            if ( skyLevel > _rules._spawnMaxLight && VoxelMobInternal::isOpenToSky( world, VoxelCoord{ column._x, feetY, column._z } ) )
                continue;
            light.compute( world, column._x, column._z, 1, 1, skyLevel );
            if ( light.getLevel( column._x, feetY, column._z ) > _rules._spawnMaxLight )
                continue;
            add( spawnID, float3{ static_cast<float32>( column._x ) + VoxelMobInternal::kCellCenter, static_cast<float32>( feetY ) + VoxelMobInternal::kFeetOffset,
                                  static_cast<float32>( column._z ) + VoxelMobInternal::kCellCenter } );
            return true;
        }
        return false;
    }

    void VoxelMobManager::update( const VoxelWorld& world, const float3& target, bool bHostile, uint8 skyLevel, float32 deltaTime )
    {
        if ( _pTable == nullptr || deltaTime <= 0.0f )
            return;
        (void)_director.update( deltaTime ); // 낸 것은 아래 알림으로 받는다
        for ( const SpawnEvent& event : _director.takeEvents() )
        {
            if ( event._type != SpawnEvent::Type::Spawned )
                continue;
            const bool bRoom = getCount() < kMaxMobs;
            if ( bRoom == false || trySpawn( world, target, skyLevel, event._spawnID ) == false )
                (void)_director.notifyDespawned( event._spawnID ); // 자리가 없다 — 살아 있는 수에서 뺀다
        }

        for ( size_t index = _listMob.size(); index > 0; --index )
        {
            VoxelMob&    mob  = _listMob[index - 1];
            const float3 feet = mob._body.getPosition();
            // 선 몸의 발은 몸 상자 여유만큼 바닥 아래일 수 있다 — 발 오프셋만큼 올려야 바닥 블록이 발 칸이 되지 않는다
            const VoxelCoord cell     = VoxelCoord::fromPosition( feet + float3{ 0.0f, VoxelMobInternal::kFeetOffset, 0.0f } );
            const bool       bDay     = skyLevel == VoxelLight::kMaxLevel;
            const bool       bExposed = bDay && VoxelMobInternal::isOpenToSky( world, cell );
            if ( bExposed || feet._y < 0.0f )
            {
                removeAt( index - 1 );
                continue;
            }
            if ( world.isAwaitingChunk( cell._x, cell._z ) )
                continue;
            const float3  toTarget    = target - feet;
            const float32 flatSquared = float3::getHorizontalDistanceSquared( feet, target );
            const float32 flatLength  = MathUtil::sqrt( flatSquared );
            const float32 reach       = MathUtil::sqrt( flatSquared + toTarget._y * toTarget._y );
            const bool    bChase      = bHostile && flatLength > _rules._attackRange * VoxelMobInternal::kStopRatio;
            float3        wish{};
            bool          bJump = false;
            if ( bChase )
            {
                wish                = float3{ toTarget._x / flatLength, 0.0f, toTarget._z / flatLength };
                const float32 ahead = _rules._body._halfWidth + VoxelMobInternal::kStepProbe;
                bJump               = mob._body.isOnGround() && mob._body.isBlockedAt( world, feet + wish * ahead );
            }
            mob._body.step( world, wish, bJump, false, deltaTime );
            const bool bInReach = bHostile && reach <= _rules._attackRange;
            if ( mob._attackWait.updateRepeat( GameSeconds{ deltaTime }, _rules._attackInterval, bInReach ) )
                _dealtDamage += _rules._damage;
        }
    }

    uint32 VoxelMobManager::findHit( const float3& origin, const float3& direction, float32 reach, float32& outDistance ) const
    {
        const Ray    ray{ origin, direction };
        const float3 halfExtent{ _rules._body._halfWidth, 0.0f, _rules._body._halfWidth };
        const float3 height{ 0.0f, _rules._body._height, 0.0f };
        uint32       found   = 0;
        float32      nearest = reach;
        for ( const VoxelMob& mob : _listMob )
        {
            const float3 feet = mob._body.getPosition();
            float32      distance{ 0.0f };
            if ( Ray::intersectAABB( ray, feet - halfExtent, feet + halfExtent + height, nearest, distance ) == false )
                continue;
            found   = mob._spawnID;
            nearest = distance;
        }
        outDistance = nearest;
        return found;
    }

    bool VoxelMobManager::hit( uint32 spawnID, int32 damage )
    {
        for ( size_t index = 0; index < _listMob.size(); ++index )
        {
            if ( _listMob[index]._spawnID != spawnID )
                continue;
            if ( DepletionUtil::take( _listMob[index]._health, damage )._bDepleted == SW_TRUE )
                removeAt( index );
            return true;
        }
        return false;
    }

    void VoxelMobManager::serializeState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isReading() && io.validate( _pTable != nullptr ) == false )
            return;
        SpawnDirector director    = _director;
        uint32        count       = static_cast<uint32>( _listMob.size() );
        int32         dealtDamage = _dealtDamage;
        io.value( director );
        io.value( _random );
        io.value( dealtDamage );
        io.value( count );
        if ( io.validate( count <= static_cast<uint32>( kMaxMobs ) ) == false )
            return;
        vector<VoxelMob> listMob = _listMob;
        if ( io.isReading() )
            listMob.assign( count, VoxelMob{} );
        for ( VoxelMob& mob : listMob )
        {
            float3 position = mob._body.getPosition();
            io.value( position );
            io.value( mob._attackWait );
            io.value( mob._spawnID );
            io.value( mob._health );
            if ( io.isWriting() || io.isOk() == false )
                continue;
            if ( io.validate( VoxelBody::isAcceptablePosition( position ) ) == false )
                return;
            mob._body.setSettings( _rules._body );
            mob._body.setPosition( position );
        }
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        _director    = std::move( director );
        _listMob     = std::move( listMob );
        _dealtDamage = dealtDamage;
    }
} // namespace sw
