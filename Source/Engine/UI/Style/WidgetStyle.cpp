#include "pch.h"

#include "Engine/UI/Style/WidgetStyle.h"

#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"

#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        /** @brief 멤버 형식의 float32 성분 수입니다. 수치가 아닌 형식(폰트 · 글)은 0 입니다. */
        template <typename T>
        constexpr uint32 kWidgetStyleComponentCount = 0;
        template <>
        constexpr uint32 kWidgetStyleComponentCount<float32> = 1;
        template <>
        constexpr uint32 kWidgetStyleComponentCount<float2> = 2;
        template <>
        constexpr uint32 kWidgetStyleComponentCount<float4> = 4;
        static_assert( sizeof( float2 ) == 2 * sizeof( float32 ) && sizeof( float4 ) == 4 * sizeof( float32 ), "vector members are read as contiguous float32 components" );

        /** @brief 서술자 표의 한 줄입니다. 수치 필드는 `WidgetStyle` 안의 오프셋과 성분 수로 읽고 쓰고 견줍니다(성분 수 0 은 수치가 아닌 필드). */
        struct WidgetStyleFieldRow
        {
            UIStyleFieldFlag _flags{ UIStyleFieldFlag::None };
            uint32           _offset{ 0 };
            uint32           _componentCount{ 0 };

            template <UIStyleField Field>
            static constexpr WidgetStyleFieldRow make()
            {
                using Member = UIStyleFieldMember<Field>;
                return WidgetStyleFieldRow{ Member::kFlags, static_cast<uint32>( Member::kOffset ), kWidgetStyleComponentCount<typename Member::Type> };
            }

            /** @brief 열거자마다 `UIStyleFieldMember` 줄에서 한 줄을 만듭니다(자리 번호가 곧 필드 번호라 순서가 어긋날 수 없다). */
            template <size_t... Index>
            static constexpr EnumArray<UIStyleField, WidgetStyleFieldRow> makeTable( std::index_sequence<Index...> )
            {
                EnumArray<UIStyleField, WidgetStyleFieldRow> arrRow{};
                ( ( arrRow[static_cast<UIStyleField>( Index )] = make<static_cast<UIStyleField>( Index )>() ), ... );
                return arrRow;
            }
        };

        struct WidgetStyleInternal
        {
            using FieldRow = WidgetStyleFieldRow;

            // 클래스 본문 안에서는 자기 constexpr 멤버 함수를 상수식에 못 쓰므로 표를 만드는 함수는 줄 형식이 든다.
            static constexpr EnumArray<UIStyleField, FieldRow> kArrRow = FieldRow::makeTable( std::make_index_sequence<kEnumCount<UIStyleField>>{} );

            /** @brief 수치가 아닌 줄 수입니다. `isSameValue` 가 따로 견주는 필드(Font · Transition)와 같은 수여야 합니다(아래 static_assert). */
            static constexpr uint32 countNonNumericRows()
            {
                uint32 count = 0;
                for ( const FieldRow& row : kArrRow )
                {
                    count += row._componentCount == 0 ? 1u : 0u;
                }
                return count;
            }

            /** @brief 필드 번호 순서로 멤버 오프셋이 커지면 true 입니다. 열거자 순서가 PROPERTY 선언 순서와 같다는 뜻이다(이름 짝은 `UIStyleTest.FieldTableMatchesReflection`). */
            static constexpr bool isDeclarationOrder()
            {
                const FieldRow* pPrevious = nullptr;
                for ( const UIStyleField field : EnumRange<UIStyleField>{} )
                {
                    if ( pPrevious != nullptr && kArrRow[field]._offset <= pPrevious->_offset )
                        return false;
                    pPrevious = &kArrRow[field];
                }
                return true;
            }

            static const FieldRow& getRow( UIStyleField field ) { return kArrRow[field]; }

            /** @brief 수치 줄의 성분을 @p outArr 앞쪽에 읽습니다(성분 수 0 이면 아무것도 읽지 않는다). */
            static void loadComponents( const WidgetStyle& style, const FieldRow& row, float32 ( &outArr )[WidgetStyle::kComponentCount] )
            {
                Memory::copy( outArr, reinterpret_cast<const uint8*>( &style ) + row._offset, row._componentCount * sizeof( float32 ) );
            }

            static bool isSameFont( const FontDesc& lhs, const FontDesc& rhs ) { return lhs._family == rhs._family && lhs._weight == rhs._weight && lhs._slant == rhs._slant; }

            /** @brief 필드 하나의 값이 같으면 true 입니다. 수치 필드는 표의 성분을 하나씩 견줍니다(`float4 ==` 와 같은 성분별 `==`). */
            static bool isSameValue( const WidgetStyle& lhs, const WidgetStyle& rhs, UIStyleField field )
            {
                const FieldRow& row            = getRow( field );
                const uint32    componentCount = row._componentCount;
                if ( componentCount > 0 )
                {
                    float32 arrLeft[WidgetStyle::kComponentCount]{};
                    float32 arrRight[WidgetStyle::kComponentCount]{};
                    loadComponents( lhs, row, arrLeft );
                    loadComponents( rhs, row, arrRight );
                    for ( uint32 component = 0; component < componentCount; ++component )
                    {
                        if ( arrLeft[component] != arrRight[component] )
                            return false;
                    }
                    return true;
                }
                if ( field == UIStyleField::Font )
                    return isSameFont( lhs._font, rhs._font );
                return lhs._transition == rhs._transition; // 수치가 아닌 나머지 하나(아래 static_assert 가 지킨다)
            }
        };
        // 클래스 본문 안에서는 멤버 constexpr 함수를 상수식에 못 쓰므로 정의가 끝난 뒤에 확인한다.
        static_assert( WidgetStyleInternal::kArrRow[UIStyleField::Font]._componentCount == 0 && WidgetStyleInternal::kArrRow[UIStyleField::Transition]._componentCount == 0 && WidgetStyleInternal::countNonNumericRows() == 2,
                       "Font and Transition must be the only non-numeric style fields; a new one needs its own comparison in isSameValue" );
        static_assert( WidgetStyleInternal::isDeclarationOrder(), "UIStyleField must follow the WidgetStyle member declaration order" );
    } // namespace

    UIStyleFieldFlag UIStyleFieldTable::getFlags( UIStyleField field )
    {
        return field < UIStyleField::Count ? WidgetStyleInternal::kArrRow[field]._flags : UIStyleFieldFlag::None;
    }

    uint32 UIStyleFieldTable::getComponentCount( UIStyleField field )
    {
        return field < UIStyleField::Count ? WidgetStyleInternal::kArrRow[field]._componentCount : 0u;
    }

    void WidgetStyle::readComponents( UIStyleField field, float32 ( &outArr )[kComponentCount] ) const
    {
        if ( field < UIStyleField::Count )
            WidgetStyleInternal::loadComponents( *this, WidgetStyleInternal::getRow( field ), outArr );
    }

    void WidgetStyle::writeComponents( UIStyleField field, const float32 ( &arr )[kComponentCount] )
    {
        const uint32 componentCount = UIStyleFieldTable::getComponentCount( field );
        if ( componentCount == 0 )
            return;
        uint8* pBase = reinterpret_cast<uint8*>( this );
        Memory::copy( pBase + WidgetStyleInternal::getRow( field )._offset, arr, componentCount * sizeof( float32 ) );
    }

    void WidgetStyle::copyFieldFrom( const WidgetStyle& source, UIStyleField field )
    {
        const uint32 componentCount = UIStyleFieldTable::getComponentCount( field );
        if ( componentCount > 0 )
        {
            // 두 값이 같은 형식이라 같은 오프셋이다 — 성분 배열을 거치지 않고 표를 한 번만 읽어 옮긴다.
            const size_t offset = WidgetStyleInternal::getRow( field )._offset;
            Memory::copy( reinterpret_cast<uint8*>( this ) + offset, reinterpret_cast<const uint8*>( &source ) + offset, componentCount * sizeof( float32 ) );
        }
        else if ( field == UIStyleField::Font )
        {
            _font = source._font;
        }
        else if ( field == UIStyleField::Transition )
        {
            _transition = source._transition; // 수치가 아닌 필드는 이 둘뿐이다(WidgetStyleInternal 의 static_assert)
        }
    }

    bool UIStyleFieldTable::tryGetField( string_view name, UIStyleField& outField )
    {
        const PropertyListView listProperty = WidgetStyle::StaticType()->getProperties();
        const uint32           fieldCount   = MathUtil::min( static_cast<uint32>( listProperty.size() ), static_cast<uint32>( UIStyleField::Count ) );
        for ( uint32 index = 0; index < fieldCount; ++index )
        {
            if ( hashed_string::matchesWrittenName( name, listProperty[index]._name.view() ) )
            {
                outField = static_cast<UIStyleField>( index );
                return true;
            }
        }
        return false;
    }

    uint32 UIComputedStyle::computeChangedProperties( const UIComputedStyle* pOld, const UIComputedStyle* pNew )
    {
        if ( pOld == pNew )
            return 0;
        // 한쪽이 없으면 다른 쪽이 정한 필드가 모두 바뀐 필드다. 빈 스타일 정적 객체는 두지 않는다. 텍스트 필드(폰트, 전환)가 힙을 잡아
        // 처음 부른 프레임의 태그(UI)로 프로세스 끝까지 남기 때문이다.
        if ( pOld == nullptr || pNew == nullptr )
            return ( pOld != nullptr ? pOld->_setMask : 0u ) | ( pNew != nullptr ? pNew->_setMask : 0u );
        const UIComputedStyle& oldStyle = *pOld;
        const UIComputedStyle& newStyle = *pNew;
        uint32                 changed  = oldStyle._setMask ^ newStyle._setMask;
        const uint32           both     = oldStyle._setMask & newStyle._setMask;
        for ( const UIStyleField field : EnumRange<UIStyleField>{} )
        {
            const uint32 bit = UIStyleFieldTable::makeBit( field );
            if ( ( both & bit ) != 0 && WidgetStyleInternal::isSameValue( oldStyle._value, newStyle._value, field ) == false )
                changed |= bit;
        }
        return changed;
    }
} // namespace sw
