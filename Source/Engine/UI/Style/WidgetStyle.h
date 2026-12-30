/**
 * @file WidgetStyle.h
 * @brief 위젯 겉모습 필드(배경, 모서리, 테두리, 그림자, 여백, 글꼴, 글자 색, 외곽선, 포커스 테두리, 불투명도, 전환)와 계산된 스타일을 정의합니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Text/FontSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <cstddef>
#include <type_traits>

namespace sw
{
    enum class UIStyleField : uint8;

    /**
     * @struct WidgetStyle
     * @brief 스타일 시트 규칙이 쓰는 겉모습 필드입니다. 규칙(`<Rule _selector="…" _backgroundColor="…" />`)의 속성 이름이 곧 이 PROPERTY 이름입니다.
     * @details 필드마다 열거자 · 멤버 · 플래그를 `UIStyleFieldMember` 한 줄이 묶는다. 선언 차례는 뜻이 없다. 길이는 UI 단위다.
     */
    REFLECT()
    struct SW_API WidgetStyle
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Background Color" )
        float4 _backgroundColor{};
        PROPERTY( DisplayName = "Corner Radius", Tooltip = "Top-left, top-right, bottom-right, bottom-left", Meta = "Units=ui" )
        float4 _cornerRadius{};
        PROPERTY( DisplayName = "Border Width", Min = 0.0, Meta = "Units=ui" )
        float32 _borderWidth{ 0.0f };
        PROPERTY( DisplayName = "Border Color" )
        float4 _borderColor{};
        PROPERTY( DisplayName = "Shadow Color" )
        float4 _shadowColor{};
        PROPERTY( DisplayName = "Shadow Offset", Meta = "Units=ui" )
        float2 _shadowOffset{};
        PROPERTY( DisplayName = "Shadow Blur", Min = 0.0, Meta = "Units=ui" )
        float32 _shadowBlur{ 0.0f };
        PROPERTY( DisplayName = "Padding", Tooltip = "Inner padding of borders and buttons (left, top, right, bottom)", Meta = "Units=ui" )
        float4 _padding{};
        PROPERTY( DisplayName = "Font" )
        FontDesc _font{};
        PROPERTY( DisplayName = "Font Size", Min = 1.0, Meta = "Units=ui" )
        float32 _fontSize{ 18.0f };
        PROPERTY( DisplayName = "Text Color" )
        float4 _textColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( DisplayName = "Text Outline Color" )
        float4 _textOutlineColor{};
        PROPERTY( DisplayName = "Text Outline Width", Min = 0.0, Meta = "Units=ui" )
        float32 _textOutlineWidth{ 0.0f };
        PROPERTY( DisplayName = "Focus Ring Color" )
        float4 _focusRingColor{ 1.0f, 0.78f, 0.2f, 1.0f };
        PROPERTY( DisplayName = "Opacity", Min = 0.0, Max = 1.0, Tooltip = "Multiplies the widget's own opacity" )
        float32 _opacity{ 1.0f };
        PROPERTY( DisplayName = "Transition", Tooltip = "Property Seconds Curve, ... (style transitions)" )
        string _transition{};
        PROPERTY( DisplayName = "Size", Tooltip = "Width, height of the widget (0 = sized by its content; the slot override wins) or of a widget part in the engine widget skin (check box, slider thumb)", Meta = "Units=ui" )
        float2 _size{};

        /** @brief 수치 필드 하나의 성분 수 상한입니다(float4). 성분 배열 · 전환 채널이 이 길이다. */
        static constexpr uint32 kComponentCount = 4;

        /** @brief 수치 필드의 값을 성분으로 읽습니다. 성분 수 뒤의 칸과 수치가 아닌 필드는 건드리지 않습니다(성분 수는 `UIStyleFieldTable::getComponentCount`). */
        void readComponents( UIStyleField field, float32 ( &outArr )[kComponentCount] ) const;
        /** @brief 성분을 수치 필드에 씁니다. 수치가 아닌 필드는 건드리지 않습니다. */
        void writeComponents( UIStyleField field, const float32 ( &arr )[kComponentCount] );
        /** @brief 필드 하나의 값을 @p source 에서 이 스타일로 옮깁니다(수치 필드는 표의 성분으로, 폰트 · 전환은 값째). 상속(`UIStyleResolver`)이 씁니다. */
        void copyFieldFrom( const WidgetStyle& source, UIStyleField field );
    };

    /**
     * @brief `WidgetStyle` 의 필드 번호입니다(계산된 스타일의 "정한 필드" 비트 위치입니다).
     * @details 어느 멤버인지는 `UIStyleFieldMember` 줄이 적는다. PROPERTY 를 더하고 여기에 빠뜨리면 `UIStyleTest.FieldTableMatchesReflection` 이 진다.
     */
    ENUM()
    enum class UIStyleField : uint8
    {
        BackgroundColor,
        CornerRadius,
        BorderWidth,
        BorderColor,
        ShadowColor,
        ShadowOffset,
        ShadowBlur,
        Padding,
        Font,
        FontSize,
        TextColor,
        TextOutlineColor,
        TextOutlineWidth,
        FocusRingColor,
        Opacity,
        Transition,
        Size,
        Count,
    };

    /**
     * @enum UIStyleFieldFlag
     * @brief 스타일 필드 하나의 성질(비트)입니다(`UIStyleFieldTable::getFlags`).
     */
    ENUM( Flags )
    enum class UIStyleFieldFlag : uint8
    {
        None           = 0,
        AffectsLayout  = BitUtil::bit( 0 ), ///< 바뀌면 원하는 크기가 바뀝니다(여백, 글꼴, 크기).
        AffectsSubtree = BitUtil::bit( 1 ), ///< 자손 그림에 곱해집니다(불투명도). 다시 칠하지 않고 이어 붙일 때 곱합니다(`WidgetDirty::Opacity`).
        Inherited      = BitUtil::bit( 2 ), ///< 부모의 계산된 값을 물려받습니다(텍스트 필드).
    };

    /**
     * @struct UIStyleFieldTable
     * @brief 필드마다 바뀌면 무엇을 다시 하는지, 물려받는지를 정의한 서술자 표입니다(CSS 의 상속 속성과 레이아웃에 닿는 속성에 해당).
     * @details 이름은 `UIStyleFieldMember` 줄의 멤버 이름이라 PROPERTY 이름과 같은 글이다(`tryGetField` · `getName`).
     *          줄마다 이름 · 플래그 · 멤버 오프셋 · 성분 수가 있어 수치 필드의 읽기 · 쓰기(`WidgetStyle::readComponents` · `writeComponents`) · 같음 · 성분 수는 표에서 나온다. 수치가 아닌 필드(폰트 · 전환)는 성분 수가 0 이다.
     */
    struct SW_API UIStyleFieldTable
    {
        /** @brief 필드 하나의 플래그입니다. */
        static UIStyleFieldFlag getFlags( UIStyleField field );
        /** @brief 필드의 float32 성분 수입니다(4 · 2 · 1, 보간되지 않는 필드는 0). */
        static uint32 getComponentCount( UIStyleField field );
        /** @brief 필드의 PROPERTY 이름(`_backgroundColor`)입니다. 범위 밖이면 빈 글입니다. */
        static const utf8* getName( UIStyleField field );
        /** @brief `WidgetStyle` 의 PROPERTY 이름(`_backgroundColor`, 대소문자 무시 — `hashed_string::matchesWrittenName`)에 해당하는 필드를 찾습니다. 없으면 false 입니다. */
        [[nodiscard]] static bool tryGetField( string_view name, UIStyleField& outField );
        /** @brief 비트 하나(칸 하나)입니다. */
        static constexpr uint32 makeBit( UIStyleField field ) { return EnumUtil::bit<uint32>( field ); }
    };

    /**
     * @brief 필드 번호 → `WidgetStyle` 멤버와 플래그입니다(형식 `Type`, 멤버 포인터 `kMember`, 이름 `kName`, 오프셋 `kOffset`, `UIStyleFieldFlag` 플래그 `kFlags`).
     * @details 서술자 표(`UIStyleFieldTable`)의 이름 · 플래그 · 오프셋 · 성분 수와 `UIOwnStyle::set` 의 형식 검사가 모두 이 줄에서 나온다 — 필드마다 줄 하나에
     *          필드 · 멤버 · 플래그를 한 번씩 적는다. 줄이 빠진 열거자는 표를 만들 때 불완전 형식이라 컴파일되지 않는다.
     */
    template <UIStyleField Field>
    struct UIStyleFieldMember;

#define SW_UI_STYLE_FIELD_MEMBER( field, member, flags )                                \
    template <>                                                                         \
    struct UIStyleFieldMember<UIStyleField::field>                                      \
    {                                                                                   \
        using Type                                   = decltype( WidgetStyle::member ); \
        static constexpr Type WidgetStyle::* kMember = &WidgetStyle::member;            \
        static constexpr const utf8*         kName   = #member;                         \
        static constexpr size_t              kOffset = offsetof( WidgetStyle, member ); \
        static constexpr UIStyleFieldFlag    kFlags  = flags;                           \
    }

    SW_UI_STYLE_FIELD_MEMBER( BackgroundColor, _backgroundColor, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( CornerRadius, _cornerRadius, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( BorderWidth, _borderWidth, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( BorderColor, _borderColor, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( ShadowColor, _shadowColor, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( ShadowOffset, _shadowOffset, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( ShadowBlur, _shadowBlur, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( Padding, _padding, UIStyleFieldFlag::AffectsLayout );
    SW_UI_STYLE_FIELD_MEMBER( Font, _font, EnumUtil::setFlag( UIStyleFieldFlag::AffectsLayout, UIStyleFieldFlag::Inherited ) );
    SW_UI_STYLE_FIELD_MEMBER( FontSize, _fontSize, EnumUtil::setFlag( UIStyleFieldFlag::AffectsLayout, UIStyleFieldFlag::Inherited ) );
    SW_UI_STYLE_FIELD_MEMBER( TextColor, _textColor, UIStyleFieldFlag::Inherited );
    SW_UI_STYLE_FIELD_MEMBER( TextOutlineColor, _textOutlineColor, UIStyleFieldFlag::Inherited );
    SW_UI_STYLE_FIELD_MEMBER( TextOutlineWidth, _textOutlineWidth, UIStyleFieldFlag::Inherited );
    SW_UI_STYLE_FIELD_MEMBER( FocusRingColor, _focusRingColor, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( Opacity, _opacity, UIStyleFieldFlag::AffectsSubtree );
    SW_UI_STYLE_FIELD_MEMBER( Transition, _transition, UIStyleFieldFlag::None );
    SW_UI_STYLE_FIELD_MEMBER( Size, _size, UIStyleFieldFlag::AffectsLayout );
#undef SW_UI_STYLE_FIELD_MEMBER

    /**
     * @class UIOwnStyle
     * @brief 위젯이 자기 필드로 그리는 겉모습과 그 필드 비트입니다(`Widget::fillOwnStyle` 의 출력).
     * @details 값은 `set<UIStyleField::X>( value )` 로만 쓴다 — 값 대입과 비트 기록이 한 번에 일어나 "값만 쓰고 비트를 빠뜨려 전환 없이 바뀌는" 경우가 없고,
     *          @p value 의 형식이 그 필드의 `WidgetStyle` 멤버 형식과 정확히 같아야 컴파일된다.
     */
    class UIOwnStyle
    {
    public:
        template <UIStyleField Field, typename T>
        void set( const T& value )
        {
            using Member = UIStyleFieldMember<Field>;
            static_assert( std::is_same_v<T, typename Member::Type>, "the value type must match the WidgetStyle member of this style field" );
            _value.*Member::kMember = value;
            _setMask |= UIStyleFieldTable::makeBit( Field );
        }
        bool               has( UIStyleField field ) const { return ( _setMask & UIStyleFieldTable::makeBit( field ) ) != 0; }
        const WidgetStyle& getValue() const { return _value; }

    private:
        WidgetStyle _value{};
        uint32      _setMask{ 0 };
    };

    /**
     * @struct UIComputedStyle
     * @brief 위젯 하나의 계산된 스타일입니다. 값과 "규칙이 정했거나 물려받은 필드" 비트를 가집니다. 정하지 않은 필드는 위젯 자기 필드(코드나 문서가 넣은 기본 겉모습)를 씁니다.
     * @details 같은 규칙 세트와 같은 부모 스타일을 가진 위젯은 한 객체를 공유한다(`UIStyleResolver`). 값은 바꾸지 않는다.
     */
    struct SW_API UIComputedStyle
    {
        WidgetStyle _value{};
        uint32      _setMask{ 0 };

        bool has( UIStyleField field ) const { return ( _setMask & UIStyleFieldTable::makeBit( field ) ) != 0; }
        /**
         * @brief 필드 @p Field 의 겉모습 값입니다: @p pStyle 이 정했으면 그 값, 아니면 위젯 자기 값 @p own(`Widget::fillOwnStyle` 이 내는 값).
         * @details `Widget::computeEffectiveStyle` 의 필드별 규칙과 같다. 몇 칸만 읽는 측정 · 칠하기 · 배치가 `WidgetStyle` 전체(글 사본 둘)를 만들지 않게 한다.
         */
        template <UIStyleField Field>
        static const typename UIStyleFieldMember<Field>::Type& pick( const UIComputedStyle* pStyle, const typename UIStyleFieldMember<Field>::Type& own )
        {
            return pStyle != nullptr && pStyle->has( Field ) ? pStyle->_value.*UIStyleFieldMember<Field>::kMember : own; // NOLINT(bugprone-return-const-ref-from-parameter): 임시 값을 받는 짝은 아래에서 지웠다 — 검사가 템플릿의 지운 짝을 보지 못한다
        }
        /** @brief 임시 값을 @p own 으로 받으면 돌려준 참조가 끊긴다 — 위젯이 쥔 칸만 받는다. */
        template <UIStyleField Field>
        static const typename UIStyleFieldMember<Field>::Type& pick( const UIComputedStyle* pStyle, typename UIStyleFieldMember<Field>::Type&& own ) = delete;
        /** @brief 두 스타일에서 값이나 정함이 다른 필드 비트입니다(nullptr 은 아무 필드도 정하지 않은 것). */
        static uint32 computeChangedProperties( const UIComputedStyle* pOld, const UIComputedStyle* pNew );
    };
} // namespace sw
