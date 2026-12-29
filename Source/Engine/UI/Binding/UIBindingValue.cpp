#include "pch.h"

#include "Engine/UI/Binding/UIBindingValue.h"

#include "Core/Base/Constants.h"
#include "Core/Container/EnumArray.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/UI/WidgetTree/Widget.h"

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
            /** @brief 종류 하나의 경로 필드 읽기 · 쓰기입니다(종류 이름은 `EnumNameCache::getEnumName`). @p owner 는 잎 프로퍼티를 가진 객체, @p value 는 잎 필드 주소, @p builtinIndex 는 잎의 내장 타입 자리입니다. */
            struct TypeOps
            {
                bool _bScalar;  ///< 수 · 불리언으로 읽는 값(수 칸에 쓸 수 있다)
                bool _bTextual; ///< 글로 든 값(Other 칸에 글로 쓸 수 있다)
                bool ( *_pToBool )( const UIBindingValue& value );
                float64 ( *_pToNumber )( const UIBindingValue& value );
                bool ( *_pIsSameValue )( const UIBindingValue& value, const UIBindingValue& other ); ///< 같은 종류끼리만 부른다
                string ( *_pToText )( const UIBindingValue& value );
                UIBindingValue ( *pRead )( const PropertyInfo& leaf, ObjectAddress owner, ValueAddress value, ReflectBuiltinIndex builtinIndex );
                bool ( *pWrite )( const PropertyInfo& leaf, MutableObjectAddress owner, MutableValueAddress value, ReflectBuiltinIndex builtinIndex, const UIBindingValue& newValue ); ///< 바뀌었으면 true 입니다.
            };

            static bool    returnFalse( const UIBindingValue& ) { return false; }
            static float64 returnZero( const UIBindingValue& ) { return 0.0; }
            static string  returnEmptyText( const UIBindingValue& ) { return {}; }
            static bool    returnSame( const UIBindingValue&, const UIBindingValue& ) { return true; }

            static bool    boolToBool( const UIBindingValue& value ) { return value._bValue; }
            static float64 boolToNumber( const UIBindingValue& value ) { return value._bValue ? 1.0 : 0.0; }
            static bool    isSameBool( const UIBindingValue& value, const UIBindingValue& other ) { return value._bValue == other._bValue; }
            static string  boolToText( const UIBindingValue& value ) { return value._bValue ? "true" : "false"; }

            static bool    numberToBool( const UIBindingValue& value ) { return value._number != 0.0; }
            static float64 numberToNumber( const UIBindingValue& value ) { return value._number; }
            static bool    isSameNumber( const UIBindingValue& value, const UIBindingValue& other )
            {
                return value._bInteger == other._bInteger && Memory::compare( &value._number, &other._number, sizeof( value._number ) ) == 0;
            }
            static string numberToText( const UIBindingValue& value )
            {
                utf8 arrBuffer[constant::buffer::kMax64];
                if ( value._bInteger )
                    StringUtil::formatNumber( arrBuffer, sizeof( arrBuffer ), MathUtil::roundToInt<int64>( value._number ) );
                else
                    StringUtil::formatNumber( arrBuffer, sizeof( arrBuffer ), value._number );
                return arrBuffer;
            }

            static bool   textToBool( const UIBindingValue& value ) { return value._text.empty() == false; }
            static bool   isSameText( const UIBindingValue& value, const UIBindingValue& other ) { return value._text == other._text; }
            static string textToText( const UIBindingValue& value ) { return value._text; }

            static UIBindingValue     readNone( const PropertyInfo&, ObjectAddress, ValueAddress, ReflectBuiltinIndex ) { return {}; }
            [[nodiscard]] static bool writeNone( const PropertyInfo&, MutableObjectAddress, MutableValueAddress, ReflectBuiltinIndex, const UIBindingValue& ) { return false; }

            static UIBindingValue readBool( const PropertyInfo&, ObjectAddress, const ValueAddress value, ReflectBuiltinIndex )
            {
                return UIBindingValue::makeBool( *static_cast<const bool*>( value.get() ) );
            }
            [[nodiscard]] static bool writeBool( const PropertyInfo&, MutableObjectAddress, const MutableValueAddress target, ReflectBuiltinIndex, const UIBindingValue& value )
            {
                if ( getTypeOps( value._type )._bScalar == false )
                    return false;
                bool&      bField = *static_cast<bool*>( target.get() );
                const bool bValue = value.toBool();
                if ( bField == bValue )
                    return false;
                bField = bValue;
                return true;
            }

            static UIBindingValue readNumber( const PropertyInfo& leaf, ObjectAddress, const ValueAddress value, ReflectBuiltinIndex builtinIndex )
            {
                // Number 로 분류한 필드다 — 내장 숫자는 그 값, 시간 길이는 칸 단위로 센 수(`PropertyInfo::readNumber`)
                float64 number = 0.0;
                return UIBindingValue::makeNumber( leaf.readNumber( builtinIndex, value.get(), number ) ? number : 0.0, ReflectBuiltinInfo::isBuiltinInteger( builtinIndex ) );
            }
            [[nodiscard]] static bool writeNumber( const PropertyInfo& leaf, MutableObjectAddress, const MutableValueAddress target, ReflectBuiltinIndex builtinIndex, const UIBindingValue& value )
            {
                if ( getTypeOps( value._type )._bScalar == false )
                    return false;
                const float64 number  = value.toNumber();
                float64       current = 0.0;
                if ( MathUtil::isFinite( number ) == false || leaf.readNumber( builtinIndex, target.get(), current ) == false )
                    return false;
                // 바인딩 값은 뷰모델 · 설정 · 변환기에서 와 필드 형식의 범위를 넘을 수 있어, 내장 숫자는 끝 값으로 잘라 쓴다. 시간 길이는 칸 단위 변환이 맡는다.
                const bool bWritten = ReflectBuiltinInfo::getBuiltinType( builtinIndex ) == ReflectBuiltinType::Number ? ReflectBuiltinInfo::writeNumberClamped( builtinIndex, target.get(), number )
                                                                                                                       : leaf.writeNumber( builtinIndex, target.get(), number );
                // 바뀐 때만 true 다 — 자르고 반올림한 뒤의 값으로 본다
                float64 written = current;
                return bWritten && leaf.readNumber( builtinIndex, target.get(), written ) && written != current;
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
                    hashed_string&      field = *static_cast<hashed_string*>( target.get() );
                    const hashed_string interned( text ); // 이름 풀 조회를 한 번만 한다
                    if ( field.isEqual( interned, TextCase::Exact ) )
                        return false;
                    field = interned;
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
                value._type          = ReflectBuiltinType::Other;
                return value;
            }
            [[nodiscard]] static bool writeOther( const PropertyInfo& leaf, const MutableObjectAddress owner, MutableValueAddress, ReflectBuiltinIndex, const UIBindingValue& value )
            {
                if ( getTypeOps( value._type )._bTextual == false )
                    return false;
                const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
                if ( PropertySerializer::formatPropertyText( leaf, owner, context ) == value._text )
                    return false;
                return PropertySerializer::applyPropertyText( leaf, owner, value._text, context );
            }

            /** @brief 종류의 줄입니다. 범위 밖 값(깨진 메모리 · 캐스트)은 'none' 줄로 떨어진다(이름 "none", 읽기 {}, 쓰기 false). */
            [[nodiscard]] static const TypeOps& getTypeOps( ReflectBuiltinType type );
        };

        using Ops = UIBindingValueInternal;

        // 칸 차례는 `TypeOps` 선언 차례다: 수로 읽나, 글인가, toBool, toNumber, 같은 값, toText, 읽기, 쓰기
        // clang-format off
        constexpr auto kArrTypeOp = EnumArray<ReflectBuiltinType, UIBindingValueInternal::TypeOps>::makeKeyed( {
            { ReflectBuiltinType::None,   { false, false, &Ops::returnFalse,  &Ops::returnZero,     &Ops::returnSame,   &Ops::returnEmptyText, &Ops::readNone,   &Ops::writeNone } },
            { ReflectBuiltinType::Bool,   { true,  false, &Ops::boolToBool,   &Ops::boolToNumber,   &Ops::isSameBool,   &Ops::boolToText,      &Ops::readBool,   &Ops::writeBool } },
            { ReflectBuiltinType::Number, { true,  false, &Ops::numberToBool, &Ops::numberToNumber, &Ops::isSameNumber, &Ops::numberToText,    &Ops::readNumber, &Ops::writeNumber } },
            { ReflectBuiltinType::Text,   { false, true,  &Ops::textToBool,   &Ops::returnZero,     &Ops::isSameText,   &Ops::textToText,      &Ops::readText,   &Ops::writeText } },
            { ReflectBuiltinType::Other,  { false, true,  &Ops::textToBool,   &Ops::returnZero,     &Ops::isSameText,   &Ops::textToText,      &Ops::readOther,  &Ops::writeOther } },
        } );
        // clang-format on

        const UIBindingValueInternal::TypeOps& UIBindingValueInternal::getTypeOps( ReflectBuiltinType type )
        {
            return type < ReflectBuiltinType::Count ? kArrTypeOp[type] : kArrTypeOp[ReflectBuiltinType::None];
        }
    } // namespace

    UIBindingValue UIBindingValue::makeBool( bool bValue )
    {
        UIBindingValue value{};
        value._type   = ReflectBuiltinType::Bool;
        value._bValue = bValue;
        return value;
    }

    UIBindingValue UIBindingValue::makeNumber( float64 number, bool bInteger )
    {
        UIBindingValue value{};
        value._type     = ReflectBuiltinType::Number;
        value._number   = number;
        value._bInteger = bInteger;
        return value;
    }

    UIBindingValue UIBindingValue::makeText( string_view text )
    {
        UIBindingValue value{};
        value._type = ReflectBuiltinType::Text;
        value._text = string( text );
        return value;
    }

    bool UIBindingValue::toBool() const
    {
        return UIBindingValueInternal::getTypeOps( _type )._pToBool( *this );
    }

    float64 UIBindingValue::toNumber() const
    {
        return UIBindingValueInternal::getTypeOps( _type )._pToNumber( *this );
    }

    bool UIBindingValue::isSameValue( const UIBindingValue& other ) const
    {
        return _type == other._type && UIBindingValueInternal::getTypeOps( _type )._pIsSameValue( *this, other );
    }

    string UIBindingValue::toText() const
    {
        return UIBindingValueInternal::getTypeOps( _type )._pToText( *this );
    }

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

    bool UIBindingValue::canConvert( ReflectBuiltinType from, ReflectBuiltinType to )
    {
        if ( from == ReflectBuiltinType::None || to == ReflectBuiltinType::None )
            return false;
        if ( to == ReflectBuiltinType::Text )
            return true;
        return UIBindingValueInternal::getTypeOps( from )._bScalar && UIBindingValueInternal::getTypeOps( to )._bScalar;
    }

    expected<void> UIBindingValue::resolvePath( const TypeInfo& type, string_view path, UIPropertyPath& outPath )
    {
        outPath                = UIPropertyPath{};
        const TypeInfo* pType  = &type;
        size_t          cursor = 0;
        string_view     segment;
        while ( StringUtil::takeToken( path, cursor, ".", StringSplitParams{}, segment ) )
        {
            const bool bIsLast = cursor > path.size();
            if ( pType == nullptr )
            {
                outPath = UIPropertyPath{};
                return unexpected( Error{ Error::Type::InvalidArgument, "the path goes through a field that is not a reflected struct", path } );
            }
            const PropertyInfo* pProperty = pType->findProperty( hashed_string( segment ) );
            if ( pProperty == nullptr )
            {
                outPath = UIPropertyPath{};
                return unexpected( Error{ Error::Type::NotFound, "the type has no property of that name", pType->_name.c_str() }.appendDetail( "." ).appendDetail( segment ) );
            }
            if ( pProperty->_bIsContainer == SW_TRUE && bIsLast == false )
            {
                outPath = UIPropertyPath{};
                return unexpected( Error{ Error::Type::Unsupported, "the path goes through a container", path } );
            }
            outPath._listProperty.push_back( PropertyHandle::of( *pType, *pProperty ) );
            if ( bIsLast == false )
                pType = pProperty->resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() )._pType;
        }
        const PropertyInfo&       leaf         = outPath.getLeafProperty();
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() )._builtinIndex;
        if ( leaf._bIsContainer == SW_TRUE )
            outPath._type = ReflectBuiltinType::Other;
        else
            outPath._type = leaf.isNumber( builtinIndex ) ? ReflectBuiltinType::Number : ReflectBuiltinInfo::getBuiltinType( builtinIndex ); // 시간 길이는 칸 단위로 센 수다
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
            return unexpected( Error{ Error::Type::Unsupported, "a widget's name identifies it in the tree and cannot be bound or animated", path } );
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
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() )._builtinIndex; // 숫자 · 글 갈래만 보고, 그 갈래는 내장 타입에서만 나온다
        return UIBindingValueInternal::getTypeOps( path._type ).pRead( leaf, ObjectAddress{ pOwner }, ValueAddress{ pValue }, builtinIndex );
    }

    bool UIBindingValue::writeValue( const UIPropertyPath& path, void* pRoot, const UIBindingValue& value )
    {
        void* pOwner = path.isValid() ? path.findLeafOwner( pRoot ) : nullptr;
        if ( pOwner == nullptr || value._type == ReflectBuiltinType::None )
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
        const ReflectBuiltinIndex builtinIndex = leaf.resolveValueTypes( engine::EngineScopeUtil::getSubsystem<TypeRegistry>() )._builtinIndex; // 숫자 · 글 갈래만 보고, 그 갈래는 내장 타입에서만 나온다
        return UIBindingValueInternal::getTypeOps( path._type ).pWrite( leaf, MutableObjectAddress{ pOwner }, MutableValueAddress{ pValue }, builtinIndex, value );
    }

    bool UIBindingValue::copyValue( const UIPropertyPath& sourcePath, const void* pSourceRoot, const UIPropertyPath& targetPath, void* pTargetRoot )
    {
        UIBindingValue value = readValue( sourcePath, pSourceRoot );
        if ( value._type == ReflectBuiltinType::Other && targetPath._type == ReflectBuiltinType::Text )
            value._type = ReflectBuiltinType::Text;
        return writeValue( targetPath, pTargetRoot, value );
    }
} // namespace sw
