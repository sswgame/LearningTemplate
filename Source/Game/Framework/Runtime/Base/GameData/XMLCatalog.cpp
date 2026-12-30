#include "pch.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalog.h"

#include "Core/Log/Logger.h"

#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/Inherit/DataCatalogReferenceRules.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogRoot.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool XMLCatalogLoader::isLoaded( const XMLElementReadResult& result )
    {
        return result.isLoaded();
    }

    void XMLCatalogLoader::reportNoEntries( ValidationContext& context, const utf8* pRootName )
    {
        context.addWarning( "XMLCatalog.NoEntries", "<%#> has no entries", pRootName );
    }

    bool XMLCatalogLoader::loadFromAsset( void* pCatalog, ReadRootFunction pReadRoot, const AssetID& assetID, const utf8* pRootName, CookedRowCheck cookedRowCheck )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context;
        if ( DataDocumentUtil::loadRootOrWarn( doc, assetID, pRootName, root, context ) == false )
        {
            (void)context.report();
            return false;
        }
        return readAndValidate( pCatalog, pReadRoot, doc, root, pRootName, cookedRowCheck, context );
    }

    bool XMLCatalogLoader::loadFromDetachedText( void* pCatalog, ReadRootFunction pReadRoot, string_view xmlText, string_view sourceName, const utf8* pRootName )
    {
        XMLDocument       doc;
        XMLNode           root;
        ValidationContext context( sourceName );
        if ( DataDocumentUtil::parseRootOrWarn( doc, xmlText, context, pRootName, root ) == false )
        {
            (void)context.report();
            return false;
        }
        return readAndValidate( pCatalog, pReadRoot, doc, root, pRootName, CookedRowCheck::Skip, context );
    }

    bool XMLCatalogLoader::readAndValidate( void* pCatalog, ReadRootFunction pReadRoot, const XMLDocument& doc, const XMLNode& root, const utf8* pRootName, CookedRowCheck cookedRowCheck,
                                            ValidationContext& context )
    {
        const bool bRead       = pReadRoot( pCatalog, XMLCatalogRoot{ doc, root }, context );
        bool       bReferenced = true;
        if ( doc.isCooked() == false ) // 쿠킹본의 참조는 쿠커가 같은 표로 보았다
        {
            // 읽기와 참조 검사를 둘 다 돌려 형식 오류와 참조 오류를 한 번에 알린다.
            const shared_ptr<const DataCatalogReferenceRules> pRules = DataCatalogReferenceRules::load();
            bReferenced                                              = pRules != nullptr && pRules->validateDocument( root, context );
            const bool bCookedRequired                               = cookedRowCheck == CookedRowCheck::Require && bReferenced;
            if ( bCookedRequired && pRules->isCookedRoot( pRootName ) == false )
                context.addError( "XMLCatalog.RootNotCooked", "카탈로그 루트 <%#> 가 쿠킹 루트 표(XMLCatalogRoots.gen.h)에 없다 - kXMLRootName 을 XMLCatalog.h 의 예처럼 한 줄로 선언하고 다시 configure 한다(그대로면 팩에 글로 담긴다)", pRootName );
        }
        // 카탈로그 읽기는 전부 아니면 없음이다. 루트 읽기가 성공을 돌려줘도 문맥에 오류가 하나라도 적혔으면 실패다(틀린 줄만 뺀 부분 표를 내놓지 않는다).
        const bool bClean = context.report();
        return bRead && bReferenced && bClean;
    }
} // namespace sw
