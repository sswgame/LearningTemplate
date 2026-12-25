// UIDocumentWriterTest — UI 문서 쓰기: 읽은 문서를 다시 쓰고 읽으면 같다(nogpu).
#include "pch.h"

#include "Dev/Engine/Client/UI/Document/Serialization/UIDocumentWriter.h"

#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestUIDocumentWriter )

using namespace sw;

namespace
{
    constexpr const utf8* kDocumentXML = R"(<UIDocument _schemaVersion="0">
  <UIScreenDef _bPausesGame="true"/>
  <_listStyleSheet><item>engine/ui/a.uss.xml</item></_listStyleSheet>
  <_listAnimation>
    <UIAnimation _name="fade"/>
  </_listAnimation>
  <BoxPanel _name="Root" _spacing="8">
    <TextWidget _name="Title" _text="Hello"/>
    <TextWidget _name="Value" _text="{bind:_health}"/>
  </BoxPanel>
</UIDocument>)";
} // namespace

/** @brief [UIDocumentWriterTest] 쓰기: 다시 읽으면 같다. 기본값은 적지 않고, 바인딩 식은 그 자리에 식 그대로 돌아간다 */
SW_TEST_CASE( UIDocumentWriterTest, WriteThenReadIsTheSame )
{
    UIDocumentAsset asset;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( kDocumentXML, "engine/ui/test.ui.xml", AssetComposeContext::forDocument(), asset ).has_value() );
    UIDocumentCacheSubsystem cache;
    vector<UIBindingDef>     listBinding;
    unique_ptr<Widget>       root = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( root != nullptr );

    const string text = UIDocumentWriter::write( asset._screenDesc, asset._listStyleSheet, *root, listBinding, asset._listAnimation, AssetFieldWrite::OmitDefaults );
    SW_EXPECT_TRUE( text.find( "{bind:_health}" ) != string::npos );
    SW_EXPECT_TRUE( text.find( "_bShowCursor" ) == string::npos ); // 기본값이다

    UIDocumentAsset reread;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( text, "engine/ui/test.ui.xml", AssetComposeContext::forDocument(), reread ).has_value() );
    SW_EXPECT_TRUE( reread._screenDesc._bPausesGame );
    SW_REQUIRE_EQUAL( size_t( 1 ), reread._listStyleSheet.size() );
    SW_EXPECT_EQUAL( string( "engine/ui/a.uss.xml" ), reread._listStyleSheet[0] );
    SW_REQUIRE_EQUAL( size_t( 1 ), reread._listAnimation.size() );
    SW_REQUIRE_EQUAL( size_t( 3 ), reread._listNode.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), reread._listNode[2]._listBinding.size() );
    SW_EXPECT_EQUAL( string( "{bind:_health}" ), reread._listNode[2]._listBinding[0]._expression );

    vector<UIBindingDef> listSecond;
    unique_ptr<Widget>   secondRoot = reread.instantiate( cache, AssetTagSet{}, listSecond, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( secondRoot != nullptr );
    SW_EXPECT_EQUAL( text, UIDocumentWriter::write( reread._screenDesc, reread._listStyleSheet, *secondRoot, listSecond, reread._listAnimation, AssetFieldWrite::OmitDefaults ) );
}

SW_TEST_FILE_END()
