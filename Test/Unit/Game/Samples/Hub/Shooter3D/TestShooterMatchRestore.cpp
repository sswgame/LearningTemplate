// ShooterMatchRestoreTest — 매치 서버의 경기 상태 저장 · 복구: 저장 바이트 왕복과 거절, 서버를 다시 세운 뒤 같은 계정 · 같은 경기만 기록을 잇는 것, 모두 떠나면 저장을 지우는 것(nogpu, 에셋 없음).
#include "pch.h"

#include "Core/Base/Duration.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Network/Server/ServerKitDirectory.h"

#include "Game/Framework/Kits/Feature/Online/Matchmaking/Runtime/IMatchStateStore.h"
#include "Game/Samples/Hub/Shooter3D/ShooterMatchState.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Runtime/Base/Subsystem/ScopedGameScope.h"
#include "Unit/Game/Samples/Hub/Shooter3D/ShooterServerTestWorld.h"

SW_TEST_FILE_BEGIN( TestShooterMatchRestore )

using namespace sw;

namespace
{
    /** @brief 서버 프로세스보다 오래 사는 저장소입니다(바이트 한 벌). */
    class FakeMatchStateStore final : public IMatchStateStore
    {
    public:
        vector<uint8> _bytes{};
        uint64        _matchID{ 7 };
        bool          _bPending{ false };

        [[nodiscard]] bool tryGetLoaded( vector<uint8>& outBytes ) const override
        {
            if ( _bPending )
                return false;
            outBytes = _bytes;
            return true;
        }
        Duration getSaveInterval() const override { return Duration::fromMilliseconds( 100 ); }
        void     save( const vector<uint8>& bytes, UnixMilliseconds /*now*/ ) override { _bytes = bytes; }
        void     remove( UnixMilliseconds /*now*/ ) override { _bytes.clear(); }
        void     flush() override {}
        uint64   findMatchID( AccountID /*accountID*/ ) const override { return _matchID; }
    };

    /** @brief 저장 창구를 게임 범위에 거는 서버 키트 조립입니다. 월드보다 먼저 만들어 늦게 사라진다. */
    struct KitFixture
    {
        SubsystemCollection _kits{};
        ServerKitDirectory  _locator{};

        explicit KitFixture( FakeMatchStateStore& store )
        {
            SW_REQUIRE_TRUE( _kits.registerBorrowed<IMatchStateStore>( &store ) );
            _locator.publish( &_kits );
        }

        void attach( ShooterServerTestWorld& world ) { SW_REQUIRE_TRUE( world._scope.registerBorrowed<IServerKitLocator>( &_locator ) ); }
    };

    void expectNoAssetLogs()
    {
        SW_EXPECT_LOG( "ShooterPlayer.NoWeaponCatalogGameService" ); // 무기 표 · 효과 프리팹이 없다(에셋 없는 테스트)
        SW_EXPECT_LOG( "PrefabPool.PrefabPoolCannotSpawn" );
    }
} // namespace

/** @brief [ShooterMatchRestoreTest] 저장 바이트는 그대로 돌아오고, 잘렸거나 자리 수가 상한을 넘으면 통째로 거절한다 */
SW_TEST_CASE( ShooterMatchRestoreTest, StateBytesRoundTripAndRejectsBadInput )
{
    ShooterMatchState state;
    ShooterMatchPlayerSlot& seat = state._listSeat.emplace_back();
    seat._accountID        = 11;
    seat._matchID          = 7;
    seat._killCount        = 3;
    seat._downCount        = 1;
    seat._health           = 40.0f;
    seat._feet             = float3{ 1.0f, 2.0f, 3.0f };
    seat._bScoreReported   = SW_TRUE;
    vector<uint8> bytes;
    state.encode( bytes );

    ShooterMatchState read;
    SW_REQUIRE_TRUE( read.decode( bytes, 4 ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, read._listSeat.size() );
    SW_EXPECT_TRUE( read._listSeat[0]._accountID == 11 && read._listSeat[0]._killCount == 3 && read._listSeat[0]._bScoreReported == SW_TRUE );
    SW_EXPECT_NEAR( 3.0f, read._listSeat[0]._feet._z, 1.0e-6f );

    SW_EXPECT_FALSE( read.decode( bytes, 0 ) );
    bytes.pop_back();
    SW_EXPECT_FALSE( read.decode( bytes, 4 ) );
    SW_EXPECT_TRUE( read._listSeat.empty() );
}

/** @brief [ShooterMatchRestoreTest] 다시 세운 서버에 같은 계정이 들어오면 처치 수 · 체력을 잇고, 다른 계정은 받지 않으며, 모두 떠나면 저장이 지워진다 */
SW_TEST_CASE( ShooterMatchRestoreTest, RestartedServerContinuesTheSameAccount )
{
    expectNoAssetLogs();
    FakeMatchStateStore store;
    float32             savedHealth = 0.0f;
    {
        KitFixture             kit{ store };
        ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
        kit.attach( world );
        game::ScopedGameScope scopedScope( world._scope );
        world._manager.beginPlay();
        world._peers.connectInWorld( 3, 11 );
        world.advance();
        ShooterPlayerComponent* pPlayer = world.findPlayer( 0 );
        SW_REQUIRE_NOT_NULL( pPlayer );
        pPlayer->recordKill();
        pPlayer->recordKill();
        pPlayer->takeDamage( 30.0f );
        savedHealth = pPlayer->getHealth();
        SW_REQUIRE_TRUE( savedHealth < pPlayer->getMaxHealth() );
        world.advance();
        world.advance();
    }
    ShooterMatchState saved;
    SW_REQUIRE_TRUE( saved.decode( store._bytes, 4 ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, saved._listSeat.size() );
    SW_EXPECT_TRUE( saved._listSeat[0]._killCount == 2 && saved._listSeat[0]._matchID == 7 );

    KitFixture             kit{ store };
    ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
    kit.attach( world );
    game::ScopedGameScope scopedScope( world._scope );
    world._manager.beginPlay();
    store._bPending = true;
    world._peers.connectInWorld( 3, 11 );
    world.advance();
    SW_EXPECT_FALSE( world._pNetPawn->hasController( *world._pPlayer ) ); // 다 읽기 전에는 앉히지 않는다

    store._bPending = false;
    world.advance();
    ShooterPlayerComponent* pPlayer = world.findPlayer( 0 );
    SW_REQUIRE_NOT_NULL( pPlayer );
    SW_EXPECT_EQUAL( uint32{ 2 }, pPlayer->getKillCount() );
    SW_EXPECT_TRUE( MathUtil::abs( pPlayer->getHealth() - savedHealth ) < 1.0f );

    world._peers.connectInWorld( 5, 22 );
    world.advance();
    ShooterPlayerComponent* pOther = world.findPlayer( 1 );
    SW_REQUIRE_NOT_NULL( pOther );
    SW_EXPECT_EQUAL( uint32{ 0 }, pOther->getKillCount() );

    world._peers.drop( 3 );
    world._peers.drop( 5 );
    world.advance();
    SW_EXPECT_TRUE( store._bytes.empty() );
}

/** @brief [ShooterMatchRestoreTest] 다른 경기에 배정받은 사람은 잇지 않고, 돌아온 사람이 떠나면 저장에는 아직 돌아오지 않은 같은 경기 사람만 남는다 */
SW_TEST_CASE( ShooterMatchRestoreTest, OtherMatchStartsFreshAndLeaverIsDropped )
{
    expectNoAssetLogs();
    ShooterMatchState state;
    for ( const uint64 accountID : { uint64{ 11 }, uint64{ 22 } } )
    {
        ShooterMatchPlayerSlot& seat = state._listSeat.emplace_back();
        seat._accountID        = accountID;
        seat._matchID          = 7;
        seat._killCount        = 4;
        seat._health           = 50.0f;
    }
    FakeMatchStateStore store;
    state.encode( store._bytes );
    {
        KitFixture             kit{ store };
        ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
        kit.attach( world );
        game::ScopedGameScope scopedScope( world._scope );
        world._manager.beginPlay();
        world._peers.connectInWorld( 3, 11 );
        world.advance();
        world._peers.drop( 3 );
        world.advance();
    }
    ShooterMatchState saved;
    SW_REQUIRE_TRUE( saved.decode( store._bytes, 4 ) );
    SW_REQUIRE_EQUAL( size_t{ 1 }, saved._listSeat.size() );
    SW_EXPECT_TRUE( saved._listSeat[0]._accountID == 22 );

    store._matchID = 8;
    KitFixture             kit{ store };
    ShooterServerTestWorld world{ ShooterServerTestWorld::WeaponTable::Absent };
    kit.attach( world );
    game::ScopedGameScope scopedScope( world._scope );
    world._manager.beginPlay();
    world._peers.connectInWorld( 5, 22 );
    world.advance();
    ShooterPlayerComponent* pPlayer = world.findPlayer( 0 );
    SW_REQUIRE_NOT_NULL( pPlayer );
    SW_EXPECT_EQUAL( uint32{ 0 }, pPlayer->getKillCount() );
}

SW_TEST_FILE_END()
