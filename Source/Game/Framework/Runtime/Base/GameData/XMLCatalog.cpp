#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Core/Log/Logger.h"

#include "Engine/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogReadResult.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    void XMLCatalogReadResult::reportNoEntries( ValidationContext& context, const utf8* pRootName )
    {
        context.addWarning( "XMLCatalog.NoEntries", "<%#> has no entries", pRootName );
    }

    void XMLCatalogReadResult::reportRepeated( ValidationContext& context, const utf8* pParentName, const utf8* pName )
    {
        context.addError( "Xml.RepeatedElement", "<%#> has <%#> more than once", pParentName, pName );
    }

    void XMLCatalogReadResult::reportUnknownElement( ValidationContext& context, const utf8* pName, string_view sourceLabel )
    {
        const string previousLabel = context.getSourceLabel();
        if ( sourceLabel.empty() == false )
            context.setSource( 0, sourceLabel );
        context.addError( "Xml.UnknownElement", "unknown element <%#>", pName );
        if ( sourceLabel.empty() == false )
            context.setSource( 0, previousLabel );
    }

    bool XMLCatalogLoader::loadFromAsset( void* pCatalog, ReadRootFunction pReadRoot, const AssetID& assetID, const utf8* pRootName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context;
        if ( XMLReadUtil::loadRootOrWarn( doc, assetID, pRootName, root, context ) == false )
        {
            (void)context.report();
            return false;
        }
        // 루트 읽기 전체가 이 문맥에 적고, 읽기를 끝낸 이 자리에서 한 번 낸다. 원소 하나의 오류는 그 원소만 빼므로 결과는 읽기의 답을 따른다.
        const bool bRead = doc.isCooked() ? pReadRoot( pCatalog, XMLCatalogRoot{ root }, context ) // 참조 규칙은 쿠커가 같은 표로 보았다
                                          : readAndValidate( pCatalog, pReadRoot, root, context );
        (void)context.report();
        return bRead;
    }

    bool XMLCatalogLoader::loadCatalog( void* pCatalog, ReadRootFunction pReadRoot, const AssetID& assetID, const utf8* pRootName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context;
        if ( XMLReadUtil::loadRootOrWarn( doc, assetID, pRootName, root, context ) == false )
        {
            (void)context.report();
            return false;
        }
        if ( doc.isCooked() )
        {
            const bool bCookedRead = pReadRoot( pCatalog, XMLCatalogRoot{ root }, context );
            (void)context.report();
            return bCookedRead;
        }
        DataCatalogReferenceRules rules;
        if ( rules.loadFromAsset() == false )
            return false;
        // 쿠킹 표 오류는 읽기를 막지 않는다 — 루트 읽기의 결과와 함께 낸다.
        if ( rules.isCookedRoot( pRootName ) == false )
            context.addError( "XMLCatalog.RootNotCooked", "catalog root <%#> has no <Cooked> row in '%#' - packs would ship it as text", pRootName, DataCatalogReferenceRules::kTableAssetID );
        const bool bRead       = pReadRoot( pCatalog, XMLCatalogRoot{ root }, context );
        const bool bReferenced = rules.validateDocument( root, context ); // 쿠커와 같은 표다
        (void)context.report();
        return bRead && bReferenced;
    }

    bool XMLCatalogLoader::readAndValidate( void* pCatalog, ReadRootFunction pReadRoot, const XMLNode& root, ValidationContext& context )
    {
        // 둘 다 돈다 — 형식 오류와 참조 오류를 한 번에 모두 알린다. 참조 규칙은 쿠커와 같은 데이터 표다(`DataCatalogReferenceRules`).
        const bool bRead       = pReadRoot( pCatalog, XMLCatalogRoot{ root }, context );
        const bool bReferenced = DataCatalogReferenceRules::validateWithTable( root, context );
        return bRead && bReferenced;
    }

    bool XMLCatalogLoader::loadFromDetachedText( void* pCatalog, ReadRootFunction pReadRoot, string_view xmlText, string_view sourceName, const utf8* pRootName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context( sourceName );
        if ( XMLReadUtil::parseRootOrWarn( doc, xmlText, context, pRootName, root ) == false )
        {
            (void)context.report();
            return false;
        }
        const bool bRead = readAndValidate( pCatalog, pReadRoot, root, context );
        (void)context.report();
        return bRead;
    }
} // namespace sw
