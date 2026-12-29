#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Plugin/Editor/GameplayTools/Inventory/Model/LootTableEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLootTableEditModel )

// LootTableEditModelTest — 전리품 테이블 편집 모델: 줄의 몫과 나올 확률(안쪽 테이블 · 항상 주는 줄 · 통화), 가중치 · 확률 · "없음" 편집과 되돌리기, 로더가 거절하는 값.
// 고친 원문을 런타임 로더(`LootCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    constexpr const utf8* kLootXML = "<LootCatalog>\n"
                                     "  <!-- 늑대 -->\n"
                                     "  <Table id=\"wolf\" rolls=\"2\" none=\"2\">\n"
                                     "    <Entry item=\"pelt\" weight=\"5\"/>\n"
                                     "    <Entry table=\"gems\" weight=\"2\"/>\n"
                                     "    <Entry currency=\"Coins\" weight=\"1\" min=\"5\" max=\"10\"/>\n"
                                     "    <Always item=\"meat\" chance=\"0.75\"/>\n"
                                     "  </Table>\n"
                                     "  <Table id=\"gems\">\n"
                                     "    <Entry item=\"ruby\" weight=\"1\"/>\n"
                                     "  </Table>\n"
                                     "  <Table id=\"empty\" none=\"3\"/>\n"
                                     "</LootCatalog>\n";

    constexpr float32 kTolerance   = MathUtil::kLooseEpsilon;
    constexpr uint32  kFirstTable  = 0;
    constexpr uint32  kEmptyTable  = 2;
    constexpr uint32  kFirstEntry  = 0;
    constexpr uint32  kAlwaysEntry = 3; ///< `<Entry>` 셋 뒤의 `<Always>`
} // namespace

// 몫은 "없음" 까지 합친 가중치의 비이고, 나올 확률은 굴림 수만큼 뽑은 것이다. 줄 것이 없는 테이블은 모두 "없음" 이다.
SW_TEST_CASE( LootTableEditModelTest, SharesAndDropChancesFollowTheWeights )
{
    CommandStack       modelStack{ kTestLimit };
    LootTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kLootXML ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getTableRows().size() );
    const LootTableEditModel::Row& row = model.getTableRows()[kFirstTable];
    SW_REQUIRE_EQUAL( size_t( 4 ), row._listEntry.size() );
    SW_EXPECT_EQUAL( string( "pelt" ), row._listEntry[kFirstEntry]._label );
    SW_EXPECT_EQUAL( string( "table: gems" ), row._listEntry[1]._label );
    SW_EXPECT_EQUAL( string( "currency: Coins" ), row._listEntry[2]._label );
    SW_EXPECT_NEAR( 0.5f, row._listEntry[kFirstEntry]._share, kTolerance );
    SW_EXPECT_NEAR( 0.75f, row._listEntry[kFirstEntry]._dropChance, kTolerance ); // 1 - 0.5^2
    SW_EXPECT_NEAR( 0.36f, row._listEntry[1]._dropChance, kTolerance );           // 1 - 0.8^2
    SW_EXPECT_NEAR( 0.19f, row._listEntry[2]._dropChance, kTolerance );           // 1 - 0.9^2
    SW_EXPECT_NEAR( 0.2f, row._noneShare, kTolerance );
    SW_EXPECT_TRUE( row._listEntry[kAlwaysEntry]._bAlways );
    SW_EXPECT_NEAR( 0.75f, row._listEntry[kAlwaysEntry]._dropChance, kTolerance );
    SW_EXPECT_TRUE( model.getTableRows()[kEmptyTable]._listEntry.empty() );
    SW_EXPECT_NEAR( 1.0f, model.getTableRows()[kEmptyTable]._noneShare, kTolerance );
}

// 가중치 · 확률 · "없음" 은 저마다 되돌리기 한 단계이고, 고친 글을 런타임 로더가 같은 값으로 읽는다.
SW_TEST_CASE( LootTableEditModelTest, WeightEditsRoundTrip )
{
    CommandStack       modelStack{ kTestLimit };
    LootTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kLootXML ) );

    SW_REQUIRE_TRUE( model.setEntryValue( kFirstTable, kFirstEntry, 15.0f ) );
    SW_EXPECT_NEAR( 0.75f, model.getTableRows()[kFirstTable]._listEntry[kFirstEntry]._share, kTolerance ); // 15 / 20
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 늑대 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kLootXML ), model.getDocument().getText() );
    SW_EXPECT_NEAR( 0.5f, model.getTableRows()[kFirstTable]._listEntry[kFirstEntry]._share, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );

    SW_REQUIRE_TRUE( model.setEntryValue( kFirstTable, kAlwaysEntry, 0.25f ) );
    SW_REQUIRE_TRUE( model.setNoneWeight( kFirstTable, 0.0f ) );
    SW_EXPECT_NEAR( 0.0f, model.getTableRows()[kFirstTable]._noneShare, kTolerance );

    LootCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "LootTableEditModelTest" ) );
    SW_EXPECT_NEAR( 15.0f, reloaded.getAt( kFirstTable )._listEntry[kFirstEntry]._weight, kTolerance );
    SW_EXPECT_NEAR( 0.25f, reloaded.getAt( kFirstTable )._listAlways[0]._chance, kTolerance );
    SW_EXPECT_NEAR( 0.0f, reloaded.getAt( kFirstTable )._noneWeight, kTolerance );
}

// 로더가 거절하는 값 · 같은 값 · 없는 번호는 문서를 바꾸지 않는다.
SW_TEST_CASE( LootTableEditModelTest, RefusedValuesKeepTheDocument )
{
    CommandStack       modelStack{ kTestLimit };
    LootTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kLootXML ) );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_FALSE( model.setEntryValue( kFirstTable, kFirstEntry, -1.0f ) );
    SW_EXPECT_FALSE( model.setEntryValue( kFirstTable, kAlwaysEntry, 2.0f ) ); // 확률은 1 까지다
    SW_EXPECT_FALSE( model.setEntryValue( kFirstTable, kFirstEntry, 5.0f ) );
    SW_EXPECT_FALSE( model.setNoneWeight( kFirstTable, 2.0f ) );
    SW_EXPECT_FALSE( model.setEntryValue( kFirstTable, 9, 1.0f ) );
    SW_EXPECT_FALSE( model.setNoneWeight( 9, 1.0f ) );
    SW_EXPECT_EQUAL( string( kLootXML ), model.getDocument().getText() );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getTableRows().size() );
    SW_EXPECT_NEAR( 0.5f, model.getTableRows()[kFirstTable]._listEntry[kFirstEntry]._share, kTolerance );
}

SW_TEST_FILE_END()
