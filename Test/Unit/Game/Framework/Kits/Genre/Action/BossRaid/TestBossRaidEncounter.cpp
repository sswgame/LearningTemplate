#include "pch.h"

#include "Core/Container/string.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidBuild.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidCatalog.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidEncounter.h"
#include "Game/Framework/Kits/Genre/Action/BossRaid/BossRaidSnapshot.h"
#include "Game/Framework/Runtime/Base/Network/NetSelfPose.h"
#include "Game/Framework/Runtime/Gameplay/Progression/Growth/SkillTreeCatalog.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Engine/Network/Session/NetBodyTestUtil.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestBossRaidEncounter )

using namespace sw;

namespace
{
    constexpr float32 kStep = 1.0f / 60.0f;

    constexpr const utf8* kTreeXML = R"(<SkillTreeCatalog>
        <Tree id="t">
            <Skill id="strong" group="hit"><Stats damage="0.5"/></Skill>
            <Skill id="swift" group="hit"><Stats cooldown="-0.5"/></Skill>
            <Skill id="deep" group="counter" spent="1" cost="3"><Stats stagger="1"/></Skill>
        </Tree>
    </SkillTreeCatalog>)";

    /** @brief 직업 하나 · 각인 하나에 관문 하나를 끼운 데이터입니다. @p pGate 는 `<Gate>` 하나입니다. */
    string makeRaidXML( const utf8* pGate )
    {
        string xml = R"(<BossRaidCatalog skillPoints="2" engravingPoints="2" gemCount="1">)";
        xml += pGate;
        xml += R"(<Class id="a" name="a" tripodTree="t" maxHealth="200" speed="5">
                <Skill id="hit" damage="30" stagger="10" range="8" cooldown="1" destruction="0"><Tripod node="strong"/><Tripod node="swift"/></Skill>
                <Skill id="counter" damage="10" stagger="5" range="8" cooldown="1" destruction="0" counter="true"><Tripod node="deep"/></Skill>
            </Class>
            <Engraving id="grudge" maxLevel="3"><Stats damage="0.1"/></Engraving>
        </BossRaidCatalog>)";
        return xml;
    }

    struct Raid
    {
        BossRaidCatalog   _catalog;
        SkillTreeCatalog  _trees;
        BossRaidBuild     _build;
        BossRaidEncounter _encounter;

        [[nodiscard]] bool open( const utf8* pGate )
        {
            const string xml = makeRaidXML( pGate );
            if ( _catalog.loadFromDetachedText( xml.c_str(), "BossRaidTest" ) == false || _trees.loadFromDetachedText( kTreeXML, "BossRaidTest" ) == false )
                return false;
            _build.reset( _catalog );
            return _encounter.start( _catalog, _trees, _build, 0, 5 );
        }

        /** @brief @p seconds 동안, 또는 판이 끝나거나 @p stop 이 참이 될 때까지 돌립니다. */
        template <typename TStop>
        void run( float32 seconds, bool bAutoPlay, TStop&& stop )
        {
            const int32 steps = static_cast<int32>( seconds / kStep );
            for ( int32 step = 0; step < steps && stop() == false; ++step )
            {
                _encounter.update( kStep, BossRaidCommand{}, bAutoPlay );
            }
        }
    };

    constexpr const utf8* kShortGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1" revives="1">
        <Health maxHealth="900" poiseMax="60" poiseBreakDuration="2"/>
        <Strike counterWindow="0.6"><Part name="horn" zone="High" breakHealth="40"/></Strike>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="10" counterable="true"/>
        <Gimmick id="shelter" type="Position" healthBelow="0.5" duration="8" radius="1.8"/>
    </Gate>)";
} // namespace

/** @brief [BossRaidEncounterTest] 전투가 읽지 않는 능력치의 각인은 카탈로그가 거절하고, 등 뒤 피해는 각인만 준다 */
SW_TEST_CASE( BossRaidEncounterTest, UnknownStatNamesAreRefused )
{
    SW_EXPECT_LOG( "StatBlock.UnknownName" );
    BossRaidCatalog catalog;
    SW_EXPECT_TRUE( catalog.loadFromDetachedText( R"(<BossRaidCatalog skillPoints="2" engravingPoints="2" gemCount="1"><Engraving id="ambush"><Stats back="0.1"/></Engraving></BossRaidCatalog>)", "BossRaidTest" ) );
    BossRaidCatalog typo;
    SW_EXPECT_FALSE( typo.loadFromDetachedText( R"(<BossRaidCatalog skillPoints="2" engravingPoints="2" gemCount="1"><Engraving id="grudge"><Stats damge="0.1"/></Engraving></BossRaidCatalog>)", "BossRaidTest" ) );

    SkillTreeCatalog trees;
    SW_REQUIRE_TRUE( trees.loadFromDetachedText( kTreeXML, "BossRaidTest" ) );
    SW_EXPECT_TRUE( trees.validateStatNames( BossRaidCatalog::kArrSkillStatName ) );
    SkillTreeCatalog backTree;
    SW_REQUIRE_TRUE( backTree.loadFromDetachedText( R"(<SkillTreeCatalog><Tree id="t"><Skill id="ambush"><Stats back="0.5"/></Skill></Tree></SkillTreeCatalog>)", "BossRaidTest" ) );
    SW_EXPECT_FALSE( backTree.validateStatNames( BossRaidCatalog::kArrSkillStatName ) );
}

SW_TEST_CASE( BossRaidEncounterTest, BuildKeepsPointAndGemBudgets )
{
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( kShortGate ) );
    const SkillTreeDef* const pTree = raid._trees.find( hashed_string( "t" ) );
    SW_REQUIRE_TRUE( pTree != nullptr );

    SW_REQUIRE_TRUE( raid._build.cycleSkillModifier( raid._catalog, *pTree, 0, hashed_string( "hit" ) ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( raid._build.getSkillModifiers().size() ) );
    // 같은 묶음은 하나만 고른다
    SW_REQUIRE_TRUE( raid._build.cycleSkillModifier( raid._catalog, *pTree, 0, hashed_string( "hit" ) ) );
    SW_EXPECT_EQUAL( 1u, static_cast<uint32>( raid._build.getSkillModifiers().size() ) );
    // 점수 3 짜리 마디는 상한 2 를 넘어 고를 수 없다
    SW_EXPECT_FALSE( raid._build.cycleSkillModifier( raid._catalog, *pTree, 1, hashed_string( "counter" ) ) );

    for ( int32 index = 0; index < 2; ++index )
    {
        raid._build.cycleEngraving( raid._catalog, 0 );
    }
    SW_EXPECT_EQUAL( 2, raid._build.getEngravingLevel( 0 ) );
    raid._build.cycleEngraving( raid._catalog, 0 );
    SW_EXPECT_EQUAL( 0, raid._build.getEngravingLevel( 0 ) );

    raid._build.cycleGem( raid._catalog, 0 );
    raid._build.cycleGem( raid._catalog, 1 );
    SW_EXPECT_TRUE( raid._build.getGem( 0 ) == BossRaidGemType::Damage );
    SW_EXPECT_TRUE( raid._build.getGem( 1 ) == BossRaidGemType::None );
}

SW_TEST_CASE( BossRaidEncounterTest, AutoPlayClearsTheGateTheSameWayTwice )
{
    Raid first;
    Raid second;
    for ( Raid* pRaid : { &first, &second } )
    {
        SW_REQUIRE_TRUE( pRaid->open( kShortGate ) );
        pRaid->run( 120.0f, true, [pRaid]()
        { return pRaid->_encounter.getPhase() == BossRaidPhase::Cleared; } );
    }
    SW_REQUIRE_TRUE( first._encounter.getPhase() == BossRaidPhase::Cleared );
    SW_EXPECT_EQUAL( 1, first._encounter.getPassedGimmickCount() );
    SW_EXPECT_TRUE( first._encounter.getStaggerCount() >= 1 );
    SW_EXPECT_EQUAL( first._encounter.getElapsed(), second._encounter.getElapsed() );
    const int32 mvp = first._encounter.findMvpIndex();
    SW_EXPECT_TRUE( 0 <= mvp && mvp < BossRaidEncounter::kPartySize );
    SW_EXPECT_TRUE( first._encounter.computeDamageRank( 0 ) >= 1 );
}

SW_TEST_CASE( BossRaidEncounterTest, CounterInTheWindowCancelsTheAttack )
{
    constexpr const utf8* kCounterGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="100000"/>
        <Strike counterWindow="0.6"/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0" counterable="true"/>
    </Gate>)";
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( kCounterGate ) );
    raid.run( 30.0f, true, [&raid]()
    { return raid._encounter.getCounterCount() > 0; } );
    SW_REQUIRE_TRUE( raid._encounter.getCounterCount() > 0 );
    SW_EXPECT_TRUE( raid._encounter.findPattern() == nullptr );
}

SW_TEST_CASE( BossRaidEncounterTest, StandingStillFailsTheGimmickAndWipes )
{
    constexpr const utf8* kGimmickGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="200"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0"/>
        <Gimmick id="shelter" type="Position" healthBelow="0.99" duration="8" radius="1.5"/>
    </Gate>)";
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( kGimmickGate ) );
    raid.run( 30.0f, false, [&raid]()
    { return raid._encounter.getPhase() == BossRaidPhase::Wiped; } );
    SW_EXPECT_TRUE( raid._encounter.getPhase() == BossRaidPhase::Wiped );
    SW_EXPECT_EQUAL( 0, raid._encounter.getPassedGimmickCount() );
    // 기믹 동안 체력은 기믹 선에서 멈춰 있었다
    SW_EXPECT_TRUE( raid._encounter.getBossHealth().isAlive() );
}

SW_TEST_CASE( BossRaidEncounterTest, ColorGimmickPassesOnOwnColorAndWipesElsewhere )
{
    constexpr const utf8* kColorGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="200"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0"/>
        <Gimmick id="hues" type="Color" healthBelow="0.99" duration="9" radius="1.8"/>
    </Gate>)";
    Raid moving;
    SW_REQUIRE_TRUE( moving.open( kColorGate ) );
    moving.run( 30.0f, true, [&moving]()
    { return moving._encounter.getPassedGimmickCount() > 0; } );
    SW_EXPECT_EQUAL( 1, moving._encounter.getPassedGimmickCount() );

    Raid standing;
    SW_REQUIRE_TRUE( standing.open( kColorGate ) );
    standing.run( 30.0f, false, [&standing]()
    { return standing._encounter.getPhase() == BossRaidPhase::Wiped; } );
    SW_EXPECT_TRUE( standing._encounter.getPhase() == BossRaidPhase::Wiped );
}

SW_TEST_CASE( BossRaidEncounterTest, BombBreaksThePartAndItsAttackStops )
{
    constexpr const utf8* kPartGate = R"(<Gate id="g" turnRate="0" enrageTime="300" patternInterval="1">
        <Health maxHealth="100000"/>
        <Strike><Part name="horn" zone="High" breakHealth="40"/></Strike>
        <Pattern id="charge" aim="Target" shape="Line" radius="9" width="2" windup="1.4" damage="0" part="horn"/>
    </Gate>)";
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( kPartGate ) );
    BossRaidCommand approach;
    approach._move = float2{ 0.4f, 0.9f };
    for ( int32 step = 0; step < 20; ++step )
    {
        raid._encounter.update( kStep, approach, false );
    }
    BossRaidCommand bomb;
    bomb._itemSlot = 2;
    raid._encounter.update( kStep, bomb, false );
    SW_REQUIRE_TRUE( raid._encounter.getBrokenPartCount() == 1 );

    bool bSeen = false;
    raid.run( 5.0f, false, [&raid, &bSeen]()
    {
        bSeen = bSeen || raid._encounter.findPattern() != nullptr;
        return false;
    } );
    // 부수기 전에 시작한 예고는 끝까지 간다 — 그 뒤 5 초 안에 새 돌진은 없다
    bSeen = false;
    raid.run( 5.0f, false, [&raid, &bSeen]()
    {
        bSeen = bSeen || raid._encounter.findPattern() != nullptr;
        return false;
    } );
    SW_EXPECT_FALSE( bSeen );
}

SW_TEST_CASE( BossRaidEncounterTest, EnrageAfterTheTimeLimit )
{
    constexpr const utf8* kEnrageGate = R"(<Gate id="g" turnRate="2" enrageTime="1" patternInterval="1">
        <Health maxHealth="100000"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0"/>
    </Gate>)";
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( kEnrageGate ) );
    raid.run( 0.5f, false, []()
    { return false; } );
    SW_EXPECT_FALSE( raid._encounter.isEnraged() );
    raid.run( 1.0f, false, []()
    { return false; } );
    SW_EXPECT_TRUE( raid._encounter.isEnraged() );
}

/** @brief [BossRaidEncounterTest] 원격 사람이 맡은 공격대원은 동료 판단 대신 그 명령을 따르고(누름은 한 번만), 돌려주면 동료 판단이 다시 몬다. 0 번과 범위 밖은 맡길 수 없다 */
SW_TEST_CASE( BossRaidEncounterTest, RemotePersonDrivesAPartyMemberUntilReleased )
{
    constexpr const utf8* kLongGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="100000"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0"/>
    </Gate>)";
    constexpr int32 kRemote = 1;
    Raid            raid;
    SW_REQUIRE_TRUE( raid.open( kLongGate ) );
    const auto getMember = [&raid]() -> const BossRaidMember&
    { return raid._encounter.getMembers()[1]; };
    const auto getPosition = [&getMember]()
    { return getMember()._position; };

    BossRaidCommand away;
    away._move = float2{ 0.0f, -1.0f }; // 보스에게서 멀어지는 쪽이다 — 동료 판단은 보스 곁으로 다가간다
    SW_EXPECT_FALSE( raid._encounter.commandMember( 0, away ) );
    SW_EXPECT_FALSE( raid._encounter.commandMember( BossRaidEncounter::kPartySize, away ) );
    SW_EXPECT_EQUAL( 0, raid._encounter.countRemoteMembers() );
    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, away ) );
    SW_EXPECT_EQUAL( 1, raid._encounter.countRemoteMembers() );

    const float32 startY = getPosition()._y;
    raid.run( 0.5f, false, []()
    { return false; } );
    SW_EXPECT_TRUE( getPosition()._y < startY - 1.0f ); // 이동은 다음 명령까지 유지한다

    BossRaidCommand strike;
    strike._skillSlot = 0;
    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, strike ) );
    raid._encounter.update( kStep, BossRaidCommand{}, false );
    const float32 firstHit = getMember()._damage;
    const float2  idlePosition    = getPosition();
    SW_REQUIRE_TRUE( firstHit > 0.0f );
    raid.run( 2.5f, false, []()
    { return false; } );
    SW_EXPECT_EQUAL( firstHit, getMember()._damage ); // 재사용 대기가 끝나도 다시 치지 않는다 — 누름은 한 걸음에만 쓴다
    SW_EXPECT_NEAR( 0.0f, float2::getDistance( idlePosition, getPosition() ), 1.0e-4f ); // 조작이 없는 사람의 자리는 동료 판단이 옮기지 않는다

    raid._encounter.releaseMember( kRemote );
    SW_EXPECT_EQUAL( 0, raid._encounter.countRemoteMembers() );
    raid.run( 1.0f, false, []()
    { return false; } );
    SW_EXPECT_TRUE( float2::getDistance( idlePosition, getPosition() ) > 1.0f ); // 동료 판단이 보스 곁으로 데려간다
}

/** @brief [BossRaidEncounterTest] 한 걸음 앞에 명령이 여럿 오면 앞 명령의 누름이 뒤의 이동에 지워지지 않는다. 자리를 돌려주거나 판을 새로 열면 그 앞의 누름은 나가지 않는다 */
SW_TEST_CASE( BossRaidEncounterTest, RemotePressSurvivesALaterCommandInTheSameStep )
{
    constexpr const utf8* kLongGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="100000"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0"/>
    </Gate>)";
    constexpr int32 kRemote = 1;
    Raid            raid;
    SW_REQUIRE_TRUE( raid.open( kLongGate ) );
    BossRaidCommand strike;
    strike._skillSlot = 0;
    BossRaidCommand walk;
    walk._move = float2{ 1.0f, 0.0f };

    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, strike ) );
    raid._encounter.releaseMember( kRemote );
    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, walk ) ); // 같은 자리를 이어받은 사람
    raid._encounter.update( kStep, BossRaidCommand{}, false );
    SW_EXPECT_EQUAL( 0.0f, raid._encounter.getMembers()[kRemote]._damage );

    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, strike ) );
    SW_REQUIRE_TRUE( raid._encounter.start( raid._catalog, raid._trees, raid._build, 0, 5 ) );
    raid._encounter.update( kStep, BossRaidCommand{}, false );
    SW_EXPECT_EQUAL( 0.0f, raid._encounter.getMembers()[kRemote]._damage );

    const float32 startX = raid._encounter.getMembers()[kRemote]._position._x;
    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, strike ) );
    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, walk ) );
    raid._encounter.update( kStep, BossRaidCommand{}, false );
    SW_EXPECT_TRUE( raid._encounter.getMembers()[kRemote]._damage > 0.0f );
    SW_EXPECT_TRUE( raid._encounter.getMembers()[kRemote]._position._x > startX ); // 이동은 뒤의 값이다
}

/** @brief [BossRaidEncounterTest] 클라이언트의 자기 몸 예측은 호스트의 규칙과 같은 함수로 걸어, 전장 끝에 막힐 때까지 호스트의 자리와 같다. 쓰러지면 걷지 못한다 */
SW_TEST_CASE( BossRaidEncounterTest, SelfPredictionWalksLikeTheHost )
{
    constexpr const utf8* kLongGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="100000"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="0"/>
    </Gate>)";
    constexpr int32 kRemote = 1;
    Raid            raid;
    SW_REQUIRE_TRUE( raid.open( kLongGate ) );
    BossRaidMemberInput input;
    input._moveX = 0.32f; // 0.3 으로 실린다
    input._moveY = -0.9f;
    BossRaidCommand walk;
    walk._move = input.computeMove();
    SW_EXPECT_NEAR( 0.3f, walk._move._x, 1.0e-5f );
    SW_REQUIRE_TRUE( raid._encounter.commandMember( kRemote, walk ) );

    const float2 start    = raid._encounter.getMembers()[kRemote]._position;
    const auto   simulate = [&raid]( const float2& position, const float2& move, float32 seconds )
    { return raid._encounter.computeMove( 1, position, move, seconds ); };
    NetSelfPose self;
    for ( int32 step = 0; step < 240; ++step )
    {
        self.update( GameSeconds{ kStep }, true, start, start, input.computeMove(), simulate );
        raid._encounter.update( kStep, BossRaidCommand{}, false );
        SW_REQUIRE_TRUE( float2::getDistance( raid._encounter.getMembers()[kRemote]._position, self.computeShown( start ) ) < 1.0e-2f );
    }
    SW_EXPECT_NEAR( BossRaidEncounter::kArenaRadius, self.computeShown( start ).getLength(), 1.0e-2f );
    SW_EXPECT_TRUE( raid._encounter.canMove( kRemote ) );
    SW_REQUIRE_TRUE( raid._encounter.hurtMember( kRemote, 10000.0f ) );
    SW_EXPECT_FALSE( raid._encounter.canMove( kRemote ) );
}

/** @brief [BossRaidEncounterTest] 호스트가 읽는 축은 `NetStickAxis::toReceived` 가 말한 값과 비트까지 같다(범위 밖 값은 경계) — 예측이 걷는 값과 호스트가 걷는 값이 한 식이다 */
SW_TEST_CASE( BossRaidEncounterTest, SticksArriveAsNetStickAxisSays )
{
    for ( float32 value = -1.3f; value <= 1.3f; value += 0.013f )
    {
        BossRaidMemberInput sent;
        sent._moveX = value;
        sent._moveY = -value;
        BitWriter writer;
        SW_REQUIRE_TRUE( LayoutSerializer::write( sent, writer ) );
        const vector<uint8> bytes = writer.getBytes();
        BossRaidMemberInput received;
        SW_REQUIRE_TRUE( LayoutSerializer::read( bytes.data(), static_cast<int32>( bytes.size() ), received ) == LayoutReadResult::Ok );
        SW_EXPECT_TRUE( received._moveX == sent.computeMove()._x );
        SW_EXPECT_TRUE( received._moveY == sent.computeMove()._y );
        SW_EXPECT_TRUE( received.isSameAs( sent ) ); // 받은 값과 보낸 값은 같은 칸이다
    }
}

/** @brief [BossRaidEncounterTest] 올리는 조작은 양자화한 축으로 견준다 — 한 걸음보다 작게 기울였다 놓아도 호스트가 받는 값이 바뀌면 다른 조작이다 */
SW_TEST_CASE( BossRaidEncounterTest, MemberInputComparesQuantizedSticks )
{
    BossRaidMemberInput tilted;
    tilted._moveX = 0.04f; // 0.05 로 실린다
    SW_EXPECT_FALSE( tilted.isSameAs( BossRaidMemberInput{} ) );
    BossRaidMemberInput half;
    half._moveY = 0.5f;
    BossRaidMemberInput nearHalf;
    nearHalf._moveY = 0.51f;
    SW_EXPECT_TRUE( half.isSameAs( nearHalf ) );
}

/** @brief [BossRaidEncounterTest] 판 상태는 편성 · 장비와 함께 커진다 — 옛 상한(16 KB)과 신뢰 메시지 하나(64 KB)를 넘는 상태도 그대로 오간다. 고치기 전에는 넘는 순간 판을 보내지 않았다 */
SW_TEST_CASE( BossRaidEncounterTest, SnapshotPastTheOldCapRoundTrips )
{
    BossRaidSnapshot snapshot;
    snapshot._stateBytes.resize( 100 * 1024, uint8{ 7 } );
    test::NetBodyTestUtil::expectPayloadRoundTrips( snapshot );
}

/** @brief [BossRaidEncounterTest] 도는 판의 상태를 빈 판이 읽고 데이터에 다시 걸면 보스 체력 · 단계 · 공격대 자리가 같다(호스트의 판을 클라이언트가 덮는 길). 번호 칸이 데이터 밖을 가리키면 걸지 않는다 */
SW_TEST_CASE( BossRaidEncounterTest, FreshEncounterReadsARunningRaidAndRefusesIndicesOutsideItsData )
{
    SW_EXPECT_LOG( "HealthStateMachine.RestoredStateAboveSettings" ); // 데이터가 다른 관문에 걸 때 한 번
    Raid raid;
    SW_REQUIRE_TRUE( raid.open( kShortGate ) );
    raid.run( 1.0f, true, []()
    { return false; } );
    Archive written;
    {
        StateIO io( written );
        io.reflected( raid._encounter );
    }
    SW_REQUIRE_TRUE( written.isOk() );

    const auto readFresh = [&written]( BossRaidEncounter& outEncounter )
    {
        Archive reading( written.getData(), written.getSize() );
        StateIO io( reading );
        io.reflected( outEncounter );
        return io.isOk();
    };
    BossRaidEncounter fresh;
    SW_REQUIRE_TRUE( readFresh( fresh ) ); // 설정을 받기 전이라 보스 체력 900 을 기본 상한으로 거르지 않는다
    SW_REQUIRE_TRUE( fresh.bind( raid._catalog ) );
    SW_EXPECT_EQUAL( raid._encounter.getBossHealth().getHealth(), fresh.getBossHealth().getHealth() );
    SW_EXPECT_TRUE( raid._encounter.getPhase() == fresh.getPhase() );
    SW_EXPECT_EQUAL( raid._encounter.getMembers()[1]._position._x, fresh.getMembers()[1]._position._x );
    SW_EXPECT_EQUAL( raid._encounter.getMembers()[1]._health.getHealth(), fresh.getMembers()[1]._health.getHealth() );

    // 보스 체력이 더 작은 데이터에는 걸리지 않는다
    constexpr const utf8* kWeakGate = R"(<Gate id="g" turnRate="2" enrageTime="300" patternInterval="1">
        <Health maxHealth="100"/>
        <Strike/>
        <Pattern id="slam" aim="Front" shape="Sector" radius="6" halfAngle="55" windup="1.4" damage="10"/>
    </Gate>)";
    Raid weak;
    SW_REQUIRE_TRUE( weak.open( kWeakGate ) );
    BossRaidEncounter mismatched;
    SW_REQUIRE_TRUE( readFresh( mismatched ) );
    SW_EXPECT_FALSE( mismatched.bind( weak._catalog ) );

    for ( const utf8* pField : { "_gimmickIndex", "_targetIndex", "_orderStep" } )
    {
        BossRaidEncounter invalid;
        SW_REQUIRE_TRUE( readFresh( invalid ) );
        test::ReflectedFieldRead::write( invalid, pField, int32{ -1 } );
        SW_EXPECT_FALSE( invalid.bind( raid._catalog ) );
    }
    BossRaidEncounter invalidPattern;
    SW_REQUIRE_TRUE( readFresh( invalidPattern ) );
    test::ReflectedFieldRead::write( invalidPattern, "_patternIndex", int32{ 99 } );
    SW_EXPECT_FALSE( invalidPattern.bind( raid._catalog ) );
}

SW_TEST_FILE_END()
