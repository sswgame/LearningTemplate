#include "pch.h"

#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Content/AssetIO.h"
#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/XML/XMLBinary.h"
#include "Engine/Serialization/XML/XMLDocument.h"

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

            /**
             * @brief 속성 하나를 @p pParse 로 읽어 @p inoutValue 에 담습니다. 선택 속성(@p bRequired = false)은 없으면 값을 두고 true 입니다.
             * @details 있는데 읽히지 않거나 필수인데 없으면 어느 원소 · 속성인지 @p context 에 오류로 적고 false 입니다(값은 그대로).
             */
            template <typename TVector>
            [[nodiscard]] static bool readFloatAttribute( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, bool bRequired, const utf8* pShape, TVector& inoutValue,
                                                          bool ( *pParse )( string_view, TVector& ) )
            {
                const utf8* pText = node.findAttribute( pAttribute );
                if ( pText == nullptr )
                {
                    if ( bRequired == false )
                        return true;
                    context.addError( "GameData.AttributeMissing", "<%#> needs %#=\"%#\"", node.getName(), pAttribute, pShape );
                    return false;
                }
                TVector parsed{};
                if ( pParse( string_view( pText ), parsed ) == false )
                {
                    context.addError( "GameData.AttributeShapeMismatch", "<%#> %#=\"%#\" must be numbers shaped \"%#\"", node.getName(), pAttribute, pText, pShape );
                    return false;
                }
                inoutValue = parsed;
                return true;
            }

            /** @brief 옛 판(출처 이름을 받아 바로 로그)의 몸통입니다. 문맥 판을 부르고 그 자리에서 `report` 한다. 옮기기를 마치면 지운다. */
            template <typename TRead>
            static auto reportNow( string_view sourceName, TRead&& read )
            {
                ValidationContext context( sourceName );
                const auto        result = read( context );
                (void)context.report();
                return result;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    XMLRootStatus XMLReadUtil::loadRoot( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, string* pOutAbsPath )
    {
        if ( outDocument.loadAsset( assetID, pOutAbsPath ) == false )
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

    hashed_string XMLReadUtil::readOptionalName( const XMLNode& node, const utf8* pAttribute, ValidationContext& context )
    {
        const string_view text = StringUtil::trim( node.getAttributeText( pAttribute ) );
        if ( text.empty() )
            return hashed_string{};
        const hashed_string name( text );
        // 빈 이름의 철자(`None`, 대소문자 무시)는 이름 값이 될 수 없다 — 담으면 "적지 않음"과 같아진다(언리얼 `NAME_None` 과 같은 함정).
        // 그 글을 값으로 쓰는 속성(열거형 `align="None"`)은 글 그대로 읽어야 하므로, 이름으로 읽은 것을 오류로 알린다.
        if ( name.empty() )
            context.addError( "Xml.EmptyNameSpelled", "<%# %#=\"%#\">: '%#' spells the empty name, so a name cannot hold it - read this attribute as text",
                              node.getName() != nullptr ? node.getName() : "?", pAttribute, text, text );
        return name;
    }

    bool XMLReadUtil::hasOnlyKnownNames( const XMLNode& node, std::initializer_list<string_view> listAttribute, std::initializer_list<string_view> listChild,
                                         ValidationContext& context )
    {
        bool bKnown = true;
        for ( XMLAttribute attribute = node.getFirstAttribute(); attribute.isValid(); attribute = attribute.getNext() )
        {
            if ( VectorUtil::contains( listAttribute, string_view{ attribute.getName() } ) )
                continue;
            context.addError( "Xml.UnknownAttribute", "<%#> has unknown attribute '%#'", node.getName(), attribute.getName() );
            bKnown = false;
        }
        for ( XMLNode child = node.findChild(); child.isValid(); child = child.findNextSibling() )
        {
            if ( VectorUtil::contains( listChild, string_view{ child.getName() } ) )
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
        string              readPath( assetID.view() );
        const XMLRootStatus status = loadRoot( outDocument, assetID, pRootName, outRoot, &readPath );
        context.setSource( 0, readPath );
        switch ( status )
        {
            case XMLRootStatus::Found:
            {
                return true;
            }
            case XMLRootStatus::NotLoaded:
            {
                context.addWarning( "Xml.ReadFailed", "Failed to read the document" );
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
                context.addWarning( "Xml.ParseFailed", "Failed to parse the document" );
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

    bool XMLReadUtil::readRequiredName( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, hashed_string& outName )
    {
        outName = readOptionalName( node, pAttribute, context );
        if ( outName.empty() == false )
            return true;
        context.addError( "Xml.MissingName", "<%#> needs a non-empty name attribute '%#'", node.getName() != nullptr ? node.getName() : "?", pAttribute );
        return false;
    }

    void XMLReadUtil::parseNameList( string_view text, ValidationContext& context, vector<hashed_string>& outListName )
    {
        outListName.clear();
        appendNameList( text, context, outListName );
    }

    void XMLReadUtil::appendNameList( string_view text, ValidationContext& context, vector<hashed_string>& outListName )
    {
        StringUtil::forEachToken( text, kListSeparators, [&]( string_view token )
        {
            const hashed_string name( token );
            // 빈 이름의 철자(`none`)는 이름이 될 수 없다 — 목록에 빈 이름이 조용히 들어가지 않게 오류로 알리고 넣지 않는다.
            if ( name.empty() )
            {
                context.addError( "Xml.EmptyNameSpelled", "A name list holds '%#', which spells the empty name - skipped", token );
                return;
            }
            outListName.push_back( name );
        } );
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

    bool XMLReadUtil::readOptionalFloat2( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, float2& inoutValue )
    {
        return XMLReadUtilInternal::readFloatAttribute( node, pAttribute, context, false, "x y", inoutValue, &XMLReadUtil::parseFloat2 );
    }

    bool XMLReadUtil::readOptionalFloat3( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, float3& inoutValue )
    {
        return XMLReadUtilInternal::readFloatAttribute( node, pAttribute, context, false, "x y z", inoutValue, &XMLReadUtil::parseFloat3 );
    }

    bool XMLReadUtil::readRequiredFloat3( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, float3& outValue )
    {
        return XMLReadUtilInternal::readFloatAttribute( node, pAttribute, context, true, "x y z", outValue, &XMLReadUtil::parseFloat3 );
    }

    bool XMLReadUtil::readOptionalNumber( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, int32 minValue, int32 maxValue, int32& inoutValue )
    {
        return node.readOptionalAttributeInRange( pAttribute, minValue, maxValue, inoutValue, context );
    }

    bool XMLReadUtil::readOptionalNumber( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, float32 minValue, float32 maxValue, float32& inoutValue )
    {
        return node.readOptionalAttributeInRange( pAttribute, minValue, maxValue, inoutValue, context );
    }

    bool XMLReadUtil::readOptionalBool( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, bool& inoutValue )
    {
        optional<bool> value;
        if ( node.readOptionalAttribute( pAttribute, value, context ) == false )
            return false;
        if ( value.has_value() )
            inoutValue = *value;
        return true;
    }

    bool XMLReadUtil::readOptionalFlag( const XMLNode& node, const utf8* pAttribute, ValidationContext& context, uint8& inoutFlag )
    {
        bool bValue = inoutFlag != SW_FALSE;
        if ( readOptionalBool( node, pAttribute, context, bValue ) == false )
            return false;
        inoutFlag = bValue ? SW_TRUE : SW_FALSE;
        return true;
    }
} // namespace sw

namespace sw
{
    // 옮기는 동안만 두는 옛 판 — 문맥 판을 부르고 그 자리에서 report 한다.
    hashed_string XMLReadUtil::readOptionalName( const XMLNode& node, const utf8* pAttribute )
    {
        return XMLReadUtilInternal::reportNow( {}, [&]( ValidationContext& context )
        { return readOptionalName( node, pAttribute, context ); } );
    }

    bool XMLReadUtil::hasOnlyKnownNames( const XMLNode& node, std::initializer_list<string_view> listAttribute, std::initializer_list<string_view> listChild, string_view sourceName )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return hasOnlyKnownNames( node, listAttribute, listChild, context ); } );
    }

    bool XMLReadUtil::loadRootOrWarn( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, string& outSourceName )
    {
        ValidationContext context;
        const bool        bLoaded = loadRootOrWarn( outDocument, assetID, pRootName, outRoot, context );
        outSourceName             = context.getSourceLabel();
        (void)context.report();
        return bLoaded;
    }

    bool XMLReadUtil::parseRootOrWarn( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName, XMLNode& outRoot )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return parseRootOrWarn( outDocument, xmlText, context, pRootName, outRoot ); } );
    }

    const utf8* XMLReadUtil::findRequiredID( const XMLNode& node, string_view sourceName )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return findRequiredID( node, context ); } );
    }

    bool XMLReadUtil::readRequiredName( const XMLNode& node, const utf8* pAttribute, string_view sourceName, hashed_string& outName )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return readRequiredName( node, pAttribute, context, outName ); } );
    }

    void XMLReadUtil::parseNameList( string_view text, vector<hashed_string>& outListName )
    {
        ValidationContext context;
        parseNameList( text, context, outListName );
        (void)context.report();
    }

    void XMLReadUtil::appendNameList( string_view text, vector<hashed_string>& outListName )
    {
        ValidationContext context;
        appendNameList( text, context, outListName );
        (void)context.report();
    }

    bool XMLReadUtil::readOptionalFloat2( const XMLNode& node, const utf8* pAttribute, string_view sourceName, float2& inoutValue )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return readOptionalFloat2( node, pAttribute, context, inoutValue ); } );
    }

    bool XMLReadUtil::readOptionalFloat3( const XMLNode& node, const utf8* pAttribute, string_view sourceName, float3& inoutValue )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return readOptionalFloat3( node, pAttribute, context, inoutValue ); } );
    }

    bool XMLReadUtil::readRequiredFloat3( const XMLNode& node, const utf8* pAttribute, string_view sourceName, float3& outValue )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return readRequiredFloat3( node, pAttribute, context, outValue ); } );
    }

    bool XMLReadUtil::readOptionalNumber( const XMLNode& node, const utf8* pAttribute, string_view sourceName, int32 minValue, int32 maxValue, int32& inoutValue )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return readOptionalNumber( node, pAttribute, context, minValue, maxValue, inoutValue ); } );
    }

    bool XMLReadUtil::readOptionalNumber( const XMLNode& node, const utf8* pAttribute, string_view sourceName, float32 minValue, float32 maxValue, float32& inoutValue )
    {
        return XMLReadUtilInternal::reportNow( sourceName, [&]( ValidationContext& context )
        { return readOptionalNumber( node, pAttribute, context, minValue, maxValue, inoutValue ); } );
    }

    bool XMLReadUtil::readOptionalBool( const XMLNode& node, const utf8* pAttribute, bool& inoutValue )
    {
        return XMLReadUtilInternal::reportNow( {}, [&]( ValidationContext& context )
        { return readOptionalBool( node, pAttribute, context, inoutValue ); } );
    }

    bool XMLReadUtil::readOptionalFlag( const XMLNode& node, const utf8* pAttribute, uint8& inoutFlag )
    {
        return XMLReadUtilInternal::reportNow( {}, [&]( ValidationContext& context )
        { return readOptionalFlag( node, pAttribute, context, inoutFlag ); } );
    }
} // namespace sw
