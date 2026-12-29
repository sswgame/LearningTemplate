#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/GamePackDataUtil.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/World/Land/LandRegistry.h"

namespace sw
{
    ParkLayout::ParkLayout()
        : _rules{}
        , _listPlacement{}
        , _gatePosition{}
        , _entryFee{ 0 }
        , _startingCash{ 0 }
        , _pCoasterLayouts{}
    {
    }

    bool ParkLayout::loadFromAsset( const AssetID& assetID )
    {
        const string&        layoutPath = assetID.str();
        string               coasterPath;
        const expected<void> path = GamePackDataUtil::tryMakeSiblingTypePath( layoutPath, kDataType, CoasterLayoutCatalog::kDataType, coasterPath );
        if ( path.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ParkLayout.CoasterLayoutsNoPath", "%#: the coaster layouts have no path - %#", layoutPath.c_str(), path.error() );
            return false;
        }
        // 코스터 레이아웃은 공유 캐시의 한 벌이다 — 배치를 쓰는 쪽과 같은 객체를 읽고 배치가 쥔다.
        SharedAssetRef<CoasterLayoutCatalog> pLayouts = SharedAssetCache<CoasterLayoutCatalog>::load( coasterPath );
        if ( pLayouts == nullptr )
            return false;
        if ( GameDataXML::loadFromAsset( *this, &ParkLayout::loadRoot, *pLayouts, assetID, "ParkLayout" ) == false )
            return false;
        _pCoasterLayouts = std::move( pLayouts );
        return true;
    }

    bool ParkLayout::loadFromDetachedText( string_view xmlText, const CoasterLayoutCatalog& layouts, string_view sourceName )
    {
        return GameDataXML::loadFromDetachedText( *this, &ParkLayout::loadRoot, layouts, xmlText, sourceName, "ParkLayout" );
    }

    XMLElementReadResult ParkLayout::loadRoot( const XMLCatalogRoot& root, const CoasterLayoutCatalog& layouts, ValidationContext& context )
    {
        // 형식 · 필수 · 범위는 스키마(ParkLayoutRootDef · ParkFlatRideDef · ParkCoasterDef)가 정한다. 여기에는 기본값 리터럴이 없다.
        auto [rootDef, bRoot] = root.readProperties<ParkLayoutRootDef>( context );
        _gatePosition         = float3{ rootDef._gateX, 0.0f, rootDef._gateZ };
        _entryFee             = rootDef._entryFee;
        _startingCash         = rootDef._startingCash;

        _listPlacement.clear();
        /** 코스터는 설계 카탈로그를 받아야 해서 문맥을 든 읽는 쪽을 둔다. 함수 안의 형식이라 이 클래스의 비공개를 볼 수 있다. */
        struct ParkElementReader
        {
            ParkLayout&                            _layout;
            const CoasterLayoutCatalog&            _layouts;
            XMLCatalogFieldList<ParkElementReader> _elementRows{};
            ThemeParkRules                         _rules{ _elementRows.addRequired<&ParkElementReader::_rules>( "Rules" ) }; ///< 공원 규칙은 데이터에만 있다(C++ 기본값으로 열리지 않는다). 참조 칸은 멤버 포인터로 못 적어 여기 읽고 끝나면 배치에 옮긴다

            bool loadFlatRide( const XMLNode& node, ValidationContext& context ) { return _layout.loadFlatRide( node, context ); }
            bool loadCoaster( const XMLNode& node, ValidationContext& context ) { return _layout.loadCoaster( node, _layouts, context ); }
            bool loadExhibit( const XMLNode& node, ValidationContext& context ) { return _layout.loadExhibit( node, context ); }
        };
        using Element                          = XMLCatalogElement<ParkElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&ParkElementReader::loadFlatRide>( "FlatRide" ),
            Element::of<&ParkElementReader::loadCoaster>( "Coaster" ),
            Element::of<&ParkElementReader::loadExhibit>( "Exhibit" ),
        };
        ParkElementReader          reader{ *this, layouts };
        const XMLElementReadResult result = XMLCatalogLoader::readInTableOrder( reader, root, context, reader._elementRows.with( kArrElement ) ); // 놀이기구가 하나도 없는 배치는 실패다
        _rules                            = reader._rules;
        return bRoot ? result : XMLElementReadResult::makeFailed();
    }

    bool ParkLayout::loadFlatRide( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<ParkFlatRideDef>( node, context );
        if ( bDefRead == false )
            return false;
        _listPlacement.push_back( makeFlatPlacement( def ) );
        return true;
    }

    bool ParkLayout::loadExhibit( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<ParkExhibitDef>( node, context );
        if ( bDefRead == false )
            return false;
        ParkRidePlacement placement = makeFlatPlacement( def );
        placement._ride._bExhibit   = SW_TRUE;
        ParkExhibit& exhibit        = placement._exhibit;
        exhibit._habitat._grass     = def._grass;
        exhibit._habitat._foliage   = def._foliage;
        exhibit._habitat._water     = def._water;
        exhibit._preferred._grass   = def._likesGrass;
        exhibit._preferred._foliage = def._likesFoliage;
        exhibit._preferred._water   = def._likesWater;
        exhibit._area               = def._sizeX * def._sizeZ;
        exhibit._spacePerAnimal     = def._spacePerAnimal;
        exhibit._animalCount        = def._animals;
        exhibit._maxAnimals         = def._maxAnimals;
        _listPlacement.push_back( placement );
        return true;
    }

    ParkRidePlacement ParkLayout::makeFlatPlacement( const ParkFlatRideDef& def )
    {
        ParkRidePlacement placement;
        ParkRide&         ride     = placement._ride;
        ride._id                   = hashed_string( def._id );
        ride._name                 = def._name;
        ride._excitement           = def._excitement;
        ride._intensity            = def._intensity;
        ride._nausea               = def._nausea;
        ride._cycleTime            = def._cycleTime;
        ride._capacity             = def._capacity;
        ride._price                = def._price;
        ride._runningCostPerMinute = def._runningCost;
        ride._entrance             = float3{ def._entranceX, 0.0f, def._entranceZ };
        placement._position        = float3{ def._x, 0.0f, def._z };
        placement._buildCost       = def._cost;
        placement._shape           = def._shape;
        placement._size            = float3{ def._sizeX, def._sizeY, def._sizeZ };
        // 공유 땅에서 얻는 영역은 놓인 자리 · 크기와 같다(에디터 미리보기의 겹침 검사도 이 사각형을 쓴다).
        ride._footprintCenter = placement._position;
        ride._footprintSize   = placement._size;
        placement._color      = def._color;
        placement._spin       = def._spin;
        return placement;
    }

    bool ParkLayout::loadCoaster( const XMLNode& node, const CoasterLayoutCatalog& layouts, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<ParkCoasterDef>( node, context );
        if ( bDefRead == false )
            return false;
        const CoasterLayoutDef* pLayout = layouts.find( def._layout );
        if ( pLayout == nullptr )
        {
            context.addError( "ParkLayout.CoasterLayoutNotCoaster", "<Coaster> layout '%#' is not in the coaster catalog - skipped", def._layout.c_str() );
            return false;
        }
        ParkRidePlacement placement;
        placement._layoutID       = pLayout->_id;
        placement._ride._id       = pLayout->_id;
        placement._ride._name     = pLayout->_name;
        placement._ride._capacity = def._capacity;
        placement._position       = float3{ def._x, 0.0f, def._z };
        placement._heading        = def._heading;
        placement._loadTime       = def._loadTime;
        placement._buildCost      = def._cost;
        placement._color          = def._color;
        _listPlacement.push_back( placement );
        return true;
    }
} // namespace sw
