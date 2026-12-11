#include "pch.h"

#include "Engine/UI/Binding/UIBindingValue.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/UI/WidgetTree/Widget.h"

#include "Foundation/Reflection/ReflectBuiltinClass.h"
#include "Foundation/Reflection/ReflectValueBinding.h"
#include "Foundation/Reflection/ReflectedValue.h"
#include "Foundation/Reflection/TypeInfo.h"
#include "Foundation/Reflection/TypeRegistry.h"

namespace sw
{
    namespace
    {
        struct UIBindingValueInternal
        {
            /** @brief 숫자 내장 타입 한 줄의 읽기 · 쓰기입니다. */
            struct NumberOps
            {
                float64 ( *pRead )( const void* pValue );
                bool ( *pWrite )( void* pValue, float64 number ); ///< 바뀌었으면 true 입니다.
                bool bInteger;
            };

            template <typename NumberType>
            static float64 readNumber( const void* pValue )
            {
                if constexpr ( kIsPackedValue<NumberType> )
                    return static_cast<float64>( PackedValueTraits<NumberType>::toFloats( *static_cast<const NumberType*>( pValue ) )._arrValue[0] );
                else
                    return static_cast<float64>( *static_cast<const NumberType*>( pValue ) );
            }

            /**
             * @brief 유한한 @p number 를 필드 타입이 담는 범위로 잘라 바꿉니다. 정수는 반올림한 뒤 자릅니다.
             * @details 바인딩 값은 뷰모델 · 설정 · 변환기에서 오므로 범위 밖 float64 를 그대로 캐스트하면 정의되지 않은 동작이다. int64 · uint64 의 max 는
             *          float64 로 바꾸면 2^63 · 2^64 로 올라가므로 상한은 `>=` 로 비교하고 max 를 직접 넣는다.
             */
            template <typename NumberType>
            [[nodiscard]] static NumberType clampToField( const float64 number )
            {
                if constexpr ( kIsPackedValue<NumberType> )
                {
                    using Traits = PackedValueTraits<NumberType>;
                    PackedFloats floats{};
                    floats._arrValue[0] = static_cast<float32>( MathUtil::clamp( number, static_cast<float64>( Traits::kRangeMin ), static_cast<float64>( Traits::kRangeMax ) ) );
                    return Traits::fromFloats( floats );
                }
                else if constexpr ( std::is_integral_v<NumberType> )
                {
                    const float64 rounded = MathUtil::round( number );
                    if ( rounded >= static_cast<float64>( std::numeric_limits<NumberType>::max() ) )
                        return std::numeric_limits<NumberType>::max();
                    if ( rounded <= static_cast<float64>( std::numeric_limits<NumberType>::lowest() ) )
                        return std::numeric_limits<NumberType>::lowest();
                    return static_cast<NumberType>( rounded );
                }
                else
                {
                    const float64 limit = static_cast<float64>( std::numeric_limits<NumberType>::max() );
                    return static_cast<NumberType>( MathUtil::clamp( number, -limit, limit ) );
                }
            }

            /** @brief NaN · 무한대는 거절하고, 유한한 값은 필드 범위로 잘라 씁니다. 바뀌었으면 true 입니다. */
            template <typename NumberType>
            [[nodiscard]] static bool writeNumber( void* pValue, const float64 number )
            {
                if ( std::isfinite( number ) == false )
                    return false;
                NumberType&      field = *static_cast<NumberType*>( pValue );
                const NumberType value = clampToField<NumberType>( number );
                if ( std::memcmp( &field, &value, sizeof( NumberType ) ) == 0 )
                    return false;
                field = value;
                return true;
            }

            template <typename NumberType>
            static constexpr NumberOps makeNumberOps()
            {
                return NumberOps{ &readNumber<NumberType>, &writeNumber<NumberType>, std::is_integral_v<NumberType> };
            }

            /** @brief 내장 타입 표의 줄마다 하나입니다. 숫자 갈래가 아닌 줄은 비어 있습니다(`pRead == nullptr`). */
            static const NumberOps kArrNumberOps[];

            /** @brief 내장 숫자 타입의 표 줄입니다. 숫자 타입이 아니면 nullptr 입니다. */
            [[nodiscard]] static const NumberOps* findNumberOps( const ReflectBuiltinIndex builtinIndex )
            {
                if ( ReflectBuiltinIndex::kCount <= builtinIndex ) // kNone
                    return nullptr;
                const NumberOps& ops = kArrNumberOps[static_cast<size_t>( builtinIndex )];
                return ops.pRead != nullptr ? &ops : nullptr;
            }

            /** @brief 종류 하나의 경로 필드 읽기 · 쓰기입니다(종류 이름은 `getEnumName`). @p owner 는 잎 프로퍼티를 가진 객체, @p value 는 잎 필드 주소, @p builtinIndex 는 잎의 내장 타입 자리입니다. */
            struct KindOps
            {
                ReflectBuiltinClass kind; ///< 이 줄의 종류입니다. 줄 위치가 이 값과 같은지 static_assert 로 본다
                UIBindingValue ( *pRead )( const PropertyInfo& leaf, ObjectAddress owner, ValueAddress value, ReflectBuiltinIndex builtinIndex );
                bool ( *pWrite )( const PropertyInfo& leaf, MutableObjectAddress owner, MutableValueAddress value, ReflectBuiltinIndex builtinIndex, const UIBindingValue& newValue ); ///< 바뀌었으면 true 입니다.
            };

            static UIBindingValue     readNone( const PropertyInfo&, ObjectAddress, ValueAddress, ReflectBuiltinIndex ) { return {}; }
            [[nodiscard]] static bool writeNone( const PropertyInfo&, MutableObjectAddress, MutableValueAddress, ReflectBuiltinIndex, const UIBindingValue& ) { return false; }

            static UIBindingValue readBool( const PropertyInfo&, ObjectAddress, const ValueAddress value, ReflectBuiltinIndex )
            {
                return UIBindingValue::makeBool( *static_cast<const bool*>( value.get() ) );
            }
            [[nodiscard]] static bool writeBool( const PropertyInfo&, MutableObjectAddress, const MutableValueAddress target, ReflectBuiltinIndex, const UIBindingValue& value )
            {
                if ( value._kind != ReflectBuiltinClass::Bool && value._kind != ReflectBuiltinClass::Number )
                    return false;
                bool&      field  = *static_cast<bool*>( target.get() );
                const bool bValue = value.toBool();
                if ( field == bValue )
                    return false;
                field = bValue;
                return true;
            }

            static UIBindingValue readNumberKind( const PropertyInfo& leaf, ObjectAddress, const ValueAddress value, ReflectBuiltinIndex builtinIndex )
            {
                // Number 로 분류한 필드다 — 내장 숫자는 표 줄, 시간 길이는 칸 단위로 센 수(`PropertyInfo::readNumber`)
                const NumberOps* pOps = findNumberOps( builtinIndex );
                if ( pOps != nullptr )
                    return UIBindingValue::makeNumber( pOps->pRead( value.get() ), pOps->bInteger );
                float64 number = 0.0;
                return UIBindingValue::makeNumber( leaf.readNumber( builtinIndex, value.get(), number ) ? number : 0.0, false );
            }
            [[nodiscard]] static bool writeNumberKind( const PropertyInfo& leaf, MutableObjectAddress, const MutableValueAddress target, ReflectBuiltinIndex builtinIndex, const UIBindingValue& value )
            {
                if ( value._kind != ReflectBuiltinClass::Bool && value._kind != ReflectBuiltinClass::Number )
                    return false;
                const NumberOps* pOps = findNumberOps( builtinIndex );
                if ( pOps != nullptr )
                    return pOps->pWrite( target.get(), value.toNumber() );
                // 바뀐 때만 true 다(표 줄의 쓰기와 같은 약속)
                float64 current = 0.0;
                if ( leaf.readNumber( builtinIndex, target.get(), current ) == false || current == value.toNumber() )
                    return false;
                return leaf.writeNumber( builtinIndex, target.get(), value.toNumber() );
            }

            static UIBindingValue readText( const PropertyInfo&, ObjectAddress, const ValueAddress value, ReflectBuiltinIndex builtinIndex )
            {
                if ( builtinIndex == ReflectBuiltinIndex::khashed_string )
                    return UIBindingValue::makeText( static_cast<const hashed_string*>( value.get() )->c_str() );
                return UIBindingValue::makeText( *static_cast<const string*>( value.get() ) );
            }
            [[nodiscard]] static bool writeText( const PropertyInfo&, MutableObjectAddress, const MutableValueAddress target, ReflectBuiltinIndex builtinIndex, const UIBindingValue& value )
            {
                const string text = value.toText();
                if ( builtinIndex == ReflectBuiltinIndex::khashed_string )
                {
                    hashed_string& field = *static_cast<hashed_string*>( target.get() );
                    if ( field.isEqual( hashed_string( text ), TextCase::Exact ) )
                        return false;
                    field = hashed_string( text );
                    return true;
                }
                string& field = *static_cast<string*>( target.get() );
                if ( field == text )
                    return false;
                field = text;
                return true;
            }

            static UIBindingValue readOther( const PropertyInfo& leaf, const ObjectAddress owner, ValueAddress, ReflectBuiltinIndex )
            {
                UIBindingValue value = UIBindingValue::makeText( PropertySerializer::formatPropertyText( leaf, owner, SerializeContext::getDefault( SerializePurpose::Authoring ) ) );
                value._kind          = ReflectBuiltinClass::Other;
                return value;
            }
            [[nodiscard]] static bool writeOther( const PropertyInfo& leaf, const MutableObjectAddress owner, MutableValueAddress, ReflectBuiltinIndex, const UIBindingValue& value )
            {
                if ( value._kind != ReflectBuiltinClass::Other && value._kind != ReflectBuiltinClass::Text )
                    return false;
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                if ( PropertySerializer::formatPropertyText( leaf, owner, context ) == value._text )
                    return false;
                return PropertySerializer::applyPropertyText( leaf, owner, value._text, context );
            }

            /** @brief 종류(`ReflectBuiltinClass`)의 수입니다. 종류는 맨 끝에 더하고 여기의 마지막 종류를 바꾼다. 값 변환(`toBool` · `toNumber` · `toText`)은 switch 라 새 종류가 빠지면 -Werror=switch 가 알린다. */
            static constexpr uint32 kKindCount = static_cast<uint32>( kEnumCount<ReflectBuiltinClass> );

            /** @brief 종류 표입니다. 줄 순서는 `ReflectBuiltinClass` 의 값 순서와 같다. 종류를 더하면 여기에 한 줄을 더한다. */
            static const KindOps kArrKindOps[];

            /** @brief 종류의 줄입니다. 범위 밖 값(깨진 메모리 · 캐스트)은 'none' 줄로 떨어진다(이름 "none", 읽기 {}, 쓰기 false). */
            [[nodiscard]] static const KindOps& getKindOps( ReflectBuiltinClass kind )
            {
                const uint32 index = static_cast<uint32>( kind );
                return index < UIBindingValueInternal::kKindCount ? kArrKindOps[index] : kArrKindOps[static_cast<uint32>( ReflectBuiltinClass::None )];
            }

            /** @brief 종류 표의 줄마다 줄 위치가 그 줄의 종류 값과 같으면 true 입니다. 열거 순서가 바뀌어도 개수가 같으면 크기 검사만으로는 못 잡는다. */
            static constexpr bool isKindRowListOrdered();
        };

        /** @brief 내장 타입 줄 하나의 숫자 읽기 · 쓰기입니다. 숫자 갈래(`ReflectBuiltinClass::Number`)가 아니면 빈 줄입니다. */
        template <typename T>
        constexpr UIBindingValueInternal::NumberOps makeRowNumberOps()
        {
            if constexpr ( getReflectBuiltinClass<T>() == ReflectBuiltinClass::Number )
                return UIBindingValueInternal::makeNumberOps<T>();
            else
                return UIBindingValueInternal::NumberOps{ nullptr, nullptr, false };
        }

        // 줄 순서는 ReflectBuiltinIndex 와 같다(같은 파일을 같은 순서로 include). 분류(`classifyType`)가 쓰는 갈래와 이 표가 같은 `getReflectBuiltinClass` 를 본다.
        constexpr UIBindingValueInternal::NumberOps UIBindingValueInternal::kArrNumberOps[] = {
#define SW_REFLECT_BUILTIN_TYPE( Canon, CppType, ... ) makeRowNumberOps<CppType>(),
#include "Foundation/Reflection/ReflectBuiltins.xxx"
#undef SW_REFLECT_BUILTIN_TYPE
        };
        static_assert( SW_COUNT_OF( UIBindingValueInternal::kArrNumberOps ) == static_cast<size_t>( ReflectBuiltinIndex::kCount ), "number table must have one row per ReflectBuiltins.xxx type" );

        constexpr UIBindingValueInternal::KindOps UIBindingValueInternal::kArrKindOps[] = {
            {  ReflectBuiltinClass::None,       &UIBindingValueInternal::readNone,       &UIBindingValueInternal::writeNone},
            {  ReflectBuiltinClass::Bool,       &UIBindingValueInternal::readBool,       &UIBindingValueInternal::writeBool},
            {ReflectBuiltinClass::Number, &UIBindingValueInternal::readNumberKind, &UIBindingValueInternal::writeNumberKind},
            {  ReflectBuiltinClass::Text,       &UIBindingValueInternal::readText,       &UIBindingValueInternal::writeText},
            { ReflectBuiltinClass::Other,      &UIBindingValueInternal::readOther,      &UIBindingValueInternal::writeOther},
        };
        static_assert( SW_COUNT_OF( UIBindingValueInternal::kArrKindOps ) == UIBindingValueInternal::kKindCount, "kind table must have one row per ReflectBuiltinClass" );

        constexpr bool UIBindingValueInternal::isKindRowListOrdered()
        {
            for ( uint32 index = 0; index < UIBindingValueInternal::kKindCount; ++index )
            {
                if ( static_cast<uint32>( kArrKindOps[index].kind ) != index )
                    return false;
            }
            return true;
        }
        static_assert( UIBindingValueInternal::isKindRowListOrdered(), "kind table rows must follow the ReflectBuiltinClass value order" );
    } // namespace
} // namespace sw

namespace sw
{
    UIBindingValue UIBindingValue::makeBool( bool bValue )
    {
        UIBindingValue value{};
        value._kind   = ReflectBuiltinClass::Bool;
        value._bValue = bValue;
        return value;
    }

    UIBindingValue UIBindingValue::makeNumber( float64 number, bool bInteger )
    {
        UIBindingValue value{};
        value._kind     = ReflectBuiltinClass::Number;
        value._number   = number;
        value._bInteger = bInteger;
        return value;
    }

    UIBindingValue UIBindingValue::makeText( string_view text )
    {
        UIBindingValue value{};
        value._kind = ReflectBuiltinClass::Text;
        value._text = string( text );
        return value;
    }

    bool UIBindingValue::toBool() const
    {
        switch ( _kind )
        {
            case ReflectBuiltinClass::Bool:
                return _bValue;
            case ReflectBuiltinClass::Number:
                return _number != 0.0;
            case ReflectBuiltinClass::Text:
            case ReflectBuiltinClass::Other:
                return _text.empty() == false;
            case ReflectBuiltinClass::None:
            case ReflectBuiltinClass::Count:
                return false;
        }
        return false;
    }

    float64 UIBindingValue::toNumber() const
    {
        switch ( _kind )
        {
            case ReflectBuiltinClass::Bool:
                return _bValue ? 1.0 : 0.0;
            case ReflectBuiltinClass::Number:
                return _number;
            case ReflectBuiltinClass::Text:
            case ReflectBuiltinClass::Other:
            case ReflectBuiltinClass::None:
            case ReflectBuiltinClass::Count:
                return 0.0;
        }
        return 0.0;
    }

    bool UIBindingValue::isSameValue( const UIBindingValue& other ) const
    {
        if ( _kind != other._kind )
            return false;
        switch ( _kind )
        {
            case ReflectBuiltinClass::Bool:
                return _bValue == other._bValue;
            case ReflectBuiltinClass::Number:
                return _bInteger == other._bInteger && Memory::compare( &_number, &other._number, sizeof( _number ) ) == 0;
            case ReflectBuiltinClass::Text:
            case ReflectBuiltinClass::Other:
                return _text == other._text;
            case ReflectBuiltinClass::None:
            case ReflectBuiltinClass::Count:
                return true;
        }
        return false;
    }

    string UIBindingValue::toText() const
    {
        switch ( _kind )
        {
            case ReflectBuiltinClass::Bool:
            {
                return _bValue ? "true" : "false";
            }
            case ReflectBuiltinClass::Number:
            {
                utf8 arrBuffer[constant::buffer::kMax64];
                if ( _bInteger )
                    StringUtil::formatNumber( arrBuffer, sizeof( arrBuffer ), MathUtil::roundToInt<int64>( _number ) );
                else
                    StringUtil::formatNumber( arrBuffer, sizeof( arrBuffer ), _number );
                return arrBuffer;
            }
            case ReflectBuiltinClass::Text:
            case ReflectBuiltinClass::Other:
            {
                return _text;
            }
            case ReflectBuiltinClass::None:
            case ReflectBuiltinClass::Count:
            {
                return {};
            }
        }
        return {};
    }
} // namespace sw

namespace sw
{
    bool UIPropertyPath::isValid() const
    {
        if ( _listProperty.empty() )
            return false;
        for ( const PropertyHandle& handle : _listProperty )
        {
            if ( handle.find() == nullptr )
                return false;
        }
        return true;
    }

    const hashed_string& UIPropertyPath::getLeafTypeName() const
    {
        return getLeafProperty()._typeName;
    }

    void* UIPropertyPath::findLeafOwner( void* pRoot ) const
    {
        void* pOwner = pRoot;
        for ( uint32 index = 0; index + 1 < static_cast<uint32>( _listProperty.size() ) && pOwner != nullptr; ++index )
        {
            pOwner = _listProperty[index].get().getRawPointer( pOwner );
        }
        return pOwner;
    }

    const void* UIPropertyPath::findLeafOwner( const void* pRoot ) const
    {
        return findLeafOwner( const_cast<void*>( pRoot ) );
    }
} // namespace sw

namespace sw
{
    ReflectBuiltinClass UIBindingValue::classifyType( const ReflectBuiltinIndex builtinIndex )
    {
        // 갈래는 내장 타입 표가 정한다 — 숫자 읽기 · 쓰기 표(`kArrNumberOps`)도 같은 갈래로 채워지므로 Number 인데 줄이 없는 타입은 없다.
        return ReflectBuiltinInfo::getBuiltinClass( builtinIndex );
    }

    bool UIBindingValue::canConvert( ReflectBuiltinClass from, ReflectBuiltinClass to )
    {
        if ( from == ReflectBuiltinClass::None || to == ReflectBuiltinClass::None )
            return false;
        if ( to == ReflectBuiltinClass::Text )
            return true;
        const bool bFromScalar = from == ReflectBuiltinClass::Bool || from == ReflectBuiltinClass::Number;
        const bool bToScalar   = to == ReflectBuiltinClass::Bool || to == ReflectBuiltinClass::Number;
        return bFromScalar && bToScalar;
    }

    expected<void> UIBindingValue::resolvePath( const TypeInfo& type, string_view path, UIPropertyPath& outPath )
    {
        outPath                 = UIPropertyPath{};
        const TypeInfo* pType   = &type;
        size_t          begin   = 0;
        bool            bIsLast = false;
        while ( bIsLast == false )
        {
            const size_t      dot     = path.find( '.', begin );
            const string_view segment = path.substr( begin, dot == string_view::npos ? string_view::npos : dot - begin );
            bIsLast                   = dot == string_view::npos;
            if ( pType == nullptr )
            {
                outPath = UIPropertyPath{};
                return unexpected( Error{ ErrorKind::InvalidArgument, "the path goes through a field that is not a reflected struct", path } );
            }
            const PropertyInfo* pProperty = pType->findPropertyInHierarchy( hashed_string( segment ) );
            if ( pProperty == nullptr )
            {
                outPath = UIPropertyPath{};
                return unexpected( Error{ ErrorKind::NotFound, "the type has no property of that name", pType->_name.c_str() }.appendDetail( "." ).appendDetail( segment ) );
            }
            if ( pProperty->_bIsContainer == SW_TRUE && bIsLast == false )
            {
                outPath = UIPropertyPath{};
                return unexpected( Error{ ErrorKind::Unsupported, "the path goes through a container", path } );
            }
            outPath._listProperty.push_back( PropertyHandle::of( *pType, *pProperty ) );
            if ( bIsLast == false )
            {
                pType = pProperty->resolveValueFacts( engine::getSubsystem<TypeRegistry>() )._pType;
                begin = dot + 1;
            }
        }
        const PropertyInfo&       leaf         = outPath.getLeafProperty();
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueFacts( engine::getSubsystem<TypeRegistry>() )._builtinIndex;
        if ( leaf._bIsContainer == SW_TRUE )
            outPath._kind = ReflectBuiltinClass::Other;
        else
            outPath._kind = leaf.isNumber( builtinIndex ) ? ReflectBuiltinClass::Number : classifyType( builtinIndex ); // 시간 길이는 칸 단위로 센 수다
        return {};
    }

    expected<void> UIBindingValue::resolveWidgetTarget( const TypeInfo& type, string_view path, UIPropertyPath& outPath )
    {
        expected<void> resolved = resolvePath( type, path, outPath );
        if ( resolved.has_value() == false )
            return resolved;
        if ( Widget::isIdentityProperty( outPath.getRootProperty() ) )
        {
            outPath = UIPropertyPath{};
            return unexpected( Error{ ErrorKind::Unsupported, "a widget's name identifies it in the tree and cannot be bound or animated", path } );
        }
        return {};
    }

    UIBindingValue UIBindingValue::readValue( const UIPropertyPath& path, const void* pRoot )
    {
        const void* pOwner = path.isValid() ? path.findLeafOwner( pRoot ) : nullptr;
        if ( pOwner == nullptr )
            return {};
        const PropertyInfo& leaf = path.getLeafProperty();
        if ( leaf._bIsContainer == SW_TRUE )
            return {};
        if ( leaf._bIsBitField == SW_TRUE )
            return UIBindingValue::makeBool( leaf.getValue<bool>( pOwner ) );
        const void*               pValue       = leaf.getRawPointer( pOwner );
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueFacts( engine::getSubsystem<TypeRegistry>() )._builtinIndex; // 숫자 · 글 갈래만 보고, 그 갈래는 내장 타입에서만 나온다
        return UIBindingValueInternal::getKindOps( path._kind ).pRead( leaf, ObjectAddress{ pOwner }, ValueAddress{ pValue }, builtinIndex );
    }

    bool UIBindingValue::writeValue( const UIPropertyPath& path, void* pRoot, const UIBindingValue& value )
    {
        void* pOwner = path.isValid() ? path.findLeafOwner( pRoot ) : nullptr;
        if ( pOwner == nullptr || value._kind == ReflectBuiltinClass::None )
            return false;
        const PropertyInfo& leaf = path.getLeafProperty();
        if ( leaf._bIsContainer == SW_TRUE )
            return false;
        if ( leaf._bIsBitField == SW_TRUE )
        {
            const bool bValue = value.toBool();
            if ( leaf.getValue<bool>( pOwner ) == bValue )
                return false;
            leaf.setValue<bool>( static_cast<uint8*>( pOwner ), bValue );
            return true;
        }
        void*                     pValue       = leaf.getRawPointer( pOwner );
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueFacts( engine::getSubsystem<TypeRegistry>() )._builtinIndex; // 숫자 · 글 갈래만 보고, 그 갈래는 내장 타입에서만 나온다
        return UIBindingValueInternal::getKindOps( path._kind ).pWrite( leaf, MutableObjectAddress{ pOwner }, MutableValueAddress{ pValue }, builtinIndex, value );
    }

    bool UIBindingValue::copyValue( const UIPropertyPath& sourcePath, const void* pSourceRoot, const UIPropertyPath& targetPath, void* pTargetRoot )
    {
        UIBindingValue value = readValue( sourcePath, pSourceRoot );
        if ( value._kind == ReflectBuiltinClass::Other && targetPath._kind == ReflectBuiltinClass::Text )
            value._kind = ReflectBuiltinClass::Text;
        return writeValue( targetPath, pTargetRoot, value );
    }
} // namespace sw
