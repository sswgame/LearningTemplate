#include "pch.h"

#include "GameFramework/Kits/Genre/Simulation/ThemePark/ParkLayout.h"

#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Engine/Serialization/XML/XMLDocument.h"

#include "GameFramework/Kits/Genre/Simulation/ThemePark/CoasterTrack.h"
#include "GameFramework/Runtime/Foundation/GameData/GameDataXML.h"
#include "GameFramework/Runtime/Foundation/GameData/GamePackDataUtil.h"
#include "GameFramework/Runtime/Foundation/GameData/XMLCatalogReadResult.h"

namespace sw
{
    ParkLayout::ParkLayout()
        : _rules{}
        , _rulesCount{ 0 }
        , _listPlacement{}
        , _gatePosition{}
        , _entryFee{ 0 }
        , _startingCash{ 0 }
        , _pCoasterLayouts{}
    {
    }

    bool ParkLayout::loadFromAsset( const AssetID& assetID )
    {
        const string& layoutPath = assetID.str();
        string        coasterPath;
        if ( const expected<void> path = GamePackDataUtil::tryMakeSiblingKindPath( layoutPath, kDataKind, CoasterLayoutCatalog::kDataKind, coasterPath ); path.has_value() == false )
        {
            SW_LOG_ERROR_ID( "ParkLayout.CoasterLayoutsNoPath", "%#: the coaster layouts have no path - %# (%#)", layoutPath.c_str(), path.error().message(), path.error().detail() );
            return false;
        }
        // 코스터 레이아웃은 공유 캐시의 한 벌이다 — 배치를 쓰는 쪽과 같은 객체를 읽고 배치가 쥔다.
        SharedAssetRef<CoasterLayoutCatalog> pLayouts = SharedAssetCache<CoasterLayoutCatalog>::acquire( coasterPath );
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

    bool ParkLayout::loadRoot( const XMLCatalogRoot& root, const CoasterLayoutCatalog& layouts, ValidationContext& context )
    {
        // 형식 · 필수 · 범위는 스키마(ParkLayoutRootDef · ParkFlatRideDef · ParkCoasterDef)가 정한다. 여기에는 기본값 리터럴이 없다.
        ParkLayoutRootDef rootDef;
        const bool        bRoot = root.readProperties( rootDef, context );
        _gatePosition           = float3{ rootDef._gateX, 0.0f, rootDef._gateZ };
        _entryFee               = rootDef._entryFee;
        _startingCash           = rootDef._startingCash;

        _listPlacement.clear();
        /** 코스터는 설계 카탈로그를 받아야 해서 문맥을 든 읽는 쪽을 둔다. 함수 안의 형식이라 이 클래스의 비공개를 볼 수 있다. */
        struct ParkElementReader
        {
            ParkLayout&                 _layout;
            const CoasterLayoutCatalog& _layouts;

            bool loadFlatRide( const XMLNode& node, ValidationContext& context ) { return _layout.loadFlatRide( node, context ); }
            bool loadCoaster( const XMLNode& node, ValidationContext& context ) { return _layout.loadCoaster( node, _layouts, context ); }
            bool loadRules( const XMLNode& node, ValidationContext& context ) { return _layout.loadRules( node, context ); }
        };
        using Element                          = XMLCatalogElement<ParkElementReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&ParkElementReader::loadFlatRide>( "FlatRide" ).uncounted(),
            Element::of<&ParkElementReader::loadCoaster>( "Coaster" ).uncounted(),
            Element::of<&ParkElementReader::loadRules>( "Rules" ).uncounted(),
        };
        _rulesCount = 0;
        ParkElementReader reader{ *this, layouts };
        const bool        bElements = XMLCatalogReadResult::readInTableOrder( reader, root, context, kArrElement ).isClean();
        // 공원 규칙은 데이터에만 있다 — 규칙 줄이 없는 배치는 공원을 열지 않는다(C++ 기본값으로 열리지 않는다, 감사 K-4).
        if ( _rulesCount == 0 )
            context.addError( "ParkLayout.RulesMissing", "<ParkLayout> needs one <Rules .../> line (every park rule value is data)" );
        return bRoot && bElements && _rulesCount > 0 && _listPlacement.empty() == false;
    }

    bool ParkLayout::loadRules( const XMLNode& node, ValidationContext& context )
    {
        ThemeParkSettings rules;
        if ( XMLFields::readProperties( node, rules, context ) == false )
        {
            context.addError( "ParkLayout.RulesInvalid", "<Rules> has missing or out-of-range values" );
            return false;
        }
        _rules = rules;
        ++_rulesCount;
        return true;
    }

    bool ParkLayout::loadFlatRide( const XMLNode& node, ValidationContext& context )
    {

        ParkFlatRideDef def;
        if ( XMLFields::readProperties( node, def, context ) == false )
        {
            return false;
        }
        ParkRidePlacement placement;
        ParkRide&         ride     = placement._ride;
        ride._id                   = hashed_string( def._id );
        ride._name                 = def._name;
        ride._excitement           = def._excitement;
        ride._intensity            = def._intensity;
        ride._nausea               = def._nausea;
        ride._cycleTime            = static_cast<float32>( def._cycleTimeSeconds.toSeconds() );
        ride._capacity             = def._capacity;
        ride._price                = def._price;
        ride._runningCostPerMinute = def._runningCost;
        ride._entrance             = float3{ def._entranceX, 0.0f, def._entranceZ };
        placement._position        = float3{ def._x, 0.0f, def._z };
        placement._buildCost       = def._cost;
        placement._shape           = def._shape;
        placement._size            = float3{ def._sizeX, def._sizeY, def._sizeZ };
        placement._color           = def._color;
        placement._spin            = def._spin;
        _listPlacement.push_back( placement );
        return true;
    }

    bool ParkLayout::loadCoaster( const XMLNode& node, const CoasterLayoutCatalog& layouts, ValidationContext& context )
    {

        ParkCoasterDef def;
        if ( XMLFields::readProperties( node, def, context ) == false )
        {
            return false;
        }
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
        placement._loadTime       = static_cast<float32>( def._loadTimeSeconds.toSeconds() );
        placement._buildCost      = def._cost;
        placement._color          = def._color;
        _listPlacement.push_back( placement );
        return true;
    }
} // namespace sw
