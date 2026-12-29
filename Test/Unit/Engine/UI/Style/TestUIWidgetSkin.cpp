// UIWidgetSkinTest — 엔진 위젯 기본 겉모습은 스타일 시트에서 온다: 시트를 바꾸면 위젯이 따라 바뀌고, 칸이 하나라도 빠지면 오류다. 위젯만 만든다(nogpu).
#include "pch.h"

#include "Core/Container/pair.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/UI/Style/UIStyleSheetAsset.h"
#include "Engine/UI/Style/UIWidgetSkin.h"
#include "Engine/UI/Widget/ButtonWidget.h"
#include "Engine/UI/Widget/CheckBoxWidget.h"
#include "Engine/UI/Widget/SliderWidget.h"

#include "Framework/TestCaseRegistration.h"
#include "Unit/Foundation/Reflection/ReflectedFieldRead.h"

SW_TEST_FILE_BEGIN( TestUIWidgetSkin )

using namespace sw;

namespace
{
    /** @struct BorderPanelTestAccess @brief `BorderPanel` 의 비공개 함수와 값을 테스트에 엽니다. */
    struct BorderPanelTestAccess
    {
        static constexpr const utf8* kContentPaddingField = "_contentPadding";

        static const float4& getContentPadding( const BorderPanel& self ) { return test::ReflectedFieldRead::readReference<float4>( self, kContentPaddingField ); }
    };

    /** @brief 다른 겉모습을 걸고 사라질 때 되돌립니다(`_skin` 의 `PROPERTY( NoSave )` 개발 구성 칸). */
    struct UIWidgetSkinTestAccess
    {
        static constexpr const utf8* kSkinField = "_skin";

        explicit UIWidgetSkinTestAccess( UIWidgetSkin skin )
            : _service{ engine::EngineScopeUtil::getSubsystem<UIWidgetSkinSubsystem>() }
            , _previous{ test::ReflectedFieldRead::readReference<shared_ptr<const UIWidgetSkin>>( _service, kSkinField ) }
        {
            test::ReflectedFieldRead::edit<shared_ptr<const UIWidgetSkin>>( _service, kSkinField ) = make_shared<UIWidgetSkin>( std::move( skin ) );
        }
        ~UIWidgetSkinTestAccess() { test::ReflectedFieldRead::edit<shared_ptr<const UIWidgetSkin>>( _service, kSkinField ) = _previous; }
        UIWidgetSkinTestAccess( const UIWidgetSkinTestAccess& )            = delete;
        UIWidgetSkinTestAccess& operator=( const UIWidgetSkinTestAccess& ) = delete;

    private:
        UIWidgetSkinSubsystem&         _service;
        shared_ptr<const UIWidgetSkin> _previous;
    };

    struct UIWidgetSkinTestUtil
    {
        /** @brief 엔진 기본 시트의 글입니다. */
        static string readSheetText()
        {
            string text;
            SW_EXPECT_TRUE( AssetIO::readTextAsset( AssetID{ engine::EngineScopeUtil::getSubsystem<EngineDefaultAssets>()._uiWidgetSkin.get() }, text ) );
            return text;
        }

        static expected<UIWidgetSkin> create( const string& text )
        {
            UIStyleSheetAsset sheet;
            expected<void>    parsed = UIStyleSheetAsset::parse( text, "skin.uistyle.xml", AssetComposeContext::forDocument(), sheet );
            if ( parsed.has_value() == false )
                return sw::unexpected( parsed.error() );
            return UIWidgetSkin::create( sheet );
        }

        /** @brief 시트 글에서 @p from 을 @p to 로 바꾼 글입니다. @p from 은 시트에 있어야 합니다. */
        static string replaceOnce( const string& text, string_view from, string_view to )
        {
            const size_t position = text.find( from );
            SW_EXPECT_TRUE( position != string::npos );
            if ( position == string::npos )
                return text;
            string result = text.substr( 0, position );
            result.append( to ).append( string_view( text ).substr( position + from.size() ) );
            return result;
        }
    };
    using Util = UIWidgetSkinTestUtil;
} // namespace

/** @brief [UIWidgetSkinTest] 시트 값을 바꾸면 새로 만든 위젯의 배경 · 안쪽 여백 · 색이 따라 바뀐다 */
SW_TEST_CASE( UIWidgetSkinTest, WidgetsFollowTheSheet )
{
    const string           text = Util::replaceOnce( Util::readSheetText(), "_backgroundColor=\"0.16,0.176,0.216,0.95\" _cornerRadius=\"6,6,6,6\" _padding=\"16,8,16,8\"",
                                                     "_backgroundColor=\"0.5,0.25,0.125,1\" _cornerRadius=\"2,2,2,2\" _padding=\"1,2,3,4\"" );
    expected<UIWidgetSkin> skin = Util::create( Util::replaceOnce( text, "0.95,0.75,0.2,1\" _cornerRadius=\"2,2,2,2\"", "0,1,0,1\" _cornerRadius=\"2,2,2,2\"" ) );
    SW_REQUIRE_TRUE( skin.has_value() );
    SW_EXPECT_TRUE( ( skin->_checkBox._mark._color == float4{ 0.0f, 1.0f, 0.0f, 1.0f } ) );
    const float4 oldPadding = BorderPanelTestAccess::getContentPadding( ButtonWidget{} );
    {
        const UIWidgetSkinTestAccess applied{ std::move( *skin ) };
        const ButtonWidget           button;
        SW_EXPECT_TRUE( ( button.getBackground()._color == float4{ 0.5f, 0.25f, 0.125f, 1.0f } ) );
        SW_EXPECT_TRUE( ( button.getBackground()._cornerRadius == float4{ 2.0f, 2.0f, 2.0f, 2.0f } ) );
        SW_EXPECT_TRUE( ( BorderPanelTestAccess::getContentPadding( button ) == float4{ 1.0f, 2.0f, 3.0f, 4.0f } ) );
        SW_EXPECT_TRUE( ( BorderPanelTestAccess::getContentPadding( CheckBoxWidget{} ) == float4{} ) ); // 버튼의 것을 물려받지 않는다
    }
    SW_EXPECT_TRUE( BorderPanelTestAccess::getContentPadding( ButtonWidget{} ) == oldPadding );
}

/** @brief [UIWidgetSkinTest] 상태 규칙이 적지 않은 칸은 바탕 규칙의 것이고, 상태의 배경색은 자기 규칙이 적은 것이다 */
SW_TEST_CASE( UIWidgetSkinTest, StatesInheritTheBaseRule )
{
    const expected<UIWidgetSkin> skin = Util::create( Util::readSheetText() );
    SW_REQUIRE_TRUE( skin.has_value() );
    const UIWidgetSkin::StateBrushes& button = skin->_button._brush;
    SW_EXPECT_TRUE( button._hovered._cornerRadius == button._normal._cornerRadius );
    SW_EXPECT_FALSE( button._hovered._color == button._normal._color );
    SW_EXPECT_FALSE( button._pressed._color == button._hovered._color );
    SW_EXPECT_TRUE( button._disabled._color._w < button._normal._color._w );
}

/**
 * @brief [UIWidgetSkinTest] 꺼진 부품의 알파는 시트의 `:disabled` `_opacity` 를 곱한 값이고, 켜진 부품의 색은 그대로다
 * @details 변이: 위젯마다 같은 칸을 상한(min)이나 배율로 달리 읽던 모양이다. 상한이면 0.9 × 0.4 가 0.4 로 남는다.
 */
SW_TEST_CASE( UIWidgetSkinTest, DisabledOpacityMultipliesAlpha )
{
    const float4 color{ 0.2f, 0.4f, 0.6f, 0.9f };
    SW_EXPECT_TRUE( ( UIWidgetSkin::makeStateColor( color, true, 0.4f ) == color ) );
    const float4 disabled = UIWidgetSkin::makeStateColor( color, false, 0.4f );
    SW_EXPECT_TRUE( ( float4{ disabled._x, disabled._y, disabled._z, 0.0f } == float4{ 0.2f, 0.4f, 0.6f, 0.0f } ) );
    SW_EXPECT_NEAR( 0.36f, disabled._w, 0.0001f );
    SW_EXPECT_NEAR( 0.4f, UIWidgetSkin::makeStateColor( float4{ 1.0f, 1.0f, 1.0f, 1.0f }, false, 0.4f )._w, 0.0001f );
}

/** @brief [UIWidgetSkinTest] 칸이 빠지면(바탕 · 상태 · 부품) 그 칸의 이름을 적은 오류다 — 다른 값으로 대신하지 않는다 */
SW_TEST_CASE( UIWidgetSkinTest, MissingValuesAreErrors )
{
    const string                         text      = Util::readSheetText();
    const pair<string_view, string_view> arrCase[] = {
        {           "<Rule _selector=\"ButtonWidget:hover\" _backgroundColor=\"0.24,0.264,0.324,0.95\" />", "ButtonWidget:hover _backgroundColor"},
        {                                    "<Rule _selector=\"RotatorWidget\" _padding=\"32,8,32,8\" />",              "RotatorWidget _padding"},
        {"<Rule _selector=\"SliderWidget.thumb\" _backgroundColor=\"0.95,0.95,0.98,1\" _size=\"16,16\" />", "SliderWidget.thumb _backgroundColor"},
        {                                                                                 " _size=\"2,0\"",         "TextInputWidget.caret _size"},
    };
    for ( const pair<string_view, string_view>& row : arrCase )
    {
        const expected<UIWidgetSkin> skin = Util::create( Util::replaceOnce( text, row.first, "" ) );
        SW_EXPECT_FALSE( skin.has_value() );
        if ( skin.has_value() == false )
            SW_EXPECT_EQUAL( string( row.second ), string( skin.error().detail() ) );
    }
}

SW_TEST_FILE_END()
