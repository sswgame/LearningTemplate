#include "pch.h"

#include "Game/Framework/Kits/Feature/World/Domain/DomainCatalog.h"

#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    DomainCatalog::DomainCatalog()
        : _catalog{}
    {
    }

    XMLElementReadResult DomainCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<DomainCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&DomainCatalog::_catalog>( "Entry" ),
        };
        const XMLElementReadResult result    = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        bool                       bAllValid = true;
        for ( const DomainDef& def : getEntries() )
        {
            if ( def._radius <= 0.0f )
            {
                context.addError( "DomainCatalog.EntryInvalid", "domain '%#' needs a radius above 0", def._id.c_str() );
                bAllValid = false;
            }
            if ( def._mode == DomainMode::NewWorld && def._scene.isSet() == false )
            {
                context.addError( "DomainCatalog.EntryInvalid", "domain '%#' opens a new world but names no scene", def._id.c_str() );
                bAllValid = false;
            }
            if ( def._mode == DomainMode::InPlace && def._bPreload )
            {
                context.addError( "DomainCatalog.EntryInvalid", "영역 '%#' 은 제자리 영역이라 미리 읽을 씬이 없습니다(preload 를 지우십시오)", def._id.c_str() );
                bAllValid = false;
            }
        }
        return bAllValid ? result : XMLElementReadResult::makeFailed();
    }

    /** @brief `DomainCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( Domain, DomainCatalog, SW_KIT_API, DomainCatalog::kAssetType.withLoader( AssetTypeLoader::of<DomainCatalog>( MemoryTag::Game ) ) );
} // namespace sw
