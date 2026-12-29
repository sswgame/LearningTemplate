#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorCatalog.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorEncounter.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorSession.h"
#include "Game/Framework/Kits/Genre/Horror/SurvivalHorror/SurvivalHorrorMapLayout.h"
#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/GridInventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Inventory.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/World/Land/AreaGraph.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestFlags.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateBytesTestUtil.h"
#include "Unit/Engine/Data/Serialization/Serializer/StateIOTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Game/Framework/Runtime/Gameplay/Inventory/GridInventoryTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

#include <utility>

SW_TEST_FILE_BEGIN( TestSurvivalHorrorRules )

// 생존 공포 키트의 규칙: 카탈로그, 정신력과 손전등, 격자 가방 · 상자 · 조합, 세이브 제한, 열쇠 · 다이얼 · 순서 퍼즐, 문서와 단서 보드, 턴제 초자연 전투, 상태 왕복과 꾸민 바이트 거절. 키트 Game_SurvivalHorror(nogpu).
// 꾸민 바이트는 형식을 맞춰 손으로 쓴 뒤(정상 값이 읽히는 것을 함께 본다) 범위 밖 값만 바꿔 넣는다.

using namespace sw;

namespace
{
    /** @struct SurvivalHorrorSessionTestAccess @brief `SurvivalHorrorSession` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct SurvivalHorrorSessionTestAccess
    {
        static constexpr const utf8* kAddClue = "addClue";

        static void addClue( SurvivalHorrorSession& self, const hashed_string& clueID ) { test::ReflectedMethod<void( const hashed_string& )>::call( self, kAddClue, clueID ); }
    };

    constexpr const utf8* kSurvivalHorrorRulesXML = R"(<Rules maxHealth="100" maxSanity="100" darknessDrain="10" sanityRegen="5" sanityRegenDelay="2" repeatSightingScale="0.5" hallucinationThreshold="0.3" maxAimSway="2" maxBattery="10" batteryDrain="2" gridWidth="4" gridHeight="2"/>)";

    /** @brief 규칙 줄을 뺀 카탈로그의 나머지입니다(`makeCatalogXML` 이 규칙 줄을 앞에 붙인다). */
    constexpr const utf8* kSurvivalHorrorBodyXML = R"(
  <Combine id="mixHerbs" a="herb" b="herb" out="mix"/>
  <Combine id="makeBig" a="ammo" b="calm" out="big"/>
  <Combine id="makeHuge" a="calm" b="board" out="big"/>
  <Monster id="zombie" sanityLoss="20"/>
  <Lock id="redDoor" key="keyRed" flag="redOpen"/>
  <Lock id="spareDoor" key="keySpare" flag="spareOpen" consumeKey="false"/>
  <Lock id="safe" code="3 1 4" flag="safeOpen" attempts="2"/>
  <Lock id="free" code="1" flag="freeOpen"/>
  <Sequence id="bells" mistakeSanity="5">
    <Gimmick>
      <Node id="low" type="Interaction"/>
      <Node id="high" type="Interaction"/>
      <Node id="order" type="Sequence" count="2" wrongCountsAsFirst="0"/>
      <Node id="done" type="Flag" flag="bellsDone"/>
      <Wire from="low.OnUsed" to="order.In0"/>
      <Wire from="high.OnUsed" to="order.In1"/>
      <Wire from="order.Done" to="done.In"/>
    </Gimmick>
  </Sequence>
  <Document id="diary" title="Diary" clues="knife,gloves"/>
  <Document id="note"/>
  <Deduction id="culprit" answer="butler" flag="solved" wrongSanity="15"><Link first="knife" second="gloves"/></Deduction>
</SurvivalHorrorCatalog>)";

    /** @brief 규칙 줄 @p rulesXML 과 나머지(`kSurvivalHorrorBodyXML`)로 카탈로그 글을 만듭니다. 규칙은 카탈로그를 읽을 때만 들어오므로 바꾼 규칙은 `<Rules>` 로 써서 새 카탈로그로 읽는다. */
    string makeCatalogXML( const string& rulesXML )
    {
        string xml = "<SurvivalHorrorCatalog>\n";
        xml.append( string_view{ rulesXML } );
        xml.append( string_view{ kSurvivalHorrorBodyXML } );
        return xml;
    }

    /** @brief 판의 아이템입니다. 쓰임은 `SurvivalHorrorItem` 조각, 격자 칸은 `GridShape` 조각(없으면 1x1)이다. */
    constexpr const utf8* kSurvivalHorrorItemsXML = R"(<ItemCatalog>
  <Item id="herb" maxStack="2"><SurvivalHorrorItem type="Heal" heal="25"/></Item>
  <Item id="calm"><SurvivalHorrorItem type="Heal" sanity="30"/></Item>
  <Item id="cell"><SurvivalHorrorItem type="Battery" battery="5"/></Item>
  <Item id="ammo" maxStack="10"><SurvivalHorrorItem type="Ammo"/></Item>
  <Item id="keyRed"><SurvivalHorrorItem type="Key"/></Item>
  <Item id="keySpare"><SurvivalHorrorItem type="Key"/></Item>
  <Item id="ribbon" maxStack="3"><SurvivalHorrorItem type="SaveItem"/></Item>
  <Item id="mix"><SurvivalHorrorItem type="Heal" heal="60"/></Item>
  <Item id="pouch"><SurvivalHorrorItem bagRows="2"/></Item>
  <Item id="big"><GridShape w="3" h="2"/></Item>
  <Item id="board"><GridShape w="2" h="2"/></Item>
</ItemCatalog>)";

    constexpr const utf8* kSurvivalHorrorGraphXML = R"(<AreaGraph><Area id="hall"/><Area id="cellar"/><Area id="attic"/>
  <Link from="hall" to="cellar" requires="redOpen"/></AreaGraph>)";

    constexpr float32 kHorrorTolerance = MathUtil::kCoarseEpsilon;

    // SurvivalHorrorSession · SurvivalHorrorEncounter 의 PROPERTY( RuntimeState ) 칸 이름
    constexpr const utf8* kClueBoardField             = "_clueBoard";
    constexpr const utf8* kWrongDeductionCountField   = "_wrongDeductionCount";
    constexpr const utf8* kSaveCountField             = "_saveCount";
    constexpr const utf8* kMonsterToughnessField      = "_monsterToughness";
    constexpr const utf8* kInvestigatorListField      = "_listInvestigator";
    constexpr const utf8* kNeedsField                 = "_needs";

    const vector<ClueLink>& readClueLinks( const SurvivalHorrorSession& session )
    {
        return test::ReflectedFieldRead::readReference<ClueBoard>( session, kClueBoardField ).getLinks();
    }
    const NeedSet& readNeeds( const SurvivalHorrorSession& session ) { return test::ReflectedFieldRead::readReference<NeedSet>( session, kNeedsField ); }
    int32 readWrongDeductionCount( const SurvivalHorrorSession& session ) { return test::ReflectedFieldRead::read<int32>( session, kWrongDeductionCountField ); }
    /** @brief 세이브 쓰기를 대신해 @p bWritten 을 답합니다. */
    SurvivalHorrorSession::WriteSaveFunction makeWriteSave( bool bWritten )
    {
        return SW_DELEGATE_LAMBDA( SurvivalHorrorSession::WriteSaveFunction, [bWritten]()
        { return bWritten; } );
    }
    int32 getSaveCount( const SurvivalHorrorSession& session ) { return test::ReflectedFieldRead::read<int32>( session, kSaveCountField ); }
    int32 readMonsterToughness( const SurvivalHorrorEncounter& encounter ) { return test::ReflectedFieldRead::read<int32>( encounter, kMonsterToughnessField ); }
    const vector<SurvivalHorrorInvestigator>& readInvestigators( const SurvivalHorrorEncounter& encounter )
    {
        return test::ReflectedFieldRead::readReference<vector<SurvivalHorrorInvestigator>>( encounter, kInvestigatorListField );
    }

    /** @brief 세션의 상태 바이트를 손으로 씁니다. 게이지는 지금 세션의 것을 그대로 싣습니다. 기본값은 정상 상태입니다. */
    struct SurvivalFixtureSession
    {
        vector<hashed_string>                   _listMonster{};
        vector<hashed_string>                   _listDocument{};
        vector<hashed_string>                   _listClue{};
        vector<hashed_string>                   _listSolved{};
        vector<pair<hashed_string, int32>> _listDial{};
        vector<hashed_string>                   _listSequence{}; ///< 순서 퍼즐 id 마다 지금 세션의 bells 회로 상태를 싣는다
        vector<ClueLink>                        _listLink{};
        hashed_string                           _area{ "hall" };
        float32                                 _health{ 100.0f };
        int32                                   _saveCount{ 0 };
        int32                                   _wrongCount{ 0 };
        uint8                                   _flashlight{ SW_FALSE };

        static void writeNames( Archive& outArchive, const vector<hashed_string>& listName )
        {
            outArchive << static_cast<uint32>( listName.size() );
            for ( const hashed_string& name : listName )
            {
                StateIO::writeName( outArchive, name );
            }
        }

        /** @brief 안쪽 반사 구조체인 게이지를 머리 없이 씁니다. */
        static void writeGauge( Archive& outArchive, const RegenGauge& gauge )
        {
            sw::StateBytesTestUtil::appendBody( outArchive, gauge );
        }

        static void writeCounts( Archive& outArchive, const vector<pair<hashed_string, int32>>& listEntry )
        {
            outArchive << static_cast<uint32>( listEntry.size() );
            for ( const pair<hashed_string, int32>& entry : listEntry )
            {
                StateIO::writeName( outArchive, entry.first );
                outArchive << entry.second;
            }
        }

        [[nodiscard]] bool read( SurvivalHorrorSession& inoutSession ) const
        {
            Archive written;
            sw::StateBytesTestUtil::appendHeader( written, inoutSession );
            // 단서 보드(단서 줄: id · 개정, 연결)는 안쪽 반사 구조체라 머리 없이 차례로 싣는다
            written << static_cast<uint32>( _listClue.size() );
            for ( const hashed_string& clueID : _listClue )
            {
                StateIO::writeName( written, clueID );
                written << int32{ 0 };
            }
            written << static_cast<uint32>( _listLink.size() );
            for ( const ClueLink& link : _listLink )
            {
                StateIO::writeName( written, link._first );
                StateIO::writeName( written, link._second );
            }
            StateIO::writeName( written, _area );
            written << _health;
            written << _saveCount;
            written << _wrongCount;
            written << _flashlight;
            written << static_cast<uint8>( SW_FALSE );
            sw::StateBytesTestUtil::appendBody( written, readNeeds( inoutSession ) ); // 정신력(욕구 묶음) · 배터리가 리플렉션 칸의 끝이다
            writeGauge( written, inoutSession.getBattery() );
            writeNames( written, _listMonster );
            writeNames( written, _listDocument );
            writeNames( written, _listSolved );
            writeCounts( written, _listDial );
            written << static_cast<uint32>( _listSequence.size() );
            for ( const hashed_string& puzzleID : _listSequence )
            {
                StateIO::writeName( written, puzzleID );
                Gimmick circuit = *inoutSession.findSequenceCircuit( "bells" ); // 회로 바이트는 형식이 맞는 것을 빌린다
                StateIO io( written );
                io.value( circuit );
            }
            return sw::StateBytesTestUtil::readFrom( written, inoutSession );
        }
    };

    /** @brief 한 판입니다. 지도, 플래그, 격자 가방, 상자는 빌려 줍니다. */
    struct SurvivalHorrorRulesTest
    {
        SurvivalHorrorCatalog                     _catalog{};
        vector<unique_ptr<SurvivalHorrorCatalog>> _listRuleCatalog{};     ///< `reopen` 이 규칙마다 읽는 카탈로그다(세션이 주소를 빌리므로 힙에 둔다)
        SurvivalHorrorCatalog*                    _pCatalog{ &_catalog }; ///< 지금 판의 카탈로그다
        AreaGraph                                 _graph{};
        GameFlags                                 _flags{};
        GridInventory                             _grid{};
        ItemCatalog                               _items{};
        Inventory                                 _box{ _items, 4 }; ///< 카탈로그는 빌리기만 한다 — 생성자가 읽는다
        optional<SurvivalHorrorSession>           _session{};
        vector<SurvivalHorrorEvent>               _listEvent{};

        SurvivalHorrorRulesTest()
        {
            // 자물쇠 · 추리의 플래그 칸, 순서 퍼즐의 Flag 노드, 그래프 조건이 읽는 플래그
            sw::test::TestRunner::declareTestFlags( { "redOpen", "spareOpen", "safeOpen", "freeOpen", "solved" } );
            sw::test::TestRunner::declareTestFlags( { "bellsDone" }, sw::FlagLifetime::Run ); // 팩 표와 같은 판 수명
            SW_REQUIRE_TRUE( _catalog.loadFromDetachedText( makeCatalogXML( kSurvivalHorrorRulesXML ).c_str(), "SurvivalHorrorRulesTest" ) );
            SW_REQUIRE_TRUE( _items.loadFromDetachedText( kSurvivalHorrorItemsXML, "SurvivalHorrorRulesTest" ) );
            SW_REQUIRE_TRUE( _graph.loadFromDetachedText( kSurvivalHorrorGraphXML, "SurvivalHorrorRulesTest" ) );
            SW_REQUIRE_TRUE( open() );
        }

        /** @brief 새 세션을 열어 `_session` 으로 삼습니다. 거절되면 앞 세션이 그대로입니다. */
        bool open( const hashed_string& startArea = "hall" )
        {
            optional<SurvivalHorrorSession> made = makeSession( startArea );
            if ( made.has_value() == false )
                return false;
            _session.emplace( std::move( *made ) );
            return true;
        }

        optional<SurvivalHorrorSession> makeSession( const hashed_string& startArea = "hall" )
        {
            return SurvivalHorrorSession::make( *_pCatalog, _graph, startArea, _flags, _grid, _box );
        }

        /** @brief 규칙 하나를 바꿔 새 판을 엽니다. 바꾼 규칙을 `<Rules>` 로 써서 읽은 새 카탈로그로 열므로 앞 판의 카탈로그는 그대로다. */
        template <typename TChange>
        bool reopen( TChange&& change )
        {
            SurvivalHorrorRules rules = _pCatalog->getRules();
            change( rules );
            XMLDocument document;
            const XMLNode rulesNode = document.appendRoot( "Rules" );
            XMLFields::writeEveryField( rulesNode, rules );
            unique_ptr<SurvivalHorrorCatalog> pCatalog = make_unique<SurvivalHorrorCatalog>();
            SW_EXPECT_TRUE( pCatalog->loadFromDetachedText( makeCatalogXML( rulesNode.toString() ).c_str(), "SurvivalHorrorRulesTest" ) );
            _listRuleCatalog.push_back( std::move( pCatalog ) );
            _pCatalog = _listRuleCatalog.back().get();
            return open();
        }

        /** @brief 쌓인 이벤트를 `_listEvent` 뒤로 모으고 @p type 의 수를 셉니다. */
        int32 countEvents( SurvivalHorrorEvent::Type type )
        {
            _session->pollEvents( _listEvent );
            return VectorUtil::countBy<&SurvivalHorrorEvent::_type>( _listEvent, type );
        }

        /** @brief 아이템을 넣고 그 슬롯 번호를 반환합니다. */
        uint32 give( const hashed_string& itemID, int32 count = 1 )
        {
            SW_EXPECT_EQUAL( count, _grid.addItem( itemID, count ) );
            for ( const GridItem& item : _grid.getItems() )
            {
                if ( item._itemID == itemID )
                    return item._instanceID;
            }
            return GridInventory::kNoInstance;
        }
    };

    /** @brief 초자연 전투의 재료입니다. */
    struct SurvivalHorrorTest
    {
        SurvivalHorrorMonsterDef _monster{};

        SurvivalHorrorTest()
        {
            _monster._id        = "ghoul";
            _monster._speed     = 1.0f;
            _monster._toughness = 3;
            _monster._damage    = 1;
            _monster._horror    = 0;
        }

        /** @brief 빠른 조사자 하나입니다. 먼저 움직입니다. */
        static SurvivalHorrorInvestigator makeInvestigator( int32 combatantID, int32 health = 5, int32 strength = 2 )
        {
            SurvivalHorrorInvestigator investigator;
            investigator._speed       = 2.0f;
            investigator._combatantID = combatantID;
            investigator._health      = health;
            investigator._strength    = strength;
            return investigator;
        }

        /** @brief 전투의 상태 바이트를 손으로 씁니다. 차례는 @p order 를 그대로 싣습니다. */
        static bool readFixture( SurvivalHorrorEncounter& inoutEncounter, const hashed_string& monsterID, const SurvivalHorrorInvestigator& investigator, const TurnOrder& order, int32 toughness, MatchResult state )
        {
            Archive written;
            sw::StateBytesTestUtil::appendHeader( written, inoutEncounter );
            written << static_cast<uint32>( 1 );
            written << investigator._speed;
            written << investigator._combatantID;
            written << investigator._health;
            written << investigator._sanity;
            written << investigator._will;
            written << investigator._strength;
            written << investigator._bDefeated;
            written << toughness;
            written << static_cast<int32>( 0 );
            written << static_cast<int64>( state ); // 리플렉션 열거는 int64 로 놓인다
            const DeterministicRandom32 random;
            StateIOTestAccess::writeRandom( written, random );
            sw::StateBytesTestUtil::appendBody( written, order ); // 차례는 리플렉션 칸의 끝이고, 안쪽 반사 구조체라 머리 없이 실린다
            StateIO::writeName( written, monsterID );
            return sw::StateBytesTestUtil::readFrom( written, inoutEncounter );
        }

        /** @brief 조사자 @p combatantID 와 괴물이 든 차례입니다. */
        static TurnOrder makeOrder( int32 combatantID )
        {
            TurnOrder order;
            order.initialize( TurnOrderMode::Rounds, 7u );
            order.addCombatant( combatantID, 2.0f );
            order.addCombatant( SurvivalHorrorEncounter::kMonsterCombatantID, 1.0f );
            return order;
        }
    };
} // namespace

// ── 카탈로그 ──────────────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorTest] 원소마다 읽는다. 조합은 재료 순서를 가리지 않고, 쓰임 · 격자 모양은 공통 아이템 카탈로그의 조각에서 온다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogReadsEveryElement )
{
    sw::test::TestRunner::declareTestFlags( { "redOpen", "spareOpen", "safeOpen", "freeOpen", "solved" } );
    sw::test::TestRunner::declareTestFlags( { "bellsDone" }, sw::FlagLifetime::Run ); // 팩 표와 같은 판 수명
    SurvivalHorrorCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( makeCatalogXML( kSurvivalHorrorRulesXML ).c_str(), "SurvivalHorrorTest" ) );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( kSurvivalHorrorItemsXML, "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.validateItems( items ) );

    SW_EXPECT_EQUAL( 4, catalog.getRules()._gridWidth );
    const SurvivalHorrorItemFragment* pHerb = items.findFragment<SurvivalHorrorItemFragment>( "herb" );
    SW_REQUIRE_TRUE( pHerb != nullptr );
    SW_EXPECT_TRUE( pHerb->_type == SurvivalHorrorItemType::Heal );
    SW_EXPECT_NEAR( 25.0f, pHerb->_healAmount, kHorrorTolerance );
    SW_EXPECT_TRUE( items.findFragment<SurvivalHorrorItemFragment>( "big" ) == nullptr ); // 쓰임 조각이 없는 아이템
    SW_REQUIRE_TRUE( catalog.findLock( "spareDoor" ) != nullptr );
    SW_EXPECT_FALSE( catalog.findLock( "spareDoor" )->_bConsumeKey );
    SW_EXPECT_FALSE( catalog.findLock( "spareDoor" )->isDial() );
    SW_EXPECT_TRUE( catalog.findLock( "redDoor" )->_bConsumeKey );
    SW_REQUIRE_TRUE( catalog.findLock( "safe" ) != nullptr );
    SW_EXPECT_FALSE( catalog.findLock( "safe" )->needsKey() );
    SW_EXPECT_EQUAL( size_t{ 3 }, catalog.findLock( "safe" )->_listDigit.size() );
    SW_EXPECT_EQUAL( 4, catalog.findLock( "safe" )->_listDigit[2] );
    SW_REQUIRE_TRUE( catalog.findDeduction( "culprit" ) != nullptr );
    SW_REQUIRE_EQUAL( size_t{ 1 }, catalog.findDeduction( "culprit" )->_listRequiredLink.size() );
    SW_EXPECT_TRUE( catalog.findDeduction( "culprit" )->_listRequiredLink[0].isSame( "gloves", "knife" ) );

    const RecipeDef* pRecipe = catalog.findRecipe( "calm", "ammo" );
    SW_REQUIRE_TRUE( pRecipe != nullptr );
    SW_EXPECT_TRUE( pRecipe->_id == hashed_string( "makeBig" ) );
    SW_EXPECT_TRUE( catalog.findRecipe( "herb", "herb" ) != nullptr );
    SW_EXPECT_TRUE( catalog.findRecipe( "calm", "calm" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findRecipe( "herb", "calm" ) == nullptr );

    GridInventory grid;
    SW_REQUIRE_TRUE( grid.initialize( items.makeShapeLookup(), 3, 2 ) );
    SW_EXPECT_EQUAL( 1, grid.addItem( "big", 1 ) );
    SW_EXPECT_EQUAL( 0, grid.countFreeCells() );
    SW_EXPECT_EQUAL( 0, grid.addItem( "nothing", 1 ) ); // 모르는 아이템은 놓을 수 없다
}

/**
 * @brief [SurvivalHorrorTest] 결함: 손으로 읽는 원소는 `add` 로 앞 정의를 말없이 덮어썼다(주석은 "뒤의 것을 버린다"). 다이얼에서 겹친 id 를 거절한다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesDuplicateDialLock )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    sw::test::TestRunner::declareTestFlags( { "first", "second" } );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Lock id="a" code="1" flag="first"/><Lock id="a" code="2" flag="second"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findLock( "a" ) == nullptr ); // 전부 아니면 없음: 파일째 거절한다
}

/**
 * @brief [SurvivalHorrorTest] 결함: 순서 퍼즐도 같다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesDuplicateSequence )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog>
  <Sequence id="a" mistakeSanity="1"><Gimmick><Node id="x" type="Interaction"/><Node id="order" type="Sequence" count="1"/><Wire from="x.OnUsed" to="order.In0"/></Gimmick></Sequence>
  <Sequence id="a" mistakeSanity="2"><Gimmick><Node id="y" type="Interaction"/><Node id="order" type="Sequence" count="1"/><Wire from="y.OnUsed" to="order.In0"/></Gimmick></Sequence>
</SurvivalHorrorCatalog>)",
                                                   "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findSequence( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 문서도 같다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesDuplicateDocument )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Document id="a" clues="x"/><Document id="a" clues="y,z"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findDocument( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 추리도 같다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesDuplicateDeduction )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Deduction id="a" answer="first"/><Deduction id="a" answer="second"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findDeduction( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 자물쇠 · 순서 퍼즐 · 추리는 풀린 퍼즐을 id 하나로 함께 기록하는데 세 목록 사이의 같은 id 를 받았다. 하나를 풀면 다른 것도 풀린 것이 됐다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesPuzzleIDSharedAcrossTypes )
{
    SW_EXPECT_LOG( "SurvivalHorrorCatalog.PuzzleIDShared" );
    sw::test::TestRunner::declareTestFlags( { "f" } );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Deduction id="a" answer="x"/><Lock id="a" code="1" flag="f"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findLock( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 조합도 같다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesDuplicateCombine )
{
    SW_EXPECT_LOG( "GameDataXML.DuplicateID" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Combine id="a" a="x" b="y" out="first"/><Combine id="a" a="p" b="q" out="second"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findRecipe( "x", "y" ) == nullptr );
    SW_EXPECT_TRUE( catalog.findRecipe( "p", "q" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 한 아이템에 같은 조각이 둘이면 그 아이템을 넣지 않는다(어느 쪽이 이기는지 정할 수 없다)
 */
SW_TEST_CASE( SurvivalHorrorTest, ItemRefusesDuplicateFragment )
{
    SW_EXPECT_LOG( "ItemCatalog.DuplicateFragment" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    ItemCatalog items;
    SW_EXPECT_FALSE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="a"><GridShape w="2"/><GridShape w="3"/></Item></ItemCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( items.find( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 어느 키트도 선언하지 않은 조각 원소(오타)는 그 아이템을 넣지 않는 오류다(조용히 버리면 쓰임이 없는 아이템이 된다)
 */
SW_TEST_CASE( SurvivalHorrorTest, ItemRefusesUnknownFragment )
{
    SW_EXPECT_LOG( "ItemCatalog.UnknownFragment" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    ItemCatalog items;
    SW_EXPECT_FALSE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="a"><SurvivalHorrorItme type="Heal"/></Item></ItemCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( items.find( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 다이얼 번호가 깨지면 그 자물쇠를 넣지 않는다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesBadDialDigit )
{
    SW_EXPECT_LOG( "XMLFields.ValueUnreadable" );
    sw::test::TestRunner::declareTestFlags( { "f" } );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Lock id="a" code="1 x" flag="f"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findLock( "a" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 빈 code 는 번호 없이 열리는 자물쇠가 되므로 넣지 않는다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesDialWithoutCode )
{
    SW_EXPECT_LOG( "Lock.EmptyCode" );
    sw::test::TestRunner::declareTestFlags( { "f" } );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Lock id="a" code="" flag="f"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 자물쇠 스키마가 종류마다 따로여서 조건식을 적을 자리가 없었다. 조건식이 거짓이면 열쇠가 있어도 열리지 않는다
 */
SW_TEST_CASE( SurvivalHorrorTest, LockConditionGatesKey )
{
    SurvivalHorrorCatalog catalog;
    sw::test::TestRunner::declareTestFlags( { "powerOn", "doorOpen" } );
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText( R"xml(<SurvivalHorrorCatalog><Lock id="door" key="keyRed" requires="flag(powerOn)" flag="doorOpen"/></SurvivalHorrorCatalog>)xml", "SurvivalHorrorTest" ) );
    const LockDef* pLock = catalog.findLock( "door" );
    SW_REQUIRE_TRUE( pLock != nullptr );
    GameFlags flags;
    SW_EXPECT_FALSE( pLock->isConditionMet( flags ) );
    flags.setFlag( sw::test::TestRunner::declareTestFlag( "powerOn" ), 1 );
    SW_EXPECT_TRUE( pLock->isConditionMet( flags ) );
}

/**
 * @brief [SurvivalHorrorTest] 걸음 회로가 없거나 결과를 낼 Sequence 노드가 하나가 아니면 넣지 않는다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesSequenceWithoutOneOrderNode )
{
    SW_EXPECT_LOG( "SurvivalHorrorCatalog.SequenceNeedsOneOrderNode" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Sequence id="a"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Sequence id="b"><Gimmick>
  <Node id="x" type="Interaction"/><Node id="one" type="Sequence" count="1"/><Node id="two" type="Sequence" count="1"/>
  <Wire from="x.OnUsed" to="one.In0"/><Wire from="x.OnUsed" to="two.In0"/></Gimmick></Sequence></SurvivalHorrorCatalog>)",
                                                   "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( catalog.findSequence( "b" ) == nullptr );
}

/**
 * @brief [SurvivalHorrorTest] 모양이 틀린 단서 연결은 그 추리를 넣지 않는다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesMalformedLink )
{
    SW_EXPECT_LOG( "XMLFields.RequiredFieldMissing" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Deduction id="a" answer="x"><Link first="knife"/></Deduction></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 단서를 자기 자신과 잇는 연결을 받았다. 보드는 그런 연결을 받지 않으므로 그 추리는 풀 수 없었다 — 거절한다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesSelfLink )
{
    SW_EXPECT_LOG( "SurvivalHorrorCatalog.DeductionSelfLink" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Deduction id="a" answer="x"><Link first="knife" second="knife"/></Deduction></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
}

/**
 * @brief [SurvivalHorrorTest] 자물쇠 열쇠 · 조합 아이템은 다른 파일(아이템 카탈로그)이라 판을 열 때 본다. 없는 것마다 알리고 거절한다
 */
SW_TEST_CASE( SurvivalHorrorTest, ValidateItemsReportsUnknownKeyAndCombineItem )
{
    SW_EXPECT_LOG( "SurvivalHorrorCatalog.UnknownKeyItem" );
    SW_EXPECT_LOG( "SurvivalHorrorCatalog.UnknownCombineItem" );
    sw::test::TestRunner::declareTestFlags( { "f", "g" } );
    SurvivalHorrorCatalog catalog;
    SW_REQUIRE_TRUE( catalog.loadFromDetachedText(
        R"(<SurvivalHorrorCatalog><Lock id="a" key="known" flag="f"/><Lock id="b" key="nothing" flag="g"/><Combine id="c" a="known" b="ghost" out="known"/></SurvivalHorrorCatalog>)",
        "SurvivalHorrorTest" ) );
    ItemCatalog items;
    SW_REQUIRE_TRUE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="known"/></ItemCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_FALSE( catalog.validateItems( items ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 아이템 카탈로그에 없는 열쇠를 든 카탈로그로는 판을 열지 않는다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, InitializeRefusesUnknownKeyItem )
{
    SW_EXPECT_LOG( "SurvivalHorrorCatalog.UnknownKeyItem" );
    sw::test::TestRunner::declareTestFlags( { "f" } );
    SurvivalHorrorCatalog broken;
    SW_REQUIRE_TRUE( broken.loadFromDetachedText( R"(<SurvivalHorrorCatalog><Lock id="a" key="nothing" flag="f"/></SurvivalHorrorCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_FALSE( SurvivalHorrorSession::make( broken, _graph, "hall", _flags, _grid, _box ).has_value() );
}

/**
 * @brief [SurvivalHorrorTest] 모르는 원소와 범위 밖 값은 오류이다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesUnknownElement )
{
    SW_EXPECT_LOG( "Xml.UnknownElement" );
    SurvivalHorrorCatalog catalog;
    SW_EXPECT_FALSE( catalog.loadFromDetachedText( "<SurvivalHorrorCatalog><Zombie/></SurvivalHorrorCatalog>", "SurvivalHorrorTest" ) );
}

/**
 * @brief [SurvivalHorrorTest] 범위 밖 격자 크기의 아이템은 넣지 않는다
 */
SW_TEST_CASE( SurvivalHorrorTest, CatalogRefusesOutOfRangeItem )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "ItemCatalog.ItemInvalidFieldsSkipped" );
    ItemCatalog items;
    SW_EXPECT_FALSE( items.loadFromDetachedText( R"(<ItemCatalog><Item id="a"><GridShape w="9"/></Item></ItemCatalog>)", "SurvivalHorrorTest" ) );
    SW_EXPECT_TRUE( items.find( "a" ) == nullptr );
}

// ── 세션 시작 ─────────────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 그래프에 없는 방에서 시작해도 받았고, 그러면 어느 길도 지날 수 없어 판이 멈췄다 — 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, InitializeRefusesUnknownStartArea )
{
    SW_EXPECT_LOG( "SurvivalHorrorSession.UnknownStartArea" );
    SW_EXPECT_FALSE( open( "nowhere" ) );
    SW_EXPECT_TRUE( _session->getCurrentArea() == hashed_string( "hall" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 범위 밖 게이지 · 격자 규칙은 카탈로그를 읽을 때 거절되어 세션까지 닿지 않는다(규칙은 카탈로그를 읽을 때만 들어온다)
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, CatalogRefusesOutOfRangeRules )
{
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    _session->applyDamage( 10.0f );
    for ( const utf8* pRulesXML : { R"(<Rules maxSanity="0"/>)", R"(<Rules gridWidth="0"/>)" } )
    {
        SurvivalHorrorCatalog refused;
        SW_EXPECT_FALSE( refused.loadFromDetachedText( makeCatalogXML( pRulesXML ).c_str(), "SurvivalHorrorRulesTest" ) );
    }
    SW_EXPECT_NEAR( 90.0f, _session->getHealth(), kHorrorTolerance );
    SW_EXPECT_EQUAL( 4, _grid.getWidth() );
    static_assert( std::is_default_constructible<SurvivalHorrorSession>::value == false, "세션은 카탈로그 없이 만들 수 없어야 한다" );
}

/**
 * @brief [SurvivalHorrorRulesTest] 시작하면 체력 · 정신력 · 배터리가 가득 차고 시작 방에 들어가며, 다시 열면 앞 판을 지운다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, InitializeFillsAndResets )
{
    SW_EXPECT_NEAR( 100.0f, _session->getHealth(), kHorrorTolerance );
    SW_EXPECT_NEAR( 100.0f, _session->getSanity(), kHorrorTolerance );
    SW_EXPECT_NEAR( 10.0f, _session->getBattery().getValue(), kHorrorTolerance );
    SW_EXPECT_TRUE( _graph.isVisited( "hall" ) );
    SW_EXPECT_EQUAL( 4, _grid.getWidth() );

    _session->applyDamage( 40.0f );
    SurvivalHorrorSessionTestAccess::addClue( *_session, "knife" );
    (void)_session->trySave( makeWriteSave( true ) );
    SW_REQUIRE_TRUE( open() );
    SW_EXPECT_NEAR( 100.0f, _session->getHealth(), kHorrorTolerance );
    SW_EXPECT_FALSE( _session->hasClue( "knife" ) );
    SW_EXPECT_EQUAL( 0, getSaveCount( *_session ) );
}

// ── 정신력과 손전등 ───────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorRulesTest] 어둠은 깎고, 밝은 곳은 지연 뒤에 찬다. 0 이하 시간은 흐르지 않는다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, DarknessDrainsAndLightRegens )
{
    _session->update( GameSeconds{ 1.0f }, true );
    SW_EXPECT_NEAR( 90.0f, _session->getSanity(), kHorrorTolerance );
    _session->update( GameSeconds{ 0.0f }, true );
    _session->update( GameSeconds{ -1.0f }, true );
    SW_EXPECT_NEAR( 90.0f, _session->getSanity(), kHorrorTolerance );

    _session->update( GameSeconds{ 1.0f }, false ); // 지연 2 초 안이다
    SW_EXPECT_NEAR( 90.0f, _session->getSanity(), kHorrorTolerance );
    _session->update( GameSeconds{ 1.5f }, false ); // 지연 뒤 0.5 초 x 5
    SW_EXPECT_NEAR( 92.5f, _session->getSanity(), kHorrorTolerance );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 회복은 어둠에서도 돌았다. 회복 지연이 걸음보다 짧으면 어둠의 감소에서 회복만큼 덜 깎였다 — 밝은 곳에서만 돈다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, DarknessDoesNotRegen )
{
    SW_REQUIRE_TRUE( reopen( []( SurvivalHorrorRules& rules )
    { rules._sanityRegenDelay = Duration::zero(); } ) );
    _session->update( GameSeconds{ 1.0f }, true );
    SW_EXPECT_NEAR( 90.0f, _session->getSanity(), kHorrorTolerance );
    _session->update( GameSeconds{ 1.0f }, false );
    SW_EXPECT_NEAR( 95.0f, _session->getSanity(), kHorrorTolerance );
}

/**
 * @brief [SurvivalHorrorRulesTest] 손전등은 어둠을 막고 배터리를 쓴다. 다 되면 꺼지고 그 걸음부터 어둠이 깎는다. 배터리 아이템으로 다시 켤 수 있다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, FlashlightUsesBatteryAndDies )
{
    SW_REQUIRE_TRUE( _session->trySetFlashlight( true ) );
    SW_EXPECT_TRUE( _session->isFlashlightOn() );
    _session->update( GameSeconds{ 1.0f }, true );
    SW_EXPECT_NEAR( 8.0f, _session->getBattery().getValue(), kHorrorTolerance );
    SW_EXPECT_NEAR( 100.0f, _session->getSanity(), kHorrorTolerance );

    _session->update( GameSeconds{ 4.0f }, true );
    SW_EXPECT_FALSE( _session->isFlashlightOn() );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::FlashlightDied ) );
    SW_EXPECT_NEAR( 60.0f, _session->getSanity(), kHorrorTolerance );
    SW_EXPECT_FALSE( _session->trySetFlashlight( true ) );
    SW_EXPECT_TRUE( _session->trySetFlashlight( false ) );

    SW_REQUIRE_TRUE( _session->tryUseItem( give( "cell" ) ) );
    SW_EXPECT_NEAR( 5.0f, _session->getBattery().getValue(), kHorrorTolerance );
    SW_EXPECT_TRUE( _session->trySetFlashlight( true ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 괴물: 처음은 전부, 다음부터는 배율만큼 깎인다. 모르는 괴물은 0 이다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, WitnessingMonsters )
{
    SW_EXPECT_NEAR( 20.0f, _session->witnessMonster( "zombie" ), kHorrorTolerance );
    SW_EXPECT_NEAR( 10.0f, _session->witnessMonster( "zombie" ), kHorrorTolerance );
    SW_EXPECT_NEAR( 0.0f, _session->witnessMonster( "nothing" ), kHorrorTolerance );
    SW_EXPECT_NEAR( 70.0f, _session->getSanity(), kHorrorTolerance );
    SW_EXPECT_EQUAL( 2, countEvents( SurvivalHorrorEvent::Type::SanityLost ) );
    SW_EXPECT_TRUE( _listEvent.back()._id == hashed_string( "zombie" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 정신력이 임계 아래면 환각이고 조준이 흔들린다. 회복하면 끝난다. 0 아래로 내려가지 않는다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, HallucinationFollowsSanity )
{
    SW_EXPECT_NEAR( 1.0f, _session->computeAimSwayScale(), kHorrorTolerance );
    SW_EXPECT_FALSE( _session->isHallucinating() );
    _session->loseSanity( 75.0f, "test" );
    SW_EXPECT_TRUE( _session->isHallucinating() );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::HallucinationStarted ) );
    SW_EXPECT_NEAR( 2.5f, _session->computeAimSwayScale(), kHorrorTolerance );

    SW_REQUIRE_TRUE( _session->tryUseItem( give( "calm" ) ) );
    SW_EXPECT_FALSE( _session->isHallucinating() );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::HallucinationEnded ) );

    _session->loseSanity( 999.0f, "test" );
    SW_EXPECT_NEAR( 0.0f, _session->getSanity(), kHorrorTolerance );
    SW_EXPECT_NEAR( 3.0f, _session->computeAimSwayScale(), kHorrorTolerance );
}

// ── 가방, 상자, 조합 ─────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorRulesTest] 회복은 최대에서 멈추고 하나를 쓴다. 쓸 수 없는 아이템과 없는 슬롯은 false 이다. 음수 피해는 아무 일도 없다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, UsingItems )
{
    const uint32 herb = give( "herb", 2 );
    _session->applyDamage( 50.0f );
    _session->applyDamage( -5.0f );
    SW_EXPECT_NEAR( 50.0f, _session->getHealth(), kHorrorTolerance );
    SW_REQUIRE_TRUE( _session->tryUseItem( herb ) );
    SW_EXPECT_NEAR( 75.0f, _session->getHealth(), kHorrorTolerance );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "herb" ) );
    _session->applyDamage( -1.0f );
    SW_REQUIRE_TRUE( _session->tryUseItem( herb ) );
    SW_EXPECT_NEAR( 100.0f, _session->getHealth(), kHorrorTolerance );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "herb" ) );

    SW_EXPECT_FALSE( _session->tryUseItem( herb ) );
    SW_EXPECT_FALSE( _session->tryUseItem( give( "keyRed" ) ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "keyRed" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 죽은 뒤에 약을 먹으면 되살아났다. 체력이 0 이면 아이템을 쓸 수 없고, 약도 그대로 있다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, DeadCannotUseItems )
{
    const uint32 herb = give( "herb" );
    _session->applyDamage( 999.0f );
    SW_EXPECT_TRUE( _session->isDead() );
    SW_EXPECT_FALSE( _session->tryUseItem( herb ) );
    SW_EXPECT_TRUE( _session->isDead() );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "herb" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 가방 확장은 주우면 줄이 늘고 가방에 남지 않는다. 다 안 들어가는 줍기는 아무것도 바꾸지 않는다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, PickUpExpandsBag )
{
    const int32 height = _grid.getHeight();
    SW_EXPECT_TRUE( _session->pickUp( "pouch", 1 ) );
    SW_EXPECT_EQUAL( height + 2, _grid.getHeight() );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "pouch" ) );
    const int32 freeCells = _grid.countFreeCells();
    SW_EXPECT_FALSE( _session->pickUp( "ammo", ( freeCells + 1 ) * 10 ) ); // 칸마다 10 발
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "ammo" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 탄약은 모두 있을 때만 쓴다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, ConsumingAmmo )
{
    (void)give( "ammo", 3 );
    SW_EXPECT_FALSE( _session->getInventory().removeItem( "ammo", 4 ) );
    SW_EXPECT_EQUAL( 3, _grid.getItemCount( "ammo" ) );
    SW_EXPECT_TRUE( _session->getInventory().removeItem( "ammo", 2 ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "ammo" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 상자: 있는 만큼만 넣고 꺼낸다. 깨진 개수와 없는 슬롯은 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, ItemBoxMovesItems )
{
    const uint32 ammo = give( "ammo", 3 );
    SW_EXPECT_FALSE( _session->storeInBox( ammo, 0 ) );
    SW_EXPECT_FALSE( _session->storeInBox( ammo, -1 ) );
    SW_EXPECT_FALSE( _session->storeInBox( ammo, 4 ) );
    SW_EXPECT_FALSE( _session->storeInBox( 999, 1 ) );
    SW_EXPECT_TRUE( _session->storeInBox( ammo, 3 ) );
    SW_EXPECT_EQUAL( 3, _box.getItemCount( "ammo" ) );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "ammo" ) );

    SW_EXPECT_EQUAL( 0, _session->takeFromBox( "ammo", -1 ) );
    SW_EXPECT_EQUAL( 0, _session->takeFromBox( "herb", 1 ) );
    SW_EXPECT_EQUAL( 3, _session->takeFromBox( "ammo", 9 ) );
    SW_EXPECT_EQUAL( 0, _box.getItemCount( "ammo" ) );
    SW_EXPECT_EQUAL( 3, _grid.getItemCount( "ammo" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 조합: 같은 슬롯의 둘도 된다. 하나뿐이면 안 된다. 레시피가 없으면 아무것도 바꾸지 않는다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, CombiningItems )
{
    const uint32 herb = give( "herb", 2 );
    SW_EXPECT_FALSE( _session->combineItems( herb, 999 ) );
    SW_EXPECT_FALSE( _session->combineItems( herb, give( "keyRed" ) ) );
    SW_EXPECT_EQUAL( 2, _grid.getItemCount( "herb" ) );

    SW_EXPECT_TRUE( _session->combineItems( herb, herb ) );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "herb" ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "mix" ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::Combined ) );

    const uint32 lone = give( "herb" );
    SW_EXPECT_FALSE( _session->combineItems( lone, lone ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "herb" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결과를 둘 자리가 없으면 없던 일로 한다(재료가 그대로 돌아온다)
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, CombineRollsBackWhenOutputDoesNotFit )
{
    // 4 x 2 격자의 (1, 1) 에 열쇠가 있어 3 x 2 결과가 들어갈 자리가 없다.
    SW_REQUIRE_TRUE( GridInventoryTestAccess::placeItem( _grid, "keyRed", 1, 1, 1, false ).has_value() );
    const uint32 ammo = give( "ammo" );
    const uint32 calm = give( "calm" );
    SW_EXPECT_FALSE( _session->combineItems( ammo, calm ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "ammo" ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "calm" ) );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "big" ) );
    SW_EXPECT_EQUAL( 0, countEvents( SurvivalHorrorEvent::Type::Combined ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 되돌린 조합은 가방을 그대로 둔다 — 재료를 다시 넣으면 작은 재료가 큰 재료의 자리를 차지해 큰 재료가 사라졌다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, RolledBackCombineKeepsEveryItemInPlace )
{
    const optional<uint32> wide = GridInventoryTestAccess::placeItem( _grid, "board", 1, 0, 0, false );
    const optional<uint32> calm = GridInventoryTestAccess::placeItem( _grid, "calm", 1, 3, 1, false );
    SW_REQUIRE_TRUE( wide.has_value() && calm.has_value() && GridInventoryTestAccess::placeItem( _grid, "keyRed", 1, 2, 0, false ).has_value() );
    SW_EXPECT_FALSE( _session->combineItems( *calm, *wide ) ); // (2, 0) 의 열쇠 때문에 3 x 2 결과가 들어갈 자리가 없다
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "board" ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "calm" ) );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "big" ) );
    SW_EXPECT_TRUE( _grid.findInstanceAt( 0, 0 ) == wide );
    SW_EXPECT_TRUE( _grid.findInstanceAt( 3, 1 ) == calm );
}

// ── 세이브 ────────────────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorRulesTest] 세이브 제한 없음: 언제나 되고 수를 센다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SaveUnlimited )
{
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::Ok );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::Ok );
    SW_EXPECT_EQUAL( 2, getSaveCount( *_session ) );
    SW_EXPECT_EQUAL( 2, countEvents( SurvivalHorrorEvent::Type::Saved ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 횟수 제한: 정한 수까지만 된다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SaveLimited )
{
    SW_REQUIRE_TRUE( reopen( []( SurvivalHorrorRules& rules )
    {
        rules._saveMode = SurvivalHorrorSaveMode::Limited;
        rules._maxSaves = 1;
    } ) );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::Ok );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::NoSavesLeft );
    SW_EXPECT_EQUAL( 1, getSaveCount( *_session ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 잉크 리본: 세이브마다 하나를 쓰고, 없으면 안 된다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SaveInkRibbon )
{
    SW_REQUIRE_TRUE( reopen( []( SurvivalHorrorRules& rules )
    { rules._saveMode = SurvivalHorrorSaveMode::InkRibbon; } ) );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::NoSaveItem );
    (void)give( "keyRed" );
    (void)give( "ribbon" );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::Ok );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "ribbon" ) );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "keyRed" ) );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::NoSaveItem );
}

/**
 * @brief [SurvivalHorrorRulesTest] 쓰기가 실패한 세이브는 리본과 횟수를 돌려주고 알리지 않는다. 쓰는 동안의 상태에는 리본이 이미 없다(세이브를 불러와 되찾지 못한다)
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, FailedSaveReturnsTheRibbon )
{
    SW_REQUIRE_TRUE( reopen( []( SurvivalHorrorRules& rules )
    { rules._saveMode = SurvivalHorrorSaveMode::InkRibbon; } ) );
    (void)give( "ribbon" );
    int32      ribbonCountInSave = -1;
    const auto refuseWrite         = [this, &ribbonCountInSave]()
    {
        ribbonCountInSave = _grid.getItemCount( "ribbon" );
        return false;
    };
    SW_EXPECT_TRUE( _session->trySave( SW_DELEGATE_LAMBDA( SurvivalHorrorSession::WriteSaveFunction, refuseWrite ) ) == SurvivalHorrorSaveResult::WriteFailed );
    SW_EXPECT_EQUAL( 0, ribbonCountInSave );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "ribbon" ) );
    SW_EXPECT_EQUAL( 0, getSaveCount( *_session ) );
    SW_EXPECT_EQUAL( 0, countEvents( SurvivalHorrorEvent::Type::Saved ) );
    SW_EXPECT_TRUE( _session->trySave( makeWriteSave( true ) ) == SurvivalHorrorSaveResult::Ok );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "ribbon" ) );
}

// ── 퍼즐, 지도 ───────────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorRulesTest] 열쇠: 없으면 못 열고, 열면 플래그가 서서 길이 열린다. 쓰는 열쇠만 없어진다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, KeyLocksOpenPaths )
{
    SW_EXPECT_TRUE( _session->useKey( "nothing" ) == SurvivalHorrorPuzzleResult::Unknown );
    SW_EXPECT_TRUE( _session->useKey( "redDoor" ) == SurvivalHorrorPuzzleResult::MissingItem );
    SW_EXPECT_FALSE( _session->tryMoveTo( "cellar" ) );
    SW_EXPECT_TRUE( _session->getCurrentArea() == hashed_string( "hall" ) );

    (void)give( "keyRed" );
    SW_EXPECT_TRUE( _session->useKey( "redDoor" ) == SurvivalHorrorPuzzleResult::Solved );
    SW_EXPECT_EQUAL( 0, _grid.getItemCount( "keyRed" ) );
    SW_EXPECT_TRUE( _flags.hasFlag( sw::test::TestRunner::declareTestFlag( "redOpen" ) ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::DoorUnlocked ) );
    SW_EXPECT_TRUE( _session->useKey( "redDoor" ) == SurvivalHorrorPuzzleResult::AlreadySolved );

    SW_EXPECT_TRUE( _session->tryMoveTo( "cellar" ) );
    SW_EXPECT_TRUE( _session->getCurrentArea() == hashed_string( "cellar" ) );
    SW_EXPECT_TRUE( _graph.isVisited( "cellar" ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::AreaEntered ) );
    SW_EXPECT_FALSE( _session->tryMoveTo( "attic" ) ); // 이어지지 않았다
    SW_EXPECT_FALSE( _session->tryMoveTo( "nowhere" ) );

    (void)give( "keySpare" );
    SW_EXPECT_TRUE( _session->useKey( "spareDoor" ) == SurvivalHorrorPuzzleResult::Solved );
    SW_EXPECT_EQUAL( 1, _grid.getItemCount( "keySpare" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 빌린 플래그가 없는 조건의 길은 닫힌 채이다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, MissingFlagKeepsConditionalPathsClosed )
{
    GameFlags otherFlags;
    _flags.setFlag( sw::test::TestRunner::declareTestFlag( "redOpen" ), 1 );
    optional<SurvivalHorrorSession> session = SurvivalHorrorSession::make( *_pCatalog, _graph, "hall", otherFlags, _grid, _box );
    SW_REQUIRE_TRUE( session.has_value() );
    SW_EXPECT_FALSE( session->tryMoveTo( "cellar" ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 다이얼: 틀린 수가 상한에 닿으면 잠겨 맞는 번호도 받지 않는다. 상한이 없으면 계속 시도한다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, DialLockAttempts )
{
    const vector<int32> listRight{ 3, 1, 4 };
    const vector<int32> listWrong{ 3, 1, 5 };
    SW_EXPECT_TRUE( _session->enterDialCode( "nothing", listRight ) == SurvivalHorrorPuzzleResult::Unknown );
    SW_EXPECT_TRUE( _session->enterDialCode( "safe", listWrong ) == SurvivalHorrorPuzzleResult::Wrong );
    SW_EXPECT_TRUE( _session->enterDialCode( "safe", vector<int32>{} ) == SurvivalHorrorPuzzleResult::LockedOut );
    SW_EXPECT_TRUE( _session->enterDialCode( "safe", listRight ) == SurvivalHorrorPuzzleResult::LockedOut );
    SW_EXPECT_FALSE( _flags.hasFlag( sw::test::TestRunner::declareTestFlag( "safeOpen" ) ) );

    const vector<int32> listFreeRight{ 1 };
    for ( int32 attempt = 0; attempt < 5; ++attempt )
    {
        SW_EXPECT_TRUE( _session->enterDialCode( "free", listWrong ) == SurvivalHorrorPuzzleResult::Wrong );
    }
    SW_EXPECT_TRUE( _session->enterDialCode( "free", listFreeRight ) == SurvivalHorrorPuzzleResult::Solved );
    SW_EXPECT_TRUE( _flags.hasFlag( sw::test::TestRunner::declareTestFlag( "freeOpen" ) ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::PuzzleSolved ) );
    SW_EXPECT_TRUE( _session->enterDialCode( "free", listWrong ) == SurvivalHorrorPuzzleResult::AlreadySolved );
}

/**
 * @brief [SurvivalHorrorRulesTest] 순서 퍼즐: 틀리면 처음부터이고 벌칙을 받는다. 끝까지 맞히면 풀린다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SequencePuzzleSteps )
{
    SW_EXPECT_TRUE( _session->pressSequenceStep( "nothing", "low" ) == SurvivalHorrorPuzzleResult::Unknown );
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "mid" ) == SurvivalHorrorPuzzleResult::Unknown );   // 회로에 없는 버튼
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "order" ) == SurvivalHorrorPuzzleResult::Unknown ); // 트리거가 아닌 노드
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Progress );
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Wrong );
    SW_EXPECT_NEAR( 95.0f, _session->getSanity(), kHorrorTolerance );
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "high" ) == SurvivalHorrorPuzzleResult::Wrong ); // 처음부터이다
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Progress );
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "high" ) == SurvivalHorrorPuzzleResult::Solved );
    SW_EXPECT_TRUE( _flags.hasFlag( sw::test::TestRunner::declareTestFlag( "bellsDone", sw::FlagLifetime::Run ) ) );
    SW_EXPECT_TRUE( _session->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::AlreadySolved );
}

/**
 * @brief [SurvivalHorrorRulesTest] 문서: 처음 읽을 때만 단서가 생긴다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, DocumentsGiveClues )
{
    SW_EXPECT_FALSE( _session->readDocument( "nothing" ) );
    SW_EXPECT_TRUE( _session->readDocument( "diary" ) );
    SW_EXPECT_TRUE( _session->hasClue( "knife" ) );
    SW_EXPECT_TRUE( _session->hasClue( "gloves" ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::DocumentRead ) );
    SW_EXPECT_EQUAL( 2, countEvents( SurvivalHorrorEvent::Type::ClueGained ) );
    SW_EXPECT_FALSE( _session->readDocument( "diary" ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::DocumentRead ) );
    SurvivalHorrorSessionTestAccess::addClue( *_session, hashed_string{} ); // 빈 단서는 없다
    SW_EXPECT_EQUAL( 2, countEvents( SurvivalHorrorEvent::Type::ClueGained ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 보드: 가진 단서끼리만, 자기 자신과 겹침 없이 잇는다. 순서는 상관없다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, ClueBoardLinks )
{
    SW_EXPECT_FALSE( _session->linkClues( "knife", "gloves" ) ); // 아직 없다
    SW_REQUIRE_TRUE( _session->readDocument( "diary" ) );
    SW_EXPECT_FALSE( _session->linkClues( "knife", "knife" ) );
    SW_EXPECT_FALSE( _session->linkClues( "knife", "pantry" ) );
    SW_EXPECT_TRUE( _session->linkClues( "knife", "gloves" ) );
    SW_EXPECT_FALSE( _session->linkClues( "gloves", "knife" ) );
    SW_EXPECT_TRUE( _session->isLinked( "gloves", "knife" ) );
    SW_EXPECT_EQUAL( size_t{ 1 }, readClueLinks( *_session ).size() );
    SW_EXPECT_TRUE( _session->unlinkClues( "gloves", "knife" ) );
    SW_EXPECT_FALSE( _session->unlinkClues( "gloves", "knife" ) );
    SW_EXPECT_TRUE( readClueLinks( *_session ).empty() );
}

/**
 * @brief [SurvivalHorrorRulesTest] 추리: 단서가 모자라면 벌칙 없이 돌려보낸다. 답이 맞아도 연결이 없으면 틀리고 벌칙을 받으며 보드를 지운다. 연결과 답이 모두 맞아야 풀린다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, DeductionNeedsCluesLinksAndAnswer )
{
    SW_EXPECT_TRUE( _session->submitDeduction( "nothing", "butler" ) == SurvivalHorrorPuzzleResult::Unknown );
    SW_EXPECT_TRUE( _session->submitDeduction( "culprit", "butler" ) == SurvivalHorrorPuzzleResult::MissingItem );
    SW_EXPECT_NEAR( 100.0f, _session->getSanity(), kHorrorTolerance );

    SW_REQUIRE_TRUE( _session->readDocument( "diary" ) );
    SW_EXPECT_TRUE( _session->submitDeduction( "culprit", "butler" ) == SurvivalHorrorPuzzleResult::Wrong ); // 찍어서 맞히기를 막는다
    SW_EXPECT_NEAR( 85.0f, _session->getSanity(), kHorrorTolerance );
    SW_EXPECT_EQUAL( 1, readWrongDeductionCount( *_session ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::DeductionFailed ) );

    SW_REQUIRE_TRUE( _session->linkClues( "knife", "gloves" ) );
    SW_EXPECT_TRUE( _session->submitDeduction( "culprit", "maid" ) == SurvivalHorrorPuzzleResult::Wrong );
    SW_EXPECT_TRUE( readClueLinks( *_session ).empty() ); // 틀리면 지운다

    SW_REQUIRE_TRUE( _session->linkClues( "knife", "gloves" ) );
    SW_EXPECT_TRUE( _session->submitDeduction( "culprit", "butler" ) == SurvivalHorrorPuzzleResult::Solved );
    SW_EXPECT_TRUE( _flags.hasFlag( sw::test::TestRunner::declareTestFlag( "solved" ) ) );
    SW_EXPECT_EQUAL( 1, countEvents( SurvivalHorrorEvent::Type::DeductionSolved ) );
    SW_EXPECT_TRUE( _session->submitDeduction( "culprit", "maid" ) == SurvivalHorrorPuzzleResult::AlreadySolved );
}

/**
 * @brief [SurvivalHorrorRulesTest] 규칙으로 끄면 틀린 뒤에도 보드를 남긴다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, WrongDeductionCanKeepLinks )
{
    SW_REQUIRE_TRUE( reopen( []( SurvivalHorrorRules& rules )
    { rules._bClearLinksOnWrong = false; } ) );
    SW_REQUIRE_TRUE( _session->readDocument( "diary" ) );
    SW_REQUIRE_TRUE( _session->linkClues( "knife", "gloves" ) );
    SW_EXPECT_TRUE( _session->submitDeduction( "culprit", "maid" ) == SurvivalHorrorPuzzleResult::Wrong );
    SW_EXPECT_EQUAL( size_t{ 1 }, readClueLinks( *_session ).size() );
}

// ── 세션 왕복 ─────────────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorRulesTest] 왕복: 진행을 모두 잇고 같은 바이트가 나온다. 이벤트는 비운다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SessionStateRoundTrip )
{
    (void)_session->witnessMonster( "zombie" );
    SW_REQUIRE_TRUE( _session->readDocument( "diary" ) );
    SW_REQUIRE_TRUE( _session->linkClues( "knife", "gloves" ) );
    SW_REQUIRE_TRUE( _session->enterDialCode( "safe", vector<int32>{ 9 } ) == SurvivalHorrorPuzzleResult::Wrong );
    SW_REQUIRE_TRUE( _session->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Progress );
    (void)give( "keyRed" );
    SW_REQUIRE_TRUE( _session->useKey( "redDoor" ) == SurvivalHorrorPuzzleResult::Solved );
    SW_REQUIRE_TRUE( _session->tryMoveTo( "cellar" ) );
    SW_REQUIRE_TRUE( _session->trySetFlashlight( true ) );
    _session->applyDamage( 10.0f );
    (void)_session->trySave( makeWriteSave( true ) );
    _session->update( GameSeconds{ 1.0f }, false );

    optional<SurvivalHorrorSession> restored = makeSession();
    SW_REQUIRE_TRUE( restored.has_value() );
    SW_REQUIRE_TRUE( StateBytesTestUtil::roundTrips( *_session, *restored ) );
    SW_EXPECT_NEAR( 90.0f, restored->getHealth(), kHorrorTolerance );
    SW_EXPECT_TRUE( restored->getCurrentArea() == hashed_string( "cellar" ) );
    SW_EXPECT_TRUE( restored->isFlashlightOn() );
    SW_EXPECT_TRUE( restored->isLinked( "knife", "gloves" ) );
    SW_EXPECT_TRUE( restored->useKey( "redDoor" ) == SurvivalHorrorPuzzleResult::AlreadySolved );
    SW_EXPECT_TRUE( restored->pressSequenceStep( "bells", "high" ) == SurvivalHorrorPuzzleResult::Solved ); // 진행을 이어 간다
    SW_EXPECT_TRUE( restored->enterDialCode( "safe", vector<int32>{ 9 } ) == SurvivalHorrorPuzzleResult::LockedOut );
    vector<SurvivalHorrorEvent>     listEvent;
    optional<SurvivalHorrorSession> fresh = makeSession();
    SW_REQUIRE_TRUE( fresh.has_value() );
    SW_REQUIRE_TRUE( StateBytesTestUtil::roundTrips( *_session, *fresh ) );
    fresh->pollEvents( listEvent );
    SW_EXPECT_TRUE( listEvent.empty() );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 푼 순서 퍼즐의 진행이 걸음 수로 남아 `readState` 의 범위를 넘었다. 순서 퍼즐을 푼 뒤의 세이브를 다시 읽지 못했다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SolvedSequenceSaveCanBeRead )
{
    SW_REQUIRE_TRUE( _session->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Progress );
    SW_REQUIRE_TRUE( _session->pressSequenceStep( "bells", "high" ) == SurvivalHorrorPuzzleResult::Solved );
    optional<SurvivalHorrorSession> restored = makeSession();
    SW_REQUIRE_TRUE( restored.has_value() );
    SW_EXPECT_TRUE( StateBytesTestUtil::roundTrips( *_session, *restored ) );
    SW_EXPECT_TRUE( restored->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::AlreadySolved );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 틀려서 처음으로 돌아간 순서 퍼즐에 값이 0 인 칸이 남아, 진행이 같은 세션이 다른 바이트를 썼다("같은 상태면 같은 바이트")
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, ResetSequenceWritesSameBytesAsUntouched )
{
    optional<SurvivalHorrorSession> other = makeSession();
    SW_REQUIRE_TRUE( other.has_value() );
    SW_EXPECT_TRUE( other->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Progress );
    SW_EXPECT_TRUE( other->pressSequenceStep( "bells", "low" ) == SurvivalHorrorPuzzleResult::Wrong );
    _session->loseSanity( 5.0f, "bells" ); // 틀린 벌칙만큼 맞춘다
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( *other, *_session ) );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 체력, 없는 괴물 · 문서 · 퍼즐 id, 다이얼 시도의 범위, 가지지 않은 단서의 연결, 없는 방을 받았다 — 모두 거절하고 상태는 그대로이다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SessionReadRefusesCraftedBytes )
{
    SurvivalFixtureSession good;
    good._listMonster  = { "zombie" };
    good._listDocument = { "diary" };
    good._listClue     = { "gloves", "knife" };
    good._listSolved   = { "culprit", "free", "redDoor", "bells" };
    good._listDial     = {
        { "safe", 2 }
    };
    good._listSequence = { "bells" };
    good._listLink.push_back( ClueLink{ "knife", "gloves" } );
    good._health = 50.0f;
    SW_REQUIRE_TRUE( good.read( *_session ) ); // 형식은 맞다
    SW_EXPECT_NEAR( 50.0f, _session->getHealth(), kHorrorTolerance );

    SurvivalFixtureSession fixture = good;
    fixture._health                = 101.0f;
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture._health = -1.0f;
    SW_EXPECT_FALSE( fixture.read( *_session ) );

    fixture            = good;
    fixture._saveCount = -1;
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture             = good;
    fixture._wrongCount = -1;
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture             = good;
    fixture._flashlight = 2;
    SW_EXPECT_FALSE( fixture.read( *_session ) );

    fixture              = good;
    fixture._listMonster = { "nothing" };
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture               = good;
    fixture._listDocument = { "nothing" };
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture             = good;
    fixture._listSolved = { "nothing" };
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture              = good;
    fixture._listMonster = { "zombie", "zombie" }; // 집합에 겹침이 없다
    SW_EXPECT_FALSE( fixture.read( *_session ) );

    fixture           = good;
    fixture._listDial = {
        { "nothing", 1 }
    };
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture._listDial = {
        { "safe", -1 }
    };
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture._listDial = {
        { "safe", 3 }
    }; // 상한 2 를 넘는다
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture._listDial = {
        { "free", 99 }
    }; // 상한이 없는 자물쇠는 받는다
    SW_EXPECT_TRUE( fixture.read( *_session ) );

    fixture               = good;
    fixture._listSequence = { "nothing" };
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture._listSequence = { "bells", "bells" }; // 같은 퍼즐의 회로가 둘이다
    SW_EXPECT_FALSE( fixture.read( *_session ) );

    fixture = good;
    fixture._listLink.push_back( ClueLink{ "gloves", "knife" } ); // 겹친다
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture = good;
    fixture._listLink.push_back( ClueLink{ "knife", "knife" } );
    SW_EXPECT_FALSE( fixture.read( *_session ) );
    fixture = good;
    fixture._listLink.push_back( ClueLink{ "knife", "pantry" } ); // 가지지 않았다
    SW_EXPECT_FALSE( fixture.read( *_session ) );

    fixture       = good;
    fixture._area = "nowhere";
    SW_EXPECT_FALSE( fixture.read( *_session ) );

    SW_REQUIRE_TRUE( good.read( *_session ) );
    SW_EXPECT_NEAR( 50.0f, _session->getHealth(), kHorrorTolerance );
}

/**
 * @brief [SurvivalHorrorRulesTest] 결함: 횟수 제한 세이브의 수가 상한을 넘어도 받았다
 */
SW_TEST_CASE_F( SurvivalHorrorRulesTest, SessionReadRefusesSavesOverLimit )
{
    SW_REQUIRE_TRUE( reopen( []( SurvivalHorrorRules& rules )
    {
        rules._saveMode = SurvivalHorrorSaveMode::Limited;
        rules._maxSaves = 2;
    } ) );
    SurvivalFixtureSession fixture;
    fixture._saveCount = 2;
    SW_EXPECT_TRUE( fixture.read( *_session ) );
    fixture._saveCount = 3;
    SW_EXPECT_FALSE( fixture.read( *_session ) );
}

// ── 초자연 전투 ───────────────────────────────────────────────────────

/**
 * @brief [SurvivalHorrorTest] 성공 눈이 범위 밖이면 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterRefusesBadSuccessFace )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.SurvivalHorrorEncounterRefusedSuccessFace" );
    SurvivalHorrorEncounter encounter;
    SW_EXPECT_FALSE( encounter.initialize( _monster, {}, 1u, 7 ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 시드 0 은 난수의 단언에 걸렸다 — 오류로 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterRefusesSeedZero )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.RefusedSeedZero" );
    SurvivalHorrorEncounter encounter;
    SW_EXPECT_FALSE( encounter.initialize( _monster, { makeInvestigator( 1 ) }, 0u ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 전투 난수와 차례 난수의 씨앗이 `시드 ^ 상수` 라 시드가 그 상수면 차례 쪽이 단언에 걸렸다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterSurvivesSeedEqualToMixConstant )
{
    SurvivalHorrorEncounter encounter;
    SW_EXPECT_TRUE( encounter.initialize( _monster, { makeInvestigator( 1 ) }, 0x5bd1e995u ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 겹친 조사자 번호는 차례 하나를 나눠 쓰고 한쪽이 빠지면 다른 쪽의 차례도 사라졌다 — 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterRefusesRepeatedCombatantID )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.RefusedActorID" );
    SurvivalHorrorEncounter encounter;
    SW_EXPECT_FALSE( encounter.initialize( _monster, { makeInvestigator( 1 ), makeInvestigator( 1 ) }, 1u ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 괴물 번호와 같은 조사자는 괴물과 차례를 나눠 썼다 — 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterRefusesMonsterCombatantID )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.RefusedActorID" );
    SurvivalHorrorEncounter encounter;
    SW_EXPECT_FALSE( encounter.initialize( _monster, { makeInvestigator( SurvivalHorrorEncounter::kMonsterCombatantID ) }, 1u ) );
}

/**
 * @brief [SurvivalHorrorTest] 음수 번호도 거절한다(-1 은 "차례 없음" 의 표시이다)
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterRefusesNegativeCombatantID )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.RefusedActorID" );
    SurvivalHorrorEncounter encounter;
    SW_EXPECT_FALSE( encounter.initialize( _monster, { makeInvestigator( -1 ) }, 1u ) );
}

/**
 * @brief [SurvivalHorrorTest] 읽을 때 거절하는 조사자 값은 열 때도 거절한다 — 받으면 그 판의 저장을 다시 읽지 못한다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterRefusesInvestigatorsItCannotReadBack )
{
    SW_EXPECT_LOG( "SurvivalHorrorEncounter.RefusedInvestigator" );
    SurvivalHorrorEncounter    encounter;
    SurvivalHorrorInvestigator still = makeInvestigator( 1 );
    still._speed                     = 0.0f;
    SW_EXPECT_FALSE( encounter.initialize( _monster, { still }, 1u ) );
    SW_EXPECT_FALSE( encounter.initialize( _monster, { makeInvestigator( 1, -1 ) }, 1u ) );
    SW_EXPECT_FALSE( encounter.initialize( _monster, { makeInvestigator( 1, 5, -1 ) }, 1u ) );
}

/**
 * @brief [SurvivalHorrorTest] 모든 눈이 성공이면 힘만큼 강인함을 깎아 이긴다. 빠른 쪽이 먼저 움직이고, 괴물은 그 사이에 때린다. 끝나면 빈 결과이다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterVictory )
{
    SurvivalHorrorEncounter encounter;
    SW_REQUIRE_TRUE( encounter.initialize( _monster, { makeInvestigator( 1 ) }, 7u, 1 ) );
    SW_EXPECT_TRUE( encounter.getState() == MatchResult::Ongoing );

    const SurvivalHorrorEncounter::TurnResult first = encounter.playNextTurn();
    SW_EXPECT_EQUAL( 1, first._combatantID );
    SW_EXPECT_EQUAL( 2, first._horrorSuccesses );
    SW_EXPECT_EQUAL( 2, first._combatSuccesses );
    SW_EXPECT_EQUAL( 1, readMonsterToughness( encounter ) );

    const SurvivalHorrorEncounter::TurnResult second = encounter.playNextTurn();
    SW_EXPECT_EQUAL( SurvivalHorrorEncounter::kMonsterCombatantID, second._combatantID );
    SW_EXPECT_EQUAL( 1, second._targetID );
    SW_EXPECT_EQUAL( 1, second._healthLoss );
    SW_EXPECT_EQUAL( 4, readInvestigators( encounter ).front()._health );

    (void)encounter.playNextTurn();
    SW_EXPECT_TRUE( encounter.getState() == MatchResult::Win );
    SW_EXPECT_EQUAL( 0, readMonsterToughness( encounter ) );
    SW_EXPECT_EQUAL( 3, encounter.getTurnCount() );

    SW_EXPECT_EQUAL( -1, encounter.playNextTurn()._combatantID );
    SW_EXPECT_EQUAL( 3, encounter.getTurnCount() );
}

/**
 * @brief [SurvivalHorrorTest] 괴물은 체력이 가장 낮은 쪽을, 같으면 번호가 작은 쪽을 때린다. 모두 빠지면 진다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterMonsterTargetsWeakestUntilDefeat )
{
    _monster._damage                   = 2;
    SurvivalHorrorInvestigator slowerA = makeInvestigator( 5, 2, 0 );
    SurvivalHorrorInvestigator slowerB = makeInvestigator( 3, 2, 0 );
    slowerA._speed                     = 0.5f; // 괴물이 먼저 움직인다
    slowerB._speed                     = 0.5f;
    SurvivalHorrorEncounter encounter;
    SW_REQUIRE_TRUE( encounter.initialize( _monster, { slowerA, slowerB }, 7u, 6 ) );

    const SurvivalHorrorEncounter::TurnResult first = encounter.playNextTurn();
    SW_EXPECT_EQUAL( SurvivalHorrorEncounter::kMonsterCombatantID, first._combatantID );
    SW_EXPECT_EQUAL( 3, first._targetID ); // 체력이 같으면 번호가 작은 쪽이다
    SW_EXPECT_EQUAL( 2, first._healthLoss );

    int32 turnGuard = 0;
    while ( encounter.getState() == MatchResult::Ongoing && turnGuard < 32 )
    {
        (void)encounter.playNextTurn();
        ++turnGuard;
    }
    SW_EXPECT_TRUE( encounter.getState() == MatchResult::Lose );
    for ( const SurvivalHorrorInvestigator& investigator : readInvestigators( encounter ) )
    {
        SW_EXPECT_EQUAL( SW_TRUE, investigator._bDefeated );
        SW_EXPECT_EQUAL( 0, investigator._health );
    }
}

/**
 * @brief [SurvivalHorrorTest] 공포 판정에 지면 정신력을 잃고, 0 이 되면 그 차례의 전투 판정 없이 빠진다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterHorrorBreaksInvestigator )
{
    _monster._horror                        = 1;
    SurvivalHorrorInvestigator investigator = makeInvestigator( 1 );
    investigator._will                      = 0; // 주사위가 없어 공포 판정은 늘 진다
    investigator._sanity                    = 1;
    SurvivalHorrorEncounter encounter;
    SW_REQUIRE_TRUE( encounter.initialize( _monster, { investigator }, 7u, 1 ) );

    const SurvivalHorrorEncounter::TurnResult result = encounter.playNextTurn();
    SW_EXPECT_EQUAL( 0, result._horrorSuccesses );
    SW_EXPECT_EQUAL( 1, result._sanityLoss );
    SW_EXPECT_EQUAL( 0, result._combatSuccesses );
    SW_EXPECT_EQUAL( 3, readMonsterToughness( encounter ) );
    SW_EXPECT_TRUE( encounter.getState() == MatchResult::Lose );
}

/**
 * @brief [SurvivalHorrorTest] 처음부터 쓰러진 조사자는 차례가 없고, 모두 쓰러졌으면 바로 진다. 조사자가 없어도 진다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterStartsWithBrokenInvestigators )
{
    SurvivalHorrorEncounter encounter;
    SW_REQUIRE_TRUE( encounter.initialize( _monster, { makeInvestigator( 1, 0 ) }, 7u ) );
    SW_EXPECT_TRUE( encounter.getState() == MatchResult::Lose );
    SW_EXPECT_EQUAL( SW_TRUE, readInvestigators( encounter ).front()._bDefeated );
    SW_EXPECT_EQUAL( -1, encounter.playNextTurn()._combatantID );

    SW_REQUIRE_TRUE( encounter.initialize( _monster, {}, 7u ) );
    SW_EXPECT_TRUE( encounter.getState() == MatchResult::Lose );
}

/**
 * @brief [SurvivalHorrorTest] 같은 시드면 같은 싸움이고, 왕복한 싸움도 같게 이어 간다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterStateRoundTrip )
{
    _monster._toughness = 50;
    const vector<SurvivalHorrorInvestigator> listInvestigator{ makeInvestigator( 1 ), makeInvestigator( 2 ) };
    SurvivalHorrorEncounter                  encounter;
    SW_REQUIRE_TRUE( encounter.initialize( _monster, listInvestigator, 11u ) );
    SurvivalHorrorEncounter twin;
    SW_REQUIRE_TRUE( twin.initialize( _monster, listInvestigator, 11u ) );
    for ( int32 turn = 0; turn < 3; ++turn )
    {
        (void)encounter.playNextTurn();
        (void)twin.playNextTurn();
    }
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( encounter, twin ) );

    SurvivalHorrorEncounter restored;
    SW_REQUIRE_TRUE( restored.initialize( _monster, {}, 99u ) );
    SW_REQUIRE_TRUE( StateBytesTestUtil::roundTrips( encounter, restored ) );
    for ( int32 turn = 0; turn < 5; ++turn )
    {
        const SurvivalHorrorEncounter::TurnResult expected = encounter.playNextTurn();
        const SurvivalHorrorEncounter::TurnResult actual   = restored.playNextTurn();
        SW_EXPECT_EQUAL( expected._combatantID, actual._combatantID );
        SW_EXPECT_EQUAL( expected._combatSuccesses, actual._combatSuccesses );
    }
    SW_EXPECT_TRUE( StateBytesTestUtil::hasSameState( encounter, restored ) );

    // 끝난 싸움도 왕복한다.
    SurvivalHorrorEncounter finished;
    SW_REQUIRE_TRUE( finished.initialize( _monster, { makeInvestigator( 1, 0 ) }, 11u ) );
    SurvivalHorrorEncounter restoredFinished;
    SW_REQUIRE_TRUE( restoredFinished.initialize( _monster, {}, 99u ) );
    SW_EXPECT_TRUE( StateBytesTestUtil::roundTrips( finished, restoredFinished ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 음수 체력 · 주사위, 범위 밖 강인함, 체력과 맞지 않는 빠짐, 명단과 맞지 않는 차례, 강인함 · 남은 수와 맞지 않는 결과를 받았다. 명단에 없는 차례는 그 차례를 헛돌고, 남은 조사자가 차례에 없으면 영영 움직이지 못한다 — 거절한다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterReadRefusesCraftedBytes )
{
    SurvivalHorrorEncounter encounter;
    SW_REQUIRE_TRUE( encounter.initialize( _monster, { makeInvestigator( 1 ) }, 7u ) );
    const SurvivalHorrorInvestigator good  = makeInvestigator( 1 );
    const TurnOrder                  order = makeOrder( 1 );
    SW_REQUIRE_TRUE( readFixture( encounter, "ghoul", good, order, 3, MatchResult::Ongoing ) ); // 형식은 맞다

    SW_EXPECT_FALSE( readFixture( encounter, "other", good, order, 3, MatchResult::Ongoing ) );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, order, 4, MatchResult::Ongoing ) );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, order, -1, MatchResult::Ongoing ) );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, order, 3, MatchResult::Win ) );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, order, 0, MatchResult::Ongoing ) );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, order, 3, MatchResult::Lose ) );
    SW_EXPECT_TRUE( readFixture( encounter, "ghoul", good, order, 0, MatchResult::Win ) );

    SurvivalHorrorInvestigator fixture = good;
    fixture._health                    = -1;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture         = good;
    fixture._sanity = -1;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture       = good;
    fixture._will = -1;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture           = good;
    fixture._strength = -1;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture        = good;
    fixture._speed = 0.0f;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture            = good;
    fixture._bDefeated = 2;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture            = good;
    fixture._bDefeated = SW_TRUE; // 체력이 남았는데 빠졌다
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Lose ) );
    fixture         = good;
    fixture._health = 0; // 체력이 없는데 남았다
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, order, 3, MatchResult::Ongoing ) );
    fixture              = good;
    fixture._combatantID = SurvivalHorrorEncounter::kMonsterCombatantID;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, makeOrder( fixture._combatantID ), 3, MatchResult::Ongoing ) );
    fixture              = good;
    fixture._combatantID = -1;
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", fixture, makeOrder( -1 ), 3, MatchResult::Ongoing ) );

    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, makeOrder( 2 ), 3, MatchResult::Ongoing ) ); // 차례의 사람이 다르다
    TurnOrder noMonster;
    noMonster.initialize( TurnOrderMode::Rounds, 7u );
    noMonster.addCombatant( 1, 2.0f );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, noMonster, 3, MatchResult::Ongoing ) );
    TurnOrder extra = order;
    extra.addCombatant( 2, 1.0f );
    SW_EXPECT_FALSE( readFixture( encounter, "ghoul", good, extra, 3, MatchResult::Ongoing ) );
}

/**
 * @brief [SurvivalHorrorTest] 결함: 기반 `TurnOrder::readState` 가 겹친 번호, 대기열의 없는 번호, 0 이하 속도(타임라인이 나눈다), 음수 라운드를 받았다 — 거절한다
 */
SW_TEST_CASE( SurvivalHorrorTest, TurnOrderReadRefusesCraftedBytes )
{
    struct FixtureCombatant
    {
        float32 _speed{ 1.0f };
        float32 _gauge{ 0.0f };
        int32   _combatantID{ 1 };
    };
    const auto read = []( const vector<FixtureCombatant>& listCombatant, const vector<int32>& listQueue, int32 round )
    {
        Archive written;
        // 리플렉션 머리는 정상 `writeState` 바이트에서 가져온다 — 손으로 짜면 머리가 달라 다른 이유로 거절되어 거짓 통과한다.
        sw::StateBytesTestUtil::appendHeader<TurnOrder>( written );
        written << static_cast<uint32>( listCombatant.size() );
        for ( const FixtureCombatant& combatant : listCombatant )
        {
            written << combatant._speed;
            written << combatant._gauge;
            written << combatant._combatantID;
            written << static_cast<int32>( 0 );
            written << static_cast<uint32>( 0 );
        }
        written << static_cast<uint32>( listQueue.size() );
        for ( const int32 combatantID : listQueue )
        {
            written << combatantID;
        }
        const DeterministicRandom32 random; // 칸 차례: 목록 · 대기열 · 난수 · 라운드 · 방식
        StateIOTestAccess::writeRandom( written, random );
        written << round;
        written << static_cast<int64>( TurnOrderMode::Rounds ); // 리플렉션 열거는 int64 로 놓인다
        Archive   reading( written.getData(), written.getSize() );
        TurnOrder order;
        return order.readState( reading );
    };
    const FixtureCombatant combatant;
    SW_EXPECT_TRUE( read( { combatant }, { 1 }, 1 ) ); // 형식은 맞다
    SW_EXPECT_FALSE( read( { combatant, combatant }, {}, 1 ) );
    SW_EXPECT_FALSE( read( { combatant }, { 2 }, 1 ) );
    SW_EXPECT_FALSE( read( { combatant }, {}, -1 ) );
    FixtureCombatant fixture = combatant;
    fixture._speed           = 0.0f;
    SW_EXPECT_FALSE( read( { fixture }, {}, 1 ) );
    fixture        = combatant;
    fixture._gauge = -1.0f;
    SW_EXPECT_FALSE( read( { fixture }, {}, 1 ) );

    TurnOrder order;
    order.initialize( TurnOrderMode::Rounds, 7u );
    order.addCombatant( 4, 1.0f );
    SW_EXPECT_TRUE( order.hasCombatant( 4 ) );
    SW_EXPECT_FALSE( order.hasCombatant( 5 ) );
    order.removeCombatant( 4 );
    SW_EXPECT_FALSE( order.hasCombatant( 4 ) );
}

/**
 * @brief [SurvivalHorrorTest] 결정성: 같은 시드면 차례 · 공포 판정 · 전투 판정 · 괴물 타격(주사위는 시드 난수)이 같은 바이트를 내고, 중간 저장에서 이어도 같다
 */
SW_TEST_CASE_F( SurvivalHorrorTest, EncounterDeterminism )
{
    _monster._toughness = 40;
    _monster._horror    = 1;
    vector<SurvivalHorrorInvestigator> listInvestigator{ makeInvestigator( 1, 20 ), makeInvestigator( 2, 20, 1 ), makeInvestigator( 3, 20, 3 ) };
    for ( SurvivalHorrorInvestigator& investigator : listInvestigator )
    {
        investigator._sanity = 20;
    }
    listInvestigator[1]._speed = 0.5f; // 괴물보다 느린 조사자도 둔다
    const auto setup           = [this, &listInvestigator]( SurvivalHorrorEncounter& encounter ) -> bool
    { return encounter.initialize( _monster, listInvestigator, 11u ); };
    const auto step = []( SurvivalHorrorEncounter& encounter, int32 )
    { (void)encounter.playNextTurn(); };
    SW_EXPECT_TRUE( StateBytesTestUtil::isDeterministic<SurvivalHorrorEncounter>( setup, step, 120 ) );
}

/** @brief [SurvivalHorrorTest] 결함: 화면은 지역만 견주어, 어두운 지역을 적지 않은 집에서 지역 없는 방을 모두 어둡게 그렸다. 어두운 지역이 비면 어떤 방도 어둡지 않다 */
SW_TEST_CASE( SurvivalHorrorTest, NoDarkRegionMeansNoDarkRoom )
{
    AreaDef plain;
    AreaDef dark;
    dark._region = "Cellar";
    SurvivalHorrorMapLayout stage;
    SW_EXPECT_FALSE( stage.isDarkArea( plain ) );
    SW_EXPECT_FALSE( stage.isDarkArea( dark ) );
    stage._darkRegion = "Cellar";
    SW_EXPECT_FALSE( stage.isDarkArea( plain ) );
    SW_EXPECT_TRUE( stage.isDarkArea( dark ) );
}

SW_TEST_FILE_END()
