#include "pch.h"

#include "Engine/Character/CharacterDataReader.h"

#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"
#include "Core/String/fixed_string.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

namespace sw
{
    CharacterDataReader::CharacterDataReader( string_view sourceName )
        : _issues{ sourceName.empty() ? string_view( "<memory>" ) : sourceName }
    {
    }

    bool CharacterDataReader::readDocument( const CharacterDataSource& source, const utf8* pRootName, const void* pRead, RootReadFunction pfnRead )
    {
        CharacterDataReader reader( source._sourceName );
        XMLDocument         document;
        XMLNode             root;
        if ( reader.openRoot( document, source, pRootName, root ) )
            pfnRead( pRead, root, reader );
        return reader.finish();
    }

    bool CharacterDataReader::openRoot( XMLDocument& outDocument, const CharacterDataSource& source, const utf8* pRootName, XMLNode& outRoot )
    {
        if ( source._bHasText == false )
            return reportRootStatus( outDocument, XMLReadUtil::loadRoot( outDocument, *source._pAssetID, pRootName, outRoot ), pRootName );
        if ( source._pAssetID != nullptr )
            return reportRootStatus( outDocument, XMLReadUtil::parseAssetRoot( outDocument, source._text, *source._pAssetID, pRootName, outRoot ), pRootName );
        return parseRoot( outDocument, source._text, pRootName, outRoot );
    }

    bool CharacterDataReader::parseRoot( XMLDocument& outDocument, string_view xmlText, const utf8* pRootName, XMLNode& outRoot )
    {
        return reportRootStatus( outDocument, XMLReadUtil::parseRoot( outDocument, xmlText, _issues.getSourceLabel(), pRootName, outRoot ), pRootName );
    }

    bool CharacterDataReader::reportRootStatus( const XMLDocument& document, XMLRootStatus status, const utf8* pRootName )
    {
        switch ( status )
        {
            case XMLRootStatus::Found:
            {
                return true;
            }
            case XMLRootStatus::NotLoaded:
            {
                addError( "Character.FileUnreadable", document.getLastError().empty() ? string( "cannot read" ) : document.getLastError() );
                return false;
            }
            case XMLRootStatus::RootMissing:
            {
                fixed_string<constant::buffer::kMax256> message;
                formatstring( message.data(), message.capacity(), "root element <%#> is missing", pRootName );
                addError( "Character.RootMissing", message );
                return false;
            }
        }
        return false;
    }

    void CharacterDataReader::addError( const utf8* pID, const XMLNode& node, string_view message )
    {
        _issues.addElementError( pID, node.isValid() ? node.getName() : "", message );
    }

    bool CharacterDataReader::readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, std::initializer_list<string_view> listHandRead )
    {
        return XMLFields::readProperties( node, pInstance, pDefaults, typeInfo, _issues, listHandRead );
    }

    void CharacterDataReader::addError( const utf8* pID, string_view message )
    {
        _issues.addError( pID, "%#", message );
    }

    void CharacterDataReader::reportUnknownAttributes( const XMLNode& node, const utf8* const* ppKnown, size_t knownCount )
    {
        vector<const utf8*> listUnknown;
        (void)node.collectUnknownAttributes( ppKnown, static_cast<uint32>( knownCount ), listUnknown ); // 수는 목록이 말한다
        for ( const utf8* pName : listUnknown )
        {
            fixed_string<constant::buffer::kMax256> message;
            formatstring( message.data(), message.capacity(), "has unknown attribute '%#'", pName );
            addError( "Character.UnknownAttribute", node, message );
        }
    }

    void CharacterDataReader::reportUnknownElement( const XMLNode& node )
    {
        addError( "Character.ElementUnknown", node, "is not a known element here" );
    }

    template <typename T>
    void CharacterDataReader::readAttribute( const XMLNode& node, const utf8* pName, Requirement requirement, T& inoutValue )
    {
        (void)XMLReadUtil::readAttribute( node, pName, requirement, _issues, inoutValue ); // 실패는 이 읽개의 문맥에 쌓이고 `finish` 가 낸다
    }

    template SW_API void CharacterDataReader::readAttribute<int32>( const XMLNode&, const utf8*, Requirement, int32& );
    template SW_API void CharacterDataReader::readAttribute<float32>( const XMLNode&, const utf8*, Requirement, float32& );
    template SW_API void CharacterDataReader::readAttribute<bool>( const XMLNode&, const utf8*, Requirement, bool& );
    template SW_API void CharacterDataReader::readAttribute<float3>( const XMLNode&, const utf8*, Requirement, float3& );
    template SW_API void CharacterDataReader::readAttribute<quaternion>( const XMLNode&, const utf8*, Requirement, quaternion& );
    template SW_API void CharacterDataReader::readAttribute<hashed_string>( const XMLNode&, const utf8*, Requirement, hashed_string& );
    template SW_API void CharacterDataReader::readAttribute<vector<hashed_string>>( const XMLNode&, const utf8*, Requirement, vector<hashed_string>& );

    bool CharacterDataReader::finish() const
    {
        return _issues.report();
    }

    string CharacterDataReader::formatFloat( float32 value )
    {
        utf8 arrBuffer[constant::buffer::kMax64]{};
        // -0 을 0 으로 바꾼다. 쓴 파일이 "-0" 으로 흔들리지 않게 하려는 것이다.
        const float32 cleanValue = MathUtil::abs( value ) < 1.0e-7f ? 0.0f : value;
        const uint32  length     = StringUtil::formatNumber( arrBuffer, constant::buffer::kMax64, cleanValue );
        return string( arrBuffer, length );
    }

    string CharacterDataReader::formatFloat3( const float3& value )
    {
        StringBuilder<constant::buffer::kMax256> builder;
        builder.appendFormat( "%# %# %#", formatFloat( value._x ), formatFloat( value._y ), formatFloat( value._z ) );
        return string( builder.view() );
    }

    string CharacterDataReader::formatRotation( const quaternion& rotation )
    {
        return formatFloat3( rotation.getEulerAngles() * MathUtil::kRadianToDegree );
    }

    string CharacterDataReader::formatNameList( const vector<hashed_string>& listName )
    {
        string text;
        for ( const hashed_string& name : listName )
        {
            if ( text.empty() == false )
                text += " ";
            text += name.c_str();
        }
        return text;
    }
} // namespace sw
