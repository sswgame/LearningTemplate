#include "pch.h"

#include "Engine/Data/Reflection/InstancedStruct.h"

#include "Core/Base/CharUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Data/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Data/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Data/Serialization/Serializer/SerializeContext.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"

#include "Foundation/Reflection/IContainerWrapper.h"
#include "Foundation/Reflection/PropertyMetadata.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct InstancedStructInternal
        {
            /** @brief 칸 하나에 글 하나를 씁니다. 목록 칸이면 뒤에 더합니다. */
            [[nodiscard]] static bool applyToken( const PropertyInfo& prop, void* pInstance, string_view token, const SerializeContext& context )
            {
                const ISequenceContainerWrapper* const pList = PropertySerializer::findTextList( prop, context );
                if ( pList == nullptr )
                    return PropertySerializer::applyPropertyText( prop, MutableObjectAddress{ pInstance }, token, context );
                void* const pContainer = prop.getRawPointer( pInstance );
                pList->addElementDefault( pContainer );
                void* const pElement = pList->getElement( pContainer, pList->getSize( pContainer ) - 1 );
                return ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._container._elementTypeName, token, context, prop.findElementBinding() );
            }

            /** @brief 목록 칸의 글입니다. 원소를 쉼표로 잇습니다. */
            [[nodiscard]] static string formatList( const PropertyInfo& prop, const ISequenceContainerWrapper& list, const void* pInstance, const SerializeContext& context )
            {
                void* const  pContainer = prop.getRawPointer( const_cast<void*>( pInstance ) ); // 시퀀스 접근이 비 const 다 - 읽기만 한다
                string       text;
                const size_t count = list.getSize( pContainer );
                for ( size_t index = 0; index < count; ++index )
                {
                    text += index == 0 ? "" : ", ";
                    const string element = ValueSerializer::formatValueText( ValueAddress{ list.getElement( pContainer, index ) }, prop._container._elementTypeName, context, prop.findElementBinding() );
                    text += element.empty() ? string( "\"\"" ) : quoteIfNeeded( element ); // 빈 원소를 그대로 쓰면 나눔에서 버려진다
                }
                return text;
            }

            /** @brief 인자 나눔과 부딪히는 글자(`,` `;` `=` 괄호 · 따옴표 · `\`)나 앞뒤 공백이 있으면 따옴표로 싸서 돌려줍니다(`InstancedStructText::unquote` 의 짝). */
            [[nodiscard]] static string quoteIfNeeded( const string& value )
            {
                const bool bEdgeSpace = value.empty() == false && ( CharUtil::isSpace( value.front() ) || CharUtil::isSpace( value.back() ) );
                if ( bEdgeSpace == false && value.find_first_of( ",;=()\"\\" ) == string::npos )
                    return value;
                string quoted;
                quoted.push_back( InstancedStructText::kQuote );
                for ( const utf8 character : value )
                {
                    if ( character == InstancedStructText::kQuote || character == '\\' )
                        quoted.push_back( '\\' );
                    quoted.push_back( character );
                }
                quoted.push_back( InstancedStructText::kQuote );
                return quoted;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    InstancedStruct::InstancedStruct()
        : _pOps{ nullptr }
        , _pInstance{}
    {
    }

    InstancedStruct::InstancedStruct( const InstancedStructOps& ops )
        : _pOps{ &ops }
        , _pInstance{ ops._pfnCreate() }
    {
    }

    InstancedStruct::InstancedStruct( const InstancedStruct& other )
        : _pOps{ other._pOps }
        , _pInstance{ other._pInstance != nullptr ? other._pOps->_pfnClone( other._pInstance.get() ) : shared_ptr<void>{} }
    {
    }

    InstancedStruct& InstancedStruct::operator=( const InstancedStruct& other )
    {
        if ( this == &other )
            return *this;
        _pOps      = other._pOps;
        _pInstance = other._pInstance != nullptr ? other._pOps->_pfnClone( other._pInstance.get() ) : shared_ptr<void>{};
        return *this;
    }

    const TypeInfo* InstancedStruct::getType() const
    {
        return _pOps != nullptr ? _pOps->_pfnGetType() : nullptr;
    }
} // namespace sw

namespace sw
{
    vector<string_view> InstancedStructText::splitList( string_view text, utf8 separator )
    {
        StringSplitParams params;
        params._bTrim        = true;
        params._bDropEmpty   = true;
        params._quote        = kQuote;
        params._bQuoteEscape = true;
        return StringUtil::split( text, string_view( &separator, 1 ), params );
    }

    bool InstancedStructText::unquote( string_view value, string& outText )
    {
        outText.clear();
        if ( value.empty() || value.front() != kQuote )
        {
            outText = string( value );
            return true;
        }
        if ( value.size() < 2 || value.back() != kQuote )
            return false;
        const string_view inner = value.substr( 1, value.size() - 2 );
        for ( size_t index = 0; index < inner.size(); ++index )
        {
            const bool bEscape = inner[index] == '\\' && index + 1 < inner.size();
            if ( bEscape )
                ++index;
            outText.push_back( inner[index] );
        }
        return true;
    }

    expected<void> InstancedStructText::read( void* pInstance, const TypeInfo& typeInfo, const vector<string_view>& listToken )
    {
        using Internal                       = InstancedStructInternal;
        const SerializeContext& context      = SerializeContext::getDefault( SerializePurpose::Authoring );
        const PropertyListView  listProperty = typeInfo.getPropertiesWithBase();
        vector<uint8>           listWritten( listProperty.size(), uint8{ 0 } );
        vector<string>          listWrittenText( listProperty.size() ); // 필수 칸 판정(빈 이름)에 쓴다 — 따옴표를 푼 글이다
        size_t                  nextPositional = 0;
        string                  unquoted;
        for ( const string_view token : listToken )
        {
            // 이름을 적었으면 그 칸, 아니면 다음 칸이다. 목록 칸은 남은 글을 모두 받으므로 다음 칸으로 넘어가지 않는다. 따옴표 뒤의 `=` 는 글자다.
            size_t       propIndex     = listProperty.size();
            string_view  value         = token;
            const size_t equalPosition = token.find( '=' );
            const bool   bNamed        = equalPosition != string_view::npos && equalPosition < token.find( kQuote );
            if ( bNamed )
            {
                const string_view name = StringUtil::trim( token.substr( 0, equalPosition ) );
                value                  = StringUtil::trim( token.substr( equalPosition + 1 ) );
                for ( size_t index = 0; index < listProperty.size(); ++index )
                {
                    if ( XMLFields::getAttributeName( listProperty[index] ) == name )
                        propIndex = index;
                }
                if ( propIndex == listProperty.size() )
                    return unexpected( Error{ ErrorKind::NotFound, "not a field of the type", name }.appendDetail( " in " ).appendDetail( typeInfo._name.c_str() ) );
                if ( PropertySerializer::findTextList( listProperty[propIndex], context ) != nullptr )
                    nextPositional = propIndex; // 이름을 적은 목록 칸도 뒤의 이름 없는 글을 받는다(`write` 가 `values=a, b` 로 쓴다)
            }
            else
            {
                propIndex = nextPositional;
                if ( propIndex >= listProperty.size() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "too many arguments", typeInfo._name.c_str() }.appendDetail( " at '" ).appendDetail( token ).appendDetail( "'" ) );
                if ( PropertySerializer::findTextList( listProperty[propIndex], context ) == nullptr )
                    ++nextPositional;
            }
            if ( unquote( value, unquoted ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a quoted value has no closing quote", value } );
            // 적은 목록은 기본값을 갈아 끼운다(뒤에 더하면 `write` 의 글을 읽을 때 기본 원소가 겹친다). `이름=` 만 적으면 빈 목록이다.
            const ISequenceContainerWrapper* const pList = PropertySerializer::findTextList( listProperty[propIndex], context );
            if ( pList != nullptr && listWritten[propIndex] == 0 )
                pList->clear( listProperty[propIndex].getRawPointer( pInstance ) );
            const bool bEmptyList = pList != nullptr && value.empty();
            if ( bEmptyList == false && Internal::applyToken( listProperty[propIndex], pInstance, unquoted, context ) == false )
            {
                StringBuilder<constant::buffer::kMax256> detailBuilder;
                detailBuilder.appendFormat( "'%#' as %# of %#", value, XMLFields::getAttributeName( listProperty[propIndex] ).c_str(), typeInfo._name.c_str() );
                return unexpected( Error{ ErrorKind::InvalidArgument, "a value cannot be read as its field", detailBuilder.view() } );
            }
            listWritten[propIndex]     = 1;
            listWrittenText[propIndex] = unquoted;
        }
        vector<string> listRangeError;
        for ( size_t index = 0; index < listProperty.size(); ++index )
        {
            if ( listWritten[index] != 0 )
                PropertyConstraints::collectPropertyRangeErrors( listProperty[index], ObjectAddress{ pInstance }, string(), listRangeError );
            // 판정은 직렬화기 · XMLFields 와 한 함수다 — 빠졌거나, 이름 · 경로 형식인데 빈 글이다.
            const string_view writtenText = listWrittenText[index];
            if ( PropertyConstraints::isRequiredValueMissing( listProperty[index], listWritten[index] != 0, listWritten[index] != 0 ? &writtenText : nullptr, RequiredScope::Root ) )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a required field is missing", typeInfo._name.c_str() }.appendDetail( "." ).appendDetail( XMLFields::getAttributeName( listProperty[index] ).c_str() ) );
        }
        if ( listRangeError.empty() == false )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a field is out of range", listRangeError.front() } );
        // 읽기 검사(`REFLECT( ReadValidate )`)는 다른 읽기 끝과 같이 여기서도 돈다. 동작 · 조건 칸의 이름 대조(선언된 플래그)가 이 길로 들어온다.
        const ValidationContext readCheck = ReflectionValidation::validateRead( typeInfo, pInstance );
        if ( readCheck.hasError() )
            return unexpected( Error{ ErrorKind::InvalidArgument, "a field failed its read check", readCheck.getIssues().front()._message } );
        return {};
    }

    string InstancedStructText::write( const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        using Internal                  = InstancedStructInternal;
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        string                  text;
        for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
        {
            const ISequenceContainerWrapper* const pList       = PropertySerializer::findTextList( prop, context );
            const bool                             bNotCarried = pList == nullptr && ( prop._bIsContainer == SW_TRUE || ValueSerializer::canCarryValueType( prop._typeName, context ) == false );
            if ( bNotCarried )
                continue;
            const string value        = pList != nullptr ? Internal::formatList( prop, *pList, pInstance, context ) : PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstance }, context );
            const string defaultValue = pList != nullptr ? Internal::formatList( prop, *pList, pDefaults, context ) : PropertySerializer::formatPropertyText( prop, ObjectAddress{ pDefaults }, context );
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::kRequired ) == false && value == defaultValue )
                continue;
            text += text.empty() ? "" : ", ";
            text += XMLFields::getAttributeName( prop );
            text += "=";
            text += pList != nullptr ? value : Internal::quoteIfNeeded( value ); // 목록 칸은 원소를 쉼표로 이은 글이다
        }
        return text;
    }
} // namespace sw
