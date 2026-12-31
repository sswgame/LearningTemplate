// UIDocumentTest — UI 문서: 읽기 오류(경로 · 줄을 담는다), 위젯 만들기 · 이름 · 바인딩 분리, 조각(이름 감싸기 · 자기 참조)(nogpu). 쓰기는 DevTools 의 UIDocumentWriterTest 가 본다.
#include "pch.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetComposition.h"
#include "Engine/Data/Serialization/Compose/AssetTags.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/UI/Animation/UIAnimatedProperty.h"
#include "Engine/UI/Binding/UIBindingManager.h"
#include "Engine/UI/Binding/UIBindingValue.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Document/UIDocumentCacheSubsystem.h"
#include "Engine/UI/Layout/UILayoutPass.h"
#include "Engine/UI/Screen/UIModelScreen.h"
#include "Engine/UI/Screen/UIScreen.h"
#include "Engine/UI/Screen/UIScreenDocuments.h"
#include "Engine/UI/Style/UIStylePass.h"
#include "Engine/UI/Style/UIStyleResolver.h"
#include "Engine/UI/Style/UIThemeSubsystem.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/UISubsystem.h"
#include "Engine/UI/WidgetTree/PanelWidget.h"
#include "Engine/UI/WidgetTree/WidgetTree.h"
#include "Engine/UI/Widget/CheckBoxWidget.h"
#include "Engine/UI/Widget/ComboBoxWidget.h"
#include "Engine/UI/Widget/ImageWidget.h"
#include "Engine/UI/Widget/ListViewWidget.h"
#include "Engine/UI/Widget/RotatorWidget.h"
#include "Engine/UI/Widget/SliderWidget.h"
#include "Engine/UI/Widget/TextInputWidget.h"
#include "Engine/UI/Widget/TextWidget.h"

#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"
#include "Framework/ThreadTestAccess.h"
#include "Unit/Engine/Data/Serialization/Compose/ScopedAssetTags.h"
#include "Unit/Engine/Platform/Input/InputSubsystemTestAccess.h"
#include "Unit/Engine/Platform/Input/InputTestUtil.h"
#include "Unit/Engine/UI/Document/UIDocumentCacheSubsystemTestAccess.h"
#include "Unit/Engine/UI/Screen/UIScreenTestAccess.h"
#include "Unit/Engine/UI/UISubsystemTestAccess.h"
#include "Unit/Engine/UI/Widget/TextWidgetTestAccess.h"
#include "Unit/Engine/UI/WidgetTree/WidgetTestAccess.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"
#include "Unit/Foundation/Reflection/ReflectedMethod.h"

SW_TEST_FILE_BEGIN( TestUIDocumentAsset )

using namespace sw;

namespace
{
    /** @struct ChoiceButtonWidgetTestAccess @brief `ChoiceButtonWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct ChoiceButtonWidgetTestAccess
    {
        static constexpr const utf8* kGetSelectedIndex = "getSelectedIndex";

        static uint32 getSelectedIndex( const ChoiceButtonWidget& self ) { return test::ReflectedMethod<uint32()>::call( self, kGetSelectedIndex ); }
    };

    /** @struct TextInputWidgetTestAccess @brief `TextInputWidget` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct TextInputWidgetTestAccess
    {
        static constexpr const utf8* kCaretByteField = "_caretByte";
        static constexpr const utf8* kSetCaretByte = "setCaretByte";

        static uint32 getCaretByte( const TextInputWidget& self ) { return test::ReflectedFieldRead::read<uint32>( self, kCaretByteField ); }
        static void   setCaretByte( TextInputWidget& self, uint32 byte, bool bExtendSelection = false ) { test::ReflectedMethod<void( uint32, bool )>::call( self, kSetCaretByte, byte, bExtendSelection ); }
    };

    /** @struct UIBindingManagerTestAccess @brief `UIBindingManager` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UIBindingManagerTestAccess
    {
        static constexpr const utf8* kListErrorField = "_listError";

        static const vector<string>& getErrors( const UIBindingManager& self ) { return test::ReflectedFieldRead::readReference<vector<string>>( self, kListErrorField ); }
    };

    /** @struct UITextAssetCacheTestAccess @brief `UITextAssetCache` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct UITextAssetCacheTestAccess
    {
        static constexpr const utf8* kParseCountField = "_parseCount";

        static const DevCounter& getParseCount( const UITextAssetCache& self ) { return test::ReflectedFieldRead::readReference<DevCounter>( self, kParseCountField ); }
    };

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

    /** @brief 실패한 결과의 글(`문장: 대상`)입니다. 성공이면 빈 글입니다. */
    template <typename T>
    string describeFailure( const expected<T>& result )
    {
        if ( result.has_value() )
            return string();
        StringBuilder<constant::buffer::kMax256> text;
        text.appendFormat( "%#", result.error() );
        return text.toString();
    }

    /** @brief 문서 @p pXML 이 @p pExpected 를 담은 오류로 거절되는지 봅니다. */
    void expectRefused( const utf8* pXML, const utf8* pExpected )
    {
        UIDocumentAsset asset;
        const string    error = describeFailure( UIDocumentAsset::parse( pXML, "engine/ui/test.ui.xml", AssetComposer::forDocument(), asset ) );
        SW_EXPECT_FALSE( error.empty() );
        SW_EXPECT_TRUE( error.find( pExpected ) != string::npos );
    }

    string makeDocument( const utf8* pBody )
    {
        StringBuilder<constant::buffer::kMax1024> document;
        document.appendFormat( "<UIDocument _schemaVersion=\"0\">%#</UIDocument>", pBody );
        return document.toString();
    }

    /** @brief 세로 상자 안의 위젯들 @p pWidgets 를 문서로 읽어 트리에 붙인 것입니다. */
    struct UIDocumentWidgets
    {
        WidgetTree _tree;

        explicit UIDocumentWidgets( const utf8* pWidgets )
            : _tree{}
        {
            StringBuilder<constant::buffer::kMax1024> body;
            body.appendFormat( "<BoxPanel>%#</BoxPanel>", pWidgets );
            UIDocumentAsset asset;
            SW_EXPECT_TRUE( UIDocumentAsset::parse( makeDocument( body.c_str() ), "engine/ui/test.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
            UIDocumentCacheSubsystem cache;
            vector<UIBindingDef>     listBinding;
            unique_ptr<Widget>       root = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
            SW_EXPECT_NOT_NULL( root.get() );
            if ( root != nullptr )
                _tree.setRoot( std::move( root ) );
        }

        template <typename T>
        T* find( const utf8* pName )
        {
            return _tree.findWidget<T>( hashed_string( pName ) );
        }
    };
} // namespace

/** @brief [UIDocumentTest] 읽기: 위젯 중첩이 깊이 상한을 넘으면 재귀로 스택을 다 쓰기 전에 읽기 오류다 */
SW_TEST_CASE( UIDocumentTest, RefusesTooDeepNesting )
{
    constexpr uint32 kDepth = 200;
    string           xml    = "<UIDocument _schemaVersion=\"0\">";
    for ( uint32 index = 0; index < kDepth; ++index )
    {
        xml += "<BoxPanel>";
    }
    for ( uint32 index = 0; index < kDepth; ++index )
    {
        xml += "</BoxPanel>";
    }
    xml += "</UIDocument>";
    expectRefused( xml.c_str(), "nested deeper than" );
}

/** @brief [UIDocumentTest] 읽기: 문서 바이트 상한(4 MiB)을 넘는 글은 XML 을 파싱하기 전에 거절한다 */
SW_TEST_CASE( UIDocumentTest, RefusesOversizedDocument )
{
    string xml = makeDocument( "<BoxPanel/>" );
    xml.append( ( size_t{ 4 } << 20 ) + 1, ' ' );
    expectRefused( xml.c_str(), "document byte limit" );
}

/** @brief [UIDocumentTest] 읽기: 화면 서술 · 스타일 시트 · 애니메이션 · 노드 트리가 담기고 바인딩 식은 값이 아니라 따로 분리된다 */
SW_TEST_CASE( UIDocumentTest, ParsesEverything )
{
    UIDocumentAsset asset;
    string          error;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( kDocumentXML, "engine/ui/test.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
    SW_EXPECT_TRUE( asset._screenDesc._bPausesGame );
    SW_REQUIRE_EQUAL( size_t( 1 ), asset._listStyleSheet.size() );
    SW_EXPECT_EQUAL( string( "engine/ui/a.uss.xml" ), asset._listStyleSheet[0] );
    SW_REQUIRE_EQUAL( size_t( 1 ), asset._listAnimation.size() );
    SW_EXPECT_TRUE( asset._listAnimation[0]._name == hashed_string( "fade" ) );
    SW_REQUIRE_EQUAL( size_t( 3 ), asset._listNode.size() );
    SW_EXPECT_EQUAL( size_t( 2 ), asset._listNode[0]._listChildIndex.size() );
    SW_REQUIRE_EQUAL( size_t( 1 ), asset._listNode[2]._listBinding.size() );
    SW_EXPECT_EQUAL( string( "_text" ), asset._listNode[2]._listBinding[0]._propertyPath );
    SW_EXPECT_EQUAL( uint32( 9 ), asset._listNode[2]._sourceLine );
}

/** @brief [UIDocumentTest] 문서에 적은 항목 · 고른 인덱스가 콤보 · 넘김 상자의 보이는 글이 되고, 항목 밖의 인덱스는 세터처럼 없음이 된다 */
SW_TEST_CASE( UIDocumentTest, SelectedOptionShowsItsText )
{
    UIDocumentWidgets     document( "<ComboBoxWidget _name=\"Combo\" _selectedIndex=\"1\"><_listChoice><item>Low</item><item>High</item></_listChoice></ComboBoxWidget>"
                                        "<RotatorWidget _name=\"Rotator\" _selectedIndex=\"0\"><_listChoice><item>Near</item><item>Far</item></_listChoice></RotatorWidget>"
                                        "<ComboBoxWidget _name=\"OutOfRange\" _selectedIndex=\"5\"><_listChoice><item>Low</item></_listChoice></ComboBoxWidget>" );
    const ComboBoxWidget* pCombo      = document.find<ComboBoxWidget>( "Combo" );
    const RotatorWidget*  pRotator    = document.find<RotatorWidget>( "Rotator" );
    const ComboBoxWidget* pOutOfRange = document.find<ComboBoxWidget>( "OutOfRange" );
    SW_REQUIRE_TRUE( pCombo != nullptr && pRotator != nullptr && pOutOfRange != nullptr );
    const TextWidget* pComboLabel   = TypeCastUtil::castTo<TextWidget>( pCombo->getChild( 0 ) );
    const TextWidget* pRotatorLabel = TypeCastUtil::castTo<TextWidget>( pRotator->getChild( 0 ) );
    SW_REQUIRE_TRUE( pComboLabel != nullptr && pRotatorLabel != nullptr );
    SW_EXPECT_EQUAL( string( "High" ), pComboLabel->getText() );
    SW_EXPECT_EQUAL( string( "Near" ), pRotatorLabel->getText() );
    SW_EXPECT_EQUAL( constant::InvalidIndex::kUint32, ChoiceButtonWidgetTestAccess::getSelectedIndex( *pOutOfRange ) );
}

/** @brief [UIDocumentTest] 문서에 적은 슬라이더 값은 세터와 같은 범위로 제한되고, 칸이 선언한 범위 밖의 값(음수 걸음 · 1 넘는 진행 비율 · 불투명도 · 0 줄 높이)은 읽기가 거절한다 */
SW_TEST_CASE( UIDocumentTest, WrittenValuesAreLimitedLikeTheSetters )
{
    // 칸의 `Min` · `Max` 가 막는 값(`_step` · `_percent` · `_opacity` · `_rowHeight`)은 읽기에서 거절한다(Serialization.ValueOutOfRange) — 세터처럼 제한되는 것은 범위가 칸 사이에 걸린 값뿐이다.
    UIDocumentWidgets   document( "<SliderWidget _name=\"Slider\" _minValue=\"0\" _maxValue=\"10\" _value=\"25\" />"
                                    "<SliderWidget _name=\"Inverted\" _minValue=\"5\" _maxValue=\"1\" _value=\"3\" />" );
    const SliderWidget* pSlider   = document.find<SliderWidget>( "Slider" );
    const SliderWidget* pInverted = document.find<SliderWidget>( "Inverted" );
    SW_REQUIRE_TRUE( pSlider != nullptr && pInverted != nullptr );
    SW_EXPECT_EQUAL( 10.0f, pSlider->getValue() );
    SW_EXPECT_EQUAL( 5.0f, pInverted->getValue() );

    SW_EXPECT_LOG( "Serialization.ValueOutOfRange" );
    for ( const char* pWidget : { "<BoxPanel><SliderWidget _name=\"Slider\" _step=\"-1\" /></BoxPanel>", "<BoxPanel><ProgressBarWidget _name=\"Progress\" _percent=\"1.5\" /></BoxPanel>", "<BoxPanel><ProgressBarWidget _name=\"Progress\" _opacity=\"2\" /></BoxPanel>", "<BoxPanel><ListViewWidget _name=\"List\" _rowHeight=\"0\" /></BoxPanel>" } )
    {
        UIDocumentAsset outOfRange;
        SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( pWidget ), "engine/ui/test.ui.xml", AssetComposer::forDocument(), outOfRange ).has_value() );
        UIDocumentCacheSubsystem cache;
        vector<UIBindingDef>     listBinding;
        SW_EXPECT_TRUE( outOfRange.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr ) == nullptr );
    }
}

/** @brief [UIDocumentTest] 문서에 적은 글 입력 칸은 글이 있으면 글(커서는 글 끝), 없으면 힌트를 보인다 */
SW_TEST_CASE( UIDocumentTest, TextInputShowsItsTextOrHint )
{
    UIDocumentWidgets      document( "<TextInputWidget _name=\"Empty\" _hintText=\"Player name\" />"
                                          "<TextInputWidget _name=\"Filled\" _hintText=\"Player name\" _text=\"Ann\" />" );
    const TextInputWidget* pEmpty  = document.find<TextInputWidget>( "Empty" );
    TextInputWidget*       pFilled = document.find<TextInputWidget>( "Filled" );
    SW_REQUIRE_TRUE( pEmpty != nullptr && pFilled != nullptr );
    const TextWidget* pEmptyText  = TypeCastUtil::castTo<TextWidget>( pEmpty->getChild( 0 ) );
    const TextWidget* pFilledText = TypeCastUtil::castTo<TextWidget>( pFilled->getChild( 0 ) );
    SW_REQUIRE_TRUE( pEmptyText != nullptr && pFilledText != nullptr );
    SW_EXPECT_EQUAL( string( "Player name" ), pEmptyText->getText() );
    SW_EXPECT_EQUAL( string( "Ann" ), pFilledText->getText() );
    SW_EXPECT_FALSE( TextWidgetTestAccess::isLocalized( *pFilledText ) );
    SW_EXPECT_EQUAL( 3u, TextInputWidgetTestAccess::getCaretByte( *pFilled ) );

    // 글이 있는 칸에 다른 글이 쓰이면 커서는 자리를 지키고 글 안으로만 물린다.
    const PropertyInfo* pTextProperty = TextInputWidget::StaticType()->findProperty( hashed_string( "_text" ) );
    SW_REQUIRE_NOT_NULL( pTextProperty );
    TextInputWidgetTestAccess::setCaretByte( *pFilled, 2, false );
    pFilled->notifyPropertyWritten( *pTextProperty );
    SW_EXPECT_EQUAL( 2u, TextInputWidgetTestAccess::getCaretByte( *pFilled ) );
}

/** @brief [UIDocumentTest] 필드 하나를 쓴 뒤의 알림이 파생 상태와 무효화를 함께 한다 — 체크는 스타일(:checked)까지 다시 맞춘다 */
SW_TEST_CASE( UIDocumentTest, WritingOnePropertySynchronizesAndInvalidates )
{
    UIDocumentWidgets document( "<CheckBoxWidget _name=\"Check\" />" );
    CheckBoxWidget*   pCheck = document.find<CheckBoxWidget>( "Check" );
    SW_REQUIRE_NOT_NULL( pCheck );
    const PropertyInfo* pChecked = CheckBoxWidget::StaticType()->findProperty( hashed_string( "_bChecked" ) );
    SW_REQUIRE_NOT_NULL( pChecked );
    UILayoutContext context{};
    context._viewportSize = float2{ 100.0f, 100.0f };
    UIStyleResolver styleResolver;
    (void)UIStylePass::update( document._tree, styleResolver, false );
    (void)UILayoutPass::update( document._tree, context );
    SW_REQUIRE_TRUE( EnumUtil::hasAnyFlag( WidgetTestAccess::getDirtyFlags( *pCheck ), WidgetDirty::Style ) == false );
    pCheck->notifyPropertyWritten( *pChecked );
    SW_EXPECT_TRUE( EnumUtil::hasAnyFlag( WidgetTestAccess::getDirtyFlags( *pCheck ), WidgetDirty::Style ) );
}

/** @brief [UIDocumentTest] 편집기가 리플렉션으로 이름을 쓴 뒤의 알림은 이름 표를 옮긴다 — 옛 이름으로는 찾히지 않는다 */
SW_TEST_CASE( UIDocumentTest, WritingTheNameMovesItInTheTree )
{
    UIDocumentWidgets   document( "<TextWidget _name=\"Old\" />" );
    TextWidget*         pText = document.find<TextWidget>( "Old" );
    const PropertyInfo* pName = TextWidget::StaticType()->findProperty( hashed_string( "_name" ) );
    SW_REQUIRE_TRUE( pText != nullptr && pName != nullptr );
    *pName->getValuePointer<hashed_string>( pText ) = hashed_string( "New" );
    pText->notifyPropertyWritten( *pName );
    SW_EXPECT_NULL( document.find<TextWidget>( "Old" ) );
    SW_EXPECT_TRUE( document.find<TextWidget>( "New" ) == pText );
}

/** @brief [UIDocumentTest] 위젯의 이름은 바인딩 · 애니메이션 대상이 아니다 — 다른 칸은 된다 */
SW_TEST_CASE( UIDocumentTest, NameIsNotABindingTarget )
{
    UIPropertyPath     path{};
    UIAnimatedProperty animated{};
    SW_EXPECT_TRUE( UIBindingValue::resolveWidgetTarget( *TextWidget::StaticType(), "_text", path ).has_value() );
    const expected<void> bound = UIBindingValue::resolveWidgetTarget( *TextWidget::StaticType(), "_name", path );
    SW_REQUIRE_TRUE( bound.has_value() == false );
    SW_EXPECT_TRUE( bound.error().type() == Error::Type::Unsupported );
    SW_EXPECT_FALSE( path.isValid() );
    SW_EXPECT_TRUE( UIAnimatedProperty::resolve( *TextWidget::StaticType(), "_opacity", animated ).has_value() );
    SW_EXPECT_FALSE( UIAnimatedProperty::resolve( *TextWidget::StaticType(), "_name", animated ).has_value() );
}

/** @brief [UIDocumentTest] 힌트는 기본이 현지화 키이고, 끄면 글 그대로다 */
SW_TEST_CASE( UIDocumentTest, HintFollowsItsLocalizedSwitch )
{
    UIDocumentWidgets      document( "<TextInputWidget _name=\"Key\" _hintText=\"Player name\" /><TextInputWidget _name=\"Plain\" _hintText=\"Player name\" _bLocalized=\"false\" />" );
    const TextInputWidget* pKey   = document.find<TextInputWidget>( "Key" );
    const TextInputWidget* pPlain = document.find<TextInputWidget>( "Plain" );
    SW_REQUIRE_TRUE( pKey != nullptr && pPlain != nullptr );
    SW_EXPECT_TRUE( TextWidgetTestAccess::isLocalized( *TypeCastUtil::castTo<TextWidget>( pKey->getChild( 0 ) ) ) );
    SW_EXPECT_FALSE( TextWidgetTestAccess::isLocalized( *TypeCastUtil::castTo<TextWidget>( pPlain->getChild( 0 ) ) ) );
}

/** @brief [UIDocumentTest] 뷰모델 글 칸에 묶은 글 위젯은 문서가 현지화를 꺼도 풀고(메시지의 구분 문자를 그리지 않는다), 묶지 않은 위젯은 문서대로다 */
SW_TEST_CASE( UIDocumentTest, ViewModelTextIsAlwaysResolved )
{
    UIDocumentAsset asset;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( "<BoxPanel><TextWidget _name=\"Bound\" _text=\"{bind:_status}\" _bLocalized=\"false\"/><TextWidget _name=\"Plain\" _text=\"Name\" _bLocalized=\"false\"/></BoxPanel>" ),
                                             "engine/ui/test.ui.xml", AssetComposer::forDocument(), asset )
                         .has_value() );
    UIDocumentCacheSubsystem cache;
    vector<UIBindingDef>     listBinding;
    unique_ptr<Widget>       root = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( root != nullptr );

    UIStatusViewModel model;
    UIScreen          screen( asset._screenDesc, std::move( root ) );
    for ( const UIBindingDef& binding : listBinding )
    {
        UIScreenTestAccess::addBinding( screen, binding );
    }
    screen.setViewModel( &model );
    model.setStatus( LocalizedMessage( "Test.Status" ).addInteger( "count", 3 ).str() );
    screen.getBindingManager().update( screen.getBindings(), UIBindingManager::Context{} );

    const TextWidget* pBound = screen.getTree().findWidget<TextWidget>( hashed_string( "Bound" ) );
    const TextWidget* pPlain = screen.getTree().findWidget<TextWidget>( hashed_string( "Plain" ) );
    SW_REQUIRE_TRUE( pBound != nullptr && pPlain != nullptr );
    SW_EXPECT_TRUE( UIBindingManagerTestAccess::getErrors( screen.getBindingManager() ).empty() );
    SW_EXPECT_TRUE( LocalizedMessage::isMessage( pBound->getText() ) );
    SW_EXPECT_TRUE( TextWidgetTestAccess::isLocalized( *pBound ) );
    SW_EXPECT_FALSE( TextWidgetTestAccess::isLocalized( *pPlain ) );
    screen.setViewModel( nullptr );
}

/** @brief [UIDocumentTest] 거절: 문법 · 루트 · 버전 · 모르는 요소와 속성 · 패널 아닌 부모 · 루트 위젯 수 · 빈 목록 항목 · 겹친 애니메이션 이름 */
SW_TEST_CASE( UIDocumentTest, RefusesBadDocuments )
{
    expectRefused( "<Other/>", "root element" );
    expectRefused( "<UIDocument><BoxPanel/></UIDocument>", "needs _schemaVersion" );
    expectRefused( "<UIDocument _schemaVersion=\"99\"><BoxPanel/></UIDocument>", "not supported" );
    expectRefused( "<UIDocument _schemaVersion=\"0\" odd=\"1\"><BoxPanel/></UIDocument>", "unknown attribute" );
    expectRefused( makeDocument( "" ).c_str(), "no root widget" );
    expectRefused( makeDocument( "<BoxPanel/><BoxPanel/>" ).c_str(), "<UIDocument> has <BoxPanel> more than once" );
    expectRefused( makeDocument( "<BoxPanel/><TextWidget/>" ).c_str(), "<UIDocument> has both <BoxPanel> and <TextWidget> where only one is allowed" );
    expectRefused( makeDocument( "<UIScreenDef/><UIScreenDef/><BoxPanel/>" ).c_str(), "<UIDocument> has <UIScreenDef> more than once" );
    expectRefused( makeDocument( "<NotAWidget/><BoxPanel/>" ).c_str(), "<UIDocument> has unknown element <NotAWidget>" );
    expectRefused( makeDocument( "<BoxPanel odd=\"1\"/>" ).c_str(), "unknown attribute 'odd'" );
    expectRefused( makeDocument( "<BoxPanel><odd/></BoxPanel>" ).c_str(), "unknown element <odd>" );
    expectRefused( makeDocument( "<TextWidget><TextWidget/></TextWidget>" ).c_str(), "not a panel" );
    expectRefused( makeDocument( "<_listStyleSheet><odd/></_listStyleSheet><BoxPanel/>" ).c_str(), "<_listStyleSheet> has unknown element <odd>" );
    expectRefused( makeDocument( "<_listStyleSheet><item/></_listStyleSheet><BoxPanel/>" ).c_str(), "empty item" );
    expectRefused( makeDocument( "<_listAnimation><UIAnimation/></_listAnimation><BoxPanel/>" ).c_str(), "without _name" );
    expectRefused( makeDocument( "<_listAnimation><UIAnimation _name=\"a\"/><UIAnimation _name=\"a\"/></_listAnimation><BoxPanel/>" ).c_str(), "two animations" );
    expectRefused( makeDocument( "<UserWidget/>" ).c_str(), "needs a _document path" );
    expectRefused( makeDocument( "<UserWidget _document=\"x.ui.xml\"><TextWidget/></UserWidget>" ).c_str(), "cannot have child widgets" );
}

/** @brief [UIDocumentTest] 오류에는 경로와 줄이 있다 */
SW_TEST_CASE( UIDocumentTest, ErrorsCarryPathAndLine )
{
    UIDocumentAsset asset;
    string          error;
    error = describeFailure( UIDocumentAsset::parse( "<UIDocument _schemaVersion=\"0\">\n<BoxPanel>\n<odd/>\n</BoxPanel>\n</UIDocument>", "engine/ui/lines.ui.xml", AssetComposer::forDocument(), asset ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "engine/ui/lines.ui.xml:3:" ) != string::npos );

    // 루트 표가 알리는 모르는 원소 · 둘째 루트 위젯도 그 원소의 줄이다.
    error = describeFailure( UIDocumentAsset::parse( "<UIDocument _schemaVersion=\"0\">\n<BoxPanel/>\n<Odd/>\n<TextWidget/>\n</UIDocument>", "engine/ui/lines.ui.xml", AssetComposer::forDocument(), asset ) );
    SW_EXPECT_TRUE( error.find( "engine/ui/lines.ui.xml:3: <UIDocument> has unknown element <Odd>" ) != string::npos );
    SW_EXPECT_TRUE( error.find( "engine/ui/lines.ui.xml:4: <UIDocument> has both <BoxPanel> and <TextWidget>" ) != string::npos );
}

/** @brief [UIDocumentTest] 만들기: 타입 · 이름 · 값이 들어가고, 바인딩은 만든 위젯 번호와 함께 나온다. 같은 문서로 몇 번이든 만든다 */
SW_TEST_CASE( UIDocumentTest, InstantiatesWidgets )
{
    UIDocumentAsset asset;
    string          error;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( kDocumentXML, "engine/ui/test.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
    UIDocumentCacheSubsystem cache;

    vector<UIBindingDef> listBinding;
    unique_ptr<Widget>   root = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( root != nullptr );
    SW_EXPECT_TRUE( root->getName() == hashed_string( "Root" ) );
    SW_REQUIRE_EQUAL( size_t( 2 ), root->getChildren().size() );
    const TextWidget* pTitle = TypeCastUtil::castTo<const TextWidget>( root->getChildren()[0].get() );
    SW_REQUIRE_TRUE( pTitle != nullptr );
    SW_EXPECT_EQUAL( string( "Hello" ), pTitle->getText() );
    SW_REQUIRE_EQUAL( size_t( 1 ), listBinding.size() );
    SW_EXPECT_TRUE( root->getChildren()[1]->getID() == listBinding[0]._widget );

    unique_ptr<Widget> second = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( second != nullptr );
    SW_EXPECT_EQUAL( size_t( 2 ), listBinding.size() );
    SW_EXPECT_FALSE( listBinding[0]._widget == listBinding[1]._widget );
}

/** @brief [UIDocumentTest] 이미지 위젯은 렌더 텍스처(`rendertarget/…` — 캡처 카메라의 그림)를 가리킬 수 있다. 예전에는 텍스처 종류가 파일 접미사만 받아 문서가 서지 않았다 */
SW_TEST_CASE( UIDocumentTest, ImageTakesARenderTexture )
{
    UIDocumentAsset asset;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( "<ImageWidget _name=\"Picture\" _imagePath=\"rendertarget/minimap\"/>" ), "engine/ui/picture.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
    UIDocumentCacheSubsystem cache;
    vector<UIBindingDef>     listBinding;
    const unique_ptr<Widget> root = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( root != nullptr );
    const ImageWidget* pImage = TypeCastUtil::castTo<const ImageWidget>( root.get() );
    SW_REQUIRE_TRUE( pImage != nullptr );
    SW_EXPECT_EQUAL( string( "rendertarget/minimap" ), test::ReflectedFieldRead::readReference<AssetRef<Texture2D>>( *pImage, "_imagePath" ).path() ); // `PROPERTY` 칸
}

/** @brief [UIDocumentTest] 값을 읽지 못하면 위젯을 만들지 않고 줄을 알린다. 그때 앞서 모은 바인딩은 되돌린다 */
SW_TEST_CASE( UIDocumentTest, BadValueFailsInstantiate )
{
    UIDocumentAsset asset;
    string          error;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( "<BoxPanel _name=\"Root\"><TextWidget _text=\"{bind:_a}\"/><BoxPanel _spacing=\"abc\"/></BoxPanel>" ), "engine/ui/bad.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
    UIDocumentCacheSubsystem cache;
    vector<UIBindingDef>     listBinding;
    listBinding.push_back( UIBindingDef{} );
    error = describeFailure( asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "engine/ui/bad.ui.xml" ) != string::npos );
    SW_EXPECT_EQUAL( size_t( 1 ), listBinding.size() );
}

/** @brief [UIDocumentTest] 변형: 문서의 `_when` 은 읽을 때 풀린다. 바꿔 끼운 태그(에디터 미리보기의 기기 견본)로 읽은 변형은 엔진 판과 따로 들고, 엔진 태그는 그대로다 */
SW_TEST_CASE( UIDocumentTest, TagOverrideVariantsAreCachedApart )
{
    UIDocumentCacheSubsystem cache;
    constexpr const utf8*    kPath = "engine/ui/adaptive.ui.xml";
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, kPath, makeDocument( "<TextWidget _name=\"Title\" _text=\"Wide\"><_when _if=\"screen.compact\" _text=\"Narrow\"/></TextWidget>" ) );
    AssetTagSet tagOverride;
    tagOverride.add( "screen.compact" );
    AssetTagSet engineTags = engine::EngineScopeUtil::getSubsystem<AssetTags>().capture();
    engineTags.removeAxis( "screen" );
    const test::ScopedAssetTags scope{ engineTags }; // 엔진 판은 screen 축이 없다 — compact 가 아니다

    const auto readParseCount = [&cache]() // `PROPERTY( NoSave )` 개발 구성 칸
    { return UITextAssetCacheTestAccess::getParseCount( test::ReflectedFieldRead::readReference<UITextAssetCache>( cache, "_documents" ) ).get(); };
    const uint64                                      parseCount = readParseCount();
    const expected<shared_ptr<const UIDocumentAsset>> engineDoc  = cache.loadDocument( kPath );
    const expected<shared_ptr<const UIDocumentAsset>> variantDoc = cache.loadDocument( kPath, tagOverride );
    SW_REQUIRE_TRUE( engineDoc.has_value() );
    SW_REQUIRE_TRUE( variantDoc.has_value() );
    SW_EXPECT_FALSE( engineDoc->get() == variantDoc->get() );
    SW_EXPECT_TRUE( cache.loadDocument( kPath, tagOverride )->get() == variantDoc->get() );
    SW_EXPECT_EQUAL( parseCount + 2u, readParseCount() );
    SW_EXPECT_TRUE( engine::EngineScopeUtil::getSubsystem<AssetTags>().capture() == engineTags );

    vector<UIBindingDef>     listBinding;
    const unique_ptr<Widget> wide   = ( **engineDoc ).instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    const unique_ptr<Widget> narrow = ( **variantDoc ).instantiate( cache, tagOverride, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( wide != nullptr && narrow != nullptr );
    SW_EXPECT_EQUAL( string( "Wide" ), TypeCastUtil::castTo<const TextWidget>( wide.get() )->getText() );
    SW_EXPECT_EQUAL( string( "Narrow" ), TypeCastUtil::castTo<const TextWidget>( narrow.get() )->getText() );
}

/** @brief [UIDocumentTest] 여러 스레드가 같은 문서를 함께 읽어도 모두 표에 든 한 객체를 받는다(에디터 미리보기가 워커에서 미리 읽는 동안 게임 스레드도 읽는다) */
SW_TEST_CASE( UIDocumentTest, ConcurrentLoadsShareOneDocument )
{
    constexpr const utf8*    kPath = "engine/ui/shared.ui.xml";
    UIDocumentCacheSubsystem cache;
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, kPath, makeDocument( "<TextWidget _name=\"Title\" _text=\"Shared\"/>" ) );
    array<shared_ptr<const UIDocumentAsset>, 4> arrDocument{};
    {
        vector<thread> listThread;
        for ( shared_ptr<const UIDocumentAsset>& document : arrDocument )
        {
            listThread.emplace_back( ThreadTestAccess::getKey(), "TestWorker", [&cache, &document]()
            { document = cache.loadDocument( kPath ).value_or( nullptr ); } );
        }
    } // 소멸이 끝을 기다린다
    for ( const shared_ptr<const UIDocumentAsset>& document : arrDocument )
    {
        SW_REQUIRE_TRUE( document != nullptr );
        SW_EXPECT_TRUE( document.get() == arrDocument[0].get() );
    }
}

/** @brief [UIDocumentTest] 화면을 처음부터 태그 변형으로 지으면 엔진 판을 읽지 않고, 같은 태그를 다시 걸어도 새로 짓지 않는다. 예전 미리보기는 엔진 판을 지었다가 버렸다 */
SW_TEST_CASE( UIDocumentTest, ScreenIsBuiltOnceForItsTagOverride )
{
    constexpr const utf8*       kPath = "engine/ui/adaptive.ui.xml";
    const test::ScopedAssetTags tagScope{ AssetTagSet{} };
    AssetTagSet                 tagOverride;
    tagOverride.add( "screen.compact" );
    UIDocumentCacheSubsystem cache;
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, kPath, makeDocument( "<TextWidget _name=\"Title\" _text=\"Wide\"><_when _if=\"screen.compact\" _text=\"Narrow\"/></TextWidget>" ) );
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        UIScreenDocuments& documents = uiSystem.getScreenDocuments();
        documents.unbind(); // 엔진 캐시에 테스트 문서를 남기지 않게 제 캐시로 바꾼다
        documents.bind( cache, engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>(), engine::EngineScopeUtil::getSubsystem<UIThemeSubsystem>() );

        const DevCounter&          parseCounter = UITextAssetCacheTestAccess::getParseCount( test::ReflectedFieldRead::readReference<UITextAssetCache>( cache, "_documents" ) );
        const uint64               parseCount   = parseCounter.get();
        const unique_ptr<UIScreen> screen       = documents.createScreen<UIScreen>( kPath, tagOverride );
        SW_REQUIRE_TRUE( screen != nullptr );
        SW_EXPECT_EQUAL( parseCount + 1u, parseCounter.get() );
        const TextWidget* pTitle = screen->getTree().findWidget<TextWidget>( hashed_string( "Title" ) );
        SW_REQUIRE_TRUE( pTitle != nullptr );
        SW_EXPECT_EQUAL( string( "Narrow" ), pTitle->getText() );
        SW_EXPECT_FALSE( documents.setAssetTagOverride( *screen, tagOverride ) );
        SW_EXPECT_TRUE( screen->getTree().findWidget<TextWidget>( hashed_string( "Title" ) ) == pTitle );
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/**
 * @brief [UIDocumentTest] 화면을 조각으로 지으면 조각 하나가 위젯 하나이고 결과는 한 번에 지은 것과 같다. 짓다 버리면 처음부터 다시 짓고, 지을 수 없는 문서와 내려간 UI 는 결과 없이 끝난다
 * @details 결함: HUD 문서를 한 번에 지어 플레이 시작의 한 프레임에 2 ms 를 넘겼다. 시간은 기계마다 달라 조각 수를 본다. 변이: 한 조각이 트리를 다 만들면 조각 수가 줄어 진다.
 */
SW_TEST_CASE( UIDocumentTest, ScreenBuildMakesOneWidgetPerStep )
{
    constexpr const utf8*    kPath         = "engine/ui/sliced.ui.xml";
    constexpr const utf8*    kRecursive    = "engine/ui/self.ui.xml";
    constexpr uint32         kStepCount    = 5; // 문서 받기, 위젯 셋, 마무리
    constexpr uint32         kMaxStepCount = 100; // 나아가지 않는 결함이 테스트를 매달지 않게 하는 상한
    UIDocumentCacheSubsystem cache;
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, kPath, makeDocument( "<BoxPanel _name=\"Root\"><TextWidget _name=\"Title\" _text=\"Hello\"/><TextWidget _name=\"Value\" _text=\"{bind:_health}\"/></BoxPanel>" ) );
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, kRecursive, makeDocument( "<UserWidget _document=\"engine/ui/self.ui.xml\"/>" ) );
    const auto finish = []( UIScreenBuild& build )
    {
        uint32 stepCount = 1;
        while ( build.step() && stepCount < kMaxStepCount )
        {
            ++stepCount;
        }
        return stepCount;
    };
    InputSubsystem input;
    SW_REQUIRE_TRUE( InputSubsystemTestAccess::initialize( input, sw::test::InputTestUtil::makeSettings() ) );
    {
        UISubsystem uiSystem;
        SW_REQUIRE_TRUE( UISubsystemTestAccess::initialize( uiSystem, input, nullptr, AssetID{} ) );
        UIScreenDocuments& documents = uiSystem.getScreenDocuments();
        const auto         bindCache = [&documents, &cache]()
        { documents.bind( cache, engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>(), engine::EngineScopeUtil::getSubsystem<UIThemeSubsystem>() ); };
        documents.unbind(); // 엔진 캐시에 테스트 문서를 남기지 않게 제 캐시로 바꾼다
        bindCache();

        UIScreenBuild build{ documents, kPath, AssetTagSet{} };
        SW_EXPECT_EQUAL( kStepCount, finish( build ) );
        optional<UIScreenContent> content = build.takeContent();
        SW_REQUIRE_TRUE( content.has_value() );
        SW_EXPECT_EQUAL( size_t{ 1 }, content->_listBinding.size() );
        const unique_ptr<UIScreen> sliced = documents.createScreen<UIScreen>( std::move( *content ) );
        const unique_ptr<UIScreen> whole  = documents.createScreen<UIScreen>( kPath );
        SW_REQUIRE_TRUE( sliced != nullptr && whole != nullptr );
        for ( const UIScreen* const pScreen : { sliced.get(), whole.get() } )
        {
            const TextWidget* const pTitle = pScreen->getTree().findWidget<TextWidget>( hashed_string( "Title" ) );
            SW_REQUIRE_TRUE( pTitle != nullptr );
            SW_EXPECT_EQUAL( string( "Hello" ), pTitle->getText() );
            SW_EXPECT_TRUE( pScreen->getTree().findWidget<TextWidget>( hashed_string( "Value" ) ) != nullptr );
        }

        UIScreenBuild interrupted{ documents, kPath, AssetTagSet{} };
        SW_EXPECT_TRUE( interrupted.step() );
        SW_EXPECT_TRUE( interrupted.step() );
        documents.restartBuilds(); // 문서가 다시 읽혔거나 위젯 타입의 모듈이 내려간다
        SW_EXPECT_EQUAL( kStepCount, finish( interrupted ) );
        SW_EXPECT_TRUE( interrupted.takeContent().has_value() );

        SW_EXPECT_LOG( "UISubsystem.ScreenDocumentCannotBuilt" );
        UIScreenBuild refused{ documents, kRecursive, AssetTagSet{} };
        SW_EXPECT_EQUAL( 2u, finish( refused ) );
        SW_EXPECT_FALSE( refused.takeContent().has_value() );

        UIScreenBuild orphan{ documents, kPath, AssetTagSet{} };
        SW_EXPECT_TRUE( orphan.step() );
        documents.unbind(); // UI 가 먼저 내려간다
        SW_EXPECT_FALSE( orphan.step() );
        SW_EXPECT_FALSE( orphan.takeContent().has_value() );
        bindCache();
        UISubsystemTestAccess::shutdown( uiSystem );
    }
    InputSubsystemTestAccess::shutdown( input );
}

/** @brief [UIDocumentTest] 프리로드: 문서를 고정하면 조각 문서와 시트까지 읽어 둔다. 캐시마다 제 종류만 맡고, 기본 에셋 표의 문서 칸은 시작 때 읽는다 */
SW_TEST_CASE( UIDocumentTest, PinReadsFragmentsAndSheets )
{
    UIDocumentCacheSubsystem cache;
    UITextAssetCache&        documents = test::ReflectedFieldRead::edit<UITextAssetCache>( cache, "_documents" );
    UITextAssetCache&        sheets    = test::ReflectedFieldRead::edit<UITextAssetCache>( cache, "_styleSheets" );
    UIDocumentCacheSubsystemTestAccess::registerMemoryText( documents, "engine/ui/row.ui.xml", makeDocument( "<_listStyleSheet><item>engine/ui/row.uistyle.xml</item></_listStyleSheet><BoxPanel/>" ) );
    UIDocumentCacheSubsystemTestAccess::registerMemoryText( documents, "engine/ui/main.ui.xml", makeDocument( "<UserWidget _document=\"engine/ui/row.ui.xml\"/>" ) );
    UIDocumentCacheSubsystemTestAccess::registerMemoryText( sheets, "engine/ui/row.uistyle.xml", R"(<UIStyleSheet _schemaVersion="0"><Rule _selector=".cell" _size="40,20" /></UIStyleSheet>)" );

    SW_EXPECT_TRUE( sheets.pinAsset( "engine/ui/main.ui.xml" )._token == nullptr );
    SW_EXPECT_TRUE( documents.pinAsset( "engine/ui/row.uistyle.xml" )._token == nullptr );
    SW_EXPECT_FALSE( documents.isCached( "engine/ui/main.ui.xml" ) );

    SW_EXPECT_TRUE( documents.pinAsset( "engine/ui/main.ui.xml" )._token != nullptr );
    SW_EXPECT_TRUE( documents.isCached( "engine/ui/row.ui.xml" ) );
    SW_EXPECT_TRUE( sheets.isCached( "engine/ui/row.uistyle.xml" ) );

    const EngineDefaultAssets& defaults = engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>();
    cache.preloadSettingsDocuments( *EngineDefaultAssets::StaticType(), &defaults );
    SW_EXPECT_TRUE( documents.isCached( defaults._uiConfirmDialog.get() ) );
}

/** @brief [UIDocumentTest] 조각: 안의 이름은 `조각.이름` 으로 감싸고, 이름 없는 조각은 바깥 접두를 넘긴다. 자기를 부르면 그 사슬을 알린다 */
SW_TEST_CASE( UIDocumentTest, FragmentsWrapNamesAndRefuseCycles )
{
    UIDocumentCacheSubsystem cache;
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, "engine/ui/row.ui.xml", makeDocument( "<BoxPanel _name=\"Box\"><TextWidget _name=\"Label\"/></BoxPanel>" ) );
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, "engine/ui/self.ui.xml", makeDocument( "<UserWidget _document=\"engine/ui/self.ui.xml\"/>" ) );

    UIDocumentAsset asset;
    string          error;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( "<BoxPanel><UserWidget _name=\"Row\" _document=\"engine/ui/row.ui.xml\"/></BoxPanel>" ), "engine/ui/main.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
    SW_REQUIRE_EQUAL( size_t( 1 ), asset._listFragment.size() );

    vector<UIBindingDef> listBinding;
    unique_ptr<Widget>   root = asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ).value_or( nullptr );
    SW_REQUIRE_TRUE( root != nullptr );
    const Widget* pRow = root->getChildren()[0].get();
    SW_EXPECT_TRUE( pRow->getName() == hashed_string( "Row" ) );
    SW_REQUIRE_EQUAL( size_t( 1 ), pRow->getChildren().size() );
    const Widget* pBox = pRow->getChildren()[0].get();
    SW_EXPECT_TRUE( pBox->getName() == hashed_string( "Row.Box" ) );
    SW_EXPECT_TRUE( pBox->getChildren()[0]->getName() == hashed_string( "Row.Label" ) );

    UIDocumentAsset selfAsset;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( "<UserWidget _document=\"engine/ui/self.ui.xml\"/>" ), "engine/ui/self.ui.xml", AssetComposer::forDocument(), selfAsset ).has_value() );
    error = describeFailure( selfAsset.instantiate( cache, AssetTagSet{}, listBinding, 0 ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "includes itself" ) != string::npos );

    UIDocumentAsset missingAsset;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeDocument( "<UserWidget _document=\"engine/ui/missing.ui.xml\"/>" ), "engine/ui/m.ui.xml", AssetComposer::forDocument(), missingAsset ).has_value() );
    error = describeFailure( missingAsset.instantiate( cache, AssetTagSet{}, listBinding, 0 ) );
    SW_EXPECT_FALSE( error.empty() );
    SW_EXPECT_TRUE( error.find( "not loaded" ) != string::npos );
}

/**
 * @brief [UIDocumentTest] 만들기: 문서마다 깊이 상한 안이어도 조각을 이은 트리나 붙일 패널의 깊이까지 더한 트리가 `Widget::kTreeLimits` 깊이를 넘으면 거절한다.
 *        트리 재귀(스타일 · 레이아웃 · 그리기 · 포커스 탐색)가 스택을 다 쓰지 않게 만들 때 막는다.
 */
SW_TEST_CASE( UIDocumentTest, RefusesTreesDeeperThanTheLimitAcrossFragments )
{
    const auto makeNested = []( uint32 depth, const utf8* pLeaf )
    {
        string xml = "<UIDocument _schemaVersion=\"0\">";
        for ( uint32 index = 0; index < depth; ++index )
        {
            xml += "<BoxPanel>";
        }
        xml += pLeaf;
        for ( uint32 index = 0; index < depth; ++index )
        {
            xml += "</BoxPanel>";
        }
        xml += "</UIDocument>";
        return xml;
    };
    constexpr uint32 kHalf = Widget::kTreeLimits._maxDepth / 2 + 1; // 둘을 이으면 상한을 넘고, 하나씩은 상한 안이다

    UIDocumentCacheSubsystem cache;
    UIDocumentCacheSubsystemTestAccess::registerMemoryDocument( cache, "engine/ui/deep.ui.xml", makeNested( kHalf, "" ) );
    UIDocumentAsset asset;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeNested( kHalf, "<UserWidget _document=\"engine/ui/deep.ui.xml\"/>" ), "engine/ui/outer.ui.xml", AssetComposer::forDocument(), asset ).has_value() );
    vector<UIBindingDef> listBinding;
    string               error = describeFailure( asset.instantiate( cache, AssetTagSet{}, listBinding, 0 ) );
    SW_EXPECT_TRUE( error.find( "nest deeper than" ) != string::npos );
    SW_EXPECT_TRUE( listBinding.empty() );

    UIDocumentAsset shallow;
    SW_REQUIRE_TRUE( UIDocumentAsset::parse( makeNested( kHalf, "" ), "engine/ui/shallow.ui.xml", AssetComposer::forDocument(), shallow ).has_value() );
    SW_EXPECT_TRUE( shallow.instantiate( cache, AssetTagSet{}, listBinding, 0 ).has_value() );
    error = describeFailure( shallow.instantiate( cache, AssetTagSet{}, listBinding, Widget::kTreeLimits._maxDepth - kHalf + 1 ) ); // 붙일 패널이 깊으면 같은 문서도 넘는다
    SW_EXPECT_TRUE( error.find( "nest deeper than" ) != string::npos );
}

SW_TEST_FILE_END()
