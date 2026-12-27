#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/SRPGCatalog.h"

#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    int32 SRPGPilotStats::get( SRPGPilotStat stat ) const
    {
        switch ( stat )
        {
            case SRPGPilotStat::Shooting:
                return _shooting;
            case SRPGPilotStat::Melee:
                return _melee;
            case SRPGPilotStat::Reaction:
                return _reaction;
            case SRPGPilotStat::Awaken:
                return _awaken;
            case SRPGPilotStat::Defense:
                return _defense;
            case SRPGPilotStat::Count:
                break;
        }
        return 0;
    }

    int32 SRPGPilotDef::computeStat( SRPGPilotStat stat, int32 level ) const
    {
        return _stats.get( stat ) + _growth.get( stat ) * MathUtil::max( 0, level - 1 );
    }

    int32 SRPGRules::countMoraleTier( int32 morale ) const
    {
        // 단계는 기력 오름차순이다(카탈로그 읽기가 본다) — 닿지 못한 첫 단계에서 멈춘다.
        int32 count = 0;
        while ( count < static_cast<int32>( _listMoraleTier.size() ) && _listMoraleTier[static_cast<size_t>( count )]._morale <= morale )
        {
            ++count;
        }
        return count;
    }

    SRPGCatalog::SRPGCatalog()
        : _terrainCatalog{}
        , _weaponCatalog{}
        , _unitCatalog{}
        , _pilotCatalog{}
        , _pilotCurve{}
        , _unitCurve{}
        , _rules{}
        , _pElementRules{}
        , _listSurfaceName{}
        , _listElementName{}
    {
    }

    XMLElementReadResult SRPGCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<SRPGCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&SRPGCatalog::_rules>( "Rules" ).uncounted().required(), // 규칙만 적은 파일은 지형 · 유닛이 없어 읽기 실패다. 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다
            Element::of<&SRPGCatalog::_pilotCurve>( "PilotCurve" ).uncounted(),
            Element::of<&SRPGCatalog::_unitCurve>( "UnitCurve" ).uncounted(),
            Element::of<&SRPGCatalog::loadTerrain>( "Terrain" ),
            Element::of<&SRPGCatalog::loadWeapon>( "Weapon" ),
            Element::of<&SRPGCatalog::loadUnit>( "Unit" ),
            Element::of<&SRPGCatalog::loadPilot>( "Pilot" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 칸 읽기는 칸 하나씩의 범위만 안다. 기력 순서(하한 <= 시작 <= 상한)는 칸 사이 관계라 읽은 뒤 한 번 본다(틀린 칸 오류는 읽기가 이미 남겼다).
        if ( _rules._moraleMin > _rules._moraleStart || _rules._moraleStart > _rules._moraleMax )
        {
            context.addError( "SRPGCatalog.RulesMoraleOutOfOrder", "<Rules> needs moraleMin <= moraleStart <= moraleMax (got %# / %# / %#)", _rules._moraleMin, _rules._moraleStart, _rules._moraleMax );
            return XMLElementReadResult::makeFailed();
        }
        // 사기 단계도 칸 사이 관계다: 기력이 오름차순이어야 닿은 단계 수가 곧 단계 번호다.
        for ( size_t index = 1; index < _rules._listMoraleTier.size(); ++index )
        {
            if ( _rules._listMoraleTier[index - 1]._morale < _rules._listMoraleTier[index]._morale )
                continue;
            context.addError( "SRPGCatalog.MoraleTiersOutOfOrder", "<Rules> moraleTiers 는 기력 오름차순이어야 한다(%# 다음에 %#)", _rules._listMoraleTier[index - 1]._morale, _rules._listMoraleTier[index]._morale );
            return XMLElementReadResult::makeFailed();
        }
        if ( bindElementRules( context ) == false )
            return XMLElementReadResult::makeFailed();
        // 서로 가리키는 id 는 데이터 표(`engine/settings/data_catalog_references.xml`)가 정하고 카탈로그 읽기가 이 뒤에 본다 — 쿠커도 같은 표로 본다.
        return result;
    }

    bool SRPGCatalog::bindElementRules( ValidationContext& context )
    {
        const bool bUsesSurface = _listSurfaceName.empty() == false || _listElementName.empty() == false;
        if ( _rules._elementTable.empty() )
        {
            if ( bUsesSurface )
                context.addError( "SRPGCatalog.ElementTableMissing", "a terrain writes surface or a weapon writes element, but <Rules> has no elementTable" );
            return bUsesSurface == false;
        }
        _pElementRules = _rules._elementTable.acquire();
        if ( _pElementRules == nullptr )
        {
            context.addError( "SRPGCatalog.ElementTableNotLoaded", "element table '%#' did not load", _rules._elementTable.path().c_str() );
            return false;
        }
        bool bValid = _pElementRules->findStatus( hashed_string( ElementRuleCatalog::kBurningStatus ) ).has_value();
        for ( const hashed_string& surface : _listSurfaceName )
        {
            bValid = _pElementRules->findMaterial( surface ).has_value() && bValid;
        }
        for ( const hashed_string& element : _listElementName )
        {
            bValid = _pElementRules->findStimulus( element ).has_value() && bValid;
        }
        if ( bValid == false )
            context.addError( "SRPGCatalog.ElementNameUnknown", "element table '%#' needs status Burning and every surface material and weapon element", _rules._elementTable.path().c_str() );
        return bValid;
    }

    bool SRPGCatalog::loadTerrain( const XMLNode& node, ValidationContext& context )
    {
        const auto [def, bValid] = XMLFields::readProperties<SRPGTerrainDef>( node, context );
        if ( def._surface.empty() == false )
            _listSurfaceName.push_back( def._surface );
        return bValid && GameDataXML::addUnique( def, context, _terrainCatalog );
    }

    bool SRPGCatalog::loadWeapon( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<SRPGWeaponDef>( node, context );
        if ( def.isMap() )
        {
            // MAP 병기의 범위는 반드시 적는다(기준 셀 하나로 물러나지 않는다). 읽지 못한 범위는 읽기가 이미 알렸다.
            if ( bValid && def._listMapOffset.empty() )
            {
                context.addError( "SRPGCatalog.MAPWeaponNeedsPattern", "MAP weapon '%#' needs pattern=\"x,y ...\"", def._id.c_str() );
                bValid = false;
            }
            def._bCounter = false; // MAP 병기로는 반격하지 않는다(규칙이다)
        }
        else if ( def._listMapOffset.empty() == false )
        {
            context.addError( "SRPGCatalog.WeaponPatternButNo", "weapon '%#' has a pattern but no map=\"Self|Target\"", def._id.c_str() );
            bValid = false;
        }
        if ( def._element.empty() == false )
            _listElementName.push_back( def._element );
        return bValid && GameDataXML::addUnique( def, context, _weaponCatalog );
    }

    bool SRPGCatalog::loadUnit( const XMLNode& node, ValidationContext& context )
    {
        const auto [def, bValid] = XMLFields::readProperties<SRPGUnitDef>( node, context );
        return bValid && GameDataXML::addUnique( def, context, _unitCatalog );
    }

    bool SRPGCatalog::loadPilot( const XMLNode& node, ValidationContext& context )
    {
        // 한 원소를 두 스키마로 읽는다. 능력치 칸은 Def 의 초기값 위에 겹쳐 읽는다.
        auto [def, bValid]   = XMLFields::readProperties<SRPGPilotDef>( node, context, &XMLFields::isFieldName<SRPGPilotStats> );
        bValid               = XMLFields::overlayProperties( node, def._stats, context, &XMLFields::isFieldName<SRPGPilotDef> ) && bValid;
        const XMLNode growth = node.findChild( "Growth" );
        if ( growth.isValid() )
            bValid = XMLFields::overlayProperties( growth, def._growth, context ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _pilotCatalog );
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<SRPGCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( SRPGCatalog, SRPGCatalog, SW_KIT_API, SRPGCatalog::kAssetType.withLoader( AssetTypeLoader::of<SRPGCatalog>( MemoryTag::Game ) ) );
} // namespace sw
