#include "pch.h"

#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"

#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Data/Content/AssetReadOrigin.h"
#include "Engine/Data/Serialization/Compose/AssetComposer.h"
#include "Engine/Data/Serialization/Compose/AssetSaveUtil.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct DataDocumentUtilInternal
        {
            /** @brief 실패 까닭을 서식으로 지어 문서에 적습니다(`XMLDocument::fail`). 늘 false 입니다. */
            template <typename... Args>
            [[nodiscard]] static bool fail( XMLDocument& outDocument, const bool bNotFound, const utf8* pFormat, const Args&... args )
            {
                StringBuilder<constant::buffer::kMax1024> message;
                message.appendFormat( pFormat, args... );
                return outDocument.fail( message.toString(), bNotFound );
            }

            /** @brief 읽기 결과 @p bLoaded 와 루트 찾기를 한 결과로 접습니다. 세 입구(에셋 · 글 · 에셋 글)가 같은 판정을 쓴다. */
            static XMLRootStatus findRoot( const bool bLoaded, const XMLDocument& document, const utf8* pRootName, XMLNode& outRoot )
            {
                if ( bLoaded == false )
                    return XMLRootStatus::NotLoaded;
                outRoot = document.getRoot( pRootName );
                return outRoot.isValid() ? XMLRootStatus::Found : XMLRootStatus::RootMissing;
            }

            /** @brief 루트를 찾았으면 true 입니다. 문서는 읽었는데 루트가 없으면 @p context 에 적습니다(읽지 못한 까닭은 부르는 쪽이 적는다). */
            static bool validateRoot( const XMLRootStatus status, const utf8* pRootName, ValidationContext& context )
            {
                if ( status == XMLRootStatus::RootMissing )
                    context.addWarning( "Xml.MissingRoot", "Missing <%#> root", pRootName );
                return status == XMLRootStatus::Found;
            }

            /** @brief 문서 입구(`loadAssetDocument` · `loadDetachedDocument`)의 루트 판정입니다. 여기서 읽는 파일은 필수라 못 찾으면 오류다(`…OrWarn` 은 경고). */
            static bool validateRequiredRoot( const XMLRootStatus status, const XMLDocument& document, const utf8* pNotLoadedLogID, const utf8* pRootName, ValidationContext& context )
            {
                if ( status == XMLRootStatus::NotLoaded )
                    context.addError( pNotLoadedLogID, "문서를 읽지 못했다: %#", document.getLastError() );
                else if ( status == XMLRootStatus::RootMissing )
                    context.addError( "Xml.MissingRoot", "<%#> 루트가 없다", pRootName );
                return status == XMLRootStatus::Found;
            }

            /** @brief `loadRoot` 를 하고 @p context 의 출처 이름을 실제로 읽은 경로로 바꿉니다. */
            static XMLRootStatus loadRootAndSetSource( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, ValidationContext& context )
            {
                AssetReadOrigin     origin;
                const XMLRootStatus status = DataDocumentUtil::loadRoot( outDocument, assetID, pRootName, outRoot, &origin );
                context.setSource( 0, origin.empty() ? string( assetID.view() ) : origin.toString() );
                return status;
            }
        };
    } // namespace

    bool DataDocumentUtil::loadDataFileAs( XMLDocument& outDocument, const AbsolutePath& absPath, const AssetComposer& context, string* pOutBaseID )
    {
        string text;
        if ( AssetIO::readTextFile( absPath, text ) == false )
            return DataDocumentUtilInternal::fail( outDocument, false, "%#: cannot read the file (or it was read during cooking outside a cook job)", absPath.str() );
        if ( pOutBaseID != nullptr )
            *pOutBaseID = DataInheritance::findBasePath( text );
        return parseComposed( outDocument, text, absPath.str(), context );
    }

    bool DataDocumentUtil::loadAsset( XMLDocument& outDocument, const AssetID& assetID, AssetReadOrigin* pOutOrigin, uint64* pOutContentHash )
    {
        return loadAssetAs( outDocument, assetID, AssetComposer::forDocument(), pOutOrigin, nullptr, pOutContentHash );
    }

    bool DataDocumentUtil::loadAssetAs( XMLDocument& outDocument, const AssetID& assetID, const AssetComposer& context, AssetReadOrigin* pOutOrigin, string* pOutBaseID, uint64* pOutContentHash )
    {
        const string_view relativePath = assetID.view();
        if ( relativePath.empty() )
            return outDocument.fail( "empty path" );
        string          text;
        AssetReadOrigin origin;
        if ( AssetIO::readTextAsset( assetID, text, &origin, pOutContentHash ) == false )
        {
            // 읽기는 bool 하나라 없는 것과 못 읽은 것을 가르지 못한다. 진 경우에만 같은 찾기 규칙(`hasAsset`)으로 다시 묻는다.
            if ( AssetIO::hasAsset( assetID ) == false )
                return DataDocumentUtilInternal::fail( outDocument, true, "%#: not found (no file at that path and no resource by that name)", relativePath );
            return DataDocumentUtilInternal::fail( outDocument, false, "%#: cannot read (the asset exists but its bytes could not be read)", relativePath );
        }
        if ( pOutOrigin != nullptr )
            *pOutOrigin = origin;
        if ( pOutBaseID != nullptr )
            *pOutBaseID = DataInheritance::findBasePath( text );
        // 에셋 id 로 읽었으니 덮어쓰기 층과 다시 읽기 기록이 이 id 를 쓴다(`AssetComposer::withAsset`).
        return parseComposed( outDocument, text, origin.toString(), context.withAsset( assetID ) );
    }

    bool DataDocumentUtil::parseAssetText( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID )
    {
        return parseComposed( outDocument, xmlText, assetID.view(), AssetComposer::forDocument().withAsset( assetID ) );
    }

    bool DataDocumentUtil::parseData( XMLDocument& outDocument, string_view xmlText, string_view sourceName )
    {
        return parseComposed( outDocument, xmlText, sourceName, AssetComposer::forDocument() );
    }

    bool DataDocumentUtil::parseComposed( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const AssetComposer& context )
    {
        xmlText = StringUtil::skipUTF8Bom( xmlText ); // 글 입구 모두가 지난다 — 부르는 쪽마다 BOM 을 떼지 않는다
        string flatText;
        bool   bComposed = false;
        if ( context.compose( xmlText, sourceName, flatText, bComposed ) == false )
            return DataDocumentUtilInternal::fail( outDocument, false, "%#: its catalog inheritance could not be flattened (the log says why)", sourceName );
        return bComposed ? outDocument.parseFlattened( flatText, sourceName ) : outDocument.parse( xmlText, sourceName );
    }

    bool DataDocumentUtil::saveCompleteToFile( const XMLDocument& document, const AbsolutePath& absPath )
    {
        if ( absPath.empty() )
            return false;
        // 루트가 없는 문서는 빈 글이 된다 - 그대로 쓰면 있던 파일이 비워진다.
        const string text = document.saveToString();
        if ( text.empty() )
        {
            SW_LOG_ERROR_ID( "Xml.EmptyDocument", "XML document is empty - %# was not written", absPath.c_str() );
            return false;
        }
        return AssetSaveUtil::saveText( absPath, AssetSaveUtil::SaveText::makeComplete( text ) );
    }

    XMLRootStatus DataDocumentUtil::loadRoot( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, AssetReadOrigin* pOutOrigin )
    {
        return DataDocumentUtilInternal::findRoot( loadAsset( outDocument, assetID, pOutOrigin ), outDocument, pRootName, outRoot );
    }

    XMLRootStatus DataDocumentUtil::parseRoot( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName,
                                               XMLNode& outRoot )
    {
        return DataDocumentUtilInternal::findRoot( parseData( outDocument, xmlText, sourceName ), outDocument, pRootName, outRoot );
    }

    XMLRootStatus DataDocumentUtil::parseAssetRoot( XMLDocument& outDocument, string_view xmlText, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot )
    {
        return DataDocumentUtilInternal::findRoot( parseAssetText( outDocument, xmlText, assetID ), outDocument, pRootName, outRoot );
    }

    expected<void> DataDocumentUtil::parseRootOrError( XMLDocument& outDocument, string_view xmlText, string_view sourceName, const utf8* pRootName, XMLNode& outRoot )
    {
        if ( parseRoot( outDocument, xmlText, sourceName, pRootName, outRoot ) == XMLRootStatus::Found )
            return {};
        if ( outDocument.getLastError().empty() == false )
            return unexpected( Error{ Error::Type::InvalidArgument, "the document is not well-formed XML", outDocument.getLastError() } );
        return unexpected( Error{ Error::Type::InvalidArgument, "the root element is wrong", sourceName }.appendDetail( ": needs <" ).appendDetail( pRootName ).appendDetail( ">" ) );
    }

    bool DataDocumentUtil::loadRootOrWarn( XMLDocument& outDocument, const AssetID& assetID, const utf8* pRootName, XMLNode& outRoot, ValidationContext& context )
    {
        const XMLRootStatus status = DataDocumentUtilInternal::loadRootAndSetSource( outDocument, assetID, pRootName, outRoot, context );
        if ( status == XMLRootStatus::NotLoaded )
            context.addWarning( "Xml.ReadFailed", "Failed to read the document: %#", outDocument.getLastError() ); // 없는 파일 · 빈 글은 문서가 로그를 남기지 않는다
        return DataDocumentUtilInternal::validateRoot( status, pRootName, context );
    }

    bool DataDocumentUtil::parseRootOrWarn( XMLDocument& outDocument, string_view xmlText, ValidationContext& context, const utf8* pRootName, XMLNode& outRoot )
    {
        const XMLRootStatus status = parseRoot( outDocument, xmlText, context.getSourceLabel(), pRootName, outRoot );
        if ( status == XMLRootStatus::NotLoaded )
            context.addWarning( "Xml.ParseFailed", "Failed to parse the document: %#", outDocument.getLastError() );
        return DataDocumentUtilInternal::validateRoot( status, pRootName, context );
    }

    bool DataDocumentUtil::loadAssetDocument( const AssetID& assetID, const utf8* pRootName, const void* pRead, DocumentReadFunction pfnRead )
    {
        XMLDocument       document;
        XMLNode           root;
        ValidationContext context;

        const XMLRootStatus status = DataDocumentUtilInternal::loadRootAndSetSource( document, assetID, pRootName, root, context );
        const bool          bFound = DataDocumentUtilInternal::validateRequiredRoot( status, document, "Xml.ReadFailed", pRootName, context );
        const bool          bRead  = bFound && pfnRead( pRead, document, root, context );
        return context.report() && bRead; // 알림은 늘 한 번 낸다(앞이 false 여도)
    }

    bool DataDocumentUtil::loadDetachedDocument( string_view xmlText, string_view sourceName, const utf8* pRootName, const void* pRead, DocumentReadFunction pfnRead )
    {
        XMLDocument       document;
        XMLNode           root;
        ValidationContext context( sourceName );

        const XMLRootStatus status = parseRoot( document, xmlText, sourceName, pRootName, root );
        const bool          bFound = DataDocumentUtilInternal::validateRequiredRoot( status, document, "Xml.ParseFailed", pRootName, context );
        const bool          bRead  = bFound && pfnRead( pRead, document, root, context );
        return context.report() && bRead;
    }
} // namespace sw
