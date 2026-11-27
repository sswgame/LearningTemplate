#include "pch.h"

#include "GameFramework/Runtime/Foundation/GameData/XMLCatalog.h"

#include "Core/Log/Logger.h"

#include "Engine/Reflection/ReflectionValidation.h"
#include "Engine/Serialization/Inherit/DataCatalogReferences.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogRoot.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogTable.h"

namespace sw
{
    void XMLCatalogReadResult::reportNoEntries( ValidationContext& context, const utf8* pRootName )
    {
        context.addWarning( "XMLCatalog.NoEntries", "<%#> has no entries", pRootName );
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
        const bool bRead = pReadRoot( pCatalog, XMLCatalogRoot{ root }, context );
        (void)context.report();
        const bool bReferenced = rules.validateDocument( root, context.getSourceLabel() ); // 참조 규칙은 따로 알린다(쿠커와 같은 표)
        return bRead && bReferenced;
    }

    bool XMLCatalogLoader::readAndValidate( void* pCatalog, ReadRootFunction pReadRoot, const XMLNode& root, ValidationContext& context )
    {
        // 둘 다 돈다 — 형식 오류와 참조 오류를 한 번에 모두 알린다. 참조 규칙은 쿠커와 같은 데이터 표다(`DataCatalogReferenceRules`).
        const bool bRead       = pReadRoot( pCatalog, XMLCatalogRoot{ root }, context );
        const bool bReferenced = DataCatalogReferenceRules::validateWithTable( root, context.getSourceLabel() );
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
