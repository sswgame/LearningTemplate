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
        : _sourceName{ sourceName.empty() ? string_view( "<memory>" ) : sourceName }
        , _issues{}
    {
    }

    bool CharacterDataReader::parseRoot( XMLDocument& outDocument, string_view xmlText, const utf8* pRootName, XMLNode& outRoot )
    {
        return reportRootStatus( outDocument, XMLReadUtil::parseRoot( outDocument, xmlText, _sourceName, pRootName, outRoot ), pRootName );
    }

    bool CharacterDataReader::parseAssetRoot( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot )
    {
        return reportRootStatus( outDocument, XMLReadUtil::parseAssetRoot( outDocument, xmlText, assetID, pRootName, outRoot ), pRootName );
    }

    bool CharacterDataReader::loadRoot( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot )
    {
        return reportRootStatus( outDocument, XMLReadUtil::loadRoot( outDocument, assetID, pRootName, outRoot ), pRootName );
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
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "%#: <%#> %#", _sourceName, node.isValid() ? node.getName() : "?", message );
        _issues.addError( pID, "%#", text.view() );
    }

    bool CharacterDataReader::readProperties( const XMLNode& node, void* pInstance, const void* pDefaults, const TypeInfo& typeInfo, std::initializer_list<string_view> listHandRead )
    {
        // 모은 결과의 다른 글은 파일 이름을 이미 담는다 — 칸 읽기 동안만 출처 이름을 이 파일로 둔다.
        _issues.setSource( 0, _sourceName );
        const bool bRead = XMLFields::readProperties( node, pInstance, pDefaults, typeInfo, _issues, listHandRead );
        _issues.setSource( 0, {} );
        return bRead;
    }

    void CharacterDataReader::addError( const utf8* pID, string_view message )
    {
        StringBuilder<constant::buffer::kMax512> text;
        text.appendFormat( "%#: %#", _sourceName, message );
        _issues.addError( pID, "%#", text.view() );
    }

    void CharacterDataReader::addIssues( const ValidationContext& issues )
    {
        for ( const ValidationIssue& issue : issues.getIssues() )
        {
            addError( issue._pLogID, string_view( issue._message.c_str(), issue._message.size() ) );
        }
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
        ValidationContext issues;
        (void)XMLReadUtil::readAttribute( node, pName, requirement, issues, inoutValue ); // 실패는 아래에서 이 읽개의 오류로 옮기고 `finish` 가 낸다
        addIssues( issues );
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
