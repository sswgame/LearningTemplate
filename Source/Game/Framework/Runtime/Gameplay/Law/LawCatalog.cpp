#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Law/LawCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    /** @brief `<LawCatalog>` 루트 속성입니다. */
    REFLECT()
    struct LawCatalogRootParams
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _currency{}; ///< 현상금 · 보석금을 치르는 화폐
    };

    LawCatalog::LawCatalog()
        : _crimeCatalog{}
        , _regionCatalog{}
        , _listPursuit{}
        , _currency{} // 루트 `currency` 가 필수다(LawCatalogRootParams). 품는 카탈로그는 `setCurrency` 로 준다
    {
    }

    const LawPursuitDef* LawCatalog::findPursuit( int32 wantedLevel ) const
    {
        const LawPursuitDef* pFound = nullptr;
        for ( const LawPursuitDef& pursuit : _listPursuit )
        {
            if ( wantedLevel > 0 && pursuit._level <= wantedLevel )
                pFound = &pursuit;
        }
        return pFound;
    }

    bool LawCatalog::loadCrime( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _crimeCatalog );
    }

    bool LawCatalog::loadRegion( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _regionCatalog );
    }

    bool LawCatalog::loadPursuit( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = GameDataXML::readDef<LawPursuitDef>( node, context );
        if ( bValid && VectorUtil::findBy<&LawPursuitDef::_level>( _listPursuit, def._level ) != nullptr )
        {
            context.addError( "LawCatalog.DuplicatePursuit", "<Pursuit level=\"%#\"> is written twice", def._level );
            bValid = false;
        }
        if ( bValid )
            _listPursuit.push_back( std::move( def ) );
        return bValid;
    }

    void LawCatalog::finishLoad( ValidationContext& context )
    {
        VectorUtil::sort<SortStability::Stable>( _listPursuit, []( const LawPursuitDef& lhs, const LawPursuitDef& rhs )
        { return lhs._level < rhs._level; } );
        for ( const LawRegionDef& region : _regionCatalog.getAll() )
        {
            if ( region._escapeCrime.empty() == false && findCrime( region._escapeCrime ) == nullptr )
                context.addError( "LawCatalog.UnknownEscapeCrime", "<Region id=\"%#\"> escapeCrime names an unknown crime", region._id.c_str() );
        }
    }

    XMLElementReadResult LawCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootDefRead] = root.readProperties<LawCatalogRootParams>( context, &XMLFields::isChildReadByCaller );
        if ( bRootDefRead )
            _currency = rootDef._currency;
        using Element                          = XMLCatalogElement<LawCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&LawCatalog::loadCrime>( "Crime" ),
            Element::of<&LawCatalog::loadRegion>( "Region" ),
            Element::of<&LawCatalog::loadPursuit>( "Pursuit" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        finishLoad( context );
        return result;
    }

    /** @brief `LawCatalog` 의 데이터 파일 종류입니다. */
    SW_MODULE_SHARED_ASSET_CACHE( Law, LawCatalog, SW_GAME_API, LawCatalog::kAssetType.withLoader( AssetTypeLoader::of<LawCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "LawCatalog.cpp.gen.inl"
