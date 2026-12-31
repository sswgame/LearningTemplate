/**
 * @file WidgetStyle.h
 * @brief 위젯 겉모습 필드(배경, 모서리, 테두리, 그림자, 여백, 글꼴, 글자 색, 외곽선, 포커스 테두리, 불투명도, 전환)와 계산된 스타일을 정의합니다.
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/VectorMath.h"

#include "Engine/Text/FontSubsystem.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <type_traits>
#include <utility>

namespace sw
{
    struct PropertyInfo;
    enum class PropertyMetadataFlag : uint32;

    /**
     * @brief `WidgetStyle` 의 필드 하나입니다. 반사 칸(PROPERTY) 목록에서의 자리이고, "정한 필드" 비트의 자리다.
     * @details 열거자를 두지 않는다 — 이름은 멤버(`&WidgetStyle::_padding`)와 PROPERTY 이름뿐이라 필드를 더할 때 고치는 곳이 PROPERTY 한 줄이다.
     *          값은 멤버(`UIStyleFieldTable::of`)나 이름(`tryGetField`)으로만 얻는다. 선언 차례를 바꾸면 달라지므로 저장하지 않는다.
     */
    enum class UIStyleField : uint8
    {
    };

    /**
     * @struct WidgetStyle
     * @brief 스타일 시트 규칙이 쓰는 겉모습 필드입니다. 규칙(`<Rule _selector="…" _backgroundColor="…" />`)의 속성 이름이 곧 이 PROPERTY 이름입니다.
     * @details 필드 하나는 PROPERTY 한 줄이다. 바뀌면 무엇을 다시 하는지 · 물려받는지도 그 줄에 적는다(`AffectsLayout` · `AffectsSubtree` · `StyleInherited`). 선언 차례는 뜻이 없다. 길이는 UI 단위다.
     */
    REFLECT()
    struct SW_API WidgetStyle
    {
        REFLECT_BODY();

        PROPERTY( Color, DisplayName = "Background Color" )
        float4 _backgroundColor{};
        PROPERTY( DisplayName = "Corner Radius", Tooltip = "Top-left, top-right, bottom-right, bottom-left", Meta = "Units=ui" )
        float4 _cornerRadius{};
        PROPERTY( DisplayName = "Border Width", Min = 0.0, Meta = "Units=ui" )
        float32 _borderWidth{ 0.0f };
        PROPERTY( Color, DisplayName = "Border Color" )
        float4 _borderColor{};
        PROPERTY( Color, DisplayName = "Shadow Color" )
        float4 _shadowColor{};
        PROPERTY( DisplayName = "Shadow Offset", Meta = "Units=ui" )
        float2 _shadowOffset{};
        PROPERTY( DisplayName = "Shadow Blur", Min = 0.0, Meta = "Units=ui" )
        float32 _shadowBlur{ 0.0f };
        PROPERTY( DisplayName = "Padding", Tooltip = "Inner padding of borders and buttons (left, top, right, bottom)", Meta = "Units=ui", AffectsLayout )
        float4 _padding{};
        PROPERTY( DisplayName = "Font", AffectsLayout, StyleInherited )
        FontDesc _font{};
        PROPERTY( DisplayName = "Font Size", Min = 1.0, Meta = "Units=ui", AffectsLayout, StyleInherited )
        float32 _fontSize{ 18.0f };
        PROPERTY( Color, DisplayName = "Text Color", StyleInherited )
        float4 _textColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        PROPERTY( Color, DisplayName = "Text Outline Color", StyleInherited )
        float4 _textOutlineColor{};
        PROPERTY( DisplayName = "Text Outline Width", Min = 0.0, Meta = "Units=ui", StyleInherited )
        float32 _textOutlineWidth{ 0.0f };
        PROPERTY( Color, DisplayName = "Focus Ring Color" )
        float4 _focusRingColor{ 1.0f, 0.78f, 0.2f, 1.0f };
        PROPERTY( DisplayName = "Opacity", Min = 0.0, Max = 1.0, Tooltip = "Multiplies the widget's own opacity", AffectsSubtree )
        float32 _opacity{ 1.0f };
        PROPERTY( DisplayName = "Transition", Tooltip = "Property Seconds Curve, ... (style transitions)" )
        string _transition{};
        PROPERTY( DisplayName = "Size", Tooltip = "Width, height of the widget (0 = sized by its content; the slot override wins) or of a widget part in the engine widget skin (check box, slider thumb)", Meta = "Units=ui", AffectsLayout )
        float2 _size{};

        /** @brief 수치 필드 하나의 성분 수 상한입니다(float4). 성분 배열 · 전환 채널이 이 길이다. */
        static constexpr uint32 kComponentCount = 4;

        /** @brief 수치 필드의 값을 성분으로 읽습니다. 성분 수 뒤의 칸과 수치가 아닌 필드는 건드리지 않습니다(성분 수는 `UIStyleFieldTable::getComponentCount`). */
        void readComponents( UIStyleField field, float32 ( &outArr )[kComponentCount] ) const;
        /** @brief 성분을 수치 필드에 씁니다. 수치가 아닌 필드는 건드리지 않습니다. */
        void writeComponents( UIStyleField field, const float32 ( &arr )[kComponentCount] );
        /** @brief 필드 하나의 값을 @p source 에서 이 스타일로 옮깁니다(수치 필드는 성분으로, 나머지는 `PropertySerializer::copyPropertyValue` 로). 상속(`UIStyleResolver`)이 씁니다. */
        void copyFieldFrom( const WidgetStyle& source, UIStyleField field );
    };

    /** @brief `WidgetStyle` 멤버 @p Member(`&WidgetStyle::_padding`)의 값 형식입니다. */
    template <auto Member>
    using UIStyleValueOf = std::remove_reference_t<decltype( std::declval<WidgetStyle&>().*Member )>;

    /**
     * @struct UIStyleFieldTable
     * @brief `WidgetStyle` 의 반사 칸 목록을 필드로 읽습니다 — 필드를 멤버나 이름으로 찾고, 성질(PROPERTY 키) · 성분 수를 답합니다.
     * @details 손으로 적은 표가 없다. 이름 · 성질 · 형식은 모두 PROPERTY 줄에서 온다(WPF 의존성 속성의 `FrameworkPropertyMetadataOptions` 자리).
     */
    struct SW_API UIStyleFieldTable
    {
        /** @brief 멤버 @p Member 의 필드입니다. PROPERTY 가 아닌 멤버면 멈춥니다(Release 포함). 찾기는 멤버마다 처음 한 번입니다. */
        template <auto Member>
        static UIStyleField of()
        {
            static const UIStyleField s_field = []()
            {
                const WidgetStyle style{};
                return getFieldAt( style, &( style.*Member ) );
            }();
            return s_field;
        }
        /** @brief PROPERTY 이름(`_backgroundColor`)이나 별칭의 필드를 찾습니다(대소문자 무시 — `PropertyInfo::matchesNameText`). 없으면 false 입니다. */
        [[nodiscard]] static bool tryGetField( string_view name, UIStyleField& outField );
        /** @brief 필드의 반사 칸입니다. */
        static const PropertyInfo& getProperty( UIStyleField field );
        /** @brief 필드의 PROPERTY 에 키 @p flag(`PropertyMetadataFlag::AffectsLayout` · `AffectsSubtree` · `StyleInherited`)를 적었으면 true 입니다. */
        static bool hasFlag( UIStyleField field, PropertyMetadataFlag flag );
        /** @brief 필드의 float32 성분 수입니다(4 · 2 · 1, 보간되지 않는 필드는 0). */
        static uint32 getComponentCount( UIStyleField field );
        /** @brief 비트 하나(칸 하나)입니다. */
        static constexpr uint32 makeBit( UIStyleField field ) { return EnumUtil::bit<uint32>( field ); }
        /** @brief 모든 필드의 비트입니다. */
        static uint32 makeAllBits();
        /** @brief @p fieldMask 에 든 필드마다 @p function 을 부릅니다. */
        template <typename TFunction>
        static void forEachField( uint32 fieldMask, TFunction&& function )
        {
            MathUtil::forEachSetBit( fieldMask, [&function]( uint32 bitIndex )
            { function( static_cast<UIStyleField>( bitIndex ) ); } );
        }

    private:
        /** @brief @p style 안의 멤버 주소 @p pMember 의 필드입니다(`of` 의 몸통). */
        static UIStyleField getFieldAt( const WidgetStyle& style, const void* pMember );
    };

    /**
     * @class UIOwnStyle
     * @brief 위젯이 자기 필드로 그리는 겉모습과 그 필드 비트입니다(`Widget::fillOwnStyle` 의 출력).
     * @details 값은 `set<&WidgetStyle::_x>( value )` 로만 쓴다 — 값 대입과 비트 기록이 한 번에 일어나 "값만 쓰고 비트를 빠뜨려 전환 없이 바뀌는" 경우가 없고,
     *          @p value 의 형식이 그 필드의 `WidgetStyle` 멤버 형식과 정확히 같아야 컴파일된다.
     */
    class UIOwnStyle
    {
    public:
        template <auto Member, typename T>
        void set( const T& value )
        {
            static_assert( std::is_same_v<T, UIStyleValueOf<Member>>, "the value type must match the WidgetStyle member of this style field" );
            _value.*Member = value;
            _setMask |= UIStyleFieldTable::makeBit( UIStyleFieldTable::of<Member>() );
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
        /** @brief 멤버 @p Member 의 필드를 정했으면 true 입니다. */
        template <auto Member>
        bool has() const
        {
            return has( UIStyleFieldTable::of<Member>() );
        }
        /**
         * @brief 멤버 @p Member 의 겉모습 값입니다: @p pStyle 이 정했으면 그 값, 아니면 위젯 자기 값 @p own(`Widget::fillOwnStyle` 이 내는 값).
         * @details `Widget::computeEffectiveStyle` 의 필드별 규칙과 같다. 몇 칸만 읽는 측정 · 칠하기 · 배치가 `WidgetStyle` 전체(글 사본 둘)를 만들지 않게 한다.
         */
        template <auto Member>
        static const UIStyleValueOf<Member>& pick( const UIComputedStyle* pStyle, const UIStyleValueOf<Member>& own )
        {
            return pStyle != nullptr && pStyle->has<Member>() ? pStyle->_value.*Member : own; // NOLINT(bugprone-return-const-ref-from-parameter): 임시 값을 받는 짝은 아래에서 지웠다 — 검사가 템플릿의 지운 짝을 보지 못한다
        }
        /** @brief 임시 값을 @p own 으로 받으면 돌려준 참조가 끊긴다 — 위젯이 쥔 칸만 받는다. */
        template <auto Member>
        static const UIStyleValueOf<Member>& pick( const UIComputedStyle* pStyle, UIStyleValueOf<Member>&& own ) = delete;
        /** @brief 두 스타일에서 값이나 정함이 다른 필드 비트입니다(nullptr 은 아무 필드도 정하지 않은 것). */
        static uint32 computeChangedProperties( const UIComputedStyle* pOld, const UIComputedStyle* pNew );
    };
} // namespace sw
