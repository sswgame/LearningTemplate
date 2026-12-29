#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Kits/Genre/Casual/KartRacing/Editor/Model/KartItemTableEditModel.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Game/Framework/Kits/Genre/Casual/KartRacing/KartItemCatalogTestAccess.h"

SW_TEST_FILE_BEGIN( TestKartItemTableEditModel )

// KartItemTableEditModelTest — 카트 아이템 표 편집 모델: 순위 구간과 뽑기 줄을 더하고 빼고, 줄의 아이템 · 가중치와 구간의 범위를 반사 칸 줄로 고치며, 줄의 확률이 게임이 굴리는 표의 값인지 본다.
// 명령마다 실행 → 되돌리기 한 단계 → 다시 하기를 보고, 고친 원문을 런타임 로더(`KartItemCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 로더가 거절하는 편집(빈 표 · 뒤집힌 범위)은 들어가지 않는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    /** @brief 선두 구간(1 등)과 뒤 구간(2 ~ 4 등). 줄의 가중치 3 : 1 이 확률 0.75 : 0.25 다. */
    constexpr const utf8* kItemsXML = "<KartItemCatalog places=\"4\">\n"
                                      "  <!-- 선두는 함정 -->\n"
                                      "  <RankTable from=\"1\" to=\"1\"><Entry item=\"banana\" weight=\"3\"/><Entry item=\"shield\" weight=\"1\"/></RankTable>\n"
                                      "  <RankTable from=\"2\" to=\"4\"><Entry item=\"booster\"/></RankTable>\n"
                                      "</KartItemCatalog>\n";

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
    constexpr uint32  kLead      = 0;
    constexpr uint32  kBack      = 1;

    /** @brief 원소 @p element 의 반사 칸 줄(정의 @p TDef) 가운데 속성 이름이 @p name 인 줄입니다. 칸에 열거형 · 불리언이 없어 창처럼 기본 인스턴스로 모은다. */
    template <typename TDef>
    CatalogFieldRow findFieldRow( const KartItemTableEditModel& model, int32 element, string_view name )
    {
        const TDef              defaults{};
        vector<CatalogFieldRow> listRow;
        model.collectFieldRows( element, *TDef::StaticType(), &defaults, listRow );
        for ( const CatalogFieldRow& row : listRow )
        {
            if ( row._name == name )
                return row;
        }
        return CatalogFieldRow{};
    }
} // namespace

// 줄의 확률은 같은 구간 안 가중치의 몫이다. 줄을 복사해 더하고 아이템 · 가중치를 고치면 확률이 따라 바뀌고, 한 단계씩 되돌아온다.
SW_TEST_CASE( KartItemTableEditModelTest, EntriesAreAddedEditedAndRemoved )
{
    CommandStack           modelStack{ kTestLimit };
    KartItemTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kItemsXML ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getRankRows().size() );
    SW_REQUIRE_EQUAL( size_t( 2 ), model.getRankRows()[kLead]._listEntry.size() );
    SW_EXPECT_TRUE( model.getEntryItem( kLead, 0 ) == "banana" );
    SW_EXPECT_NEAR( 0.75f, model.computeEntryChance( kLead, 0 ), kTolerance );
    SW_EXPECT_NEAR( 0.25f, model.computeEntryChance( kLead, 1 ), kTolerance );
    SW_EXPECT_NEAR( 1.0f, model.computeEntryChance( kBack, 0 ), kTolerance );
    SW_EXPECT_NEAR( 0.0f, model.computeEntryChance( kLead, 9 ), kTolerance ); // 없는 줄
    SW_EXPECT_TRUE( model.getEntryItem( 9, 0 ).empty() );                     // 없는 구간

    // 방패 줄을 복사한다 — 같은 아이템 두 줄의 확률은 합이다(3 : 1 : 1)
    SW_REQUIRE_TRUE( model.addEntry( kLead, 1 ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getRankRows()[kLead]._listEntry.size() );
    SW_EXPECT_TRUE( model.getEntryItem( kLead, 2 ) == "shield" );
    SW_EXPECT_NEAR( 0.6f, model.computeEntryChance( kLead, 0 ), kTolerance );
    SW_EXPECT_NEAR( 0.4f, model.computeEntryChance( kLead, 2 ), kTolerance );

    // 새 줄의 아이템과 가중치를 반사 칸 줄로 고친다(3 : 1 : 6)
    const optional<int32> added = model.findEntryElement( kLead, 2 );
    SW_REQUIRE_TRUE( added.has_value() );
    SW_REQUIRE_TRUE( model.commitField( *added, findFieldRow<WeightedItemParams>( model, *added, "item" ), "booster" ) );
    SW_REQUIRE_TRUE( model.commitField( *added, findFieldRow<WeightedItemParams>( model, *added, "weight" ), "6" ) );
    SW_EXPECT_TRUE( model.getEntryItem( kLead, 2 ) == "booster" );
    SW_EXPECT_NEAR( 0.6f, model.computeEntryChance( kLead, 2 ), kTolerance );
    SW_EXPECT_NEAR( 0.3f, model.computeEntryChance( kLead, 0 ), kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 선두는 함정 -->" ) != string::npos );

    KartItemCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "KartItemTableEditModelTest" ) );
    SW_EXPECT_NEAR( 0.6f, reloaded.computeItemChance( 1, 0, "booster" ), kTolerance );

    SW_REQUIRE_TRUE( modelStack.undo() ); // 가중치
    SW_EXPECT_NEAR( 0.2f, model.computeEntryChance( kLead, 2 ), kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_NEAR( 0.6f, model.computeEntryChance( kLead, 2 ), kTolerance );

    SW_REQUIRE_TRUE( model.removeEntry( kLead, 2 ) );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getRankRows()[kLead]._listEntry.size() );
    SW_EXPECT_NEAR( 0.75f, model.computeEntryChance( kLead, 0 ), kTolerance );
    SW_EXPECT_FALSE( model.removeEntry( kLead, 9 ) ); // 없는 줄
    SW_EXPECT_FALSE( model.addEntry( 9, 0 ) );        // 없는 구간

    // 구간의 마지막 줄은 뺄 수 없다 — 빈 표를 로더가 거절한다(틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다)
    SW_EXPECT_LOG( "KartItems.RankTableNeedsEntryChildren" );
    SW_EXPECT_FALSE( model.removeEntry( kBack, 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getRankRows()[kBack]._listEntry.size() );
}

// 구간은 줄째 복사해 더한다 — 새 구간의 범위는 가장 뒤 순위 다음 한 자리다. 범위는 반사 칸 줄로 고치고, 뒤집힌 범위는 로더가 거절한다. 마지막 구간은 빼지 않는다.
SW_TEST_CASE( KartItemTableEditModelTest, RanksAreAddedRangedAndRemoved )
{
    CommandStack           modelStack{ kTestLimit };
    KartItemTableEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kItemsXML ) );
    SW_EXPECT_EQUAL( 2, model.makeRange( kBack )._fromPlace );
    SW_EXPECT_EQUAL( 4, model.makeRange( kBack )._toPlace );

    SW_REQUIRE_TRUE( model.addRank( kLead ) ); // 선두 구간의 복사가 바로 뒤(1 번)에 선다
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getRankRows().size() );
    SW_EXPECT_EQUAL( 5, model.makeRange( 1 )._fromPlace );
    SW_EXPECT_EQUAL( 5, model.makeRange( 1 )._toPlace );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getRankRows()[1]._listEntry.size() );
    SW_EXPECT_NEAR( 0.75f, model.computeEntryChance( 1, 0 ), kTolerance );
    SW_EXPECT_EQUAL( 2, model.makeRange( 2 )._fromPlace ); // 뒤 구간은 한 칸 밀렸다

    // 새 구간의 범위를 5 ~ 8 등으로 넓힌다
    const int32 rankElement = model.getRankRows()[1]._element;
    SW_REQUIRE_TRUE( model.commitField( rankElement, findFieldRow<KartRankRangeDef>( model, rankElement, "to" ), "8" ) );
    SW_EXPECT_EQUAL( 8, model.makeRange( 1 )._toPlace );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( 5, model.makeRange( 1 )._toPlace );
    SW_REQUIRE_TRUE( modelStack.redo() );

    KartItemCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "KartItemTableEditModelTest" ) );
    SW_REQUIRE_TRUE( KartItemCatalogTestAccess::findRankTable( reloaded, 7, 0 ) != nullptr );
    SW_EXPECT_EQUAL( 5, KartItemCatalogTestAccess::findRankTable( reloaded, 7, 0 )->_fromPlace );

    // 끝이 시작보다 앞인 범위는 로더가 거절한다(틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다)
    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    SW_EXPECT_LOG( "XMLFields.ValueOutOfRange" );
    SW_EXPECT_FALSE( model.commitField( rankElement, findFieldRow<KartRankRangeDef>( model, rankElement, "to" ), "4" ) );
    SW_EXPECT_EQUAL( 8, model.makeRange( 1 )._toPlace );

    SW_REQUIRE_TRUE( model.removeRank( 1 ) );
    SW_REQUIRE_TRUE( model.removeRank( 1 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getRankRows().size() );
    SW_EXPECT_FALSE( model.removeRank( 0 ) ); // 마지막 구간은 빼지 않는다
    SW_EXPECT_FALSE( model.removeRank( 9 ) ); // 없는 구간
    SW_EXPECT_FALSE( model.addRank( 9 ) );
    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( size_t( 2 ), model.getRankRows().size() );
}

SW_TEST_FILE_END()
