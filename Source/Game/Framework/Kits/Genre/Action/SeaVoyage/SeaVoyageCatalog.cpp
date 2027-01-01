#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/SeaVoyage/SeaVoyageCatalog.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief `<SeaVoyageCatalog>` 루트의 속성입니다. */
    REFLECT()
    struct SeaVoyageCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 보물과 항구 강화 값의 통화
    };

    SeaVoyageCatalog::SeaVoyageCatalog()
        : _currency{}
    {
    }

    XMLElementReadResult SeaVoyageCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootRead] = root.readProperties<SeaVoyageCatalogRootDef>( context, &XMLFields::isChildReadByCaller );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _currency = rootDef._currency;
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows ); // 틀린 항목이 하나라도 있으면 로드 실패다
    }

    /** @brief `SeaVoyageCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( SeaVoyage, SeaVoyageCatalog, SW_KIT_API, SeaVoyageCatalog::kAssetType.withLoader( AssetTypeLoader::of<SeaVoyageCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "SeaVoyageCatalog.cpp.gen.inl"
