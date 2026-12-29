#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"

#include "Game/Framework/Kits/Genre/Strategy/SideScrollConquest/Editor/Model/ConquestMapEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestConquestMapEditModel )

// ConquestMapEditModelTest — 정복 거점 편집 모델: 거점 옮기기와 되돌리기, 전선이 놓인 범위, 반사 칸 편집을 로더가 거절하는 규칙(중립 거점의 수비).
// 고친 원문을 런타임 로더(`ConquestCatalog`)로 다시 읽어 같은 값인지 본다(데이터 왕복). 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    constexpr const utf8* kConquestXML = "<ConquestCatalog>\n"
                                         "  <Rules waveInterval=\"0\"/>\n"
                                         "  <Unit id=\"raider\" hp=\"25\"/>\n"
                                         "  <!-- 전선 -->\n"
                                         "  <Site id=\"home\" x=\"0\" type=\"Village\" owner=\"0\"/>\n"
                                         "  <Site id=\"outpost\" x=\"16\" type=\"Outpost\" captureRadius=\"5\"/>\n"
                                         "  <Site id=\"keep\" x=\"34\" type=\"Fortress\" owner=\"1\" gate=\"40\"><Garrison unitID=\"raider\" count=\"2\"/></Site>\n"
                                         "</ConquestCatalog>\n";

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;
    constexpr uint32  kOutpost   = 1;
    constexpr uint32  kKeep      = 2;
} // namespace

// 거점을 옮기면 되돌리기 한 단계로 돌아오고, 고친 글을 런타임 로더가 같은 자리로 읽는다. 전선의 범위는 점령 반경까지 담는다.
SW_TEST_CASE( ConquestMapEditModelTest, SitePositionRoundTrips )
{
    CommandStack         modelStack{ kTestLimit };
    ConquestMapEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kConquestXML ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), model.getSiteElements().size() );
    SW_EXPECT_NEAR( -4.0f, model.computeFrontRange()._x, kTolerance ); // 반경을 적지 않은 거점은 정의의 기본값 4
    SW_EXPECT_NEAR( 38.0f, model.computeFrontRange()._y, kTolerance );

    SW_REQUIRE_TRUE( model.setSitePosition( kOutpost, 40.0f ) );
    SW_EXPECT_NEAR( 40.0f, model.getCatalog().getSites()[kOutpost]._x, kTolerance );
    SW_EXPECT_NEAR( 45.0f, model.computeFrontRange()._y, kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 전선 -->" ) != string::npos );
    SW_EXPECT_TRUE( model.getDocument().isUnsaved() );

    ConquestCatalog reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "ConquestMapEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), reloaded.getSites().size() );
    SW_EXPECT_NEAR( 40.0f, reloaded.getSites()[kOutpost]._x, kTolerance );

    SW_REQUIRE_TRUE( modelStack.undo() );
    SW_EXPECT_EQUAL( string( kConquestXML ), model.getDocument().getText() );
    SW_EXPECT_NEAR( 16.0f, model.getCatalog().getSites()[kOutpost]._x, kTolerance );
    SW_REQUIRE_TRUE( modelStack.redo() );
    SW_EXPECT_NEAR( 40.0f, model.getCatalog().getSites()[kOutpost]._x, kTolerance );

    SW_EXPECT_FALSE( model.setSitePosition( kOutpost, 40.0f ) ); // 같은 자리
    SW_EXPECT_FALSE( model.setSitePosition( 9, 1.0f ) );         // 없는 거점
}

// 거점의 칸은 정의(`ConquestSiteDef`)에서 나오고, 수비가 있는 거점을 중립으로 바꾸는 편집은 로더가 거절해 문서가 그대로다.
SW_TEST_CASE( ConquestMapEditModelTest, NeutralSiteWithGarrisonIsRefused )
{
    CommandStack         modelStack{ kTestLimit };
    ConquestMapEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kConquestXML ) );
    vector<CatalogFieldRow> listRow;
    model.collectFieldRows( model.getSiteElements()[kKeep], *ConquestSiteDef::StaticType(), &model.getCatalog().getSites()[kKeep], listRow );
    const CatalogFieldRow* pOwner = nullptr;
    for ( const CatalogFieldRow& row : listRow )
    {
        if ( row._name == "owner" )
            pOwner = &row;
    }
    SW_REQUIRE_TRUE( pOwner != nullptr );
    SW_EXPECT_LOG( "ConquestCatalog.NeutralSiteGarrison" ); // 틀린 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_EQUAL( string( "1" ), pOwner->_text );
    SW_EXPECT_FALSE( model.commitField( model.getSiteElements()[kKeep], *pOwner, "-1" ) );
    SW_EXPECT_EQUAL( string( kConquestXML ), model.getDocument().getText() );
    SW_REQUIRE_TRUE( model.commitField( model.getSiteElements()[kKeep], *pOwner, "0" ) );
    SW_EXPECT_EQUAL( kPlayerTeam, model.getCatalog().getSites()[kKeep]._owner );
}

SW_TEST_FILE_END()
