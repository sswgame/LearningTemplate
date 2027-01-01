#include "pch.h"

#include "Core/Math/MathUtil.h"

#define SW_TEST_INTERNAL // 형식 왕복 도우미(`FormatRoundTripTestUtil`)가 엔진 서비스(`TypeRegistry`)를 직접 쓴다

#include "Engine/Data/Serialization/Serializer/Archive.h"

#include "Game/Framework/Kits/Genre/Action/Fighting/FightingMatch.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Data/Serialization/FormatRoundTripTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestFightingMatch )

// 3D 격투 키트의 규칙: 프레임 판정 · 가드 높이 · 상쇄 · 잡기와 풀기 · 라운드 · 레이지 · 히트 · 자세 · 횡이동 · 저글 · 벽꽝 · 선입력 · 롤백과 세이브 상태 · 캐릭터 카탈로그.
// 기본은 꺼진 규칙: 평면 2D(횡이동 없음 · 위 방향 점프) · 공중 점프와 공중 대시 · 실드 · 연쇄 제한 · 투사체 · 훈련.
// 결함: 같은 프레임에 닿으면 0 번만 맞혔다(맞으면 기술이 끊겨 뒤쪽 적용이 지금 기술을 찾지 못했다) · 잡기끼리 닿으면 0 번이 늘 잡았다 · 자세 시간 설정 0 이면 저장이 범위 밖으로 멈췄다 ·
// 정의의 최대를 넘는 체력을 읽었다 · 카탈로그의 겹친 캐릭터 id 가 앞 정의를 말없이 덮어썼다. 키트 Game_Fighting(nogpu).

using namespace sw;

namespace
{
    /** @struct FightingMatchTestAccess @brief `FightingMatch` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FightingMatchTestAccess
    {
        static constexpr const utf8* kIsNearWall = "isNearWall";
        static constexpr const utf8* kDecodeInput = "decodeInput";

        static bool       isNearWall( const FightingMatch& self, int32 player ) { return test::ReflectedMethod<bool( int32 )>::call( self, kIsNearWall, player ); }
        static InputFrame decodeInput( uint8 byte ) { return test::ReflectedMethod<InputFrame( uint8 )>::callStatic<FightingMatch>( kDecodeInput, byte ); }
    };

    /** @struct FighterCatalogTestAccess @brief `FighterCatalog` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct FighterCatalogTestAccess
    {
        static constexpr const utf8* kAddFighter = "addFighter";

        static expected<int32> addFighter( FighterCatalog& self, const FighterDef& fighter ) { return test::ReflectedMethod<expected<int32>( const FighterDef& )>::call( self, kAddFighter, fighter ); }
    };

    /** @brief 지난 라운드의 결과입니다. 0, 1, `kDraw` 중 하나이고 아직 없으면 −1입니다(`_lastRoundWinner` 는 `PROPERTY` 칸). */
    int32 getLastRoundWinner( const FightingMatch& match ) { return test::ReflectedFieldRead::read<int32>( match, "_lastRoundWinner" ); }

    /** @brief 지금까지 지난 프레임 수입니다(`_frame` 은 `PROPERTY` 칸). */
    int32 getFrame( const FightingMatch& match ) { return test::ReflectedFieldRead::read<int32>( match, "_frame" ); }

    // 게이지 · 스타일: 하단(low)과 중단(jab, 선 상대는 막는다)이 게이지를 채우고 1+2(art)가 40 을 쓴다. 3 은 고른 스타일에 따라 poke 나 high 다.
    constexpr const utf8* kFightingMeterCatalogXML = R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="charger" name="Charger" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="jab" command="1" meterGain="20" startup="3" active="2" recovery="6" damage="10" chip="2" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="low" command="2" meterGain="20" startup="3" active="2" recovery="6" damage="10" chip="1" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="art" command="1+2" priority="1" meterCost="40" startup="3" active="2" recovery="6" damage="40" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="poke" weapon="style_low" command="3" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="high" weapon="style_high" command="3" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="High"><Hitbox x="0.6" y="1.6" w="1.4" h="0.2"/></Move>
    <Move id="grab" command="4" breakButtons="1" meterGain="30" startup="3" active="2" recovery="5" damage="30" height="Throw"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Weapon id="style_low"/>
    <Weapon id="style_high"/>
  </Fighter>
</FighterCatalog>)";

    // 버튼 이름 1, 2, 3, 4 가 비트 0 .. 3 이다.
    constexpr const utf8* kFightingCatalogXML = R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="basic" name="Basic" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="jab" command="1" startup="3" active="2" recovery="6" damage="10" chip="2" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/><Cancel groups="Follow" from="5" to="10"/></Move>
    <Move id="jab2" group="Follow" command="2" stringOnly="true" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="low" command="3" startup="3" active="2" recovery="6" damage="10" chip="1" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="grab" command="4" breakButtons="1" startup="3" active="2" recovery="5" damage="30" height="Throw"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
  </Fighter>
  <Fighter id="combo" name="Combo" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="launch" command="1" startup="3" active="2" recovery="6" damage="20" hitstun="12" height="Low" launcher="true"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="poke" command="2" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="spin" command="3" screw="true" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="bounce" command="4" bound="true" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
  </Fighter>
  <Fighter id="ender" name="Ender" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="knock" command="1" startup="3" active="2" recovery="6" damage="10" height="Low" knockdown="true"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="stomp" command="2" groundHit="true" startup="3" active="2" recovery="6" damage="5" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="splat" command="3" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Low" wallSplat="true"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="slow" command="4" startup="14" active="2" recovery="2" damage="10" hitstun="12" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
  </Fighter>
  <Fighter id="special" name="Special" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="art" command="1" rageArt="true" startup="3" active="2" recovery="6" damage="40" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="burst" command="2" heatBurst="true" startup="3" active="2" recovery="6" damage="0" hitstun="12" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="track" command="3" tracking="true" startup="14" active="2" recovery="2" damage="10" hitstun="12" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="high" command="4" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="High"><Hitbox x="0.6" y="1.6" w="1.4" h="0.2"/></Move>
  </Fighter>
  <Fighter id="stancer" name="Stancer" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="enter" command="1" enterStance="crane" startup="3" active="2" recovery="6" damage="10" chip="2" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="crane" command="2" stance="crane" startup="3" active="2" recovery="6" damage="10" chip="1" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
  </Fighter>
  <Fighter id="armed" name="Armed" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="jab" command="1" startup="3" active="2" recovery="6" damage="10" chip="2" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/><Cancel moves="draw" from="5" to="10"/></Move>
    <Move id="low" weapon="fists" command="3" startup="3" active="2" recovery="6" damage="10" chip="1" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="high" weapon="blade" command="4" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6" height="High"><Hitbox x="0.6" y="1.6" w="1.4" h="0.2"/></Move>
    <Move id="draw" command="b+2" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="stow" command="b+2" startup="3" active="2" recovery="6" damage="10" hitstun="12" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Weapon id="fists" switchMove="stow" switchCooldown="30"/>
    <Weapon id="blade" switchMove="draw" switchCooldown="30"/>
  </Fighter>
  <Fighter id="beater" name="Beater" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="beat" group="Beat" command="1" startup="3" active="2" recovery="6" damage="5" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/><Cancel groups="Beat" from="5" to="10"/></Move>
    <Move id="beat2" group="Beat" command="2" startup="3" active="2" recovery="6" damage="5" hitstun="12" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/><Cancel groups="Beat" from="5" to="10"/></Move>
  </Fighter>
</FighterCatalog>)";

    // 평면 2D 카탈로그: 횡이동 · 점프 커맨드가 없다. 결투사는 공중 점프 하나 · 공중 대시 하나(6 프레임에 1.2), 투사체(프레임마다 0.2, 30 프레임), 실드를 쓴다.
    constexpr const utf8* kFightingPlanarCatalogXML = R"(<FighterCatalog buttons="1,2,3,4" planar="true">
  <Fighter id="duelist" name="Duelist" airJumps="1" airDashes="1" airDash="f,f" airDashFrames="6" airDashDistance="1.2">
    <Move id="jab" command="1" startup="3" active="2" recovery="6" damage="10" chip="2" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="low" command="2" startup="3" active="2" recovery="6" damage="10" chip="1" hitstun="12" blockstun="6" height="Low"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/></Move>
    <Move id="bolt" command="3" projectileSpeed="0.2" projectileFrames="30" startup="4" active="2" recovery="10" damage="8" chip="1" hitstun="12" blockstun="6" height="Mid"><Hitbox x="0.6" y="0.8" w="0.4" h="0.4"/></Move>
    <Move id="ward" command="4" shield="true" startup="2" active="10" recovery="6" height="Mid"><Cancel moves="jab" from="2" to="17" onHit="true"/></Move>
  </Fighter>
</FighterCatalog>)";

    constexpr uint16 kFightingButton1 = 1 << 0;
    constexpr uint16 kFightingButton2 = 1 << 1;
    constexpr uint16 kFightingButton3 = 1 << 2;
    constexpr uint16 kFightingButton4 = 1 << 3;

    constexpr uint8 kFightingUp        = 8;
    constexpr uint8 kFightingUpForward = 9;
    constexpr uint8 kFightingUpBack    = 7;
    constexpr uint8 kFightingDown      = 2;
    constexpr uint8 kFightingLeft      = 4;
    constexpr uint8 kFightingRight     = 6;

    constexpr int32   kFightingMaxHealth = 170; ///< `FighterDef::_health` 의 초기값
    constexpr float32 kFightingTolerance = MathUtil::kCoarseEpsilon;

    /** @brief 카탈로그와 대전 하나입니다. 입력은 `_arrHold` 를 유지하고, 버튼은 `press` 가 한 프레임만 누릅니다. */
    struct FightingRulesTest
    {
        FighterCatalog        _fighters{};
        FighterCatalog        _planarFighters{};
        FighterCatalog        _meterFighters{};
        FightingMatch         _match{};
        FightingRules         _settings{};
        InputFrame            _arrHold[FightingMatch::kPlayerCount]{};
        vector<FightingEvent> _listEvent{};

        FightingRulesTest()
        {
            SW_REQUIRE_TRUE( _fighters.loadFromDetachedText( kFightingCatalogXML, "FightingTest" ) );
            SW_REQUIRE_TRUE( _planarFighters.loadFromDetachedText( kFightingPlanarCatalogXML, "FightingTest" ) );
            SW_REQUIRE_TRUE( _meterFighters.loadFromDetachedText( kFightingMeterCatalogXML, "FightingTest" ) );
        }

        /** @brief 세 카탈로그(3D · 평면 · 게이지)에서 찾습니다. id 는 겹치지 않습니다. */
        const FighterDef& def( const utf8* pID ) const
        {
            for ( const FighterCatalog* pCatalog : { &_fighters, &_planarFighters } )
            {
                const FighterDef* const pDef = pCatalog->find( hashed_string( pID ) );
                if ( pDef != nullptr )
                    return *pDef;
            }
            return *_meterFighters.find( hashed_string( pID ) );
        }

        /** @brief 대전을 열고 중립을 한 프레임 넣습니다(첫 입력이 "새로 누름" 으로 읽히도록). */
        [[nodiscard]] bool open( const utf8* pID0, const utf8* pID1 )
        {
            if ( _match.initialize( def( pID0 ), def( pID1 ), _settings ) == false )
                return false;
            _arrHold[0] = InputFrame{};
            _arrHold[1] = InputFrame{};
            _listEvent.clear();
            run( 1 );
            return true;
        }

        void run( int32 frames )
        {
            for ( int32 frame = 0; frame < frames; ++frame )
            {
                _match.advanceFrame( _arrHold[0], _arrHold[1] );
            }
        }

        /** @brief 두 쪽의 버튼을 이번 프레임에만 함께 누릅니다. */
        void pressBoth( uint16 buttons0, uint16 buttons1 )
        {
            InputFrame input0 = _arrHold[0];
            InputFrame input1 = _arrHold[1];
            input0._buttons   = buttons0;
            input1._buttons   = buttons1;
            _match.advanceFrame( input0, input1 );
        }

        void press( int32 player, uint16 buttons ) { pressBoth( player == 0 ? buttons : 0, player == 1 ? buttons : 0 ); }

        /** @brief 방향을 이번 프레임에만 넣습니다. */
        void tap( int32 player, uint8 direction )
        {
            InputFrame input0                            = _arrHold[0];
            InputFrame input1                            = _arrHold[1];
            ( player == 0 ? input0 : input1 )._direction = direction;
            _match.advanceFrame( input0, input1 );
        }

        const FighterInstance& fighter( int32 player ) const { return _match.getFighter( player ); }
        bool                   isState( int32 player, FighterState state ) const { return fighter( player )._state == state; }

        int32 countEvents( FightingEvent::Type type )
        {
            vector<FightingEvent> listNew;
            _match.pollEvents( listNew );
            for ( const FightingEvent& event : listNew )
            {
                _listEvent.push_back( event );
            }
            int32 count = 0;
            for ( const FightingEvent& event : _listEvent )
            {
                count += event._type == type ? 1 : 0;
            }
            return count;
        }

        /** @brief 0 번이 뒤(4)를 넣으며 @p buttons 를 누릅니다(장비 전환의 진입 기술). 그 프레임에만 넣습니다. */
        void pressBack( uint16 buttons )
        {
            InputFrame input0 = _arrHold[0];
            input0._direction = kFightingLeft;
            input0._buttons   = buttons;
            _match.advanceFrame( input0, _arrHold[1] );
        }

        vector<uint8> saveBytes() const
        {
            vector<uint8> listByte;
            _match.saveState( listByte );
            return listByte;
        }

        /** @brief 0 번이 공중 대시 커맨드("f,f")를 넣습니다 — 앞, 뗌, 앞의 세 프레임이고 마지막 프레임에 대시가 나갑니다. */
        void tapAirDash()
        {
            tap( 0, kFightingRight );
            run( 1 );
            tap( 0, kFightingRight );
        }

        /** @brief 두 몸을 x 축 위 ±@p halfDistance 에 세웁니다(0 번이 왼쪽). */
        void placeApart( float32 halfDistance )
        {
            _match.setFighterPosition( 0, -halfDistance, 0.0f );
            _match.setFighterPosition( 1, halfDistance, 0.0f );
        }
    };
} // namespace

/**
 * @brief [FightingRulesTest] 기술은 발생 프레임에 맞고, 경직은 맞은 다음 프레임부터 센다
 */
SW_TEST_CASE_F( FightingRulesTest, HitLandsOnStartupAndHitstunCountsFromTheNextFrame )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton3 ); // 하단이라 서 있는 상대가 막지 못한다. 지금 1 프레임째
    run( 1 );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    run( 1 ); // 3 프레임째가 첫 지속 프레임
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    SW_EXPECT_EQUAL( 12, fighter( 1 )._stateFrames );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Hit ) );

    run( 12 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    run( 1 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Hit ) ); // 지속 프레임이 둘이어도 한 번만 맞는다
}

/**
 * @brief [FightingRulesTest] 가만히 서 있으면 상단 · 중단을 막고, 앉으면 하단을 막고 중단을 맞으며 상단은 머리 위로 지나간다
 */
SW_TEST_CASE_F( FightingRulesTest, GuardFollowsAttackHeight )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton1 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 2, fighter( 1 )._health ); // 가드 피해
    SW_EXPECT_TRUE( isState( 1, FighterState::Blockstun ) );
    SW_EXPECT_EQUAL( 6, fighter( 1 )._stateFrames );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Blocked ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    _arrHold[1]._direction = kFightingDown;
    run( 1 );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 1, fighter( 1 )._health ); // 앉아서 하단을 막았다
    SW_EXPECT_TRUE( isState( 1, FighterState::Blockstun ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    _arrHold[1]._direction = kFightingDown;
    run( 1 );
    press( 0, kFightingButton1 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 1 )._health ); // 앉아서 중단을 맞았다

    SW_REQUIRE_TRUE( open( "special", "basic" ) );
    _arrHold[1]._direction = kFightingDown;
    run( 1 );
    press( 0, kFightingButton4 );
    run( 8 );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health ); // 상단은 앉은 머리 위로 지나간다
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::Blocked ) );
}

/**
 * @brief [FightingRulesTest] 같은 프레임에 닿은 타격은 둘 다 들어간다. 결함: 맞으면 기술이 끊겨 1 번의 타격이 사라졌다(0 번이 늘 이겼다)
 */
SW_TEST_CASE_F( FightingRulesTest, SimultaneousStrikesTradeForBothPlayers )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    pressBoth( kFightingButton1, kFightingButton1 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 0 )._health );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 0, FighterState::Hitstun ) );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::Hit ) );
}

/**
 * @brief [FightingRulesTest] 타격과 잡기가 함께 닿으면 어느 쪽이 0 번이든 타격이 이기고, 잡기끼리는 둘 다 헛친다. 결함: 0 번이 늘 잡았다
 */
SW_TEST_CASE_F( FightingRulesTest, StrikeBeatsThrowAndThrowsWhiffEachOther )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    pressBoth( kFightingButton3, kFightingButton4 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 0 )._health );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::ThrowGrab ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    pressBoth( kFightingButton4, kFightingButton3 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 0 )._health );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 0, FighterState::Hitstun ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::ThrowGrab ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    pressBoth( kFightingButton4, kFightingButton4 );
    run( 3 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Attacking ) );
    SW_EXPECT_TRUE( isState( 1, FighterState::Attacking ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::ThrowGrab ) );
}

/**
 * @brief [FightingRulesTest] 잡기는 풀기 창이 닫힐 때 들어가고, 맞는 버튼을 첫 시도로 누르면 풀리며, 틀리면 더 풀 수 없다
 */
SW_TEST_CASE_F( FightingRulesTest, ThrowLandsUnlessTheFirstPressBreaksIt )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton4 );
    run( 2 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Throwing ) );
    SW_EXPECT_TRUE( isState( 1, FighterState::ThrowBreak ) );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    run( _settings._throwBreakFrames );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 30, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Down ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::ThrowLanded ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton4 );
    run( 2 );
    press( 1, kFightingButton1 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Blockstun ) );
    SW_EXPECT_TRUE( isState( 1, FighterState::Blockstun ) );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::ThrowBroken ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton4 );
    run( 2 );
    press( 1, kFightingButton2 ); // 틀린 첫 시도
    press( 1, kFightingButton1 );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::ThrowBroken ) );
    run( _settings._throwBreakFrames );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 30, fighter( 1 )._health );
}

/**
 * @brief [FightingRulesTest] K.O. 는 라운드를 끝내고 대기 뒤 새 라운드가 열리며, 선승에 닿으면 대전이 끝나 프레임이 멈춘다
 */
SW_TEST_CASE_F( FightingRulesTest, KnockoutsDecideRoundsAndTheMatch )
{
    _settings._roundOverFrames = 3;
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    SW_EXPECT_EQUAL( 1, _match.getRound() );
    SW_EXPECT_EQUAL( -1, getLastRoundWinner( _match ) );
    SW_EXPECT_EQUAL( -1, _match.getMatchWinner() );

    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 5 ) );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_EQUAL( 0, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Knockout ) );
    SW_EXPECT_EQUAL( 0, getLastRoundWinner( _match ) );
    SW_EXPECT_EQUAL( 1, _match.getRoundWins( 0 ) );
    SW_EXPECT_EQUAL( 0, _match.getRoundWins( 1 ) );
    SW_EXPECT_TRUE( _match.getSeries().getPhase() == RoundSeriesPhase::Intermission );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Knockout ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::RoundEnd ) );

    run( 3 );
    SW_EXPECT_TRUE( _match.getSeries().getPhase() == RoundSeriesPhase::RoundActive );
    SW_EXPECT_EQUAL( 2, _match.getRound() );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
    SW_EXPECT_NEAR( 0.6f, fighter( 1 )._x, kFightingTolerance );

    run( 1 );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 5 ) );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_EQUAL( 0, _match.getMatchWinner() );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MatchEnd ) );
    const int32 endFrame = getFrame( _match );
    run( 5 );
    SW_EXPECT_EQUAL( endFrame, getFrame( _match ) );
}

/**
 * @brief [FightingRulesTest] 함께 쓰러지면 둘 다 1 승이고, 함께 선승에 닿으면 대전이 무승부다
 */
SW_TEST_CASE_F( FightingRulesTest, DoubleKnockoutIsADrawForBoth )
{
    _settings._roundsToWin = 1;
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 0, 0 ) );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 0 ) );
    run( 1 );
    SW_EXPECT_EQUAL( FightingMatch::kDraw, getLastRoundWinner( _match ) );
    SW_EXPECT_EQUAL( 1, _match.getRoundWins( 0 ) );
    SW_EXPECT_EQUAL( 1, _match.getRoundWins( 1 ) );
    SW_EXPECT_EQUAL( FightingMatch::kDraw, _match.getMatchWinner() );
}

/**
 * @brief [FightingRulesTest] 시간이 다 되면 체력이 많은 쪽이 이기고, 같으면 무승부 라운드다
 */
SW_TEST_CASE_F( FightingRulesTest, TimeOutComparesHealth )
{
    _settings._roundFrames = 5;
    _settings._roundsToWin = 3;
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    SW_EXPECT_EQUAL( 4, _match.getRoundFramesRemaining() );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 100 ) );
    run( 3 );
    SW_EXPECT_EQUAL( -1, getLastRoundWinner( _match ) );
    run( 1 );
    SW_EXPECT_EQUAL( 0, getLastRoundWinner( _match ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::TimeOut ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    run( 4 );
    SW_EXPECT_EQUAL( FightingMatch::kDraw, getLastRoundWinner( _match ) );
}

/**
 * @brief [FightingRulesTest] 체력이 문턱 아래면 레이지가 켜지고 피해가 늘며, 레이지 아츠는 레이지에서만 나가고 쓰면 라운드 끝까지 다시 켜지지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, RageEntersBelowThresholdAndArtSpendsIt )
{
    SW_REQUIRE_TRUE( open( "special", "basic" ) );
    press( 0, kFightingButton1 );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::MoveStarted ) ); // 레이지가 아니라 나가지 않는다

    SW_REQUIRE_TRUE( _match.setFighterHealth( 0, 40 ) );
    run( 1 );
    SW_EXPECT_EQUAL( SW_TRUE, fighter( 0 )._bRage );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::RageEntered ) );

    press( 0, kFightingButton1 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::RageArt ) );
    SW_EXPECT_EQUAL( SW_FALSE, fighter( 0 )._bRage );
    SW_EXPECT_EQUAL( SW_TRUE, fighter( 0 )._bRageUsed );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 40, fighter( 1 )._health ); // 아츠를 내며 레이지가 끝나 배율이 붙지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::RageEntered ) );
}

/**
 * @brief [FightingRulesTest] 레이지 중에는 주는 피해에 배율이 붙는다
 */
SW_TEST_CASE_F( FightingRulesTest, RageScalesDamage )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 0, 40 ) );
    run( 1 );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 11, fighter( 1 )._health ); // 10 x 1.1
}

/**
 * @brief [FightingRulesTest] 히트 발동은 켠 대전에서 라운드마다 한 번이고 그동안 피해에 배율이 붙는다
 */
SW_TEST_CASE_F( FightingRulesTest, HeatBurstOnceAndScalesDamage )
{
    SW_REQUIRE_TRUE( open( "special", "basic" ) );
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::MoveStarted ) ); // 히트를 끈 대전

    _settings._bHeatEnabled = SW_TRUE;
    SW_REQUIRE_TRUE( open( "special", "basic" ) );
    _arrHold[1]._direction = kFightingLeft; // 1 번의 앞이라 가드하지 않는다
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::HeatActivated ) );
    SW_EXPECT_EQUAL( SW_TRUE, fighter( 0 )._bHeatUsed );
    SW_EXPECT_EQUAL( _settings._heatFrames, fighter( 0 )._heatFrames );
    run( 10 );
    press( 0, kFightingButton2 ); // 두 번째는 나가지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MoveStarted ) );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health ); // 발동 기술의 피해는 0

    press( 0, kFightingButton3 ); // 추적 기술(14 프레임)
    run( 13 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 11, fighter( 1 )._health ); // 10 x 1.1
}

/**
 * @brief [FightingRulesTest] 기술이 끝나 고유 자세로 들어가면 자세 기술이 나가고, 시간이 지나면 자세가 풀린다. 결함: 자세 시간 0 이면 −1 이 남아 저장이 범위 밖으로 멈췄다
 */
SW_TEST_CASE_F( FightingRulesTest, StanceOpensItsMovesUntilItExpires )
{
    SW_REQUIRE_TRUE( open( "stancer", "basic" ) );
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::MoveStarted ) ); // 자세가 아니라 나가지 않는다

    press( 0, kFightingButton1 );
    run( 10 );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._stanceIndex );
    SW_EXPECT_TRUE( fighter( 0 )._posture == FighterPosture::Stance );
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );

    SW_REQUIRE_TRUE( open( "stancer", "basic" ) );
    press( 0, kFightingButton1 );
    run( 10 + _settings._stanceFrames );
    SW_EXPECT_EQUAL( -1, fighter( 0 )._stanceIndex );
    SW_EXPECT_TRUE( fighter( 0 )._posture == FighterPosture::Standing );

    _settings._stanceFrames = 0;
    SW_REQUIRE_TRUE( open( "stancer", "basic" ) );
    press( 0, kFightingButton1 );
    run( 11 );
    SW_EXPECT_EQUAL( -1, fighter( 0 )._stanceIndex );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._stanceFrames );
    SW_EXPECT_FALSE( saveBytes().empty() );
}

/**
 * @brief [FightingRulesTest] 횡이동은 직선 기술을 빗나가게 하고, 추적 기술은 따라가 맞힌다
 */
SW_TEST_CASE_F( FightingRulesTest, SidestepEvadesLinearMovesButNotTracking )
{
    SW_REQUIRE_TRUE( open( "ender", "basic" ) );
    press( 0, kFightingButton4 ); // 직선, 14 프레임 발생
    tap( 1, kFightingUp );
    SW_EXPECT_TRUE( isState( 1, FighterState::Sidestep ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Sidestep ) );
    run( 18 );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
    SW_EXPECT_TRUE( fighter( 1 )._z > 0.1f ); // 상대를 축으로 돌았다

    SW_REQUIRE_TRUE( open( "special", "basic" ) );
    press( 0, kFightingButton3 ); // 추적
    tap( 1, kFightingUp );
    run( 14 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 1 )._health );
}

/**
 * @brief [FightingRulesTest] 점프는 뜨고 내려와 중립으로 돌아온다
 */
SW_TEST_CASE_F( FightingRulesTest, JumpArcsAndLands )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    tap( 0, kFightingUpForward );
    SW_EXPECT_TRUE( isState( 0, FighterState::Jump ) );
    SW_EXPECT_EQUAL( SW_TRUE, fighter( 0 )._bAirborne );
    run( 20 );
    SW_EXPECT_NEAR( 1.0f, fighter( 0 )._y, 0.1f ); // 40 프레임의 절반에 높이 1(이산 적분이라 조금 넘는다)
    run( 25 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Neutral ) );
    SW_EXPECT_NEAR( 0.0f, fighter( 0 )._y, kFightingTolerance );
    SW_EXPECT_EQUAL( SW_FALSE, fighter( 0 )._bAirborne );
}

/**
 * @brief [FightingRulesTest] 띄운 상대의 추가타는 감쇠되고, 떨어지면 다운 · 기상을 거쳐 콤보가 비워진다
 */
SW_TEST_CASE_F( FightingRulesTest, JuggleScalesDamageThenDownAndWakeup )
{
    _settings._downFrames   = 4;
    _settings._wakeupFrames = 4;
    SW_REQUIRE_TRUE( open( "combo", "basic" ) );
    press( 0, kFightingButton1 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 20, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Juggle ) );
    SW_EXPECT_EQUAL( 1, fighter( 1 )._airHits );

    run( 7 ); // 띄우기가 끝날 때까지
    press( 0, kFightingButton2 );
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 20 - 9, fighter( 1 )._health ); // 10 x 0.85 를 반올림
    SW_EXPECT_EQUAL( 2, fighter( 1 )._airHits );
    SW_EXPECT_EQUAL( 2, fighter( 1 )._comboHits );

    int32 frames = 0;
    while ( isState( 1, FighterState::Juggle ) && frames < 120 )
    {
        run( 1 );
        ++frames;
    }
    SW_EXPECT_TRUE( isState( 1, FighterState::Down ) );
    SW_EXPECT_NEAR( 0.0f, fighter( 1 )._y, kFightingTolerance );
    run( 4 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Wakeup ) );
    run( 4 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
    SW_EXPECT_EQUAL( 0, fighter( 1 )._airHits );
    SW_EXPECT_EQUAL( 0, fighter( 1 )._comboHits );
}

/**
 * @brief [FightingRulesTest] 스크류 · 바운드는 공중 상대를 다시 띄우고 쓴 표시를 남긴다
 */
SW_TEST_CASE_F( FightingRulesTest, ScrewAndBoundRelaunchTheAirborneTarget )
{
    SW_REQUIRE_TRUE( open( "combo", "basic" ) );
    press( 0, kFightingButton1 );
    run( 9 );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Screw ) );
    SW_EXPECT_EQUAL( SW_TRUE, fighter( 1 )._bScrewUsed );
    SW_EXPECT_NEAR( _settings._screwVelocity, fighter( 1 )._velocityY, kFightingTolerance );

    SW_REQUIRE_TRUE( open( "combo", "basic" ) );
    press( 0, kFightingButton1 );
    run( 9 );
    press( 0, kFightingButton4 );
    run( 2 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Bound ) );
    SW_EXPECT_EQUAL( SW_TRUE, fighter( 1 )._bBoundUsed );
}

/**
 * @brief [FightingRulesTest] 벽 근처에서만 벽꽝이 되고 벽꽝 → 다운 → 기상 → 중립으로 간다. 벽에서 멀면 그냥 경직이다
 */
SW_TEST_CASE_F( FightingRulesTest, WallSplatOnlyNearTheWall )
{
    SW_REQUIRE_TRUE( open( "ender", "basic" ) );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::WallSplat ) );

    _settings._wallSplatFrames = 3;
    _settings._downFrames      = 3;
    _settings._wakeupFrames    = 3;
    SW_REQUIRE_TRUE( open( "ender", "basic" ) );
    SW_EXPECT_FALSE( FightingMatchTestAccess::isNearWall( _match, 1 ) );
    _match.setFighterPosition( 1, 100.0f, 0.0f ); // 벽 안으로 잘린다
    SW_EXPECT_NEAR( _settings._stageHalfSize - def( "basic" )._pushRadius, fighter( 1 )._x, kFightingTolerance );
    _match.setFighterPosition( 0, 3.5f, 0.0f );
    SW_EXPECT_TRUE( FightingMatchTestAccess::isNearWall( _match, 1 ) );
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_TRUE( isState( 1, FighterState::WallSplat ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::WallSplat ) );
    run( 3 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Down ) );
    run( 3 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Wakeup ) );
    run( 3 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
    SW_EXPECT_EQUAL( SW_FALSE, fighter( 1 )._bWallSplatUsed );
}

/**
 * @brief [FightingRulesTest] 누운 상대는 다운 타격 기술만 맞고, 그 기술은 상대가 누웠을 때만 나간다
 */
SW_TEST_CASE_F( FightingRulesTest, GroundHitOnlyWhileTheTargetIsDown )
{
    SW_REQUIRE_TRUE( open( "ender", "basic" ) );
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::MoveStarted ) );

    press( 0, kFightingButton1 );
    run( 2 );
    SW_EXPECT_TRUE( isState( 1, FighterState::Down ) );
    const int32 healthDown = fighter( 1 )._health;
    run( 7 );
    press( 0, kFightingButton2 );
    run( 2 );
    SW_EXPECT_EQUAL( healthDown - 5, fighter( 1 )._health );
}

/**
 * @brief [FightingRulesTest] 스트링 기술은 앞 기술의 캔슬 창에서만 나간다
 */
SW_TEST_CASE_F( FightingRulesTest, StringMoveOnlyInTheCancelWindow )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::MoveStarted ) );

    press( 0, kFightingButton1 );
    run( 3 );
    press( 0, kFightingButton2 ); // 5 프레임째
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._moveIndex );
}

/**
 * @brief [FightingRulesTest] 움직일 수 없을 때 넣은 커맨드는 선입력 시간 안에 풀리면 나가고, 넘기면 버린다
 */
SW_TEST_CASE_F( FightingRulesTest, BufferedMoveFiresOnlyInsideTheBufferWindow )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton3 );
    run( 6 );
    press( 0, kFightingButton3 ); // 8 프레임째, 후딜 중
    SW_EXPECT_EQUAL( 2, fighter( 0 )._moveIndex );
    SW_EXPECT_TRUE( fighter( 0 )._bufferedMove >= 0 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MoveStarted ) );
    run( 3 );
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );

    _settings._inputBufferFrames = 1;
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton3 );
    run( 6 );
    press( 0, kFightingButton3 );
    run( 3 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MoveStarted ) );
    SW_EXPECT_EQUAL( -1, fighter( 0 )._bufferedMove );
}

/**
 * @brief [FightingRulesTest] 입력 1 바이트는 왕복하고 범위 밖은 중립이며, 모자란 입력은 중립으로 읽는다. initialize 전에는 프레임이 돌지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, InputByteRoundTripsAndMissingPlayerIsNeutral )
{
    InputFrame frame;
    frame._buttons           = 0x1F; // 다섯째 버튼은 1 바이트에 담지 않는다
    frame._direction         = 9;
    const InputFrame decoded = FightingMatchTestAccess::decodeInput( FightingMatch::encodeInput( frame ) );
    SW_EXPECT_EQUAL( 0x0F, static_cast<int32>( decoded._buttons ) );
    SW_EXPECT_EQUAL( 9, static_cast<int32>( decoded._direction ) );
    frame._direction = 0;
    SW_EXPECT_EQUAL( 5, static_cast<int32>( FightingMatchTestAccess::decodeInput( FightingMatch::encodeInput( frame ) )._direction ) );
    SW_EXPECT_EQUAL( 5, static_cast<int32>( FightingMatchTestAccess::decodeInput( 0xF0 )._direction ) ); // 깨진 바이트

    FightingMatch empty;
    empty.advanceFrame( vector<uint8>{} );
    SW_EXPECT_EQUAL( 0, getFrame( empty ) );
    SW_EXPECT_EQUAL( 0, empty.getRound() );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    run( 1 );
    InputFrame pressLow;
    pressLow._buttons = kFightingButton3;
    _match.advanceFrame( vector<uint8>{ FightingMatch::encodeInput( pressLow ) } ); // 1 번의 입력이 없다
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MoveStarted ) );
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
}

/**
 * @brief [FightingRulesTest] 범위 밖 설정 · 범위 밖 체력은 오류로 거절하고 위치는 벽 안으로 자른다. 없는 사람은 무시한다
 */
SW_TEST_CASE_F( FightingRulesTest, BrokenSettingsAndHealthAreRefused )
{
    SW_EXPECT_LOG( "ConfigRange.SettingsRefused" );
    SW_EXPECT_LOG( "FightingMatch.FighterHealthOutOfRange" );
    FightingRules broken;
    broken._roundsToWin = 0;
    SW_EXPECT_FALSE( _match.initialize( def( "basic" ), def( "basic" ), broken ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    SW_EXPECT_FALSE( _match.setFighterHealth( 0, -1 ) );
    SW_EXPECT_FALSE( _match.setFighterHealth( 0, kFightingMaxHealth + 1 ) );
    SW_EXPECT_FALSE( _match.setFighterHealth( 2, 1 ) );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 0 )._health );
    const float32 before = fighter( 0 )._x;
    _match.setFighterPosition( 5, 1.0f, 1.0f );
    SW_EXPECT_NEAR( before, fighter( 0 )._x, kFightingTolerance );
}

/**
 * @brief [FightingRulesTest] 롤백 바이트로 되돌려 같은 입력을 다시 돌리면 같은 바이트가 나온다
 */
SW_TEST_CASE_F( FightingRulesTest, RollbackReplaysToTheSameBytes )
{
    SW_REQUIRE_TRUE( open( "combo", "basic" ) );
    press( 0, kFightingButton1 );
    run( 1 ); // 판정 전, 타임라인 재생 중
    const vector<uint8> listSaved = saveBytes();
    SW_REQUIRE_TRUE( listSaved.empty() == false );

    const auto replay = [&]()
    {
        run( 8 );
        press( 0, kFightingButton2 );
        run( 6 );
        press( 1, kFightingButton3 );
        run( 4 );
    };
    replay();
    const vector<uint8> listFirst = saveBytes();
    SW_EXPECT_EQUAL( kFightingMaxHealth - 29, fighter( 1 )._health );

    SW_REQUIRE_TRUE( _match.loadState( listSaved ) );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    SW_EXPECT_TRUE( fighter( 0 )._timeline.isPlaying() );
    replay();
    SW_EXPECT_TRUE( saveBytes() == listFirst );
}

/**
 * @brief [FightingRulesTest] 잘리거나 남거나 다른 캐릭터의 롤백 바이트는 거절하고 상태를 바꾸지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, RollbackRejectsBrokenBytes )
{
    SW_EXPECT_LOG( "FightingMatch.FightingRollbackStateRejected" );
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    run( 3 );
    const vector<uint8> listSaved = saveBytes();

    SW_REQUIRE_TRUE( open( "combo", "basic" ) );
    const int32 frame = getFrame( _match );
    SW_EXPECT_FALSE( _match.loadState( listSaved ) ); // 다른 캐릭터
    SW_EXPECT_EQUAL( frame, getFrame( _match ) );

    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    vector<uint8> listCut( listSaved.begin(), listSaved.begin() + static_cast<ptrdiff_t>( listSaved.size() / 2 ) );
    SW_EXPECT_FALSE( _match.loadState( listCut ) );
    vector<uint8> listLong = listSaved;
    listLong.push_back( 0 );
    listLong.push_back( 0 );
    SW_EXPECT_FALSE( _match.loadState( listLong ) );
    SW_EXPECT_EQUAL( frame, getFrame( _match ) );
    SW_EXPECT_TRUE( _match.loadState( listSaved ) );
    SW_EXPECT_EQUAL( frame + 3, getFrame( _match ) );
}

/**
 * @brief [FightingRulesTest] 세이브 왕복은 같은 상태를 만들고, 이어 돌리면 같은 바이트가 나온다
 */
SW_TEST_CASE_F( FightingRulesTest, SaveRoundTripContinuesIdentically )
{
    SW_REQUIRE_TRUE( open( "combo", "basic" ) );
    press( 0, kFightingButton1 );
    run( 4 );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 0, 100 ) );

    Archive written;
    _match.writeState( written );
    SW_REQUIRE_TRUE( written.isOk() );

    FightingMatch copy;
    SW_REQUIRE_TRUE( copy.initialize( def( "combo" ), def( "basic" ), _settings ) );
    Archive reading( written.getData(), written.getSize() );
    SW_REQUIRE_TRUE( copy.readState( reading ) );
    SW_EXPECT_EQUAL( getFrame( _match ), getFrame( copy ) );
    SW_EXPECT_EQUAL( 100, copy.getFighter( 0 )._health );
    SW_EXPECT_EQUAL( _match.getFighter( 1 )._health, copy.getFighter( 1 )._health );

    vector<uint8> listSavedMain;
    vector<uint8> listSavedCopy;
    _match.saveState( listSavedMain );
    copy.saveState( listSavedCopy );
    SW_EXPECT_TRUE( listSavedMain == listSavedCopy );

    run( 5 );
    for ( int32 frame = 0; frame < 5; ++frame )
    {
        copy.advanceFrame( InputFrame{}, InputFrame{} );
    }
    _match.saveState( listSavedMain );
    copy.saveState( listSavedCopy );
    SW_EXPECT_TRUE( listSavedMain == listSavedCopy );
}

/**
 * @brief [FightingRulesTest] 세이브가 잘렸거나 정의와 맞지 않으면(다른 캐릭터 · 없는 기술 번호 · 최대를 넘는 체력) 거절하고 상태를 바꾸지 않는다. 결함: 최대를 넘는 체력을 받았다
 */
SW_TEST_CASE_F( FightingRulesTest, SaveRejectsBytesThatDoNotFitTheDefinition )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton3 ); // 정의의 2 번 기술을 재생 중이다
    Archive written;
    _match.writeState( written );
    SW_REQUIRE_TRUE( written.isOk() );

    const auto readInto = [&]( const FighterDef& def0, const FighterDef& def1 ) -> bool
    {
        FightingMatch target;
        if ( target.initialize( def0, def1, _settings ) == false )
            return false;
        const int32 frame = getFrame( target );
        Archive     reading( written.getData(), written.getSize() );
        const bool  bRead = target.readState( reading );
        SW_EXPECT_EQUAL( bRead ? getFrame( _match ) : frame, getFrame( target ) );
        return bRead;
    };
    SW_EXPECT_TRUE( readInto( def( "basic" ), def( "basic" ) ) );
    SW_EXPECT_LOG( "Validation.Issue" ); // 거절한 까닭을 읽기가 남긴다
    SW_EXPECT_FALSE( readInto( def( "combo" ), def( "basic" ) ) );

    FighterDef weak = def( "basic" );
    weak._health    = kFightingMaxHealth - 1;
    SW_EXPECT_FALSE( readInto( weak, def( "basic" ) ) );

    FighterDef shortList = def( "basic" );
    shortList._listMove.resize( 1 );
    SW_EXPECT_FALSE( readInto( shortList, def( "basic" ) ) );

    FightingMatch target;
    SW_REQUIRE_TRUE( target.initialize( def( "basic" ), def( "basic" ), _settings ) );
    Archive cut( written.getData(), written.getSize() / 2 );
    SW_EXPECT_FALSE( target.readState( cut ) );
    SW_EXPECT_EQUAL( 0, getFrame( target ) );

    FightingMatch bare; // initialize 전이라 정의가 없다
    Archive       reading( written.getData(), written.getSize() );
    SW_EXPECT_FALSE( bare.readState( reading ) );
}

/**
 * @brief [FightingRulesTest] 잡기 중인 상태도 두 저장 형식을 왕복한다. `validateState` 가 잡힌 쪽에 잡은 쪽을 요구하므로 진짜 잡기가 거절되지 않는지 본다
 */
SW_TEST_CASE_F( FightingRulesTest, ThrowInProgressSurvivesBothSaves )
{
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    press( 0, kFightingButton4 );
    run( 2 );
    SW_REQUIRE_TRUE( isState( 1, FighterState::ThrowBreak ) );

    // 잡은 상태 그대로는 왕복한다. 롤백은 프레임마다 쓰므로 잡기 중에도 읽혀야 한다.
    const vector<uint8> listSaved = saveBytes();
    SW_EXPECT_TRUE( _match.loadState( listSaved ) );
    Archive written;
    _match.writeState( written );
    Archive reading( written.getData(), written.getSize() );
    SW_EXPECT_TRUE( _match.readState( reading ) );
    SW_EXPECT_TRUE( isState( 0, FighterState::Throwing ) );
    run( _settings._throwBreakFrames );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 30, fighter( 1 )._health ); // 되돌린 뒤에도 잡기가 들어간다
}

/**
 * @brief [FightingTest] 카탈로그는 칸 · 커맨드 · 자세 · 프레임 데이터를 읽고 고유 자세 목록을 모은다
 */
SW_TEST_CASE( FightingTest, CatalogReadsPropertiesAndCollectsStances )
{
    FighterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<FighterCatalog buttons="LP,RP">
  <Fighter id="kaz" name="Kaz" health="120" walkSpeed="0.05" hurtRadius="0.4" pushRadius="0.2" standHeight="2" crouchHeight="1" sidestepAngle="28.64789" sidestepFrames="8" sidestep="u" sidestepDown="d,n" jump="u/f" jumpFrames="20" jumpHeight="2" jumpDistance="1">
    <Move id="one" startup="3" command="LP" priority="3" maxGap="5" from="Standing,Crouching" pushback="0.5" tracking="true"/>
    <Move id="grab" command="RP" breakButtons="LP+RP"/>
    <Move id="pose" command="LP" stance="crane" enterStance="tiger"/>
  </Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    const FighterDef* pDef = catalog.find( hashed_string( "kaz" ) );
    SW_REQUIRE_NOT_NULL( pDef );
    SW_EXPECT_EQUAL( 120, pDef->_health );
    SW_EXPECT_EQUAL( 8, pDef->_sidestepFrames );
    SW_EXPECT_NEAR( 0.05f, pDef->_walkSpeed, kFightingTolerance );
    SW_REQUIRE_EQUAL( size_t( 3 ), pDef->_listMove.size() );

    const FighterMove& one = pDef->_listMove[0];
    SW_EXPECT_TRUE( one._id == hashed_string( "one" ) );
    SW_EXPECT_EQUAL( 3, one._startup );
    SW_EXPECT_EQUAL( 3, one._command._priority );
    SW_EXPECT_EQUAL( 5, one._command._maxGap );
    SW_EXPECT_TRUE( one.allowsPosture( FighterPosture::Standing ) );
    SW_EXPECT_TRUE( one.allowsPosture( FighterPosture::Crouching ) );
    SW_EXPECT_FALSE( one.allowsPosture( FighterPosture::Airborne ) );
    SW_EXPECT_TRUE( one._bTracking );
    SW_EXPECT_NEAR( 0.5f, one._pushback, kFightingTolerance );

    SW_EXPECT_EQUAL( 3, static_cast<int32>( pDef->_listMove[1]._breakButtons ) ); // LP + RP
    SW_EXPECT_TRUE( pDef->_listMove[2].allowsPosture( FighterPosture::Stance ) );
    SW_EXPECT_FALSE( pDef->_listMove[2].allowsPosture( FighterPosture::Standing ) );

    SW_EXPECT_EQUAL( 1, pDef->findMoveIndex( hashed_string( "grab" ) ).value() );
    SW_EXPECT_FALSE( pDef->findMoveIndex( hashed_string( "none" ) ).has_value() );
    SW_EXPECT_EQUAL( 0, pDef->findStanceIndex( hashed_string( "crane" ) ).value() );
    SW_EXPECT_EQUAL( 1, pDef->findStanceIndex( hashed_string( "tiger" ) ).value() );
    SW_EXPECT_FALSE( pDef->findStanceIndex( hashed_string( "none" ) ).has_value() );
}

/**
 * @brief [FightingTest] 틀린 기술이 하나라도 있으면 기술마다 오류를 남기고 카탈로그 전체가 실패한다. 틀린 기술을 뺀 같은 글은 읽힌다
 */
SW_TEST_CASE( FightingTest, BrokenMoveFailsTheWholeCatalog )
{
    SW_EXPECT_LOG( "FrameData.MoveEmptyCancelWindow" );
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" ); // 모르는 자세 이름(`from` 은 `FighterPosture` 목록 칸이다)
    SW_EXPECT_LOG( "Serialization.UnknownEnumerator" );
    SW_EXPECT_LOG( "FighterCatalog.IdNeedsReadableCommand" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" ); // priority="-1"
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "FighterCatalog.MoveUnreadableBreakButtonsOne" );
    SW_EXPECT_LOG( "FighterCatalog.FighterMoveNotRead" );
    FighterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<FighterCatalog>
  <Fighter id="kaz" name="Kaz" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="good" command="1"/>
    <Move id="badcancel" command="1" recovery="5"><Cancel/></Move>
    <Move id="badposture" command="1" from="Flying"/>
    <Move id="badcommand" command="zz"/>
    <Move id="badpriority" command="1" priority="-1"/>
    <Move id="badbreak" command="1" breakButtons="1,2"/>
  </Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );

    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<FighterCatalog>
  <Fighter id="kaz" name="Kaz" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="good" command="1"/>
  </Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    const FighterDef* pDef = catalog.find( hashed_string( "kaz" ) );
    SW_REQUIRE_NOT_NULL( pDef );
    SW_REQUIRE_EQUAL( size_t( 1 ), pDef->_listMove.size() );
    SW_EXPECT_EQUAL( 0, pDef->findMoveIndex( hashed_string( "good" ) ).value() );
}

/**
 * @brief [FightingTest] 캔슬 창의 기술 · 묶음, 기술의 장비, 장비의 진입 기술이 그 캐릭터에 없으면 참조 표가 알리고 카탈로그 전체를 읽지 않는다. 다른 캐릭터에 있는 것은 치지 않는다
 */
SW_TEST_CASE( FightingTest, CatalogFailsWhenAFighterLacksWhatItsLinesName )
{
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    SW_EXPECT_LOG( "XMLCatalog.UnknownReference" );
    FighterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<FighterCatalog>
  <Fighter id="owner" name="Owner" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="draw" group="EX" command="1"/>
    <Weapon id="gale" switchMove="draw"/>
  </Fighter>
  <Fighter id="lacking" name="Lacking" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="jab" command="1" recovery="5"><Cancel moves="draw"/><Cancel groups="EX"/></Move>
    <Move id="kick" command="2" weapon="gale"/>
    <Weapon id="thorn" switchMove="draw"/>
  </Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/**
 * @brief [FightingTest] 커맨드가 빠진 캐릭터 · 범위 밖 칸의 캐릭터는 넣지 않고, 기술 없는 캐릭터는 경고만 남긴다
 */
SW_TEST_CASE( FightingTest, CatalogRefusesBrokenFighters )
{
    SW_EXPECT_LOG( "FighterCatalog.IdNeedsReadableCommand" );
    SW_EXPECT_LOG( "FighterCatalog.FighterIdErrorsNot" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "FighterCatalog.FighterNoUsableMove" );
    FighterCatalog noJump;
    SW_EXPECT_FALSE( noJump.loadFromDetachedText( R"(<FighterCatalog><Fighter id="a" name="A" sidestep="u" sidestepDown="d,n"/></FighterCatalog>)", "FightingTest" ) );
    SW_EXPECT_TRUE( noJump.isEmpty() );

    FighterCatalog badHealth;
    SW_EXPECT_FALSE( badHealth.loadFromDetachedText( R"(<FighterCatalog><Fighter id="a" name="A" health="0" sidestep="u" sidestepDown="d,n" jump="u/f"/></FighterCatalog>)", "FightingTest" ) );
    SW_EXPECT_TRUE( badHealth.isEmpty() );

    FighterCatalog noMoves;
    SW_EXPECT_TRUE( noMoves.loadFromDetachedText( R"(<FighterCatalog><Fighter id="a" name="A" sidestep="u" sidestepDown="d,n" jump="u/f"/></FighterCatalog>)", "FightingTest" ) );
    SW_EXPECT_NOT_NULL( noMoves.find( hashed_string( "a" ) ) );
}

/** @brief [FightingTest] 캐릭터의 모르는 자식 줄(`<Weapn>`)은 조용히 버리지 않고 파일째 거절한다 */
SW_TEST_CASE( FightingTest, CatalogRefusesUnknownFighterChild )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SW_EXPECT_LOG( "FighterCatalog.FighterIdErrorsNot" );
    FighterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<FighterCatalog><Fighter id="a" name="A" sidestep="u" sidestepDown="d,n" jump="u/f"><Weapn id="sword"/></Fighter></FighterCatalog>)", "FightingTest" ) );
    SW_EXPECT_TRUE( catalog.isEmpty() );
}

/** @brief [FightingTest] 버튼 이름이 비트 수(16)를 넘거나 겹치면 카탈로그째 거절한다 — 17 번째 버튼을 적은 커맨드가 아무 입력에나 맞지 않게 */
SW_TEST_CASE( FightingTest, CatalogRefusesTooManyButtonNames )
{
    SW_EXPECT_LOG( "FighterCatalog.ButtonNamesRefused" );
    SW_EXPECT_LOG( "FighterCatalog.ButtonNamesRefused" );
    FighterCatalog tooMany;
    SW_EXPECT_FALSE( tooMany.loadFromDetachedText( R"(<FighterCatalog buttons="a,c,e,g,h,i,j,k,l,m,o,p,q,r,s,t,v">
  <Fighter id="a" name="A" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="jab" command="v"/></Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    SW_EXPECT_TRUE( tooMany.isEmpty() );
    FighterCatalog repeated;
    SW_EXPECT_FALSE( repeated.loadFromDetachedText( R"(<FighterCatalog buttons="LP,LP"><Fighter id="a" name="A" sidestep="u" sidestepDown="d,n" jump="u/f"/></FighterCatalog>)", "FightingTest" ) );
}

/**
 * @brief [FightingTest] 겹친 캐릭터 id 는 오류이고 파일째 로드 실패다(뒤 정의가 앞 정의를 말없이 덮지도, 말없이 빠지지도 않는다). 코드로 더해도 겹치면 오류다
 */
SW_TEST_CASE( FightingTest, CatalogRefusesDuplicateFighterIDs )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    FighterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<FighterCatalog>
  <Fighter id="a" name="First" health="100" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="jab" command="1"/></Fighter>
  <Fighter id="a" name="Second" health="50" sidestep="u" sidestepDown="d,n" jump="u/f"><Move id="jab" command="1"/></Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    SW_EXPECT_EQUAL( size_t( 0 ), catalog.getCount() );

    FighterDef fighter;
    fighter._id = hashed_string( "a" );
    SW_EXPECT_TRUE( FighterCatalogTestAccess::addFighter( catalog, fighter ).has_value() );
    const expected<int32> again = FighterCatalogTestAccess::addFighter( catalog, fighter );
    SW_REQUIRE_FALSE( again.has_value() );
    SW_EXPECT_TRUE( again.error().type() == Error::Type::AlreadyExists );
}

/**
 * @brief [FightingRulesTest] 결정성: 걸음 번호로 정한 입력을 두 판에 돌리면 세이브 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 */
SW_TEST_CASE_F( FightingRulesTest, MatchDeterminism )
{
    const auto setup = [this]( FightingMatch& match )
    { return match.initialize( def( "combo" ), def( "basic" ), _settings ); };
    const auto step = []( FightingMatch& match, int32 stepIndex )
    {
        InputFrame input0;
        InputFrame input1;
        input0._direction = static_cast<uint8>( stepIndex % 7 == 0 ? kFightingUp : 6 );
        input1._direction = static_cast<uint8>( stepIndex % 11 == 0 ? kFightingDown : 4 );
        input0._buttons   = static_cast<uint16>( stepIndex % 5 == 0 ? kFightingButton1 : ( stepIndex % 9 == 0 ? kFightingButton3 : 0 ) );
        input1._buttons   = static_cast<uint16>( stepIndex % 6 == 0 ? kFightingButton3 : ( stepIndex % 13 == 0 ? kFightingButton4 : 0 ) );
        match.advanceFrame( input0, input1 );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<FightingMatch>( setup, step, 240 ) );
}

/**
 * @brief [FightingRulesTest] 장비는 진입 기술로 바꾸고, 든 장비의 기술만 나가며, 전환 쿨다운 동안은 다시 바꾸지 못한다
 */
SW_TEST_CASE_F( FightingRulesTest, WeaponSwitchChangesTheUsableMovesAndCoolsDown )
{
    SW_REQUIRE_TRUE( open( "armed", "basic" ) );
    press( 0, kFightingButton4 ); // high 는 blade 의 기술이라 fists 로는 나가지 않는다
    SW_EXPECT_TRUE( isState( 0, FighterState::Neutral ) );

    pressBack( kFightingButton2 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Attacking ) );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._weaponIndex );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::WeaponSwitched ) );

    run( 12 ); // 진입 기술이 끝났고 쿨다운은 남았다
    pressBack( kFightingButton2 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Neutral ) );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._weaponIndex );

    run( 30 );
    pressBack( kFightingButton2 );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._weaponIndex );
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::WeaponSwitched ) );
}

/**
 * @brief [FightingRulesTest] 지금 기술의 캔슬 창에서 진입 기술이 나가며 장비가 바뀐다
 */
SW_TEST_CASE_F( FightingRulesTest, WeaponSwitchCancelsInsideTheCancelWindow )
{
    SW_REQUIRE_TRUE( open( "armed", "basic" ) );
    press( 0, kFightingButton1 ); // jab: 캔슬 창 5 .. 10
    run( 1 );
    pressBack( kFightingButton2 ); // 창 앞이다
    SW_EXPECT_EQUAL( 0, fighter( 0 )._weaponIndex );

    SW_REQUIRE_TRUE( open( "armed", "basic" ) );
    press( 0, kFightingButton1 );
    run( 4 );
    pressBack( kFightingButton2 );
    const optional<int32> drawIndex = def( "armed" ).findMoveIndex( hashed_string( "draw" ) );
    SW_REQUIRE_TRUE( drawIndex.has_value() );
    SW_EXPECT_EQUAL( *drawIndex, fighter( 0 )._moveIndex );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._weaponIndex );
}

/**
 * @brief [FightingRulesTest] 든 장비와 전환 쿨다운은 롤백 상태에 실린다
 */
SW_TEST_CASE_F( FightingRulesTest, WeaponStateSurvivesARollback )
{
    SW_REQUIRE_TRUE( open( "armed", "basic" ) );
    pressBack( kFightingButton2 );
    const int32         cooldown = fighter( 0 )._switchCooldownFrames;
    const vector<uint8> listByte = saveBytes();
    run( 40 );
    pressBack( kFightingButton2 );
    SW_REQUIRE_TRUE( fighter( 0 )._weaponIndex == 0 );
    SW_REQUIRE_TRUE( _match.loadState( listByte ) );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._weaponIndex );
    SW_EXPECT_EQUAL( cooldown, fighter( 0 )._switchCooldownFrames );
}

/**
 * @brief [FightingRulesTest] 평면 대전은 위 방향이 점프이고(7 뒤 · 8 제자리 · 9 앞) 횡이동이 없어 두 몸이 x 축을 떠나지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, PlanarMatchJumpsOnUpAndNeverSidesteps )
{
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    tap( 0, kFightingUp ); // 3D 라면 화면 안쪽 횡이동이다
    SW_EXPECT_TRUE( isState( 0, FighterState::Jump ) );
    SW_EXPECT_NEAR( 0.0f, fighter( 0 )._carryX, kFightingTolerance ); // 제자리 점프
    run( 60 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Neutral ) );

    tap( 0, kFightingDown ); // 3D 라면 "d,n" 이 화면 바깥쪽 횡이동이다
    run( 1 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Neutral ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::Sidestep ) );

    tap( 0, kFightingUpForward );
    SW_EXPECT_TRUE( fighter( 0 )._carryX > 0.0f ); // 0 번의 앞은 +x
    run( 60 );
    tap( 0, kFightingUpBack );
    SW_EXPECT_TRUE( fighter( 0 )._carryX < 0.0f );
    run( 60 );
    SW_EXPECT_NEAR( 0.0f, fighter( 0 )._z, kFightingTolerance );
    SW_EXPECT_NEAR( 0.0f, fighter( 1 )._z, kFightingTolerance );

    _match.setFighterPosition( 0, -1.0f, 2.0f ); // 평면이라 z 는 쓰지 않는다
    SW_EXPECT_NEAR( 0.0f, fighter( 0 )._z, kFightingTolerance );
}

/**
 * @brief [FightingRulesTest] 공중 점프는 위를 새로 넣어야 나가고 캐릭터가 정한 횟수(결투사 1)까지다. 위를 쥐고 있기만 하면 나가지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, AirJumpRelaunchesOnceOnANewUpPress )
{
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    tap( 0, kFightingUp );
    SW_EXPECT_NEAR( 0.1f, fighter( 0 )._velocityY, kFightingTolerance ); // 4 x 높이 1 / 40 프레임
    run( 10 );
    tap( 0, kFightingUp );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._airJumpsUsed );
    SW_EXPECT_NEAR( 0.1f, fighter( 0 )._velocityY, kFightingTolerance ); // 다시 뛰었다
    run( 5 );
    tap( 0, kFightingUp ); // 두 번째 공중 점프는 없다
    SW_EXPECT_EQUAL( 1, fighter( 0 )._airJumpsUsed );
    SW_EXPECT_NEAR( 0.07f, fighter( 0 )._velocityY, kFightingTolerance ); // 0.1 에서 여섯 프레임 떨어졌다(프레임마다 0.005)

    run( 80 );
    SW_REQUIRE_TRUE( isState( 0, FighterState::Neutral ) );
    _arrHold[0]._direction = kFightingUp; // 쥐고 있으면 땅에서는 뛰지만 공중 점프는 나가지 않는다
    run( 5 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Jump ) );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._airJumpsUsed ); // 땅에서 뛸 때 다시 찼고, 쥔 위로는 쓰지 않았다
}

/**
 * @brief [FightingRulesTest] 공중 대시는 정한 프레임 동안 높이를 지킨 채 정한 거리를 가고, 한 번 뛰어 정한 횟수(결투사 1)까지다
 */
SW_TEST_CASE_F( FightingRulesTest, AirDashHoldsHeightAndCoversItsDistance )
{
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    placeApart( 4.0f );
    tap( 0, kFightingUp );
    run( 5 );
    tapAirDash();
    SW_EXPECT_EQUAL( 1, fighter( 0 )._airDashesUsed );
    SW_EXPECT_EQUAL( 6, fighter( 0 )._airDashFrames );
    const float32 startX = fighter( 0 )._x;
    const float32 startY = fighter( 0 )._y;
    SW_EXPECT_TRUE( startY > 0.1f );
    run( 6 );
    SW_EXPECT_NEAR( startX + 1.2f, fighter( 0 )._x, kFightingTolerance );
    SW_EXPECT_NEAR( startY, fighter( 0 )._y, kFightingTolerance );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._airDashFrames );

    tapAirDash(); // 두 번째 공중 대시는 없다
    SW_EXPECT_EQUAL( 1, fighter( 0 )._airDashesUsed );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._airDashFrames );
    run( 60 );
    SW_EXPECT_TRUE( isState( 0, FighterState::Neutral ) );
}

/**
 * @brief [FightingRulesTest] 실드는 지속 프레임에 선 자세가 막는 높이(상단 · 중단)를 피해 · 경직 없이 받아내고 반격 캔슬을 연다. 하단은 받아내지 못한다
 */
SW_TEST_CASE_F( FightingRulesTest, ShieldCatchesWithoutDamageAndOpensTheCounter )
{
    const optional<int32> counterIndex = def( "duelist" ).findMoveIndex( hashed_string( "jab" ) );
    const optional<int32> wardIndex    = def( "duelist" ).findMoveIndex( hashed_string( "ward" ) );
    SW_REQUIRE_TRUE( counterIndex.has_value() && wardIndex.has_value() );

    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    press( 0, kFightingButton4 ); // 실드: 2 프레임째부터 10 프레임 지속
    press( 1, kFightingButton1 ); // 중단, 3 프레임째에 닿는다
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 0 )._health ); // 가드와 달리 가드 피해가 없다
    SW_EXPECT_TRUE( isState( 0, FighterState::Attacking ) );     // 가드 경직도 없다 — 실드 기술이 이어진다
    SW_EXPECT_TRUE( fighter( 0 )._timeline.hasContact() );
    SW_EXPECT_TRUE( fighter( 1 )._timeline.wasBlocked() );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Blocked ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::Hit ) );
    press( 0, kFightingButton1 ); // 받아냈으므로 실드의 onHit 캔슬 창이 열렸다
    SW_EXPECT_EQUAL( *counterIndex, fighter( 0 )._moveIndex );

    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    press( 0, kFightingButton4 );
    run( 3 );
    press( 0, kFightingButton1 ); // 받아낸 것이 없으면 캔슬 창이 닫혀 있다
    SW_EXPECT_EQUAL( *wardIndex, fighter( 0 )._moveIndex );

    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    press( 0, kFightingButton4 );
    press( 1, kFightingButton2 ); // 하단은 선 실드가 받아내지 못한다
    run( 2 );
    SW_EXPECT_EQUAL( kFightingMaxHealth - 10, fighter( 0 )._health );
    SW_EXPECT_TRUE( isState( 0, FighterState::Hitstun ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::Blocked ) );
}

/**
 * @brief [FightingRulesTest] 연쇄 제한을 켜면 캔슬로 잇는 연쇄에서 같은 기술이 한 번만 나가고, 연쇄가 끝나면 다시 나간다. 끈 대전(기본)은 같은 기술로 캔슬한다
 */
SW_TEST_CASE_F( FightingRulesTest, ChainLimitAllowsEachMoveOncePerChain )
{
    _settings._inputBufferFrames = 0; // 거절된 누름이 선입력으로 뒤에 나가지 않게 한다
    SW_REQUIRE_TRUE( open( "beater", "basic" ) );
    press( 0, kFightingButton1 );
    run( 3 );
    press( 0, kFightingButton1 ); // 5 프레임째 — 캔슬 창 안
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );

    _settings._bChainMoveOnce = SW_TRUE;
    SW_REQUIRE_TRUE( open( "beater", "basic" ) );
    press( 0, kFightingButton1 );
    run( 3 );
    press( 0, kFightingButton1 ); // 이번 연쇄에 이미 낸 기술
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MoveStarted ) );
    press( 0, kFightingButton2 ); // 다른 기술로는 잇는다
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );
    SW_EXPECT_EQUAL( uint32{ 3 }, fighter( 0 )._chainMask ); // 0 번 · 1 번 기술
    run( 3 );
    press( 0, kFightingButton1 ); // 연쇄의 앞에서 낸 기술로 돌아가지 못한다
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );

    run( 12 );
    SW_REQUIRE_TRUE( isState( 0, FighterState::Neutral ) );
    press( 0, kFightingButton1 ); // 새 연쇄
    SW_EXPECT_EQUAL( 3, countEvents( FightingEvent::Type::MoveStarted ) );
    SW_EXPECT_EQUAL( uint32{ 1 }, fighter( 0 )._chainMask );
}

/**
 * @brief [FightingRulesTest] 연쇄 제한을 켠 대전은 기술이 마스크(32)를 넘는 캐릭터로 열리지 않는다. 끈 대전은 열린다
 */
SW_TEST_CASE_F( FightingRulesTest, ChainLimitRefusesFightersWithTooManyMoves )
{
    SW_EXPECT_LOG( "FightingMatch.ChainMoveLimit" );
    FighterDef        many  = def( "beater" );
    const FighterMove first = many._listMove[0];
    while ( many._listMove.size() <= FightingMatch::kChainMoveLimit )
    {
        many._listMove.push_back( first );
    }
    SW_EXPECT_TRUE( _match.initialize( many, def( "basic" ), _settings ) );
    _settings._bChainMoveOnce = SW_TRUE;
    SW_EXPECT_FALSE( _match.initialize( many, def( "basic" ), _settings ) );
}

/**
 * @brief [FightingRulesTest] 투사체는 첫 지속 프레임에 몸 앞에서 떠나 날아가 맞히고 사라진다. 서서 막으면 가드 피해만 든다
 */
SW_TEST_CASE_F( FightingRulesTest, ProjectileFliesHitsAndVanishes )
{
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    placeApart( 2.0f );
    _arrHold[1]._direction = kFightingLeft; // 1 번의 앞이라 가드하지 않는다(걸어온다)
    press( 0, kFightingButton3 );
    run( 2 );
    SW_EXPECT_FALSE( fighter( 0 )._projectile.isActive() ); // 발생 중
    run( 1 );
    SW_REQUIRE_TRUE( fighter( 0 )._projectile.isActive() );                   // 4 프레임째가 첫 지속 프레임
    SW_EXPECT_NEAR( -1.4f, fighter( 0 )._projectile._x, kFightingTolerance ); // 몸(-2) 앞 0.6
    SW_EXPECT_NEAR( 0.8f, fighter( 0 )._projectile._y, kFightingTolerance );
    SW_EXPECT_EQUAL( 30, fighter( 0 )._projectile._framesLeft );
    run( 1 );
    SW_EXPECT_NEAR( -1.2f, fighter( 0 )._projectile._x, kFightingTolerance ); // 프레임마다 0.2

    int32 frames = 0;
    while ( fighter( 1 )._health == kFightingMaxHealth && frames < 60 )
    {
        run( 1 );
        ++frames;
    }
    SW_EXPECT_EQUAL( kFightingMaxHealth - 8, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    SW_EXPECT_FALSE( fighter( 0 )._projectile.isActive() ); // 닿으면 사라진다
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Hit ) );

    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    placeApart( 2.0f ); // 1 번은 가만히 서서 막는다
    press( 0, kFightingButton3 );
    frames = 0;
    while ( fighter( 1 )._health == kFightingMaxHealth && frames < 60 )
    {
        run( 1 );
        ++frames;
    }
    SW_EXPECT_EQUAL( kFightingMaxHealth - 1, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Blockstun ) );
    SW_EXPECT_FALSE( fighter( 0 )._projectile.isActive() );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::Blocked ) );
}

/**
 * @brief [FightingRulesTest] 투사체는 캐릭터마다 한 발이고, 닿지 못하면 수명이 다해 사라진 뒤에야 다시 쏜다
 */
SW_TEST_CASE_F( FightingRulesTest, ProjectileIsOneAtATimeAndExpires )
{
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    placeApart( 4.0f ); // 수명(30 프레임 x 0.2) 안에 닿지 않는 거리
    press( 0, kFightingButton3 );
    run( 15 ); // 기술(15 프레임)이 끝났다
    SW_REQUIRE_TRUE( isState( 0, FighterState::Neutral ) );
    SW_REQUIRE_TRUE( fighter( 0 )._projectile.isActive() );
    press( 0, kFightingButton3 ); // 날아가는 동안에는 나가지 않는다
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MoveStarted ) );
    run( 20 );
    SW_EXPECT_FALSE( fighter( 0 )._projectile.isActive() );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    press( 0, kFightingButton3 );
    SW_EXPECT_EQUAL( 2, countEvents( FightingEvent::Type::MoveStarted ) );
}

/**
 * @brief [FightingRulesTest] 새 상태(공중 대시 · 쓴 횟수 · 날아가는 투사체)는 롤백 바이트에 실려, 되돌려 다시 돌리면 같은 바이트가 나온다
 */
SW_TEST_CASE_F( FightingRulesTest, AirAndProjectileStateSurviveARollback )
{
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    placeApart( 4.0f );
    press( 0, kFightingButton3 );
    run( 15 );
    tap( 0, kFightingUp );
    run( 2 );
    tapAirDash();
    run( 2 );
    SW_REQUIRE_EQUAL( 4, fighter( 0 )._airDashFrames );
    SW_REQUIRE_TRUE( fighter( 0 )._projectile.isActive() );
    const int32         projectileFrames = fighter( 0 )._projectile._framesLeft;
    const float32       projectileX      = fighter( 0 )._projectile._x;
    const vector<uint8> listSaved        = saveBytes();
    SW_REQUIRE_TRUE( listSaved.empty() == false );

    run( 8 );
    const vector<uint8> listFirst = saveBytes();
    SW_EXPECT_EQUAL( 0, fighter( 0 )._airDashFrames );

    SW_REQUIRE_TRUE( _match.loadState( listSaved ) );
    SW_EXPECT_EQUAL( 4, fighter( 0 )._airDashFrames );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._airDashesUsed );
    SW_EXPECT_EQUAL( projectileFrames, fighter( 0 )._projectile._framesLeft );
    SW_EXPECT_NEAR( projectileX, fighter( 0 )._projectile._x, kFightingTolerance );
    run( 8 );
    SW_EXPECT_TRUE( saveBytes() == listFirst );
}

/**
 * @brief [FightingRulesTest] 훈련 대전은 라운드 시간이 흐르지 않고, 피해로 쓰러지지 않으며, 콤보가 끝나면 체력이 찬다
 */
SW_TEST_CASE_F( FightingRulesTest, TrainingNeverEndsARoundAndRefillsHealth )
{
    _settings._bTraining   = SW_TRUE;
    _settings._roundFrames = 5;
    SW_REQUIRE_TRUE( open( "basic", "basic" ) );
    SW_EXPECT_EQUAL( 0, _match.getRoundFramesRemaining() ); // 시간 제한이 없다
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 5 ) );
    press( 0, kFightingButton3 ); // 피해 10
    run( 2 );
    SW_EXPECT_EQUAL( 1, fighter( 1 )._health );
    SW_EXPECT_TRUE( isState( 1, FighterState::Hitstun ) );
    run( 13 ); // 경직이 끝나 콤보가 비워진다
    SW_EXPECT_TRUE( isState( 1, FighterState::Neutral ) );
    SW_EXPECT_EQUAL( kFightingMaxHealth, fighter( 1 )._health );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::Knockout ) );
    SW_EXPECT_EQUAL( 0, countEvents( FightingEvent::Type::TimeOut ) ); // 라운드 시간 5 프레임을 넘겼다
    SW_EXPECT_TRUE( _match.getSeries().getPhase() == RoundSeriesPhase::RoundActive );
    SW_EXPECT_EQUAL( -1, getLastRoundWinner( _match ) );
}

/**
 * @brief [FightingRulesTest] 평면 대전도 두 라운드를 먼저 얻는 쪽이 이긴다 — 1 대 1 에서는 끝나지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, PlanarMatchIsFirstToTwoRounds )
{
    _settings._roundOverFrames = 3;
    SW_REQUIRE_TRUE( open( "duelist", "duelist" ) );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 0 ) );
    run( 1 );
    SW_EXPECT_EQUAL( 1, _match.getRoundWins( 0 ) );
    SW_EXPECT_EQUAL( -1, _match.getMatchWinner() );
    run( 3 );
    SW_EXPECT_EQUAL( 2, _match.getRound() );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 0, 0 ) );
    run( 1 );
    SW_EXPECT_EQUAL( 1, _match.getRoundWins( 1 ) );
    SW_EXPECT_EQUAL( -1, _match.getMatchWinner() );
    run( 3 );
    SW_EXPECT_EQUAL( 3, _match.getRound() );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 0 ) );
    run( 1 );
    SW_EXPECT_EQUAL( 2, _match.getRoundWins( 0 ) );
    SW_EXPECT_EQUAL( 0, _match.getMatchWinner() );
    SW_EXPECT_EQUAL( 3, countEvents( FightingEvent::Type::RoundEnd ) );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::MatchEnd ) );
}

/**
 * @brief [FightingRulesTest] 평면 대전의 결정성: 점프 · 공중 대시 · 투사체 · 실드 · 연쇄 제한이 섞인 입력을 두 판에 돌리면 세이브 바이트가 같고, 중간 세이브를 읽어 이어 돌려도 같다
 */
SW_TEST_CASE_F( FightingRulesTest, PlanarMatchDeterminism )
{
    _settings._bChainMoveOnce = SW_TRUE;
    const auto setup          = [this]( FightingMatch& match )
    { return match.initialize( def( "duelist" ), def( "duelist" ), _settings ); };
    const auto step = []( FightingMatch& match, int32 stepIndex )
    {
        InputFrame input0;
        InputFrame input1;
        // 0 번은 뛰고 앞을 끊어 넣어 공중 대시를 내며 투사체를 쏜다. 1 번은 다가오며 실드와 하단을 낸다.
        input0._direction = static_cast<uint8>( stepIndex % 17 == 0 ? kFightingUp : ( stepIndex % 5 < 2 ? kFightingRight : 5 ) );
        input1._direction = static_cast<uint8>( stepIndex % 23 == 0 ? kFightingUpForward : ( stepIndex % 11 == 0 ? kFightingDown : kFightingLeft ) );
        input0._buttons   = static_cast<uint16>( stepIndex % 7 == 0 ? kFightingButton3 : ( stepIndex % 9 == 0 ? kFightingButton1 : 0 ) );
        input1._buttons   = static_cast<uint16>( stepIndex % 6 == 0 ? kFightingButton4 : ( stepIndex % 13 == 0 ? kFightingButton2 : 0 ) );
        match.advanceFrame( input0, input1 );
    };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<FightingMatch>( setup, step, 240 ) );
}

/**
 * @brief [FightingTest] 평면 카탈로그는 횡이동 · 점프 커맨드를 받지 않고, 공중 대시 횟수는 커맨드를, 투사체는 판정 상자를 요구한다. 평면 여부가 다른 두 캐릭터로는 대전이 열리지 않는다
 */
SW_TEST_CASE( FightingTest, CatalogRefusesBrokenPlanarAndProjectileData )
{
    SW_EXPECT_LOG( "FighterCatalog.PlanarFighterTakesNoPlaneCommand" );
    SW_EXPECT_LOG( "FighterCatalog.IdNeedsReadableCommand" );
    SW_EXPECT_LOG( "FighterCatalog.FighterIdErrorsNot" );
    SW_EXPECT_LOG( "FighterCatalog.MoveBadProjectile" );
    SW_EXPECT_LOG( "FighterCatalog.FighterMoveNotRead" );
    SW_EXPECT_LOG( "FightingMatch.PlanarMismatch" );
    FighterCatalog withSidestep;
    SW_EXPECT_FALSE( withSidestep.loadFromDetachedText( R"(<FighterCatalog planar="true"><Fighter id="a" name="A" sidestep="u"/></FighterCatalog>)", "FightingTest" ) );
    SW_EXPECT_TRUE( withSidestep.isEmpty() );

    FighterCatalog noDashCommand;
    SW_EXPECT_FALSE( noDashCommand.loadFromDetachedText( R"(<FighterCatalog planar="true"><Fighter id="a" name="A" airDashes="1"/></FighterCatalog>)", "FightingTest" ) );
    SW_EXPECT_TRUE( noDashCommand.isEmpty() );

    // 판정 상자가 없는 기술은 쏠 것이 없고, 수명만 적은 기술은 반만 적은 것이다.
    FighterCatalog noHitbox;
    SW_EXPECT_FALSE( noHitbox.loadFromDetachedText(
        R"(<FighterCatalog planar="true"><Fighter id="a" name="A"><Move id="shot" startup="2" command="1" projectileSpeed="0.2" projectileFrames="10"/></Fighter></FighterCatalog>)", "FightingTest" ) );
    FighterCatalog halfWritten;
    SW_EXPECT_FALSE( halfWritten.loadFromDetachedText( R"(<FighterCatalog planar="true"><Fighter id="a" name="A"><Move id="bolt" command="1" projectileFrames="10"/></Fighter></FighterCatalog>)",
                                                       "FightingTest" ) );

    FighterCatalog planar;
    SW_REQUIRE_TRUE( planar.loadFromDetachedText( kFightingPlanarCatalogXML, "FightingTest" ) );
    FighterCatalog spatial;
    SW_REQUIRE_TRUE( spatial.loadFromDetachedText( kFightingCatalogXML, "FightingTest" ) );
    const FighterDef* const pDuelist = planar.find( hashed_string( "duelist" ) );
    const FighterDef* const pBasic   = spatial.find( hashed_string( "basic" ) );
    SW_REQUIRE_TRUE( pDuelist != nullptr && pBasic != nullptr );
    SW_EXPECT_TRUE( pDuelist->_bPlanar );
    SW_EXPECT_FALSE( pBasic->_bPlanar );
    SW_EXPECT_TRUE( pDuelist->_listMove[2].isProjectile() );
    SW_EXPECT_TRUE( pDuelist->_listMove[3]._bShield );
    FightingMatch match;
    SW_EXPECT_FALSE( match.initialize( *pBasic, *pDuelist, FightingRules{} ) );
}

/**
 * @brief [FightingRulesTest] 기술 한 줄만 더하면 EX 기술이 하나 는다 — 보통기의 캔슬 창은 묶음으로 가리켜 고치지 않고, 줄에 적은 스타일에서만 나가며 게이지를 쓴다
 */
SW_TEST_CASE_F( FightingRulesTest, OneMoveLineAddsAnExMove )
{
    const string kLines( R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="stylist" name="Stylist" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Weapon id="gale"/>
    <Weapon id="thorn"/>
    <Move id="jab" group="Normal" command="1" meterGain="40" startup="3" active="2" recovery="6" damage="10" hitstun="12" blockstun="6"><Hitbox x="0.6" y="0.8" w="1.4" h="1.6"/><Cancel groups="Normal,EX" from="5" to="10" onHit="true"/></Move>
    <Move id="low_ex" group="EX" weapon="gale" command="3" meterCost="40" startup="3" active="2" recovery="6"/>
  </Fighter>
</FighterCatalog>)" );
    const string kNewLine( R"(    <Move id="jab_ex" group="EX" weapon="thorn" command="2" meterCost="40" startup="3" active="2" recovery="6"/>
)" );
    string       added = kLines;
    added.insert( kLines.find( "  </Fighter>" ), kNewLine );
    _settings._meterMax = 100;

    // 지르기가 막힌 뒤 캔슬 창 안에서 2 를 누르면 지금 기술이 pExpected 다.
    const auto expectCancel = [this]( const string& xmlText, const utf8* pStyle, const utf8* pExpected )
    {
        FighterCatalog catalog;
        SW_REQUIRE_TRUE( catalog.loadFromDetachedText( xmlText, "FightingExTest" ) );
        const FighterDef* const pFighter = catalog.find( hashed_string( "stylist" ) );
        SW_REQUIRE_NOT_NULL( pFighter );
        SW_REQUIRE_TRUE( _match.initialize( *pFighter, def( "basic" ), _settings ) );
        SW_REQUIRE_TRUE( _match.selectStyle( 0, hashed_string( pStyle ) ) );
        run( 1 );
        placeApart( 0.6f );
        press( 0, kFightingButton1 );
        run( 4 );
        SW_EXPECT_EQUAL( 40, fighter( 0 )._meter );
        press( 0, kFightingButton2 );
        const hashed_string moveID = pFighter->_listMove[static_cast<size_t>( fighter( 0 )._moveIndex )]._id;
        SW_EXPECT_TRUE( moveID == hashed_string( pExpected ) );
        SW_EXPECT_EQUAL( moveID == hashed_string( "jab_ex" ) ? 0 : 40, fighter( 0 )._meter );
    };
    expectCancel( kLines, "thorn", "jab" );
    expectCancel( added, "gale", "jab" ); // 다른 스타일이다
    expectCancel( added, "thorn", "jab_ex" );
}

/**
 * @brief [FightingTest] 다른 캐릭터를 물려받은 캐릭터는 그 기술을 받고, 적은 기술만 고치거나 더하며, 적은 차례에 놓는다
 */
SW_TEST_CASE( FightingTest, FighterInheritsMovesByID )
{
    FighterCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="boxer" _base="wrestler" name="Boxer" health="90">
    <Move id="hook" command="2" weapon="fists" _after="straight"/>
    <Move id="uppercut" weapon="staff" _after="low"/>
    <Weapon id="fists"/>
    <Weapon id="staff"/>
  </Fighter>
  <Fighter id="wrestler" name="Wrestler" health="150" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="straight" command="1" startup="10"/>
    <Move id="uppercut" command="2" startup="16"><Hitbox x="0.6" y="0.9" w="1.4" h="1.4"/></Move>
    <Move id="low" command="3"/>
  </Fighter>
</FighterCatalog>)",
                                                   "FightingTest" ) );
    const FighterDef* const pChild    = catalog.find( hashed_string( "boxer" ) );
    const FighterDef* const pParent = catalog.find( hashed_string( "wrestler" ) );
    SW_REQUIRE_TRUE( pChild != nullptr && pParent != nullptr );
    SW_EXPECT_EQUAL( 90, pChild->_health );
    SW_REQUIRE_EQUAL( size_t( 4 ), pChild->_listMove.size() );
    SW_EXPECT_TRUE( pChild->_listMove[0]._id == hashed_string( "straight" ) );
    SW_EXPECT_EQUAL( 10, pChild->_listMove[0]._startup );
    SW_EXPECT_TRUE( pChild->_listMove[1]._id == hashed_string( "hook" ) );
    SW_EXPECT_TRUE( pChild->_listMove[2]._id == hashed_string( "low" ) );
    const FighterMove& changed = pChild->_listMove[3];
    SW_EXPECT_TRUE( changed._id == hashed_string( "uppercut" ) );
    SW_EXPECT_TRUE( changed._weapon == hashed_string( "staff" ) );
    SW_EXPECT_EQUAL( 16, changed._startup );
    SW_EXPECT_EQUAL( size_t( 1 ), changed._listHitbox.size() );
    SW_REQUIRE_EQUAL( size_t( 3 ), pParent->_listMove.size() );
    SW_EXPECT_TRUE( pParent->_listMove[1]._weapon.empty() );
    SW_EXPECT_TRUE( pParent->_listWeapon.empty() );
}

/**
 * @brief [FightingRulesTest] 게이지는 맞히기 · 막히기 · 잡기로 차고 맞은 쪽은 정한 백분율만큼 차며, EX 는 모자라면 나가지 않고 나가면 그만큼 쓴다. 롤백 상태에 실린다
 */
SW_TEST_CASE_F( FightingRulesTest, MeterFillsFromContactsAndPaysForTheExMove )
{
    _settings._meterMax           = 100;
    _settings._meterTakenPercent  = 50;
    const optional<int32> exIndex = def( "charger" ).findMoveIndex( hashed_string( "art" ) );
    SW_REQUIRE_TRUE( exIndex.has_value() );
    SW_REQUIRE_TRUE( open( "charger", "basic" ) );

    placeApart( 0.6f );
    press( 0, kFightingButton2 ); // 하단이라 맞는다
    run( 30 );
    SW_EXPECT_EQUAL( 20, fighter( 0 )._meter );
    SW_EXPECT_EQUAL( 10, fighter( 1 )._meter );
    press( 0, kFightingButton1 | kFightingButton2 ); // 20 으로는 모자라 보통 기술이 나간다
    SW_EXPECT_TRUE( fighter( 0 )._moveIndex != *exIndex );
    run( 40 );

    SW_REQUIRE_TRUE( open( "charger", "basic" ) );
    placeApart( 0.6f );
    press( 0, kFightingButton2 );
    run( 30 );
    placeApart( 0.6f );
    press( 0, kFightingButton1 ); // 선 상대가 막는 중단: 때린 쪽만 찬다
    run( 30 );
    SW_EXPECT_EQUAL( 40, fighter( 0 )._meter );
    SW_EXPECT_EQUAL( 10, fighter( 1 )._meter );
    const vector<uint8> savedBytes = saveBytes();
    press( 0, kFightingButton1 | kFightingButton2 );
    SW_EXPECT_EQUAL( *exIndex, fighter( 0 )._moveIndex );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._meter );
    SW_REQUIRE_TRUE( _match.loadState( savedBytes ) );
    SW_EXPECT_EQUAL( 40, fighter( 0 )._meter );

    SW_REQUIRE_TRUE( open( "charger", "basic" ) );
    placeApart( 0.6f );
    press( 0, kFightingButton4 ); // 잡기는 풀기 창이 닫혀 들어갈 때 찬다
    run( 60 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::ThrowLanded ) );
    SW_EXPECT_EQUAL( 30, fighter( 0 )._meter );
    SW_EXPECT_EQUAL( 15, fighter( 1 )._meter );
}

/**
 * @brief [FightingRulesTest] 최대보다 많이 쓰는 기술이 있는 캐릭터로는 대전이 열리지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, MoveCostingMoreThanTheMeterRefusesTheMatch )
{
    SW_EXPECT_LOG( "FightingMatch.MeterCost" );
    _settings._meterMax = 30;
    SW_EXPECT_FALSE( open( "charger", "basic" ) );
}

/**
 * @brief [FightingRulesTest] 고른 스타일의 기술만 나가고, 스타일과 게이지는 다음 라운드로 이어진다. 스타일이 아닌 캐릭터는 고르지 못한다
 */
SW_TEST_CASE_F( FightingRulesTest, ChosenStyleGatesItsMovesAndStaysAcrossRounds )
{
    _settings._meterMax             = 100;
    _settings._roundOverFrames      = 10;
    const optional<int32> highIndex = def( "charger" ).findMoveIndex( hashed_string( "high" ) );
    SW_REQUIRE_TRUE( highIndex.has_value() );
    SW_REQUIRE_TRUE( open( "charger", "basic" ) );
    SW_EXPECT_FALSE( _match.selectStyle( 0, hashed_string( "fists" ) ) );
    SW_EXPECT_FALSE( _match.selectStyle( 1, hashed_string( "style_high" ) ) );
    SW_REQUIRE_TRUE( _match.selectStyle( 0, hashed_string( "style_high" ) ) );

    press( 0, kFightingButton3 );
    SW_EXPECT_EQUAL( *highIndex, fighter( 0 )._moveIndex );
    run( 30 );

    placeApart( 0.6f );
    SW_REQUIRE_TRUE( _match.setFighterHealth( 1, 1 ) );
    press( 0, kFightingButton2 );
    run( 60 );
    SW_EXPECT_EQUAL( 2, _match.getRound() );
    SW_EXPECT_EQUAL( 1, fighter( 0 )._weaponIndex );
    SW_EXPECT_EQUAL( 20, fighter( 0 )._meter );
}

/**
 * @brief [FightingRulesTest] 한 캐릭터에 스타일(switchMove 없음)과 바꿔 드는 장비를 섞으면 캐릭터를 넣지 않는 오류다
 */
SW_TEST_CASE_F( FightingRulesTest, MixingStylesAndSwitchableWeaponsRejectsTheFighter )
{
    SW_EXPECT_LOG( "FighterCatalog.WeaponMixedStyle" );
    SW_EXPECT_LOG( "FighterCatalog.FighterWeaponNotRead" );
    FighterCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<FighterCatalog buttons="1,2,3,4">
  <Fighter id="mixed" name="Mixed" sidestep="u" sidestepDown="d,n" jump="u/f">
    <Move id="poke" command="1"/>
    <Move id="draw" command="3"/>
    <Weapon id="style_low"/>
    <Weapon id="blade" switchMove="draw"/>
  </Fighter>
</FighterCatalog>)",
                                                   "FightingStyleTest" ) );
}

/** @brief [FightingTest] 장비 줄(`<Weapon>`)은 읽고 쓰고 다시 읽어도 같다 */
SW_TEST_CASE( FightingTest, WeaponRowSurvivesRewrite )
{
    FormatRoundTripTestUtil::expectXMLSurvivesRewrite( "sw::FighterWeaponDef", R"(<Weapon id="sword" name="Sword" switchMove="draw" switchCooldown="30"/>)" );
}
/**
 * @brief [FightingRulesTest] 히트는 정한 프레임만큼만 켜져 있고, 꺼진 뒤 같은 라운드에 다시 켜지지 않는다
 */
SW_TEST_CASE_F( FightingRulesTest, HeatRunsOutAndStaysSpent )
{
    _settings._bHeatEnabled = SW_TRUE;
    SW_REQUIRE_TRUE( open( "special", "basic" ) );
    _arrHold[1]._direction = kFightingLeft; // 1 번의 앞이라 가드하지 않는다
    press( 0, kFightingButton2 );
    SW_REQUIRE_EQUAL( _settings._heatFrames, fighter( 0 )._heatFrames );
    run( _settings._heatFrames / 2 );
    SW_EXPECT_TRUE( fighter( 0 )._heatFrames > 0 );
    run( _settings._heatFrames );
    SW_EXPECT_EQUAL( 0, fighter( 0 )._heatFrames );
    press( 0, kFightingButton2 );
    SW_EXPECT_EQUAL( 1, countEvents( FightingEvent::Type::HeatActivated ) );
}

SW_TEST_FILE_END()
