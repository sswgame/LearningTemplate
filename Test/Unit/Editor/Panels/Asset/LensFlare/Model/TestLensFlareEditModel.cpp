#include "pch.h"

#include "Core/Math/MathUtil.h"

#include "Editor/Base/Workspace/Undo/CommandStack.h"
#include "Editor/Panels/Asset/LensFlare/Model/LensFlareEditModel.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestLensFlareEditModel )

// LensFlareEditModelTest — 렌즈 플레어 편집 모델: 원소 더하기 · 빼기, 텍스처와 모양을 함께 고치기, 빛 자리에서 스프라이트가 놓이는 자리와 차례.
// 명령마다 실행 → 되돌리기 한 단계를 보고, 고친 원문을 런타임(`LensFlareAsset`)으로 다시 읽어 같은 값인지 본다. 원문의 주석은 남는다.

using namespace sw;
using namespace sw::editor;

namespace
{
    constexpr UndoBufferLimit kTestLimit{ 64, 1u << 20 }; ///< 테스트마다 새로 만드는 되돌리기 스택의 한도

    constexpr const utf8* kPairXML = "<LensFlareAsset _edgeFade=\"0.5\" _occlusionRadius=\"0.01\">\n"
                                     "  <_listElement>\n"
                                     "    <!-- 빛무리 -->\n"
                                     "    <LensFlareElement _shape=\"Glow\" _axisPosition=\"0\" _size=\"0.2\" _color=\"1,0.5,0\"/>\n"
                                     "    <LensFlareElement _shape=\"Disc\" _axisPosition=\"2\" _size=\"0.1\" _color=\"0,0,1\"/>\n"
                                     "  </_listElement>\n"
                                     "</LensFlareAsset>\n";

    constexpr const utf8* kTexturePath = "engine/textures/test/checker.dds";

    constexpr float32 kTolerance = MathUtil::kLooseEpsilon;

    CatalogFieldRow makeRow( const utf8* pName )
    {
        CatalogFieldRow row{};
        row._name = pName;
        return row;
    }
} // namespace

// 더한 원소는 원본 바로 뒤, 축 위로 한 걸음 나아간 자리다. 되돌리면 원문이 그대로 돌아온다. 마지막 남은 원소는 로더가 거절해 빠지지 않는다.
SW_TEST_CASE( LensFlareEditModelTest, AddsAndRemovesElements )
{
    CommandStack       modelStack{ kTestLimit };
    LensFlareEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kPairXML ) );

    SW_REQUIRE_TRUE( model.addFlareElement( 0 ) );
    LensFlareAsset reloaded;
    SW_REQUIRE_TRUE( reloaded.loadFromDetachedText( model.getDocument().getText(), "LensFlareEditModelTest" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), reloaded._listElement.size() );
    SW_EXPECT_NEAR( LensFlareEditModel::kNewElementAxisStep, reloaded._listElement[1]._axisPosition, kTolerance );
    SW_EXPECT_TRUE( reloaded._listElement[1]._shape == LensFlareShape::Glow );
    SW_EXPECT_NEAR( 2.0f, reloaded._listElement[2]._axisPosition, kTolerance );
    SW_EXPECT_TRUE( model.getDocument().getText().find( "<!-- 빛무리 -->" ) != string::npos );
    SW_EXPECT_FALSE( model.addFlareElement( 9 ) );

    SW_REQUIRE_TRUE( modelStack.undo() );
    model.rebuild();
    SW_EXPECT_EQUAL( string( kPairXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );

    SW_REQUIRE_TRUE( model.removeFlareElement( 0 ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getFlareElements().size() );
    SW_EXPECT_EQUAL( string( "Disc" ), model.getShapeText( 0 ) );
    SW_EXPECT_LOG( "LensFlareAsset.NoElements" ); // 빈 후보를 로더가 읽어 보며 내는 오류가 이 테스트가 보려는 판정이다
    SW_EXPECT_FALSE( model.removeFlareElement( 0 ) );
    SW_EXPECT_EQUAL( size_t( 1 ), model.getFlareElements().size() );
}

// 텍스처를 적으면 모양이 Image 가 되고, 텍스처를 빼거나 다른 모양을 고르면 다른 쪽도 함께 바뀐다. 모두 되돌리기 한 단계다. 텍스처 없이 Image 만 고르면 로더가 거절한다.
SW_TEST_CASE( LensFlareEditModelTest, TextureAndShapeChangeTogether )
{
    CommandStack       modelStack{ kTestLimit };
    LensFlareEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kPairXML ) );
    CatalogFieldRow texture = makeRow( "_texture" );
    texture._type           = CatalogFieldType::Asset;

    SW_REQUIRE_TRUE( model.commitField( model.getFlareElements()[1], texture, kTexturePath ) );
    SW_EXPECT_TRUE( model.getFlare()._listElement[1]._shape == LensFlareShape::Image );
    SW_EXPECT_TRUE( model.getFlare()._listElement[1]._texture == string_view( kTexturePath ) );
    SW_REQUIRE_TRUE( modelStack.undo() );
    model.rebuild();
    SW_EXPECT_EQUAL( string( kPairXML ), model.getDocument().getText() );
    SW_EXPECT_FALSE( modelStack.undo() );

    SW_REQUIRE_TRUE( model.commitField( model.getFlareElements()[1], texture, kTexturePath ) );
    SW_REQUIRE_TRUE( model.commitField( model.getFlareElements()[1], makeRow( "_shape" ), "Ring" ) );
    SW_EXPECT_TRUE( model.getFlare()._listElement[1]._shape == LensFlareShape::Ring );
    SW_EXPECT_FALSE( model.getFlare()._listElement[1]._texture.isSet() );

    SW_REQUIRE_TRUE( model.commitField( model.getFlareElements()[1], texture, kTexturePath ) );
    SW_REQUIRE_TRUE( model.commitField( model.getFlareElements()[1], texture, "" ) );
    SW_EXPECT_TRUE( model.getFlare()._listElement[1]._shape == LensFlareShape::Glow );
    SW_EXPECT_FALSE( model.getFlare()._listElement[1]._texture.isSet() );

    SW_EXPECT_LOG( "LensFlareAsset.TextureMismatch" );
    SW_EXPECT_FALSE( model.commitField( model.getFlareElements()[0], makeRow( "_shape" ), "Image" ) );
    SW_EXPECT_TRUE( model.getFlare()._listElement[0]._shape == LensFlareShape::Glow );
}

// 원소는 빛에서 화면 가운데를 지나는 축 위에 놓이고(축 자리 2 는 빛의 반대쪽), 화면 끝에 가까우면 색이 준다. Image 원소가 섞여도 스프라이트의 차례는 원소의 차례다.
SW_TEST_CASE( LensFlareEditModelTest, SpritesFollowTheLight )
{
    CommandStack       modelStack{ kTestLimit };
    LensFlareEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kPairXML ) );

    vector<LensFlareEditModel::PreviewSprite> listSprite;
    model.collectSprites( float2{ 0.5f, -0.5f }, 2.0f, listSprite );
    SW_REQUIRE_EQUAL( size_t( 2 ), listSprite.size() );
    SW_EXPECT_NEAR( 0.5f, listSprite[0]._center._x, kTolerance );
    SW_EXPECT_NEAR( -0.5f, listSprite[0]._center._y, kTolerance );
    SW_EXPECT_NEAR( -0.5f, listSprite[1]._center._x, kTolerance );
    SW_EXPECT_NEAR( 0.5f, listSprite[1]._center._y, kTolerance );
    SW_EXPECT_NEAR( 0.4f, listSprite[0]._halfSize._x, kTolerance ); // 화면 높이의 0.2 — 높이가 2 인 평면에서 0.4 이고 가로도 같다
    SW_EXPECT_NEAR( 0.4f, listSprite[0]._halfSize._y, kTolerance );
    SW_EXPECT_NEAR( 1.0f, listSprite[0]._color._x, kTolerance );

    model.collectSprites( float2{ 0.0f, 0.75f }, 2.0f, listSprite ); // 끝까지 0.25 — 감쇠 폭 0.5 의 절반
    SW_REQUIRE_EQUAL( size_t( 2 ), listSprite.size() );
    SW_EXPECT_NEAR( 0.5f, listSprite[0]._color._x, kTolerance );
    model.collectSprites( float2{ 0.0f, 1.5f }, 2.0f, listSprite );
    SW_EXPECT_TRUE( listSprite.empty() );

    CatalogFieldRow texture = makeRow( "_texture" );
    texture._type           = CatalogFieldType::Asset;
    SW_REQUIRE_TRUE( model.commitField( model.getFlareElements()[0], texture, kTexturePath ) );
    model.collectSprites( float2{ 0.5f, -0.5f }, 2.0f, listSprite );
    SW_REQUIRE_EQUAL( size_t( 2 ), listSprite.size() );
    SW_EXPECT_TRUE( listSprite[0]._shape == LensFlareShape::Image );
    SW_EXPECT_TRUE( listSprite[1]._shape == LensFlareShape::Disc );
}

// 조건(`_when`)이 원소를 뺀 문서는 원문의 원소 수와 런타임 값의 수가 달라 번호로 짝지을 수 없다. 행을 모두 비우고 편집을 거절하며 까닭을 남긴다.
SW_TEST_CASE( LensFlareEditModelTest, ConditionRemovedElementEmptiesTheRows )
{
    constexpr const utf8* kConditionalXML = "<LensFlareAsset _edgeFade=\"0.5\" _occlusionRadius=\"0.01\"><_listElement>"
                                            "<LensFlareElement _shape=\"Glow\" _axisPosition=\"0\" _size=\"0.2\" _color=\"1,0.5,0\"><_when _if=\"!platform.android\" _op=\"Remove\"/></LensFlareElement>"
                                            "<LensFlareElement _shape=\"Disc\" _axisPosition=\"2\" _size=\"0.1\" _color=\"0,0,1\"/>"
                                            "</_listElement></LensFlareAsset>";
    CommandStack       modelStack{ kTestLimit };
    LensFlareEditModel model{ modelStack };
    SW_REQUIRE_TRUE( model.load( kConditionalXML ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), model.getFlare()._listElement.size() );
    SW_EXPECT_TRUE( model.hasRowMismatch() );
    SW_EXPECT_TRUE( model.getFlareElements().empty() );
    vector<LensFlareEditModel::PreviewSprite> listSprite;
    model.collectSprites( float2{ 0.0f, 0.0f }, 1.0f, listSprite );
    SW_EXPECT_TRUE( listSprite.empty() );
}

SW_TEST_FILE_END()
