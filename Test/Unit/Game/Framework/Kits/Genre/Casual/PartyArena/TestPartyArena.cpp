#include "pch.h"

#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawnState.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyItemSpawner.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartyRoundSeries.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/PartySeriesState.h"
#include "Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArena.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Kits/Genre/Casual/PartyArena/TrampolineArenaTestAccess.h"

#include <limits>

SW_TEST_FILE_BEGIN( TestPartyArena )

// 파티 아레나 키트의 규칙: 튕김 타이밍과 콤보 · 돌진 · 내려찍기 · 링 아웃 점수 · 부활 · 아이템 효과 · 입력 비트 · 상태 왕복, 아이템 스포너, 라운드 시리즈.
// 결함: 내려찍기가 방패를 뚫었다 · `start` 전에도 몸이 움직이고 아이템이 나왔다 · 사람 수 거절에 오류가 없었다 · 땅에 닿아도 돌진 시간이 남아 튀어 오른 뒤 중력 없이 떠올랐다 ·
// Heavy 의 시간 0 이하 · 음수 배율을 받았다 · 모르는 효과를 말없이 무시했다 · 겹친 아이템 id 가 앞 정의를 덮어썼다 · 시리즈 XML 이 앞 칸만 바꾼 채 실패하고 다시 읽으면 라운드가 덧붙었다 ·
// 상태 읽기가 최대를 넘는 콤보 · 음수 배율 · 음수 시각 · 경기와 어긋난 탈락 상태와 스포너의 수 초과 · 음수 나이 · 범위 밖 번호를 받았다. 키트 Game_PartyArena(nogpu).

using namespace sw;

namespace
{
    constexpr float32 kPartyStep      = 0.02f;
    constexpr float32 kPartyTolerance = MathUtil::kCoarseEpsilon;

    // PartyItemSpawnState 의 PROPERTY( NoSave ) 칸 이름
    constexpr const char* kFieldDirector = "_director";

    // TrampolineArena 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const char* kFieldStepCount = "_stepCount";

    TrampolineStepCount getStepCount( const TrampolineArena& arena )
    {
        return test::ReflectedFieldRead::readReference<TrampolineStepCount>( arena, kFieldStepCount );
    }

    // 아이템의 효과 이름은 공통 아이템 카탈로그의 `PartyItem` 조각, 수치는 `<Stats>` 다. 스포너 XML 은 나오는 아이템만 적는다.
    constexpr const utf8* kPartyItemCatalogXML = R"(<ItemCatalog>
  <Item id="shield"><PartyItem effect="Shield"/></Item>
  <Item id="spring"><PartyItem effect="SuperBounce"/></Item>
  <Item id="anvil"><Stats duration="0.1" knockbackTaken="0.5" knockbackDealt="2"/><PartyItem effect="Heavy"/></Item>
  <Item id="heavy_short"><Stats duration="1"/><PartyItem effect="Heavy"/></Item>
  <Item id="heavy_negative_time"><Stats duration="-1" knockbackTaken="0.5" knockbackDealt="2"/><PartyItem effect="Heavy"/></Item>
  <Item id="heavy_negative_taken"><Stats duration="1" knockbackTaken="-0.5" knockbackDealt="2"/><PartyItem effect="Heavy"/></Item>
  <Item id="mystery"><PartyItem effect="Mystery"/></Item>
  <Item id="potion"/>
</ItemCatalog>)";

    // 상한 1000 초 간격이라 둘째 아이템은 테스트 안에 나오지 않는다.
    constexpr const utf8* kPartyShieldXML = R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="shield"/></PartyItems>)";

    // 진행만 보는 스포너 테스트의 카탈로그다. 1 초마다 하나, 2 초 수명, 둘까지. 놓는 원판은 무대가 정하므로 반지름은 `start` 에 준다.
    constexpr const utf8* kPartySpawnXML    = R"(<PartyItems minInterval="1" maxInterval="1" lifetime="2" height="1.5" maxActive="2"><Spawn item="a"/></PartyItems>)";
    constexpr float32     kPartySpawnRadius = 5.0f;

    // 사람 상태의 배치(사람 머리부터의 바이트). 꾸민 바이트를 쓰려고 적는다. 첫 사람의 자리는 `computeFirstPlayer` 가 센다(경기 칸의 길이가 판마다 다르다).
    constexpr size_t kPartyFieldPosition   = 0;
    constexpr size_t kPartyFieldInputFlag  = 44;
    constexpr size_t kPartyFieldLandStep   = 47;
    constexpr size_t kPartyFieldTaken      = 79;
    constexpr size_t kPartyFieldDealt      = 83;
    constexpr size_t kPartyFieldCombo      = 87;
    constexpr size_t kPartyFieldLastHitter = 91;
    constexpr size_t kPartyFieldFlag       = 95;
    constexpr size_t kPartyFieldState      = 99;
    constexpr size_t kPartyNoStepPlayer    = 102; ///< 누름 · 맞음 걸음이 없는 사람 하나의 크기(고정 칸 100 + 없음 깃발 둘)

    /** @brief 2 x 2 m 무대의 아레나입니다. 둘은 x = ±1 위 높이 3 에서 시작합니다. */
    struct PartyArenaRulesTest
    {
        TrampolineRules         _settings{};
        ItemCatalog             _items{};
        PartyItemSpawner        _spawnTable{}; ///< 나오는 아이템. 읽지 않으면 빈 표라 아무것도 나오지 않는다. 무대가 빌리므로 무대보다 먼저 선언한다
        TrampolineArena         _arena{};
        vector<TrampolineEvent> _listEvent{};

        PartyArenaRulesTest()
        {
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( kPartyItemCatalogXML, "PartyArenaTest" ) );
            _settings._step              = kPartyStep;
            _settings._arenaRadius       = 2.0f;
            _settings._spawnInvulnerable = Duration::zero();
            _settings._respawnDelay      = Duration::fromSeconds( 0.5 );
            _settings._attackDashSpeed   = 3.0f;
        }

        [[nodiscard]] bool open( Duration roundTime = Duration::zero(), int32 scoreLimit = 0 )
        {
            if ( _arena.initialize( _settings, 2, roundTime, scoreLimit, 5u, &_items, &_spawnTable ) == false )
                return false;
            _arena.start();
            _listEvent.clear();
            return true;
        }

        const TrampolineArena::Player& body( int32 player ) const { return *_arena.findPlayer( player ); }

        void step( int32 stepCount = 1 )
        {
            for ( int32 index = 0; index < stepCount; ++index )
            {
                TrampolineArenaTestAccess::step( _arena );
            }
        }

        void collect()
        {
            vector<TrampolineEvent> listNew;
            _arena.pollEvents( listNew );
            for ( const TrampolineEvent& event : listNew )
            {
                _listEvent.push_back( event );
            }
        }

        int32 countEvents( TrampolineEvent::Type type, int32 player )
        {
            collect();
            int32 count = 0;
            for ( const TrampolineEvent& event : _listEvent )
            {
                count += event._type == type && event._player == player ? 1 : 0;
            }
            return count;
        }

        /** @brief 그 사람의 마지막 @p type 이벤트입니다. 없으면 빈 이벤트입니다. */
        TrampolineEvent findLastEvent( TrampolineEvent::Type type, int32 player )
        {
            collect();
            TrampolineEvent found;
            for ( const TrampolineEvent& event : _listEvent )
            {
                if ( event._type == type && event._player == player )
                    found = event;
            }
            return found;
        }

        bool stepUntilState( int32 player, TrampolinePlayerState state, int32 maxSteps = 200 )
        {
            for ( int32 index = 0; index < maxSteps && body( player )._state != state; ++index )
            {
                step();
            }
            return body( player )._state == state;
        }

        bool stepUntilEvent( TrampolineEvent::Type type, int32 player, int32 maxSteps = 200 )
        {
            for ( int32 index = 0; index < maxSteps && countEvents( type, player ) == 0; ++index )
            {
                step();
            }
            return countEvents( type, player ) > 0;
        }

        void pressJump( int32 player )
        {
            TrampolineInput input;
            input._bJumpPressed = SW_TRUE;
            _arena.setInput( player, input );
        }

        /** @brief 땅에 닿아 튀어 오를 때까지 진행합니다. @p bPress 면 닿은 다음 걸음에 점프를 누릅니다(완벽 판정). */
        bool bounceOnce( int32 player, bool bPress )
        {
            if ( stepUntilState( player, TrampolinePlayerState::Contact ) == false )
                return false;
            if ( bPress )
                pressJump( player );
            return stepUntilState( player, TrampolinePlayerState::Air );
        }

        /** @brief 0 번이 1 번 쪽으로 돌진해 맞힙니다. */
        bool dashIntoOther()
        {
            TrampolineInput input;
            input._moveX          = -1.0f;
            input._bAttackPressed = SW_TRUE;
            _arena.setInput( 0, input );
            step();
            input._bAttackPressed = SW_FALSE;
            input._moveX          = 0.0f;
            _arena.setInput( 0, input );
            return stepUntilEvent( TrampolineEvent::Type::Hit, 1, 30 );
        }

        bool readInFreshArena( const vector<uint8>& listByte ) const
        {
            TrampolineArena target;
            if ( target.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) == false )
                return false;
            Archive reading( listByte.data(), listByte.size() );
            return target.readState( reading );
        }

        /** @brief 첫 사람 머리의 자리입니다. 리플렉션 본문(머리 · 판 걸음 수 · 고정 걸음 타이머 · 경기) 뒤 사람 수(4) 다음이다. */
        size_t computeFirstPlayer() const { return StateBytesTestUtil::computeReflectedBytes( _arena ) + sizeof( uint32 ); }

        template <typename T>
        bool readPatched( size_t offset, T value )
        {
            vector<uint8> listByte = StateBytesTestUtil::computeStateBytes( _arena );
            Memory::copy( listByte.data() + offset, &value, sizeof( T ) );
            return readInFreshArena( listByte );
        }
    };

    /** @brief 스포너를 손으로 쓴 상태 바이트로 읽어 봅니다. */
    struct PartyArenaTestUtil
    {
        /** @brief 스포너의 다음 아이템까지 남은 시간입니다(감독의 간격 타이머). */
        static float32 readSpawnTimer( const PartyItemSpawnState& spawner )
        {
            return test::ReflectedFieldRead::readReference<SpawnDirector>( spawner, kFieldDirector ).getIntervalRemaining();
        }

        /** @brief 놓인 아이템 목록(개수 + 위치 · 이름 · 나이 · 스폰 번호)을 손으로 씁니다. */
        static vector<uint8> writeInstances( const utf8* pItemID, float32 age, uint32 firstSpawnID, uint32 count )
        {
            Archive written;
            written << count;
            for ( uint32 index = 0; index < count; ++index )
            {
                written << float3{};
                StateIO::writeName( written, hashed_string( pItemID ) );
                written << age;
                written << firstSpawnID + index;
            }
            vector<uint8> listByte;
            written.writeData( listByte );
            return listByte;
        }

        /** @brief @p spawner 상태 바이트에서 놓인 목록 뒤(위치 난수 · 감독 상태)를 떼어 냅니다. 놓인 것은 모두 "a" 여야 합니다. */
        static vector<uint8> takeTailAfterInstances( const PartyItemSpawnState& spawner )
        {
            Archive written;
            spawner.writeState( written );
            vector<uint8> listWhole;
            written.writeData( listWhole );
            const uint32  count = static_cast<uint32>( spawner.getInstances().size() );
            const size_t  head  = writeInstances( "a", 0.0f, 1, count ).size();
            vector<uint8> listTail;
            for ( size_t index = head; index < listWhole.size(); ++index )
            {
                listTail.push_back( listWhole[index] );
            }
            return listTail;
        }

        /** @brief 손으로 쓴 놓인 목록에 @p listTail(진짜 감독 상태)을 붙여 읽어 봅니다. */
        static bool readFixture( PartyItemSpawnState& spawner, const vector<uint8>& listTail, const utf8* pItemID, float32 age, uint32 firstSpawnID, uint32 count )
        {
            vector<uint8> listByte = writeInstances( pItemID, age, firstSpawnID, count );
            for ( const uint8 value : listTail )
            {
                listByte.push_back( value );
            }
            Archive reading( listByte.data(), listByte.size() );
            return spawner.readState( reading );
        }

        static int32 countEvents( const vector<PartyItemEvent>& listEvent, PartyItemEvent::Type type )
        {
            int32 count = 0;
            for ( const PartyItemEvent& event : listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        static int32 countEvents( const vector<PartySeriesEvent>& listEvent, PartySeriesEvent::Type type )
        {
            int32 count = 0;
            for ( const PartySeriesEvent& event : listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }
    };
} // namespace

/**
 * @brief [PartyArenaRulesTest] 닿은 순간 가까이 누르면 콤보가 오르고 더 높이 튀며, 넓은 창은 낮은 등급이다. 누르지 않으면 콤보가 끊긴다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, BounceTimingRaisesAndBreaksCombo )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( bounceOnce( 0, true ) );
    SW_EXPECT_EQUAL( 1, body( 0 )._combo );
    SW_EXPECT_NEAR( MathUtil::sqrt( 2.0f * 30.0f * 2.75f ), body( 0 )._velocity._y, kPartyTolerance );
    const TrampolineEvent perfect = findLastEvent( TrampolineEvent::Type::Bounced, 0 );
    SW_EXPECT_EQUAL( 1, perfect._value );
    SW_EXPECT_TRUE( perfect._grade == hashed_string( "Perfect" ) );

    // 1 번은 누르지 않았다.
    SW_REQUIRE_TRUE( stepUntilState( 1, TrampolinePlayerState::Air ) );
    SW_EXPECT_EQUAL( 0, body( 1 )._combo );
    SW_EXPECT_TRUE( findLastEvent( TrampolineEvent::Type::Bounced, 1 )._grade.empty() );

    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Contact ) );
    step( 3 );
    pressJump( 0 ); // 닿은 뒤 0.08 초
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Air ) );
    SW_EXPECT_EQUAL( 2, body( 0 )._combo );
    SW_EXPECT_TRUE( findLastEvent( TrampolineEvent::Type::Bounced, 0 )._grade == hashed_string( "Good" ) );

    SW_REQUIRE_TRUE( bounceOnce( 0, false ) );
    SW_EXPECT_EQUAL( 0, body( 0 )._combo );
    SW_EXPECT_EQUAL( 2, findLastEvent( TrampolineEvent::Type::ComboBroken, 0 )._value );
}

/**
 * @brief [PartyArenaRulesTest] 닿기 직전에 미리 누른 입력은 받고, 너무 이른 입력과 창이 닫힌 뒤의 입력은 받지 않는다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, EarlyAndLatePressesFollowTheWindow )
{
    SW_REQUIRE_TRUE( open() );
    while ( body( 0 )._position._y >= 0.6f )
    {
        step();
    }
    pressJump( 0 );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Contact ) );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Air ) );
    SW_EXPECT_EQUAL( 1, body( 0 )._combo );

    SW_REQUIRE_TRUE( open() );
    pressJump( 0 ); // 높이 3, 닿기 0.4 초 전
    SW_REQUIRE_TRUE( bounceOnce( 0, false ) );
    SW_EXPECT_EQUAL( 0, body( 0 )._combo );

    _settings._contactTime = Duration::fromSeconds( 0.2 );
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Contact ) );
    step( 6 );
    SW_EXPECT_TRUE( body( 0 )._state == TrampolinePlayerState::Contact );
    pressJump( 0 ); // 닿은 뒤 0.14 초, 가장 넓은 창(0.1)이 닫혔다
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Air ) );
    SW_EXPECT_EQUAL( 0, body( 0 )._combo );
}

/**
 * @brief [PartyArenaRulesTest] 콤보와 튀는 높이는 상한에서 멈춘다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, ComboStopsAtTheLimit )
{
    _settings._maxCombo = 1;
    SW_REQUIRE_TRUE( open() );
    SW_EXPECT_NEAR( 2.0f, TrampolineArenaTestAccess::computeBounceHeight( _arena, -1 ), kPartyTolerance );
    SW_EXPECT_NEAR( 2.0f, TrampolineArenaTestAccess::computeBounceHeight( _arena, 0 ), kPartyTolerance );
    SW_EXPECT_NEAR( 2.75f, TrampolineArenaTestAccess::computeBounceHeight( _arena, 1 ), kPartyTolerance );
    SW_EXPECT_NEAR( 2.75f, TrampolineArenaTestAccess::computeBounceHeight( _arena, 99 ), kPartyTolerance );
    SW_REQUIRE_TRUE( bounceOnce( 0, true ) );
    SW_REQUIRE_TRUE( bounceOnce( 0, true ) );
    SW_EXPECT_EQUAL( 1, body( 0 )._combo );
}

/**
 * @brief [PartyArenaRulesTest] 돌진은 닿은 상대를 한 번 밀고 경직을 걸며 쿨다운이 돈다. 경직 중인 쪽은 공격하지 못한다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, DashHitsOnceAndStuns )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( dashIntoOther() );
    SW_EXPECT_EQUAL( 1, countEvents( TrampolineEvent::Type::Attacked, 0 ) );
    SW_EXPECT_TRUE( findLastEvent( TrampolineEvent::Type::Hit, 1 )._other == 0 );
    SW_EXPECT_EQUAL( 0, body( 1 )._lastHitter );
    SW_EXPECT_TRUE( body( 1 )._stunTimer.isActive() );
    SW_EXPECT_TRUE( body( 1 )._velocity._x < 0.0f );

    TrampolineInput attack;
    attack._bAttackPressed = SW_TRUE;
    _arena.setInput( 0, attack ); // 쿨다운 중
    _arena.setInput( 1, attack ); // 경직 중
    step( 3 );
    SW_EXPECT_EQUAL( 1, countEvents( TrampolineEvent::Type::Attacked, 0 ) );
    SW_EXPECT_EQUAL( 0, countEvents( TrampolineEvent::Type::Attacked, 1 ) );
    SW_EXPECT_EQUAL( 1, countEvents( TrampolineEvent::Type::Hit, 1 ) );
}

/**
 * @brief [PartyArenaRulesTest] 무적인 상대는 돌진이 지나간다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, InvulnerableTargetIsNotHit )
{
    _settings._spawnInvulnerable = Duration::fromSeconds( 10 );
    SW_REQUIRE_TRUE( open() );
    SW_EXPECT_FALSE( dashIntoOther() );
    SW_EXPECT_EQUAL( -1, body( 1 )._lastHitter );
}

/**
 * @brief [PartyArenaRulesTest] 내려찍기는 높이를 넘은 곳에서만 나가고 낮은 상대만 밀며 콤보를 끊는다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, GroundPoundPushesLowTargets )
{
    _settings._poundHitHeight = 100.0f;
    SW_REQUIRE_TRUE( open() );
    TrampolineInput pound;
    pound._bPoundPressed = SW_TRUE;
    _arena.setInput( 1, pound );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::GroundPound, 1, 20 ) );
    SW_EXPECT_EQUAL( 1, findLastEvent( TrampolineEvent::Type::GroundPound, 1 )._value );
    SW_EXPECT_EQUAL( 1, body( 0 )._lastHitter );
    SW_EXPECT_TRUE( body( 0 )._velocity._x > 0.0f );
    SW_EXPECT_TRUE( body( 1 )._state == TrampolinePlayerState::Contact );
    SW_EXPECT_EQUAL( SW_FALSE, body( 1 )._bPounding );

    _settings._poundHitHeight = 1.0f;
    SW_REQUIRE_TRUE( open() );
    _arena.setInput( 1, pound );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::GroundPound, 1, 20 ) );
    SW_EXPECT_EQUAL( 0, findLastEvent( TrampolineEvent::Type::GroundPound, 1 )._value ); // 0 번은 아직 높이 있다
    SW_EXPECT_EQUAL( -1, body( 0 )._lastHitter );

    SW_REQUIRE_TRUE( open() );
    while ( body( 1 )._position._y >= 0.9f )
    {
        step();
    }
    _arena.setInput( 1, pound ); // 너무 낮다
    step();
    SW_EXPECT_EQUAL( SW_FALSE, body( 1 )._bPounding );
}

/**
 * @brief [PartyArenaRulesTest] 방패는 돌진과 내려찍기를 한 번 막고 깨진다. 결함: 내려찍기가 방패를 뚫었다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, ShieldBlocksDashAndPoundOnce )
{
    _settings._pickupRadius   = 100.0f; // 먼저 보는 0 번이 줍는다
    _settings._poundHitHeight = 100.0f;
    SW_REQUIRE_TRUE( _spawnTable.loadFromDetachedText( kPartyShieldXML, "PartyArenaTest" ) );
    SW_REQUIRE_TRUE( open() );
    step();
    SW_EXPECT_EQUAL( SW_TRUE, body( 0 )._bShield );
    SW_EXPECT_TRUE( findLastEvent( TrampolineEvent::Type::ItemPicked, 0 )._itemID == hashed_string( "shield" ) );

    TrampolineInput pound;
    pound._bPoundPressed = SW_TRUE;
    _arena.setInput( 1, pound );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::GroundPound, 1, 20 ) );
    SW_EXPECT_EQUAL( 0, findLastEvent( TrampolineEvent::Type::GroundPound, 1 )._value );
    SW_EXPECT_EQUAL( 1, countEvents( TrampolineEvent::Type::ShieldBlocked, 0 ) );
    SW_EXPECT_EQUAL( SW_FALSE, body( 0 )._bShield );
    SW_EXPECT_EQUAL( -1, body( 0 )._lastHitter );
    SW_EXPECT_FALSE( body( 0 )._stunTimer.isActive() );

    // 돌진: 1 번이 방패를 든 0 번을 민다.
    SW_REQUIRE_TRUE( _arena.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    _arena.start();
    _listEvent.clear();
    step();
    SW_REQUIRE_TRUE( body( 0 )._bShield == SW_TRUE );
    TrampolineInput dash;
    dash._moveX          = 1.0f;
    dash._bAttackPressed = SW_TRUE;
    _arena.setInput( 1, dash );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::ShieldBlocked, 0, 30 ) );
    SW_EXPECT_EQUAL( 0, countEvents( TrampolineEvent::Type::Hit, 0 ) );
    SW_EXPECT_EQUAL( SW_FALSE, body( 0 )._bShield );
    SW_EXPECT_EQUAL( SW_TRUE, body( 1 )._bHitThisDash );
}

/**
 * @brief [PartyArenaRulesTest] 밀려 떨어지면 민 쪽이 점수를 받고, 떨어진 쪽은 대기 뒤 스폰 지점으로 돌아온다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, RingOutCreditsThePusherThenRespawns )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( dashIntoOther() );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::RingOut, 1 ) );
    SW_EXPECT_TRUE( findLastEvent( TrampolineEvent::Type::RingOut, 1 )._other == 0 );
    SW_EXPECT_TRUE( body( 1 )._state == TrampolinePlayerState::Respawning );
    vector<int32> listScore;
    _arena.computeRoundScores( listScore );
    SW_REQUIRE_EQUAL( size_t( 2 ), listScore.size() );
    SW_EXPECT_EQUAL( 1, listScore[0] );
    SW_EXPECT_EQUAL( 0, listScore[1] );
    SW_EXPECT_EQUAL( 1, _arena.getMatch().findParticipant( 1 )->_deaths );
    SW_EXPECT_TRUE( readInFreshArena( StateBytesTestUtil::computeStateBytes( _arena ) ) ); // 탈락한 상태도 읽힌다

    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::Respawned, 1, 40 ) );
    SW_EXPECT_TRUE( body( 1 )._state == TrampolinePlayerState::Air );
    SW_EXPECT_NEAR( -1.0f, body( 1 )._position._x, kPartyTolerance );
    SW_EXPECT_EQUAL( -1, body( 1 )._lastHitter );
}

/**
 * @brief [PartyArenaRulesTest] 민 지 오래되었거나 혼자 떨어지면 점수가 없고, 벌점이 있으면 깎인다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, RingOutWithoutCredit )
{
    _settings._creditSpan = Duration::zero();
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( dashIntoOther() );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::RingOut, 1 ) );
    SW_EXPECT_FALSE( findLastEvent( TrampolineEvent::Type::RingOut, 1 )._other.has_value() );
    SW_EXPECT_EQUAL( 0, _arena.getMatch().findTeam( 0 )->_score );

    _settings._creditSpan     = Duration::fromSeconds( 3 );
    _settings._selfOutPenalty = 2;
    SW_REQUIRE_TRUE( open() );
    TrampolineInput walkOff;
    walkOff._moveX = 1.0f;
    _arena.setInput( 0, walkOff );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::RingOut, 0 ) );
    SW_EXPECT_FALSE( findLastEvent( TrampolineEvent::Type::RingOut, 0 )._other.has_value() );
    SW_EXPECT_EQUAL( -2, _arena.getMatch().findTeam( 0 )->_score );
}

/**
 * @brief [PartyArenaRulesTest] 점수 제한 · 시간 제한에 닿으면 라운드가 끝나고 시간이 멈춘다. `start` 전에도 시간이 흐르지 않는다. 결함: `start` 전에 몸이 원점에서 떨어졌다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, RoundEndsAtLimitsAndTimeOnlyRunsWhileInProgress )
{
    SW_REQUIRE_TRUE( open( Duration::zero(), 1 ) );
    SW_REQUIRE_TRUE( dashIntoOther() );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::RingOut, 1 ) );
    SW_EXPECT_TRUE( _arena.isRoundOver() );
    SW_EXPECT_TRUE( _arena.getMatch().getWinningTeam() == 0 );
    const TrampolineStepCount endStep = getStepCount( _arena );
    step( 5 );
    SW_EXPECT_TRUE( endStep == getStepCount( _arena ) );
    SW_EXPECT_TRUE( readInFreshArena( StateBytesTestUtil::computeStateBytes( _arena ) ) );

    SW_REQUIRE_TRUE( open( Duration::fromSeconds( 0.1 ), 0 ) );
    step( 7 );
    SW_EXPECT_TRUE( _arena.isRoundOver() );
    SW_EXPECT_FALSE( _arena.getMatch().getWinningTeam().has_value() );                  // 동점
    SW_EXPECT_TRUE( readInFreshArena( StateBytesTestUtil::computeStateBytes( _arena ) ) ); // 저장 바이트의 -1 이 무승부로 읽힌다

    TrampolineArena waiting;
    SW_REQUIRE_TRUE( waiting.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    TrampolineArenaTestAccess::step( waiting );
    SW_EXPECT_EQUAL( 1, waiting.update( GameSeconds{ kPartyStep } ) );
    SW_EXPECT_EQUAL( uint64{ 0 }, getStepCount( waiting ).getTicks() );
    SW_EXPECT_NEAR( 0.0f, waiting.findPlayer( 0 )->_position._y, 0.0f );
}

/**
 * @brief [PartyArenaRulesTest] 땅에 닿으면 돌진이 끝난다. 결함: 남은 돌진이 튀어 오른 뒤 이어져 중력 없이 떠올랐다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, LandingEndsTheDash )
{
    _settings._baseBounceHeight = 0.0f;
    _settings._comboHeightStep  = 0.0f;
    _settings._contactTime      = Duration::zero();
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Contact ) );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Air ) ); // 높이 0 으로 튀었다
    TrampolineInput attack;
    attack._bAttackPressed = SW_TRUE;
    _arena.setInput( 0, attack );
    step();
    SW_EXPECT_TRUE( body( 0 )._state == TrampolinePlayerState::Contact );
    SW_EXPECT_FALSE( body( 0 )._attackTimer.isActive() );
}

/**
 * @brief [PartyArenaRulesTest] 사람 수 · 설정 · 시간 · 점수가 범위 밖이면 오류로 거절한다. 결함: 사람 수는 말없이 거절했다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, BrokenInitializeIsRefused )
{
    SW_EXPECT_LOG( "TrampolineArena.TrampolineArenaRefusedPlayerCount" );
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    SW_EXPECT_LOG( "TrampolineArena.TrampolineArenaRefusedRoundTimeScoreLimit" );
    SW_EXPECT_FALSE( _arena.initialize( _settings, 1, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    SW_EXPECT_FALSE( _arena.initialize( _settings, 5, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    SW_EXPECT_FALSE( _arena.initialize( _settings, 2, Duration::fromSeconds( -1 ), 0, 5u, &_items, &_spawnTable ) );
    SW_EXPECT_FALSE( _arena.initialize( _settings, 2, Duration::zero(), -1, 5u, &_items, &_spawnTable ) );
    TrampolineRules broken = _settings;
    broken._arenaRadius    = 0.0f;
    SW_EXPECT_FALSE( _arena.initialize( broken, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    SW_EXPECT_EQUAL( 0, _arena.getPlayerCount() );
    SW_EXPECT_NULL( _arena.findPlayer( 0 ) );
}

/**
 * @brief [PartyArenaRulesTest] 눌림은 다음 걸음까지 모았다가 한 걸음에만 쓰고, 입력 비트는 왕복하며 축은 잘린다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, InputPressesAccumulateAndBitsRoundTrip )
{
    SW_REQUIRE_TRUE( open() );
    pressJump( 0 );
    _arena.setInput( 0, TrampolineInput{} );
    SW_EXPECT_EQUAL( SW_TRUE, body( 0 )._input._bJumpPressed );
    step();
    SW_EXPECT_EQUAL( SW_FALSE, body( 0 )._input._bJumpPressed );
    _arena.setInput( 9, TrampolineInput{} );
    SW_EXPECT_NULL( _arena.findPlayer( 9 ) );

    TrampolineInput input;
    input._moveX          = 5.0f;
    input._moveZ          = -1.0f;
    input._bAttackPressed = SW_TRUE;
    BitWriter writer;
    TrampolineArena::writeInput( writer, input );
    writer.alignToByte();
    BitReader             reader( writer.getBytes().data(), writer.getByteCount() );
    const TrampolineInput decoded = TrampolineArena::readInput( reader );
    SW_EXPECT_NEAR( 1.0f, decoded._moveX, kPartyTolerance );
    SW_EXPECT_NEAR( -1.0f, decoded._moveZ, kPartyTolerance );
    SW_EXPECT_EQUAL( SW_FALSE, decoded._bJumpPressed );
    SW_EXPECT_EQUAL( SW_TRUE, decoded._bAttackPressed );
    SW_EXPECT_EQUAL( SW_FALSE, decoded._bPoundPressed );
    const TrampolineInput quantized = TrampolineArena::quantizeInput( input ); // 와이어를 건넌 값과 같다(할당 없는 길)
    SW_EXPECT_EQUAL( decoded._moveX, quantized._moveX );
    SW_EXPECT_EQUAL( decoded._moveZ, quantized._moveZ );
    SW_EXPECT_EQUAL( decoded._bAttackPressed, quantized._bAttackPressed );
    SW_EXPECT_EQUAL( decoded._bJumpPressed, quantized._bJumpPressed );
    SW_EXPECT_EQUAL( decoded._bPoundPressed, quantized._bPoundPressed );

    BitWriter centerWriter;
    TrampolineArena::writeInput( centerWriter, TrampolineInput{} );
    centerWriter.alignToByte();
    BitReader             centerReader( centerWriter.getBytes().data(), centerWriter.getByteCount() );
    const TrampolineInput center = TrampolineArena::readInput( centerReader );
    SW_EXPECT_EQUAL( 0.0f, center._moveX ); // 가만히 둔 스틱이 와이어를 건너도 0 이다(움직임이 새지 않는다)
    SW_EXPECT_EQUAL( 0.0f, center._moveZ );
}

/**
 * @brief [PartyArenaRulesTest] SuperBounce 는 다음 튕김만 두 배로 높이고, Heavy 는 시간 동안 배율을 바꾼다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, ItemEffectsApply )
{
    _settings._pickupRadius = 100.0f;
    SW_REQUIRE_TRUE( _spawnTable.loadFromDetachedText( R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="spring"/></PartyItems>)", "PartyArenaTest" ) );
    SW_REQUIRE_TRUE( open() );
    step();
    SW_EXPECT_EQUAL( SW_TRUE, body( 0 )._bSuperBounce );
    SW_REQUIRE_TRUE( bounceOnce( 0, false ) );
    SW_EXPECT_NEAR( MathUtil::sqrt( 2.0f * 30.0f * 4.0f ), body( 0 )._velocity._y, kPartyTolerance );
    SW_EXPECT_EQUAL( SW_FALSE, body( 0 )._bSuperBounce );

    PartyItemSpawner heavyItems;
    SW_REQUIRE_TRUE( heavyItems.loadFromDetachedText( R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="anvil"/></PartyItems>)", "PartyArenaTest" ) );
    TrampolineArena heavy;
    SW_REQUIRE_TRUE( heavy.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &heavyItems ) );
    heavy.start();
    TrampolineArenaTestAccess::step( heavy );
    SW_EXPECT_NEAR( 0.5f, heavy.findPlayer( 0 )->_knockbackTaken, kPartyTolerance );
    SW_EXPECT_NEAR( 2.0f, heavy.findPlayer( 0 )->_knockbackDealt, kPartyTolerance );
    for ( int32 index = 0; index < 7; ++index )
    {
        TrampolineArenaTestAccess::step( heavy );
    }
    SW_EXPECT_NEAR( 1.0f, heavy.findPlayer( 0 )->_knockbackTaken, kPartyTolerance );
    SW_EXPECT_NEAR( 1.0f, heavy.findPlayer( 0 )->_knockbackDealt, kPartyTolerance );
}

/**
 * @brief [PartyArenaRulesTest] 준 아이템은 주운 것과 같은 효과 · 알림을 내고, 옮긴 몸은 멈춘 공중의 몸이다. 없는 아이템 · 없는 사람 · 떨어진 사람은 거절한다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, GivenItemsAndPlacedPlayers )
{
    SW_REQUIRE_TRUE( open() );
    SW_EXPECT_FALSE( _arena.giveItem( 0, hashed_string( "potion" ) ) );
    SW_EXPECT_FALSE( _arena.giveItem( 7, hashed_string( "shield" ) ) );
    SW_EXPECT_TRUE( _arena.giveItem( 0, hashed_string( "shield" ) ) );
    SW_EXPECT_EQUAL( SW_TRUE, body( 0 )._bShield );
    SW_EXPECT_EQUAL( 1, countEvents( TrampolineEvent::Type::ItemPicked, 0 ) );

    step( 5 );
    SW_EXPECT_TRUE( _arena.placePlayer( 0, float3{ 5.0f, 1.0f, 0.0f } ) );
    SW_EXPECT_NEAR( 0.0f, body( 0 )._velocity._y, kPartyTolerance );
    SW_EXPECT_EQUAL( SW_TRUE, body( 0 )._bShield ); // 효과는 그대로다
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Falling ) );
    SW_EXPECT_FALSE( _arena.placePlayer( 0, float3{} ) );
    SW_EXPECT_FALSE( _arena.giveItem( 0, hashed_string( "shield" ) ) );
}

/**
 * @brief [PartyArenaRulesTest] 수치가 빠졌거나 범위 밖인 Heavy 와 모르는 효과는 오류로 알리고 효과를 내지 않는다. 결함: 시간 0 이하면 배율이 부활까지 남았고, 모르는 효과는 말없이 사라졌다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, BrokenItemsAreReported )
{
    SW_EXPECT_LOG( "TrampolineArena.ItemHeavyNeedsDuration" );
    SW_EXPECT_LOG( "TrampolineArena.ItemUnknownEffect" );
    _settings._pickupRadius    = 100.0f;
    const utf8* const arrXML[] = {
        R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="heavy_short"/></PartyItems>)",
        R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="heavy_negative_time"/></PartyItems>)",
        R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="heavy_negative_taken"/></PartyItems>)",
        R"(<PartyItems minInterval="0" maxInterval="1000" lifetime="0" height="0" maxActive="1"><Spawn item="mystery"/></PartyItems>)",
    };
    for ( const utf8* const pXML : arrXML )
    {
        PartyItemSpawner spawnTable;
        SW_REQUIRE_TRUE( spawnTable.loadFromDetachedText( pXML, "PartyArenaTest" ) );
        TrampolineArena arena;
        SW_REQUIRE_TRUE( arena.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &spawnTable ) );
        arena.start();
        TrampolineArenaTestAccess::step( arena );
        SW_EXPECT_NEAR( 1.0f, arena.findPlayer( 0 )->_knockbackTaken, kPartyTolerance );
        SW_EXPECT_FALSE( arena.findPlayer( 0 )->_heavyTimer.isActive() );
    }
}

/**
 * @brief [PartyArenaRulesTest] 상태 왕복은 몸 · 아이템 · 경기 · 시각을 이어 같은 바이트를 낸다. 다른 인원 · 잘린 바이트는 거절한다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, StateRoundTripContinuesIdentically )
{
    SW_REQUIRE_TRUE( _spawnTable.loadFromDetachedText( R"(<PartyItems minInterval="0" maxInterval="0.1" lifetime="0" height="50" maxActive="2"><Spawn item="spring"/></PartyItems>)", "PartyArenaTest" ) );
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( dashIntoOther() );
    step( 5 );
    SW_REQUIRE_NOT_NULL( _arena.findItemSpawner() );
    SW_EXPECT_FALSE( _arena.findItemSpawner()->getInstances().empty() );

    const vector<uint8> listSaved = StateBytesTestUtil::computeStateBytes( _arena );
    TrampolineArena     restored;
    SW_REQUIRE_TRUE( restored.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    Archive reading( listSaved.data(), listSaved.size() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( restored ) == listSaved );

    for ( int32 index = 0; index < 60; ++index )
    {
        TrampolineArenaTestAccess::step( restored );
    }
    step( 60 );
    SW_EXPECT_TRUE( StateBytesTestUtil::computeStateBytes( restored ) == StateBytesTestUtil::computeStateBytes( _arena ) );

    TrampolineArena three;
    SW_REQUIRE_TRUE( three.initialize( _settings, 3, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
    Archive threeReading( listSaved.data(), listSaved.size() );
    SW_EXPECT_FALSE( three.readState( threeReading ) );
    SW_EXPECT_EQUAL( 3, three.getPlayerCount() );

    Archive cut( listSaved.data(), listSaved.size() / 2 );
    SW_EXPECT_FALSE( restored.readState( cut ) );
    SW_EXPECT_TRUE( getStepCount( _arena ) == getStepCount( restored ) );
}

/**
 * @brief [PartyArenaRulesTest] 꾸민 바이트: 콤보 · 때린 사람 · 상태 · 깃발 · 배율 · 걸음이 범위 밖이거나 NaN 이면 거절한다. 결함: 최대를 넘는 콤보 · 음수 배율 · 음수 시각을 받았다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, CraftedBytesAreRefused )
{
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( readInFreshArena( StateBytesTestUtil::computeStateBytes( _arena ) ) );
    const size_t head = computeFirstPlayer();
    SW_EXPECT_FALSE( readPatched<int32>( head + kPartyFieldCombo, -1 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kPartyFieldCombo, _settings._maxCombo + 1 ) );
    SW_EXPECT_TRUE( readPatched<int32>( head + kPartyFieldCombo, _settings._maxCombo ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kPartyFieldLastHitter, 2 ) );
    SW_EXPECT_FALSE( readPatched<int32>( head + kPartyFieldLastHitter, -2 ) );
    SW_EXPECT_FALSE( readPatched<uint8>( head + kPartyFieldState, 4 ) );
    SW_EXPECT_FALSE( readPatched<uint8>( head + kPartyFieldFlag, 2 ) );
    SW_EXPECT_FALSE( readPatched<uint8>( head + kPartyFieldInputFlag, 2 ) );
    SW_EXPECT_FALSE( readPatched<float32>( head + kPartyFieldTaken, -1.0f ) );
    SW_EXPECT_FALSE( readPatched<float32>( head + kPartyFieldDealt, -1.0f ) );
    SW_EXPECT_FALSE( readPatched<float32>( head + kPartyFieldPosition, std::numeric_limits<float32>::quiet_NaN() ) );
    SW_EXPECT_FALSE( readPatched<uint64>( head + kPartyFieldLandStep, std::numeric_limits<uint64>::max() ) ); // 판 걸음보다 뒤에 닿은 걸음
}

/**
 * @brief [PartyArenaRulesTest] 진행 중에 몸은 탈락인데 경기는 살아 있으면 거절한다. 결함: 받으면 그 몸은 오지 않을 부활을 기다렸다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, CraftedRespawnStateMustMatchTheMatch )
{
    SW_REQUIRE_TRUE( open() );
    SW_EXPECT_FALSE( readPatched<uint8>( computeFirstPlayer() + kPartyFieldState, static_cast<uint8>( TrampolinePlayerState::Respawning ) ) );

    SW_REQUIRE_TRUE( dashIntoOther() );
    SW_REQUIRE_TRUE( stepUntilEvent( TrampolineEvent::Type::RingOut, 1 ) );
    const size_t second = computeFirstPlayer() + kPartyNoStepPlayer;                                                      // 0 번은 누르지도 맞지도 않았다
    SW_EXPECT_FALSE( readPatched<uint8>( second + kPartyFieldState, static_cast<uint8>( TrampolinePlayerState::Air ) ) ); // 경기는 탈락인데 몸은 공중이다
}

/**
 * @brief [PartyArenaTest] 첫 아이템은 최소 간격 뒤에 원판 안에 놓이고, 수는 상한을 넘지 않으며, 수명이 지나면 치운다. 같은 시드면 같은 위치다
 */
SW_TEST_CASE( PartyArenaTest, SpawnerPlacesCapsAndExpires )
{
    PartyItemSpawner catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kPartySpawnXML, "PartyArenaTest" ) );
    PartyItemSpawnState spawner{ catalog, float3{}, kPartySpawnRadius, 7u };
    PartyItemSpawnState twin{ catalog, float3{}, kPartySpawnRadius, 7u };

    spawner.update( GameSeconds{ 0.5f } );
    spawner.update( GameSeconds{ 0.0f } ); // 시간이 흐르지 않는다
    spawner.update( GameSeconds{ -1.0f } );
    SW_EXPECT_TRUE( spawner.getInstances().empty() );
    SW_EXPECT_NEAR( 0.5f, PartyArenaTestUtil::readSpawnTimer( spawner ), kPartyTolerance );
    spawner.update( GameSeconds{ 0.5f } );
    SW_REQUIRE_EQUAL( size_t( 1 ), spawner.getInstances().size() );
    const PartyItemSpawnState::Instance& first = spawner.getInstances()[0];
    SW_EXPECT_EQUAL( 1u, first._spawnID );
    SW_EXPECT_NEAR( 1.5f, first._position._y, kPartyTolerance );
    SW_EXPECT_TRUE( first._position._x * first._position._x + first._position._z * first._position._z <= kPartySpawnRadius * kPartySpawnRadius + kPartyTolerance );

    twin.update( GameSeconds{ 1.0f } );
    SW_REQUIRE_EQUAL( size_t( 1 ), twin.getInstances().size() );
    SW_EXPECT_NEAR( first._position._x, twin.getInstances()[0]._position._x, kPartyTolerance );
    SW_EXPECT_NEAR( first._position._z, twin.getInstances()[0]._position._z, kPartyTolerance );

    size_t most = 0;
    for ( int32 index = 0; index < 20; ++index )
    {
        spawner.update( GameSeconds{ 0.5f } );
        most = spawner.getInstances().size() > most ? spawner.getInstances().size() : most;
    }
    SW_EXPECT_EQUAL( size_t( 2 ), most );
    vector<PartyItemEvent> listEvent;
    spawner.pollEvents( listEvent );
    SW_EXPECT_TRUE( PartyArenaTestUtil::countEvents( listEvent, PartyItemEvent::Type::Expired ) > 0 );
    SW_EXPECT_TRUE( PartyArenaTestUtil::countEvents( listEvent, PartyItemEvent::Type::Spawned ) > 2 );
}

/**
 * @brief [PartyArenaTest] 가중치 0 은 고르지 않는다. 수명 0 은 치우지 않는다
 */
SW_TEST_CASE( PartyArenaTest, SpawnerRespectsWeights )
{
    PartyItemSpawner weightlessItems;
    SW_REQUIRE_TRUE( weightlessItems.loadFromDetachedText( R"(<PartyItems minInterval="1" maxInterval="1" lifetime="0" maxActive="20"><Spawn item="zero" weight="0"/></PartyItems>)", "PartyArenaTest" ) );
    PartyItemSpawnState weightless{ weightlessItems, float3{}, kPartySpawnRadius, 7u };
    weightless.update( GameSeconds{ 1.0f } );
    SW_EXPECT_TRUE( weightless.getInstances().empty() );

    PartyItemSpawner weightedItems;
    SW_REQUIRE_TRUE( weightedItems.loadFromDetachedText( R"(<PartyItems minInterval="1" maxInterval="1" lifetime="0" maxActive="20"><Spawn item="zero" weight="0"/><Spawn item="some" weight="1"/></PartyItems>)",
                                                         "PartyArenaTest" ) );
    PartyItemSpawnState weighted{ weightedItems, float3{}, kPartySpawnRadius, 7u };
    for ( int32 index = 0; index < 10; ++index )
    {
        weighted.update( GameSeconds{ 1.0f } );
    }
    SW_EXPECT_EQUAL( size_t( 10 ), weighted.getInstances().size() );
    for ( const PartyItemSpawnState::Instance& instance : weighted.getInstances() )
    {
        SW_EXPECT_TRUE( instance._itemID == hashed_string( "some" ) );
    }
}

/**
 * @brief [PartyArenaTest] 줍기는 반지름 안의 가장 가까운 것을 가져가고, 없으면 false 다
 */
SW_TEST_CASE( PartyArenaTest, SpawnerPicksUpTheNearest )
{
    PartyItemSpawner catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kPartySpawnXML, "PartyArenaTest" ) );
    PartyItemSpawnState spawner{ catalog, float3{}, kPartySpawnRadius, 7u };
    spawner.update( GameSeconds{ 1.0f } );
    spawner.update( GameSeconds{ 1.0f } );
    SW_REQUIRE_EQUAL( size_t( 2 ), spawner.getInstances().size() );
    const float3 second = spawner.getInstances()[1]._position;

    PartyItemSpawnState::Instance item;
    SW_EXPECT_FALSE( spawner.tryPickUp( second + float3{ 100.0f, 0.0f, 0.0f }, 1.0f, item ) );
    SW_REQUIRE_TRUE( spawner.tryPickUp( second, 0.5f, item ) );
    SW_EXPECT_EQUAL( 2u, item._spawnID );
    SW_REQUIRE_EQUAL( size_t( 1 ), spawner.getInstances().size() );
    SW_EXPECT_EQUAL( 1u, spawner.getInstances()[0]._spawnID );

    vector<PartyItemEvent> listEvent;
    spawner.pollEvents( listEvent ); // 줍기는 알리지 않는다 — 놓인 알림 둘뿐이고 저마다 놓인 자리를 든다
    SW_REQUIRE_EQUAL( size_t( 2 ), listEvent.size() );
    SW_REQUIRE_EQUAL( 2, PartyArenaTestUtil::countEvents( listEvent, PartyItemEvent::Type::Spawned ) );
    SW_EXPECT_NEAR( 0.0f, float3::getDistance( second, listEvent[1]._position ), kPartyTolerance );
}

/**
 * @brief [PartyArenaTest] 스포너 상태 왕복은 난수 · 타이머 · 번호를 이어 같은 곳에 같은 번호로 놓는다
 */
SW_TEST_CASE( PartyArenaTest, SpawnerStateRoundTrips )
{
    PartyItemSpawner catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<PartyItems minInterval="1" maxInterval="1" lifetime="0" height="1.5" maxActive="2"><Spawn item="a"/></PartyItems>)", "PartyArenaTest" ) );
    PartyItemSpawnState source{ catalog, float3{}, kPartySpawnRadius, 7u };
    source.update( GameSeconds{ 1.25f } );
    Archive written;
    source.writeState( written );

    PartyItemSpawnState restored{ catalog, float3{}, kPartySpawnRadius, 99u };
    Archive             reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( restored.readState( reading ) );
    SW_EXPECT_NEAR( PartyArenaTestUtil::readSpawnTimer( source ), PartyArenaTestUtil::readSpawnTimer( restored ), 0.0f );

    source.update( GameSeconds{ 1.0f } );
    restored.update( GameSeconds{ 1.0f } );
    SW_REQUIRE_EQUAL( size_t( 2 ), source.getInstances().size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), restored.getInstances().size() );
    SW_EXPECT_EQUAL( 2u, restored.getInstances()[1]._spawnID );
    SW_EXPECT_NEAR( source.getInstances()[1]._position._x, restored.getInstances()[1]._position._x, 0.0f );
    SW_EXPECT_NEAR( source.getInstances()[1]._position._z, restored.getInstances()[1]._position._z, 0.0f );
}

/**
 * @brief [PartyArenaTest] 꾸민 스포너 바이트: 모르는 id, 음수 나이, 감독이 모르는 번호, 감독과 다른 수, 상한을 넘는 수, 잘린 바이트는 거절하고 상태를 바꾸지 않는다.
 *        결함: id 만 보고 나머지를 받았다. 감독과 어긋난 목록을 받으면 줍기 · 만료가 자리를 돌려주지 못한다
 */
SW_TEST_CASE( PartyArenaTest, SpawnerRefusesCraftedState )
{
    PartyItemSpawner catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( kPartySpawnXML, "PartyArenaTest" ) );
    PartyItemSpawnState spawner{ catalog, float3{}, kPartySpawnRadius, 7u };
    spawner.update( GameSeconds{ 1.0f } );
    spawner.update( GameSeconds{ 1.0f } );
    SW_REQUIRE_EQUAL( size_t( 2 ), spawner.getInstances().size() ); // 감독은 1, 2 번이 살아 있다고 안다
    using Util                   = PartyArenaTestUtil;
    const vector<uint8> listTail = Util::takeTailAfterInstances( spawner );
    SW_EXPECT_FALSE( Util::readFixture( spawner, listTail, "ghost", 0.0f, 1, 2 ) );
    SW_EXPECT_FALSE( Util::readFixture( spawner, listTail, "a", -1.0f, 1, 2 ) );
    SW_EXPECT_FALSE( Util::readFixture( spawner, listTail, "a", 0.0f, 0, 2 ) );
    SW_EXPECT_FALSE( Util::readFixture( spawner, listTail, "a", 0.0f, 2, 2 ) ); // 3 번은 감독이 모른다
    SW_EXPECT_FALSE( Util::readFixture( spawner, listTail, "a", 0.0f, 1, 1 ) ); // 감독은 둘이다
    SW_EXPECT_FALSE( Util::readFixture( spawner, listTail, "a", 0.0f, 1, 3 ) ); // 상한은 둘이다
    SW_EXPECT_NEAR( 1.0f, spawner.getInstances()[0]._age, kPartyTolerance );
    SW_EXPECT_TRUE( Util::readFixture( spawner, listTail, "a", 0.5f, 1, 2 ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), spawner.getInstances().size() );
    SW_EXPECT_NEAR( 0.5f, spawner.getInstances()[0]._age, kPartyTolerance );

    Archive written;
    spawner.writeState( written );
    Archive cut( written.getData(), written.getSize() - 1 );
    SW_EXPECT_FALSE( spawner.readState( cut ) );
    SW_EXPECT_EQUAL( size_t( 2 ), spawner.getInstances().size() );
}

/**
 * @brief [PartyArenaTest] 스포너 XML: 규칙과 나오는 아이템 · 가중치를 읽는다. 겹친 아이템 · 범위 밖 가중치 · 모르는 원소(옛 `<Item>` 줄 포함)가 하나라도 있거나 루트가 틀리면 파일째 거절한다.
 *        결함: 겹친 id 가 덮어썼고 틀린 루트에도 성공했다
 */
SW_TEST_CASE( PartyArenaTest, SpawnerReadsXML )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "PartyItemSpawner.DuplicateSpawn" );
    SW_EXPECT_LOG( "XMLCatalog.NoEntries" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    PartyItemSpawner spawner;
    SW_REQUIRE_TRUE( spawner.loadFromDetachedText( R"(<PartyItems minInterval="2" maxInterval="3" lifetime="4" height="6" maxActive="7">
  <Spawn item="anvil" weight="2"/>
  <Spawn item="spring" weight="1"/>
</PartyItems>)",
                                                   "PartyArenaTest" ) );
    SW_EXPECT_TRUE( spawner.getSettings()._minInterval == Duration::fromSeconds( 2 ) );
    SW_EXPECT_EQUAL( 7, spawner.getSettings()._maxActive );
    SW_REQUIRE_EQUAL( size_t( 2 ), spawner.getEntries().size() );
    SW_EXPECT_TRUE( spawner.hasItem( hashed_string( "anvil" ) ) );
    SW_EXPECT_NEAR( 2.0f, spawner.getEntries()[0]._weight, kPartyTolerance );

    // 틀린 줄마다 까닭을 알리고 파일째 거절한다. 실패한 읽기는 앞 내용(규칙 · 아이템)을 그대로 둔다
    SW_EXPECT_FALSE( spawner.loadFromDetachedText( R"(<PartyItems minInterval="1" maxInterval="3" maxActive="9">
  <Spawn item="anvil" weight="2"/>
  <Spawn item="anvil" weight="9"/>
  <Spawn item="bad" weight="-1"/>
  <Item id="spring" effect="SuperBounce"/>
  <Thing id="x"/>
</PartyItems>)",
                                                   "PartyArenaTest" ) );
    SW_EXPECT_EQUAL( 7, spawner.getSettings()._maxActive );
    SW_EXPECT_EQUAL( size_t( 2 ), spawner.getEntries().size() );
    SW_EXPECT_TRUE( spawner.hasItem( hashed_string( "spring" ) ) );
    SW_EXPECT_FALSE( spawner.hasItem( hashed_string( "bad" ) ) );

    PartyItemSpawner none;
    SW_EXPECT_FALSE( none.loadFromDetachedText( R"(<PartyItems/>)", "PartyArenaTest" ) );

    PartyItemSpawner brokenRoot;
    SW_EXPECT_FALSE( brokenRoot.loadFromDetachedText( R"(<PartyItems maxActive="0"><Spawn item="a"/></PartyItems>)", "PartyArenaTest" ) );
    SW_EXPECT_FALSE( brokenRoot.hasItem( hashed_string( "a" ) ) );
}

/**
 * @brief [PartyArenaRulesTest] 나오는 아이템은 공통 아이템 카탈로그의 `PartyItem` 조각이어야 무대가 열린다. 조각 없는 아이템 · 없는 아이템 · 카탈로그 없음은 오류로 거절한다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, SpawnItemsNeedTheirFragment )
{
    SW_EXPECT_LOG( "TrampolineArena.ItemNotPartyItem" );
    PartyItemSpawner plainItems;
    SW_REQUIRE_TRUE( plainItems.loadFromDetachedText( R"(<PartyItems maxActive="1"><Spawn item="potion"/></PartyItems>)", "PartyArenaTest" ) );
    TrampolineArena plain;
    SW_EXPECT_FALSE( plain.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &plainItems ) );
    PartyItemSpawner unknownItems;
    SW_REQUIRE_TRUE( unknownItems.loadFromDetachedText( R"(<PartyItems maxActive="1"><Spawn item="ghost"/></PartyItems>)", "PartyArenaTest" ) );
    TrampolineArena unknown;
    SW_EXPECT_FALSE( unknown.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &unknownItems ) );
    SW_REQUIRE_TRUE( _spawnTable.loadFromDetachedText( kPartyShieldXML, "PartyArenaTest" ) );
    SW_EXPECT_FALSE( _arena.initialize( _settings, 2, Duration::zero(), 0, 5u, nullptr, &_spawnTable ) );
    SW_EXPECT_TRUE( _arena.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );
}

/**
 * @brief [PartyArenaTest] 라운드 순위대로 점수가 쌓이고 먼저 목표에 닿은 사람이 우승한다. 라운드 목록은 돌고, 끝나면 결과를 받지 않는다
 */
SW_TEST_CASE( PartyArenaTest, SeriesRanksRoundsAndFindsAWinner )
{
    const PartyRoundSeries empty;
    PartyRoundSeries       catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<PartySeries><Round id="a"/><Round id="b"/></PartySeries>)", "PartyArenaTest" ) );
    static_assert( std::is_default_constructible<PartySeriesState>::value == false, "카탈로그 없는 시리즈가 형식으로 없어야 한다" );
    SW_EXPECT_FALSE( PartySeriesState::make( empty, 3 ).has_value() ); // 라운드가 없다
    SW_EXPECT_FALSE( PartySeriesState::make( catalog, 1 ).has_value() );
    optional<PartySeriesState> opened = PartySeriesState::make( catalog, 3 );
    SW_REQUIRE_TRUE( opened.has_value() );
    PartySeriesState& series = *opened;
    SW_EXPECT_EQUAL( 3, series.getPlayerCount() );
    SW_EXPECT_TRUE( series.getCurrentRound()._id == hashed_string( "a" ) );

    SW_EXPECT_FALSE( series.reportRound( { 1, 2 } ) ); // 사람 수가 다르다
    SW_REQUIRE_TRUE( series.reportRound( { 10, 5, 1 } ) );
    SW_EXPECT_EQUAL( 3, series.getTotal( 0 ) );
    SW_EXPECT_EQUAL( 2, series.getTotal( 1 ) );
    SW_EXPECT_EQUAL( 1, series.getTotal( 2 ) );
    SW_EXPECT_EQUAL( 1, series.getRoundNumber() );
    SW_EXPECT_TRUE( series.getCurrentRound()._id == hashed_string( "b" ) );

    vector<PartySeriesEvent> listEvent;
    series.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 2, PartyArenaTestUtil::countEvents( listEvent, PartySeriesEvent::Type::RoundStarted ) );
    SW_EXPECT_EQUAL( 3, PartyArenaTestUtil::countEvents( listEvent, PartySeriesEvent::Type::RoundRanked ) );
    for ( const PartySeriesEvent& event : listEvent )
    {
        if ( event._type != PartySeriesEvent::Type::RoundRanked )
            continue;
        SW_EXPECT_TRUE( event._roundID == hashed_string( "a" ) ); // 끝난 라운드의 id
        SW_EXPECT_EQUAL( event._player.value() + 1, event._value );
        SW_EXPECT_EQUAL( 3 - event._player.value(), event._points );
    }

    SW_REQUIRE_TRUE( series.reportRound( { 10, 5, 1 } ) );
    SW_EXPECT_TRUE( series.isFinished() );
    SW_EXPECT_EQUAL( 0, series.getWinner() );
    listEvent.clear();
    series.pollEvents( listEvent );
    SW_EXPECT_EQUAL( 3, PartyArenaTestUtil::countEvents( listEvent, PartySeriesEvent::Type::RoundRanked ) ); // 마지막 라운드의 순위뿐이다 — 우승은 상태가 말한다
    SW_EXPECT_EQUAL( size_t( 3 ), listEvent.size() );
    SW_EXPECT_FALSE( series.reportRound( { 10, 5, 1 } ) );
}

/**
 * @brief [PartyArenaTest] 같은 점수는 같은 순위이고, 함께 닿아 총점까지 같으면 서든 데스로 이어 간다. 목록보다 낮은 순위는 0 점이고 라운드 목록은 처음으로 돈다
 */
SW_TEST_CASE( PartyArenaTest, SeriesTiesGoToSuddenDeath )
{
    PartyRoundSeries catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<PartySeries><Round id="only"/></PartySeries>)", "PartyArenaTest" ) );
    optional<PartySeriesState> opened = PartySeriesState::make( catalog, 3 );
    SW_REQUIRE_TRUE( opened.has_value() );
    PartySeriesState& series = *opened;
    SW_REQUIRE_TRUE( series.reportRound( { 5, 5, 1 } ) );
    SW_EXPECT_EQUAL( 3, series.getTotal( 0 ) );
    SW_EXPECT_EQUAL( 3, series.getTotal( 1 ) );
    SW_EXPECT_EQUAL( 1, series.getTotal( 2 ) ); // 3 위
    SW_REQUIRE_TRUE( series.reportRound( { 5, 5, 1 } ) );
    SW_EXPECT_FALSE( series.isFinished() );
    SW_EXPECT_EQUAL( -1, series.getWinner() );
    SW_EXPECT_TRUE( series.getCurrentRound()._id == hashed_string( "only" ) );
    SW_REQUIRE_TRUE( series.reportRound( { 1, 9, 1 } ) );
    SW_EXPECT_TRUE( series.isFinished() );
    SW_EXPECT_EQUAL( 1, series.getWinner() );

    // 순위 점수 · 우승 점수는 카탈로그가 정한다(0 인 우승 점수는 카탈로그 읽기가 거절한다 — SeriesLoadsXMLAllOrNothing)
    PartyRoundSeries customCatalog;
    SW_REQUIRE_TRUE( customCatalog.loadFromDetachedText( R"(<PartySeries winScore="2" placementPoints="1"><Round id="only"/></PartySeries>)", "PartyArenaTest" ) );
    optional<PartySeriesState> customOpened = PartySeriesState::make( customCatalog, 2 );
    SW_REQUIRE_TRUE( customOpened.has_value() );
    PartySeriesState& custom = *customOpened;
    SW_EXPECT_EQUAL( 2, custom.getWinScore() );
    SW_REQUIRE_TRUE( custom.reportRound( { 9, 1 } ) );
    SW_EXPECT_EQUAL( 1, custom.getTotal( 0 ) );
    SW_EXPECT_EQUAL( 0, custom.getTotal( 1 ) );
}

/**
 * @brief [PartyArenaTest] 시리즈 XML 은 끝까지 읽혀야 옮겨진다. 결함: 깨진 순위 점수 앞의 우승 점수가 바뀐 채 실패했고, 다시 읽으면 라운드가 뒤에 덧붙었다
 */
SW_TEST_CASE( PartyArenaTest, SeriesLoadsXMLAllOrNothing )
{
    SW_EXPECT_LOG( "XMLCatalog.NoEntries" );
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    PartyRoundSeries series;
    SW_REQUIRE_TRUE( series.loadFromDetachedText( R"(<PartySeries winScore="9" placementPoints="4,2"><Round id="a" timeLimit="60" scoreLimit="5"/><Round id="b"/></PartySeries>)", "PartyArenaTest" ) );
    SW_EXPECT_EQUAL( 9, series.getWinScore() );
    SW_REQUIRE_EQUAL( size_t( 2 ), series.getSettings()._listPlacementPoint.size() );
    SW_EXPECT_EQUAL( 4, series.getSettings()._listPlacementPoint[0] );
    SW_REQUIRE_EQUAL( size_t( 2 ), series.getRounds().size() );
    SW_EXPECT_TRUE( series.getRounds()[0]._timeLimit == Duration::fromSeconds( 60 ) );
    SW_EXPECT_EQUAL( 5, series.getRounds()[0]._scoreLimit );

    // 틀린 라운드 하나 · 모르는 원소 하나도 파일째 거절한다(맞는 라운드 c 도 들어가지 않는다)
    SW_EXPECT_FALSE( series.loadFromDetachedText( R"(<PartySeries winScore="3"><Round id="c"/><Round id="bad" timeLimit="-1"/><Thing/></PartySeries>)", "PartyArenaTest" ) );
    SW_EXPECT_FALSE( series.loadFromDetachedText( R"(<PartySeries winScore="abc"><Round id="c"/></PartySeries>)", "PartyArenaTest" ) );
    SW_EXPECT_FALSE( series.loadFromDetachedText( R"(<PartySeries winScore="0"><Round id="c"/></PartySeries>)", "PartyArenaTest" ) );
    SW_EXPECT_FALSE( series.loadFromDetachedText( R"(<PartySeries winScore="3" placementPoints="1,x"><Round id="c"/></PartySeries>)", "PartyArenaTest" ) );
    SW_EXPECT_FALSE( series.loadFromDetachedText( R"(<PartySeries winScore="3" placementPoints="7"/>)", "PartyArenaTest" ) );
    SW_EXPECT_EQUAL( 9, series.getWinScore() );
    SW_EXPECT_EQUAL( 4, series.getSettings()._listPlacementPoint[0] );
    SW_EXPECT_EQUAL( size_t( 2 ), series.getRounds().size() );

    SW_REQUIRE_TRUE( series.loadFromDetachedText( R"(<PartySeries><Round id="c"/></PartySeries>)", "PartyArenaTest" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), series.getRounds().size() ); // 덧붙지 않는다
    SW_EXPECT_TRUE( series.getRounds()[0]._id == hashed_string( "c" ) );
    SW_EXPECT_EQUAL( 5, series.getWinScore() ); // 적지 않은 칸은 기본 설정이다(공유 캐시가 새 판을 읽을 때와 같다)
}

/**
 * @brief [PartyArenaRulesTest] 결정성: 같은 입력이면 튕김 · 돌진 · 내려찍기 · 링 아웃 · 아이템(시드 난수)이 같은 바이트를 내고, 중간 저장에서 이어도 같다
 */
SW_TEST_CASE_F( PartyArenaRulesTest, ArenaDeterminism )
{
    _settings._pickupRadius = 1.5f;
    SW_REQUIRE_TRUE( _spawnTable.loadFromDetachedText(
        R"(<PartyItems minInterval="0.2" maxInterval="0.6" lifetime="2" height="0" maxActive="2"><Spawn item="spring" weight="2"/><Spawn item="anvil"/></PartyItems>)", "PartyArenaTest" ) );
    const auto setup = [this]( TrampolineArena& arena ) -> bool
    {
        if ( arena.initialize( _settings, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) == false )
            return false;
        arena.start();
        return true;
    };
    const auto step = []( TrampolineArena& arena, int32 stepIndex )
    {
        const float32 side = ( stepIndex / 20 ) % 2 == 0 ? 1.0f : -1.0f;
        for ( int32 player = 0; player < 2; ++player )
        {
            TrampolineInput input;
            input._moveX          = player == 0 ? side : -side;
            input._moveZ          = ( stepIndex / 13 ) % 2 == 0 ? 0.5f : -0.5f;
            input._bJumpPressed   = stepIndex % 7 == player ? SW_TRUE : SW_FALSE;
            input._bAttackPressed = stepIndex % 11 == 3 + player ? SW_TRUE : SW_FALSE;
            input._bPoundPressed  = stepIndex % 29 == 13 + player ? SW_TRUE : SW_FALSE;
            arena.setInput( player, input );
        }
        TrampolineArenaTestAccess::step( arena );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<TrampolineArena>( setup, step, 240 ) );
}

/** @brief [PartyArenaRulesTest] 튕김 판정 창은 설정 칸이다 — Good 창이 Perfect 창보다 좁은 설정은 거절하고, Perfect 창을 넓히면 같은 누름의 등급이 오른다 */
SW_TEST_CASE_F( PartyArenaRulesTest, BounceWindowsComeFromTheSettings )
{
    SW_EXPECT_LOG( "TrampolineArena.TrampolineArenaRefusedWindows" );
    TrampolineRules inverted = _settings;
    inverted._perfectWindow  = Duration::fromSeconds( 0.2 );
    inverted._goodWindow     = Duration::fromSeconds( 0.1 );
    SW_EXPECT_FALSE( _arena.initialize( inverted, 2, Duration::zero(), 0, 5u, &_items, &_spawnTable ) );

    // 닿은 뒤 0.08 초에 누른 튕김은 기본 창(±0.05)에서 Good 이다(BounceTimingRaisesAndBreaksCombo). Perfect 창을 0.09 로 넓히면 같은 누름이 Perfect 다.
    _settings._perfectWindow = Duration::fromSeconds( 0.09 );
    _settings._goodWindow    = Duration::fromSeconds( 0.1 );
    SW_REQUIRE_TRUE( open() );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Contact ) );
    step( 3 );
    pressJump( 0 );
    SW_REQUIRE_TRUE( stepUntilState( 0, TrampolinePlayerState::Air ) );
    SW_EXPECT_TRUE( findLastEvent( TrampolineEvent::Type::Bounced, 0 )._grade == hashed_string( "Perfect" ) );
}

SW_TEST_FILE_END()
