#include "pch.h"

#include "Core/Container/vector.h"

#include "Engine/UI/Style/WidgetStyle.h"

#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Framework/TestCaseRegistration.h"

SW_TEST_FILE_BEGIN( TestWidgetStyle )

using namespace sw;

namespace
{
    struct WidgetStyleTestUtil
    {
        /** @brief 멤버로 찾은 필드가 그 이름의 PROPERTY 이고, 이름으로 찾은 필드와 같습니다. */
        template <auto Member>
        static bool isNamed( const utf8* pName )
        {
            const UIStyleField field = UIStyleFieldTable::of<Member>();
            UIStyleField       named{};
            return UIStyleFieldTable::tryGetField( pName, named ) && named == field && UIStyleFieldTable::getProperty( field )._name.view() == string_view( pName );
        }

        /** @brief 두 스타일을 모든 필드 비트로 정합니다(값은 같습니다). */
        static UIComputedStyle makeAllSet()
        {
            UIComputedStyle style;
            style._setMask = UIStyleFieldTable::makeAllBits();
            return style;
        }
    };
    using Util = WidgetStyleTestUtil;
} // namespace

/**
 * @brief [UIStyleTest] 필드는 멤버와 이름 어느 쪽으로 찾아도 같은 PROPERTY 다 — 몇째로 선언했는지는 결과에 들지 않는다
 * @details 앞 · 가운데 · 끝에 선언한 필드를 고르고, 모든 필드의 비트가 서로 다른지 함께 본다.
 */
SW_TEST_CASE( UIStyleTest, EachFieldIsFoundByMemberAndName )
{
    SW_EXPECT_TRUE( Util::isNamed<&WidgetStyle::_backgroundColor>( "_backgroundColor" ) );
    SW_EXPECT_TRUE( Util::isNamed<&WidgetStyle::_padding>( "_padding" ) );
    SW_EXPECT_TRUE( Util::isNamed<&WidgetStyle::_font>( "_font" ) );
    SW_EXPECT_TRUE( Util::isNamed<&WidgetStyle::_transition>( "_transition" ) );
    SW_EXPECT_TRUE( Util::isNamed<&WidgetStyle::_size>( "_size" ) );

    uint32 foundMask = 0;
    for ( const PropertyInfo& prop : WidgetStyle::StaticType()->getProperties() )
    {
        UIStyleField field{};
        SW_REQUIRE_TRUE( UIStyleFieldTable::tryGetField( prop._name.view(), field ) );
        SW_EXPECT_TRUE( &UIStyleFieldTable::getProperty( field ) == &prop );
        SW_EXPECT_EQUAL( 0u, foundMask & UIStyleFieldTable::makeBit( field ) );
        foundMask |= UIStyleFieldTable::makeBit( field );
    }
    SW_EXPECT_EQUAL( UIStyleFieldTable::makeAllBits(), foundMask );
}

/** @brief [UIStyleTest] 모르는 이름은 찾지 못하고 출력을 건드리지 않는다. 대소문자만 다른 이름은 그 필드로 찾고 경고한다 */
SW_TEST_CASE( UIStyleTest, UnknownFieldNameIsNotFound )
{
    UIStyleField field = UIStyleFieldTable::of<&WidgetStyle::_opacity>();
    SW_EXPECT_FALSE( UIStyleFieldTable::tryGetField( "_nothing", field ) );
    SW_EXPECT_FALSE( UIStyleFieldTable::tryGetField( "backgroundColor", field ) );
    SW_EXPECT_FALSE( UIStyleFieldTable::tryGetField( "", field ) );
    SW_EXPECT_TRUE( field == UIStyleFieldTable::of<&WidgetStyle::_opacity>() );

    SW_EXPECT_LOG( "Serialization.NameCaseMismatch" );
    SW_EXPECT_TRUE( UIStyleFieldTable::tryGetField( "_BackgroundColor", field ) );
    SW_EXPECT_TRUE( UIStyleFieldTable::tryGetField( "_backgroundColor", field ) );
}

/** @brief [UIStyleTest] 성질은 PROPERTY 줄에 적은 키다 — 레이아웃 · 자손 · 상속이 CSS 의 뜻과 같다 */
SW_TEST_CASE( UIStyleTest, FieldFlagsComeFromTheProperty )
{
    using Table = UIStyleFieldTable;
    using Flag  = PropertyMetadataFlag;
    uint32 layoutMask    = 0;
    uint32 subtreeMask   = 0;
    uint32 inheritedMask = 0;
    Table::forEachField( Table::makeAllBits(), [&]( UIStyleField field )
    {
        layoutMask |= Table::hasFlag( field, Flag::AffectsLayout ) ? Table::makeBit( field ) : 0u;
        subtreeMask |= Table::hasFlag( field, Flag::AffectsSubtree ) ? Table::makeBit( field ) : 0u;
        inheritedMask |= Table::hasFlag( field, Flag::StyleInherited ) ? Table::makeBit( field ) : 0u;
    } );
    const uint32 fontMask = Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_font>() ) | Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_fontSize>() );
    SW_EXPECT_EQUAL( fontMask | Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_padding>() ) | Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_size>() ), layoutMask );
    SW_EXPECT_EQUAL( Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_opacity>() ), subtreeMask );
    SW_EXPECT_EQUAL( fontMask | Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_textColor>() ) | Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_textOutlineColor>() ) | Table::makeBit( UIStyleFieldTable::of<&WidgetStyle::_textOutlineWidth>() ), inheritedMask );
}

/** @brief [UIStyleTest] 성분 수는 멤버 형식에서 나온다(float4 · float2 · float32 · 수치 아님) */
SW_TEST_CASE( UIStyleTest, ComponentCountsFollowTheMemberTypes )
{
    using Table = UIStyleFieldTable;
    SW_EXPECT_EQUAL( 4u, Table::getComponentCount( UIStyleFieldTable::of<&WidgetStyle::_backgroundColor>() ) );
    SW_EXPECT_EQUAL( 2u, Table::getComponentCount( UIStyleFieldTable::of<&WidgetStyle::_shadowOffset>() ) );
    SW_EXPECT_EQUAL( 1u, Table::getComponentCount( UIStyleFieldTable::of<&WidgetStyle::_opacity>() ) );
    SW_EXPECT_EQUAL( 0u, Table::getComponentCount( UIStyleFieldTable::of<&WidgetStyle::_font>() ) );
    SW_EXPECT_EQUAL( 0u, Table::getComponentCount( UIStyleFieldTable::of<&WidgetStyle::_transition>() ) );
}

/** @brief [UIStyleTest] 수치 필드는 쓴 성분을 그대로 읽고, 그 필드의 멤버에 들어가며, 옆 필드를 건드리지 않는다 */
SW_TEST_CASE( UIStyleTest, ComponentsReadAndWriteTheirOwnMember )
{
    UIStyleFieldTable::forEachField( UIStyleFieldTable::makeAllBits(), []( UIStyleField field )
    {
        const uint32 componentCount = UIStyleFieldTable::getComponentCount( field );
        if ( componentCount == 0 )
            return;
        WidgetStyle   style;
        const float32 arrWrite[4] = { 11.0f, 22.0f, 33.0f, 44.0f };
        style.writeComponents( field, arrWrite );
        float32 arrRead[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
        style.readComponents( field, arrRead );
        for ( uint32 component = 0; component < 4; ++component )
        {
            // 성분 수 뒤의 칸은 건드리지 않는다.
            SW_EXPECT_NEAR( component < componentCount ? arrWrite[component] : -1.0f, arrRead[component], 0.0f );
        }
        // 다른 필드는 기본값 그대로다 — 오프셋이 어긋나면 옆 필드가 바뀐다.
        const WidgetStyle defaults;
        UIStyleFieldTable::forEachField( UIStyleFieldTable::makeAllBits() & ~UIStyleFieldTable::makeBit( field ), [&]( UIStyleField other )
        {
            const uint32 otherCount = UIStyleFieldTable::getComponentCount( other );
            float32 arrActual[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
            float32 arrDefault[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
            style.readComponents( other, arrActual );
            defaults.readComponents( other, arrDefault );
            for ( uint32 component = 0; component < otherCount; ++component )
            {
                SW_EXPECT_NEAR( arrDefault[component], arrActual[component], 0.0f );
            }
        } );
    } );
}

/** @brief [UIStyleTest] 필드로 쓴 값은 그 멤버에 들어간다 — 쓴 값을 멤버 이름으로 읽는다 */
SW_TEST_CASE( UIStyleTest, ComponentsMapToNamedMembers )
{
    WidgetStyle   style;
    const float32 arrWrite[4] = { 0.25f, 0.5f, 0.75f, 1.5f };
    style.writeComponents( UIStyleFieldTable::of<&WidgetStyle::_shadowOffset>(), arrWrite );
    SW_EXPECT_NEAR( 0.25f, style._shadowOffset._x, 0.0f );
    SW_EXPECT_NEAR( 0.5f, style._shadowOffset._y, 0.0f );
    style.writeComponents( UIStyleFieldTable::of<&WidgetStyle::_opacity>(), arrWrite );
    SW_EXPECT_NEAR( 0.25f, style._opacity, 0.0f );
    style.writeComponents( UIStyleFieldTable::of<&WidgetStyle::_focusRingColor>(), arrWrite );
    SW_EXPECT_NEAR( 0.25f, style._focusRingColor._x, 0.0f );
    SW_EXPECT_NEAR( 1.5f, style._focusRingColor._w, 0.0f );
}

/** @brief [UIStyleTest] 수치가 아닌 필드는 성분 읽기 · 쓰기가 아무것도 하지 않는다 */
SW_TEST_CASE( UIStyleTest, NonNumericPropertiesIgnoreComponents )
{
    WidgetStyle style;
    style._transition         = "Opacity 1 Linear";
    style._font._family       = "Roboto";
    const float32 arrWrite[4] = { 1.0f, 2.0f, 3.0f, 4.0f };
    style.writeComponents( UIStyleFieldTable::of<&WidgetStyle::_transition>(), arrWrite );
    style.writeComponents( UIStyleFieldTable::of<&WidgetStyle::_font>(), arrWrite );
    SW_EXPECT_TRUE( style._transition == "Opacity 1 Linear" );
    SW_EXPECT_TRUE( style._font._family == "Roboto" );

    float32 arrRead[4] = { -1.0f, -1.0f, -1.0f, -1.0f };
    style.readComponents( UIStyleFieldTable::of<&WidgetStyle::_transition>(), arrRead );
    style.readComponents( UIStyleFieldTable::of<&WidgetStyle::_font>(), arrRead );
    SW_EXPECT_NEAR( -1.0f, arrRead[0], 0.0f );
}

/** @brief [UIStyleTest] 필드 복사는 그 필드만 옮긴다 — 수치 · 폰트 · 전환 모두 */
SW_TEST_CASE( UIStyleTest, CopyFieldMovesOnlyThatField )
{
    WidgetStyle source;
    source._fontSize     = 42.0f;
    source._padding      = float4{ 1.0f, 2.0f, 3.0f, 4.0f };
    source._font._family = "Roboto";
    source._font._weight = FontWeight::Bold;
    source._transition   = "Opacity 1 Linear";

    WidgetStyle target;
    target.copyFieldFrom( source, UIStyleFieldTable::of<&WidgetStyle::_fontSize>() );
    SW_EXPECT_NEAR( 42.0f, target._fontSize, 0.0f );
    SW_EXPECT_NEAR( 0.0f, target._padding._x, 0.0f );
    SW_EXPECT_TRUE( target._font._family.empty() );
    SW_EXPECT_TRUE( target._transition.empty() );

    target.copyFieldFrom( source, UIStyleFieldTable::of<&WidgetStyle::_padding>() );
    SW_EXPECT_NEAR( 4.0f, target._padding._w, 0.0f );

    target.copyFieldFrom( source, UIStyleFieldTable::of<&WidgetStyle::_font>() );
    SW_EXPECT_TRUE( target._font._family == "Roboto" );
    SW_EXPECT_TRUE( target._font._weight == FontWeight::Bold );
    SW_EXPECT_TRUE( target._transition.empty() );

    target.copyFieldFrom( source, UIStyleFieldTable::of<&WidgetStyle::_transition>() );
    SW_EXPECT_TRUE( target._transition == "Opacity 1 Linear" );
}

/** @brief [UIStyleTest] 비교 — 같은 객체는 0, 한쪽이 없으면 다른 쪽이 정한 필드 전부다(둘 다 없으면 0) */
SW_TEST_CASE( UIStyleTest, ChangedPropertiesWithMissingStyles )
{
    UIComputedStyle style;
    style._setMask = UIStyleFieldTable::makeBit( UIStyleFieldTable::of<&WidgetStyle::_opacity>() ) | UIStyleFieldTable::makeBit( UIStyleFieldTable::of<&WidgetStyle::_padding>() );
    SW_EXPECT_EQUAL( 0u, UIComputedStyle::computeChangedProperties( &style, &style ) );
    SW_EXPECT_EQUAL( 0u, UIComputedStyle::computeChangedProperties( nullptr, nullptr ) );
    SW_EXPECT_EQUAL( style._setMask, UIComputedStyle::computeChangedProperties( &style, nullptr ) );
    SW_EXPECT_EQUAL( style._setMask, UIComputedStyle::computeChangedProperties( nullptr, &style ) );
}

/** @brief [UIStyleTest] 비교 — 한쪽만 정한 필드는 값이 같아도 바뀐 것이고, 정하지 않은 필드의 값 차이는 보지 않는다 */
SW_TEST_CASE( UIStyleTest, ChangedPropertiesFollowTheMasks )
{
    UIComputedStyle oldStyle;
    UIComputedStyle newStyle;
    oldStyle._setMask = UIStyleFieldTable::makeBit( UIStyleFieldTable::of<&WidgetStyle::_opacity>() );
    newStyle._setMask = UIStyleFieldTable::makeBit( UIStyleFieldTable::of<&WidgetStyle::_fontSize>() );
    SW_EXPECT_EQUAL( oldStyle._setMask | newStyle._setMask, UIComputedStyle::computeChangedProperties( &oldStyle, &newStyle ) );

    newStyle._setMask            = oldStyle._setMask;
    oldStyle._value._borderWidth = 3.0f; // 어느 쪽도 정하지 않은 필드다
    newStyle._value._borderWidth = 9.0f;
    SW_EXPECT_EQUAL( 0u, UIComputedStyle::computeChangedProperties( &oldStyle, &newStyle ) );
}

/** @brief [UIStyleTest] 비교 — 둘 다 정한 필드는 필드마다 값으로 본다. 벡터는 성분 하나만 달라도 다르다. 폰트 · 전환은 글과 값째 본다 */
SW_TEST_CASE( UIStyleTest, ChangedPropertiesCompareEachFieldByValue )
{
    const UIComputedStyle base = Util::makeAllSet();
    SW_EXPECT_EQUAL( 0u, UIComputedStyle::computeChangedProperties( &base, &base ) );
    UIComputedStyle same = Util::makeAllSet();
    SW_EXPECT_EQUAL( 0u, UIComputedStyle::computeChangedProperties( &base, &same ) );

    UIStyleFieldTable::forEachField( UIStyleFieldTable::makeAllBits(), [&base]( UIStyleField field )
    {
        const uint32 componentCount = UIStyleFieldTable::getComponentCount( field );
        for ( uint32 component = 0; component < componentCount; ++component )
        {
            UIComputedStyle changed = Util::makeAllSet();
            float32         arrValue[4]{ 0.0f, 0.0f, 0.0f, 0.0f };
            changed._value.readComponents( field, arrValue );
            arrValue[component] += 1.0f;
            changed._value.writeComponents( field, arrValue );
            SW_EXPECT_EQUAL( UIStyleFieldTable::makeBit( field ), UIComputedStyle::computeChangedProperties( &base, &changed ) );
        }
    } );

    const uint32    fontBit     = UIStyleFieldTable::makeBit( UIStyleFieldTable::of<&WidgetStyle::_font>() );
    UIComputedStyle family      = Util::makeAllSet();
    family._value._font._family = "Roboto";
    SW_EXPECT_EQUAL( fontBit, UIComputedStyle::computeChangedProperties( &base, &family ) );
    UIComputedStyle weight      = Util::makeAllSet();
    weight._value._font._weight = FontWeight::Bold;
    SW_EXPECT_EQUAL( fontBit, UIComputedStyle::computeChangedProperties( &base, &weight ) );
    UIComputedStyle slant     = Util::makeAllSet();
    slant._value._font._slant = FontSlant::Italic;
    SW_EXPECT_EQUAL( fontBit, UIComputedStyle::computeChangedProperties( &base, &slant ) );

    UIComputedStyle transition    = Util::makeAllSet();
    transition._value._transition = "Opacity 1 Linear";
    SW_EXPECT_EQUAL( UIStyleFieldTable::makeBit( UIStyleFieldTable::of<&WidgetStyle::_transition>() ), UIComputedStyle::computeChangedProperties( &base, &transition ) );
}

/** @brief [UIStyleTest] 자기 스타일은 쓴 필드만 비트가 서고 값이 함께 들어간다(값과 비트가 어긋날 길이 없다) */
SW_TEST_CASE( UIStyleTest, OwnStyleSetsValueAndBitTogether )
{
    UIOwnStyle own;
    UIStyleFieldTable::forEachField( UIStyleFieldTable::makeAllBits(), [&own]( UIStyleField field )
    { SW_EXPECT_FALSE( own.has( field ) ); } );
    SW_EXPECT_NEAR( 18.0f, own.getValue()._fontSize, 0.0f ); // 기본값

    own.set<&WidgetStyle::_fontSize>( 32.0f );
    own.set<&WidgetStyle::_transition>( string( "Opacity 1 Linear" ) );
    SW_EXPECT_TRUE( own.has( UIStyleFieldTable::of<&WidgetStyle::_fontSize>() ) );
    SW_EXPECT_TRUE( own.has( UIStyleFieldTable::of<&WidgetStyle::_transition>() ) );
    SW_EXPECT_FALSE( own.has( UIStyleFieldTable::of<&WidgetStyle::_opacity>() ) );
    SW_EXPECT_NEAR( 32.0f, own.getValue()._fontSize, 0.0f );
    SW_EXPECT_TRUE( own.getValue()._transition == "Opacity 1 Linear" );
}

SW_TEST_FILE_END()
