#include "pch.h"

#include "Engine/Reflection/InstancedStruct.h"

#include "Core/Foundation/CharUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Reflection/IContainerWrapper.h"
#include "Engine/Reflection/PropertyMetadata.h"
#include "Engine/Serialization/Serializer/PropertyConstraints.h"
#include "Engine/Serialization/Serializer/PropertySerializer.h"
#include "Engine/Serialization/Serializer/SerializeContext.h"
#include "Engine/Serialization/Serializer/ValueSerializer.h"
#include "Engine/Serialization/XML/XMLFields.h"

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
                void* const pContainer = prop.getRawPtr( pInstance );
                pList->addElementDefault( pContainer );
                void* const pElement = pList->getElement( pContainer, pList->getSize( pContainer ) - 1 );
                return ValueSerializer::parseTextValue( MutableValueAddress{ pElement }, prop._elementTypeName, token, context );
            }

            /** @brief 목록 칸의 글입니다. 원소를 쉼표로 잇습니다. */
            [[nodiscard]] static string formatList( const PropertyInfo& prop, const ISequenceContainerWrapper& list, const void* pInstance, const SerializeContext& context )
            {
                void* const  pContainer = prop.getRawPtr( const_cast<void*>( pInstance ) ); // 시퀀스 접근이 비 const 다 - 읽기만 한다
                string       text;
                const size_t count = list.getSize( pContainer );
                for ( size_t index = 0; index < count; ++index )
                {
                    text += index == 0 ? "" : ", ";
                    text += ValueSerializer::formatValueText( ValueAddress{ list.getElement( pContainer, index ) }, prop._elementTypeName, context );
                }
                return text;
            }

            /** @brief @p value 가 `"…"` 이면 따옴표를 떼고 `\` 이스케이프를 푼 글을 @p outText 에 씁니다. 아니면 그대로입니다. 닫는 따옴표가 없으면 false 입니다. */
            [[nodiscard]] static bool unquote( string_view value, string& outText )
            {
                outText.clear();
                if ( value.empty() || value.front() != InstancedStructText::kQuote )
                {
                    outText = string( value );
                    return true;
                }
                if ( value.size() < 2 || value.back() != InstancedStructText::kQuote )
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

            /** @brief 인자 나눔과 부딪히는 글자(`,` `;` `=` 괄호 · 따옴표 · `\`)나 앞뒤 공백이 있으면 따옴표로 싸서 돌려줍니다(`unquote` 의 짝). */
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
    void InstancedStructText::splitArguments( string_view text, vector<string_view>& outListToken )
    {
        StringSplitOptions options;
        options._bTrim        = true;
        options._bDropEmpty   = true;
        options._quote        = kQuote;
        options._bQuoteEscape = true;
        outListToken          = StringUtil::split( text, ",", options );
    }

    expected<void> InstancedStructText::read( void* pInstance, const TypeInfo& typeInfo, const vector<string_view>& listToken )
    {
        using Internal                       = InstancedStructInternal;
        const SerializeContext& context      = SerializeContext::getDefault( SerializePurpose::Authoring );
        const auto&             listProperty = typeInfo.getPropertiesWithBase();
        vector<uint8>           listWritten( listProperty.size(), uint8{ 0 } );
        vector<string>          listWrittenText( listProperty.size() ); // 필수 칸 판정(빈 이름)에 쓴다 — 따옴표를 푼 글이다
        size_t                  nextPositional = 0;
        string                  unquoted;
        for ( const string_view token : listToken )
        {
            // 이름을 적었으면 그 칸, 아니면 다음 칸이다. 목록 칸은 남은 글을 모두 받으므로 다음 칸으로 넘어가지 않는다. 따옴표 뒤의 `=` 는 글자다.
            size_t       propIndex = listProperty.size();
            string_view  value     = token;
            const size_t equalPos  = token.find( '=' );
            const bool   bNamed    = equalPos != string_view::npos && equalPos < token.find( kQuote );
            if ( bNamed )
            {
                const string_view name = StringUtil::trim( token.substr( 0, equalPos ) );
                value                  = StringUtil::trim( token.substr( equalPos + 1 ) );
                for ( size_t index = 0; index < listProperty.size(); ++index )
                {
                    if ( XMLFields::getAttributeName( listProperty[index] ) == name )
                        propIndex = index;
                }
                if ( propIndex == listProperty.size() )
                    return unexpected( Error{ ErrorKind::NotFound, "not a field of the type", name }.appendDetail( " in " ).appendDetail( typeInfo._name.c_str() ) );
            }
            else
            {
                propIndex = nextPositional;
                if ( propIndex >= listProperty.size() )
                    return unexpected( Error{ ErrorKind::InvalidArgument, "too many arguments", typeInfo._name.c_str() }.appendDetail( " at '" ).appendDetail( token ).appendDetail( "'" ) );
                if ( PropertySerializer::findTextList( listProperty[propIndex], context ) == nullptr )
                    ++nextPositional;
            }
            if ( Internal::unquote( value, unquoted ) == false )
                return unexpected( Error{ ErrorKind::InvalidArgument, "a quoted value has no closing quote", value } );
            if ( Internal::applyToken( listProperty[propIndex], pInstance, unquoted, context ) == false )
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
        return {};
    }

    string InstancedStructText::write( const void* pInstance, const void* pDefaults, const TypeInfo& typeInfo )
    {
        using Internal                  = InstancedStructInternal;
        const SerializeContext& context = SerializeContext::getDefault( SerializePurpose::Authoring );
        string                  text;
        for ( const PropertyInfo& prop : typeInfo.getPropertiesWithBase() )
        {
            const ISequenceContainerWrapper* const pList = PropertySerializer::findTextList( prop, context );
            if ( pList == nullptr && ( prop._bIsContainer == SW_TRUE || ValueSerializer::canCarryValueType( prop._typeName, context ) == false ) )
                continue;
            const string value        = pList != nullptr ? Internal::formatList( prop, *pList, pInstance, context ) : PropertySerializer::formatPropertyText( prop, ObjectAddress{ pInstance }, context );
            const string defaultValue = pList != nullptr ? Internal::formatList( prop, *pList, pDefaults, context ) : PropertySerializer::formatPropertyText( prop, ObjectAddress{ pDefaults }, context );
            if ( prop._metadata->_bRequired == SW_FALSE && value == defaultValue )
                continue;
            text += text.empty() ? "" : ", ";
            text += XMLFields::getAttributeName( prop );
            text += "=";
            text += pList != nullptr ? value : Internal::quoteIfNeeded( value ); // 목록 칸은 원소를 쉼표로 이은 글이다
        }
        return text;
    }
} // namespace sw
