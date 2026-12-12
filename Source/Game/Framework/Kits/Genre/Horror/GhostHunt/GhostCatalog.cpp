#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/GhostHunt/GhostCatalog.h"

#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    GhostCatalog::GhostCatalog()
        : _flashlight{}
        , _vacuum{}
        , _ghostCatalog{}
        , _roomCatalog{}
        , _doorCatalog{}
        , _furnitureCatalog{}
        , _booCatalog{}
        , _currency{ GhostHuntRootDef{}._currency }
    {
    }

    XMLElementReadResult GhostCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<GhostHuntRootDef>( context );
        if ( bRootDefRead )
            _currency = rootDef._currency;
        using Element                          = XMLCatalogElement<GhostCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&GhostCatalog::_flashlight>( "Flashlight" ),
            Element::of<&GhostCatalog::loadVacuum>( "Vacuum" ),
            Element::of<&GhostCatalog::_ghostCatalog>( "Ghost" ),
            Element::of<&GhostCatalog::_roomCatalog>( "Room" ),
            Element::of<&GhostCatalog::_doorCatalog>( "Lock" ),
            Element::of<&GhostCatalog::loadFurniture>( "Furniture" ),
            Element::of<&GhostCatalog::_booCatalog>( "Boo" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return result;
    }

    bool GhostCatalog::loadVacuum( const XMLNode& node, ValidationContext& context )
    {
        auto [vacuum, bVacuumRead] = XMLFields::readProperties<GhostVacuumDef>( node, context );
        if ( bVacuumRead == false )
            return false;
        // 단계가 없으면 흡입 피해가 0 이라 유령을 잡을 수 없다.
        if ( vacuum._listStagePower.empty() )
        {
            context.addError( "GhostCatalog.VacuumNeedsStages", "<Vacuum> needs stages=\"...\"" );
            return false;
        }
        _vacuum = vacuum;
        return true;
    }

    bool GhostCatalog::loadFurniture( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<GhostFurnitureDef> furnitureRead = XMLFields::readProperties<GhostFurnitureDef>( node, context, { "search" } );
        GhostFurnitureDef&                    furniture     = furnitureRead._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        bool                                  bValid        = furnitureRead._bValid;
        // 뒤지는 방법은 적었으면 그것만 된다(적지 않으면 둘 다). 모르는 이름은 오류다.
        const string_view search = node.getAttributeText( "search" );
        if ( search.empty() == false )
        {
            furniture._bVacuum = false;
            furniture._bShake  = false;
            StringUtil::forEachToken( search, XMLReadUtil::kListSeparators, [&]( string_view token )
            {
                if ( StringUtil::equals( token, string_view( "Vacuum" ) ) )
                {
                    furniture._bVacuum = true;
                }
                else if ( StringUtil::equals( token, string_view( "Shake" ) ) )
                {
                    furniture._bShake = true;
                }
                else
                {
                    context.addError( "GhostCatalog.FurnitureUnknownSearchMode", "furniture '%#' has an unknown search mode '%#' (Vacuum, Shake)", furniture._id.c_str(), token );
                    bValid = false;
                }
            } );
            // 구분자만 적으면 어느 방법으로도 뒤질 수 없는 가구가 된다.
            const bool bNoSearchMode = furniture._bVacuum == false && furniture._bShake == false;
            if ( bValid && bNoSearchMode )
            {
                context.addError( "GhostCatalog.FurnitureNeedsSearchMode", "furniture '%#' has an empty search mode (Vacuum, Shake)", furniture._id.c_str() );
                bValid = false;
            }
        }
        return bValid && GameDataXML::addUnique( furniture, context, _furnitureCatalog );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<GhostCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( GhostCatalog, GhostCatalog, SW_KIT_API, GhostCatalog::kAssetType.withLoader( AssetTypeLoader::of<GhostCatalog>( MemoryTag::Game ) ) );
} // namespace sw
