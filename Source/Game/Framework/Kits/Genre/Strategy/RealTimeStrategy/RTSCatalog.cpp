#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    /** @brief `<RTSCatalog>` 루트 속성의 스키마입니다. */
    REFLECT()
    struct RTSCatalogRootDef
    {
        REFLECT_BODY();

        PROPERTY( Min = 1 )
        int32 _supplyMax{ 200 }; ///< 보급 상한
    };

    RTSCatalog::RTSCatalog()
        : _supplyMax{ RTSCatalogRootDef{}._supplyMax }
    {
    }

    void RTSCatalog::findProducts( const hashed_string& producerID, vector<const RTSUnitDef*>& outListDef ) const
    {
        outListDef.clear();
        for ( const RTSUnitDef& def : getAll() )
        {
            if ( def._producedBy == producerID )
                outListDef.push_back( &def );
        }
    }

    XMLElementReadResult RTSCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rootDef, bRootDefRead] = root.readProperties<RTSCatalogRootDef>( context );
        if ( bRootDefRead )
            _supplyMax = rootDef._supplyMax;
        using Element                          = XMLCatalogElement<RTSCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RTSCatalog::loadUnit>( "Unit" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
        // 생산자 · 선행 유닛은 참조 표(`engine/settings/data_catalog_references.xml`)가 보고 없으면 로드를 멈춘다(예전에는 오류만 남기고 로드가 성공했다).
        return result;
    }

    bool RTSCatalog::loadUnit( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RTSUnitDef>( node, context );
        // 적지 않으면 초기값(지상)이 남는다. 구분자만 적으면 비어 아무것도 공격하지 못한다.
        if ( bValid && def._listTarget.empty() )
        {
            context.addError( "RTSCatalog.TargetsEmpty", "'%#' has an empty targets list (Ground, Air)", def._id.c_str() );
            bValid = false;
        }
        const bool bSuperweaponBroken = def.isSuperweapon() && ( def._type != RTSUnitType::Building || def._blastRadius <= 0.0f );
        if ( bValid && bSuperweaponBroken )
        {
            context.addError( "RTSCatalog.SuperweaponInvalid", "'%#' has blastDamage but is not a building with a blastRadius", def._id.c_str() );
            bValid = false;
        }
        // 태우기 · 성벽 · 점령 칸은 종류가 맞지 않으면 아무 일도 하지 않으므로 읽을 때 멈춘다.
        const bool bBuilding      = def._type == RTSUnitType::Building;
        const bool bSoldierBroken = ( def._bInfantry && def._type != RTSUnitType::Unit ) || ( ( def._bCapturer || def._bSpy ) && def._bInfantry == false );
        const bool bWallBroken    = ( def._bWall && bBuilding == false ) || ( def._bGate && def._bWall == false );
        const bool bHolderBroken  = def._garrisonCapacity > 0 && bBuilding == false && def._type != RTSUnitType::Unit;
        const bool bNavalBroken   = def._bNaval && ( def._type != RTSUnitType::Unit || def._bAir );
        const bool bRoleBroken    = bSoldierBroken || bWallBroken || bHolderBroken || bNavalBroken;
        if ( bValid && bRoleBroken )
        {
            context.addError( "RTSCatalog.RoleInvalid", "'%#' has infantry, capturer, spy, wall, gate, garrison or naval on the wrong type of unit", def._id.c_str() );
            bValid = false;
        }
        for ( size_t index = 0; index < def._listCost.size(); ++index )
        {
            const RTSResourceAmount& cost = def._listCost[index];
            if ( _rules.hasResource( cost._resource ) == false )
            {
                context.addError( "RTSCatalog.CostInvalid", "'%#' has a cost '%#' that is not one of the rules' resources", def._id.c_str(), cost._resource.c_str() );
                bValid = false;
            }
            // 같은 자원을 두 번 적으면 값 검사(`RTSSimulation::evaluateCost`)는 줄마다 따로 통과하고, 치를 때(`payCost`) 뒤 줄이 모자라 앞 줄만 빠진다.
            for ( size_t earlier = 0; earlier < index; ++earlier )
            {
                if ( def._listCost[earlier]._resource != cost._resource )
                    continue;
                context.addError( "RTSCatalog.CostRepeated", "'%#' 의 cost 에 자원 '%#' 이 두 번 적혔다", def._id.c_str(), cost._resource.c_str() );
                bValid = false;
            }
        }
        const bool bResourceUnknown = def._type == RTSUnitType::Resource && _rules.hasResource( def._resource ) == false;
        if ( bValid && bResourceUnknown )
        {
            context.addError( "RTSCatalog.ResourceUnknown", "resource node '%#' names a resource the rules do not declare", def._id.c_str() );
            bValid = false;
        }
        def._bTargetsGround = VectorUtil::contains( def._listTarget, RTSAttackTarget::Ground );
        def._bTargetsAir    = VectorUtil::contains( def._listTarget, RTSAttackTarget::Air );
        // 건물과 자원의 몸 반지름은 막는 셀(`footprint`)이 정한다 — 두 값이 어긋나지 않게 데이터에 따로 적지 않는다.
        if ( def._type != RTSUnitType::Unit )
            def._radius = static_cast<float32>( def._footprint ) * 0.5f;
        return bValid && GameDataXML::addUnique( def, context, *this );
    }

    /** @brief `RTSCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( RTSUnits, RTSCatalog, SW_KIT_API, RTSCatalog::kAssetType.withLoader( AssetTypeLoader::of<RTSCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "RTSCatalog.cpp.gen.inl"
