#include "pch.h"

#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Content/AssetReadOrigin.h"
#include "Engine/Serialization/XML/XMLBinary.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct XMLReadUtilInternal
        {
            /** @brief @p text 가 정확히 `Count` 개의 실수로 읽힐 때만 @p outArr 를 채우고 true 입니다(규칙은 `StringUtil::parseExactFloats`). */
            template <uint32 Count>
            [[nodiscard]] static bool parseExactFloats( string_view text, float32 ( &outArr )[Count] )
            {
                return StringUtil::parseExactFloats( text, XMLReadUtil::kListSeparators, outArr, Count );
            }

            static const utf8* getElementName( const XMLNode& node ) { return node.getName() != nullptr ? node.getName() : "?"; }

            /** @brief 없는 속성의 판정입니다. 선택이면 true, 필수면 `Xml.MissingRequired`(`XMLNode::readAttribute` 와 같은 글)와 false 입니다. */
            [[nodiscard]] static bool acceptMissing( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context )
            {
                if ( requirement == Requirement::Optional )
                    return true;
                context.addError( "Xml.MissingRequired", "<%#> has no required attribute '%#'", getElementName( node ), pAttribute );
                return false;
            }

            /** @brief 이름 목록 글을 @p outListName 뒤에 덧붙입니다. 빈 이름의 철자는 오류로 적고 넣지 않으며, 그런 토큰이 있으면 false 입니다. */
            static bool appendNames( string_view text, ValidationContext& context, vector<hashed_string>& outListName )
            {
                bool bValid = true;
                StringUtil::forEachToken( text, XMLReadUtil::kListSeparators, [&]( string_view token )
                {
                    const hashed_string name( token );
                    // 빈 이름의 철자(`none`)가 목록에 조용히 빈 이름으로 들어가지 않게 한다.
                    if ( name.empty() )
                    {
                        context.addError( "Xml.EmptyNameSpelled", "A name list holds '%#', which spells the empty name - skipped", token );
                        bValid = false;
                        return;
                    }
                    outListName.push_back( name );
                } );
                return bValid;
            }

            /** @brief 실수 묶음 형식의 글 모양(오류 글에 쓴다)과 풀기입니다. */
            static const utf8* getShape( const float2& ) { return "x y"; }
            static const utf8* getShape( const float3& ) { return "x y z"; }
            static const utf8* getShape( const float4& ) { return "x y z w"; }
            static bool        parseVector( string_view text, float2& outValue ) { return XMLReadUtil::parseFloat2( text, outValue ); }
            static bool        parseVector( string_view text, float3& outValue ) { return XMLReadUtil::parseFloat3( text, outValue ); }
            static bool        parseVector( string_view text, float4& outValue ) { return XMLReadUtil::parseFloat4( text, outValue ); }

            /** @brief 실수 묶음 속성을 읽습니다. 모양이 틀리면 `Xml.AttributeShapeMismatch` 오류와 false 이고 값은 그대로입니다. */
            template <typename TVector>
            [[nodiscard]] static bool readVector( const XMLNode& node, const utf8* pAttribute, const utf8* pShape, Requirement requirement, ValidationContext& context,
                                                  TVector& inoutValue )
            {
                const utf8* const pText = node.findAttribute( pAttribute );
                if ( pText == nullptr )
                    return acceptMissing( node, pAttribute, requirement, context );
                TVector parsed{};
                if ( parseVector( string_view( pText ), parsed ) == false )
                    return reportShapeMismatch( node, pAttribute, string_view( pText ), pShape, context );
                inoutValue = parsed;
                return true;
            }

            /** @brief 모양이 틀린 속성 글을 `Xml.AttributeShapeMismatch` 로 적고 false 입니다. 실수 묶음과 정수 배열(`readIntArray`)이 같은 글을 쓴다. */
            [[nodiscard]] static bool reportShapeMismatch( const XMLNode& node, const utf8* pAttribute, string_view text, const utf8* pShape, ValidationContext& context )
            {
                context.addError( "Xml.AttributeShapeMismatch", "<%#> %#=\"%#\" must be numbers shaped \"%#\"", getElementName( node ), pAttribute, text, pShape );
                return false;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    XMLRootStatus XMLReadUtil::loadRoot( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, AssetReadOrigin* pOutOrigin )
    {
        if ( outDocument.loadAsset( assetID, pOutOrigin ) == false )
            return XMLRootStatus::NotLoaded;
        outRoot = outDocument.getRoot( pRootName );
        return outRoot.isValid() ? XMLRootStatus::Found : XMLRootStatus::RootMissing;
    }

    XMLRootStatus XMLReadUtil::parseRoot( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName,
                                          XMLNode& outRoot )
    {
        if ( outDocument.parseData( xmlText, sourceName ) == false )
            return XMLRootStatus::NotLoaded;
        outRoot = outDocument.getRoot( pRootName );
        return outRoot.isValid() ? XMLRootStatus::Found : XMLRootStatus::RootMissing;
    }

    XMLRootStatus XMLReadUtil::parseAssetRoot( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot )
    {
        if ( outDocument.parseAssetText( xmlText, assetID ) == false )
            return XMLRootStatus::NotLoaded;
        outRoot = outDocument.getRoot( pRootName );
        return outRoot.isValid() ? XMLRootStatus::Found : XMLRootStatus::RootMissing;
    }

    template <typename T>
    bool XMLReadUtil::readAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context, T& inoutValue )
    {
        using Internal              = XMLReadUtilInternal;
        constexpr bool bFloatVector = std::is_same_v<T, float2> || std::is_same_v<T, float3> || std::is_same_v<T, float4>;
        if constexpr ( std::is_same_v<T, hashed_string> || std::is_same_v<T, vector<hashed_string>> )
        {
            const string_view text = StringUtil::trim( node.getAttributeText( pAttribute ) );
            if ( text.empty() )
                return Internal::acceptMissing( node, pAttribute, requirement, context );
            if constexpr ( std::is_same_v<T, hashed_string> )
            {
                const hashed_string name( text );
                // 빈 이름의 철자(`None`, 대소문자 무시)는 이름 값이 될 수 없다 — 담으면 "적지 않음"과 같아진다(언리얼 `NAME_None` 과 같은 함정).
                // 그 글을 값으로 쓰는 속성(열거형 `align="None"`)은 글 그대로 읽어야 하므로, 이름으로 읽은 것을 오류로 알린다.
                if ( name.empty() )
                {
                    context.addError( "Xml.EmptyNameSpelled", "<%# %#=\"%#\">: '%#' spells the empty name, so a name cannot hold it - read this attribute as text",
                                      Internal::getElementName( node ), pAttribute, text, text );
                    return false;
                }
                inoutValue = name;
            }
            else
            {
                vector<hashed_string> listName;
                if ( Internal::appendNames( text, context, listName ) == false )
                    return false;
                inoutValue = std::move( listName );
            }
            return true;
        }
        else if constexpr ( std::is_same_v<T, quaternion> )
        {
            if ( node.findAttribute( pAttribute ) == nullptr )
                return Internal::acceptMissing( node, pAttribute, requirement, context );
            float3 degrees{};
            if ( Internal::readVector( node, pAttribute, "pitch yaw roll", requirement, context, degrees ) == false )
                return false;
            inoutValue = quaternion::makeFromYawPitchRoll( degrees * MathUtil::kDegreeToRadian );
            return true;
        }
        else if constexpr ( bFloatVector )
        {
            return Internal::readVector( node, pAttribute, Internal::getShape( inoutValue ), requirement, context, inoutValue );
        }
        else
        {
            optional<T> value;
            if ( node.readAttribute( pAttribute, requirement, value, context ) == false )
                return false;
            if ( value.has_value() )
                inoutValue = *value;
            return true;
        }
    }

    template SW_API bool XMLReadUtil::readAttribute<int32>( const XMLNode&, const utf8*, Requirement, ValidationContext&, int32& );
    template SW_API bool XMLReadUtil::readAttribute<uint32>( const XMLNode&, const utf8*, Requirement, ValidationContext&, uint32& );
    template SW_API bool XMLReadUtil::readAttribute<float32>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float32& );
    template SW_API bool XMLReadUtil::readAttribute<bool>( const XMLNode&, const utf8*, Requirement, ValidationContext&, bool& );
    template SW_API bool XMLReadUtil::readAttribute<float2>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float2& );
    template SW_API bool XMLReadUtil::readAttribute<float3>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float3& );
    template SW_API bool XMLReadUtil::readAttribute<float4>( const XMLNode&, const utf8*, Requirement, ValidationContext&, float4& );
    template SW_API bool XMLReadUtil::readAttribute<quaternion>( const XMLNode&, const utf8*, Requirement, ValidationContext&, quaternion& );
    template SW_API bool XMLReadUtil::readAttribute<hashed_string>( const XMLNode&, const utf8*, Requirement, ValidationContext&, hashed_string& );
    template SW_API bool XMLReadUtil::readAttribute<vector<hashed_string>>( const XMLNode&, const utf8*, Requirement, ValidationContext&, vector<hashed_string>& );

    bool XMLReadUtil::readFlag( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context, uint8& inoutFlag )
    {
        bool bValue = inoutFlag != SW_FALSE;
        if ( readAttribute( node, pAttribute, requirement, context, bValue ) == false )
            return false;
        inoutFlag = bValue ? SW_TRUE : SW_FALSE;
        return true;
    }

    bool XMLReadUtil::acceptMissingAttribute( const XMLNode& node, const utf8* pAttribute, Requirement requirement, ValidationContext& context )
    {
        return XMLReadUtilInternal::acceptMissing( node, pAttribute, requirement, context );
    }

    bool XMLReadUtil::reportShapeMismatch( const XMLNode& node, const utf8* pAttribute, string_view text, const utf8* pShape, ValidationContext& context )
    {
        return XMLReadUtilInternal::reportShapeMismatch( node, pAttribute, text, pShape, context );
    }

    bool XMLReadUtil::hasOnlyKnownNames( const XMLNode& node, std::initializer_list<string_view> listAttribute, std::initializer_list<string_view> listChild,
                                         ValidationContext& context )
    {
        bool bKnown = true;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            if ( VectorUtil::containsIf( listAttribute, [&attribute]( string_view known )
            { return hashed_string::matchesWrittenName( attribute.getName(), known ); } ) )
                continue;
            context.addError( "Xml.UnknownAttribute", "<%#> has unknown attribute '%#'", node.getName(), attribute.getName() );
            bKnown = false;
        }
        for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            if ( VectorUtil::containsIf( listChild, [&child]( string_view known )
            { return hashed_string::matchesWrittenName( child.getName(), known ); } ) )
                continue;
            context.addError( "Xml.UnknownElement", "<%#> has unknown element <%#>", node.getName(), child.getName() );
            bKnown = false;
        }
        return bKnown;
    }

    bool XMLReadUtil::readFloatList( string_view text, float32* pOutValue, uint32 count )
    {
        return StringUtil::parseExactFloats( text, kListSeparators, pOutValue, count );
    }

    string XMLReadUtil::makeFloatListText( const float32* pValue, uint32 count )
    {
        string text;
        for ( uint32 index = 0; index < count; ++index )
        {
            if ( index > 0 )
                text.push_back( ',' );
            text.append( to_string( pValue[index] ) );
        }
        return text;
    }

    bool XMLReadUtil::readText( const AssetID& assetID, string& outText )
    {
        if ( AssetIO::readTextAsset( assetID, outText ) == false )
            return false;
        if ( XMLBinary::isBinary( outText ) == false )
            return true;
        const string cookedBytes = std::move( outText );
        if ( XMLBinary::decodeText( cookedBytes, outText ) )
            return true;
        SW_LOG_ERROR_ID( "Xml.CookedBroken", "%#: the cooked document is broken or of another version - cook the pack again", assetID.view() );
        return false;
    }

    bool XMLReadUtil::loadRootOrWarn( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, ValidationContext& context )
    {
        AssetReadOrigin     origin;
        const XMLRootStatus status = loadRoot( outDocument, assetID, pRootName, outRoot, &origin );
        context.setSource( 0, origin.empty() ? string( assetID.view() ) : origin.toString() );
        switch ( status )
        {
            case XMLRootStatus::Found:
            {
                return true;
            }
            case XMLRootStatus::NotLoaded:
            {
                context.addWarning( "Xml.ReadFailed", "Failed to read the document: %#", outDocument.getLastError() ); // 없는 파일 · 빈 글은 문서가 로그를 남기지 않는다
                return false;
            }
            case XMLRootStatus::RootMissing:
            {
                context.addWarning( "Xml.MissingRoot", "Missing <%#> root", pRootName );
                return false;
            }
        }
        return false;
    }

    bool XMLReadUtil::parseRootOrWarn( XMLDocument& outDocument, string_view xmlText, ValidationContext& context, const utf8* pRootName, XMLNode& outRoot )
    {
        switch ( parseRoot( outDocument, xmlText, context.getSourceLabel(), pRootName, outRoot ) )
        {
            case XMLRootStatus::Found:
            {
                return true;
            }
            case XMLRootStatus::NotLoaded:
            {
                context.addWarning( "Xml.ParseFailed", "Failed to parse the document: %#", outDocument.getLastError() );
                return false;
            }
            case XMLRootStatus::RootMissing:
            {
                context.addWarning( "Xml.MissingRoot", "Missing <%#> root", pRootName );
                return false;
            }
        }
        return false;
    }

    const utf8* XMLReadUtil::findRequiredID( const XMLNode& node, ValidationContext& context )
    {
        const utf8* pID = node.findAttribute( "id" );
        if ( StringUtil::isNullOrEmpty( pID ) )
        {
            context.addWarning( "Xml.MissingID", "<%#> without an id - skipped", node.getName() );
            return nullptr;
        }
        return pID;
    }

    void XMLReadUtil::parseNameList( string_view text, ValidationContext& context, vector<hashed_string>& outListName )
    {
        outListName.clear();
        appendNameList( text, context, outListName );
    }

    void XMLReadUtil::appendNameList( string_view text, ValidationContext& context, vector<hashed_string>& outListName )
    {
        (void)XMLReadUtilInternal::appendNames( text, context, outListName ); // 오류는 문맥에 남고, 맞는 이름은 넣는다
    }

    bool XMLReadUtil::parseFloatList( string_view text, uint32 maxCount, vector<float32>& outListValue )
    {
        vector<float32> listValue;
        bool            bValid = true;
        StringUtil::forEachToken( text, kListSeparators, [&]( string_view token )
        {
            float32 value = 0.0f;
            if ( listValue.size() >= maxCount || StringUtil::parseFloat( token, value ) == false )
                bValid = false;
            else
                listValue.push_back( value );
        } );
        if ( bValid == false || listValue.empty() )
            return false;
        outListValue = std::move( listValue );
        return true;
    }

    bool XMLReadUtil::parseFloat2( string_view text, float2& outValue )
    {
        float32 arrValue[2] = {};
        if ( XMLReadUtilInternal::parseExactFloats( text, arrValue ) == false )
            return false;
        outValue = float2{ arrValue[0], arrValue[1] };
        return true;
    }

    bool XMLReadUtil::parseFloat3( string_view text, float3& outValue )
    {
        float32 arrValue[3] = {};
        if ( XMLReadUtilInternal::parseExactFloats( text, arrValue ) == false )
            return false;
        outValue = float3{ arrValue[0], arrValue[1], arrValue[2] };
        return true;
    }

    bool XMLReadUtil::parseFloat4( string_view text, float4& outValue )
    {
        float32 arrValue[4] = {};
        if ( XMLReadUtilInternal::parseExactFloats( text, arrValue ) == false )
            return false;
        outValue = float4{ arrValue[0], arrValue[1], arrValue[2], arrValue[3] };
        return true;
    }

} // namespace sw
