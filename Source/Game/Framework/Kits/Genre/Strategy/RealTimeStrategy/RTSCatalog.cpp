#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    RTSCatalog::RTSCatalog()
        : _rules{}
        , _supplyMax{ RTSCatalogRootDef{}._supplyMax }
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
            Element::of<&RTSCatalog::_rules>( "Rules" ).uncounted().required(), // 규칙만 적은 파일은 유닛이 없어 읽기 실패다. 덧씌우는 파일(합치기)은 규칙 전체를 바꾼다
            Element::of<&RTSCatalog::loadUnit>( "Unit" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        // 생산자 · 선행 유닛은 참조 표(`engine/settings/datacatalogreferences.xml`)가 보고 없으면 로드를 멈춘다(예전에는 오류만 남기고 로드가 성공했다).
        return result;
    }

    bool RTSCatalog::loadUnit( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RTSUnitDef>( node, context );
        // 공격 대상은 적었으면 그것만이다(적지 않으면 지상). 모르는 이름은 목록 칸 읽기가 오류로 남긴다.
        const bool bTargetsWritten = node.findAttribute( XMLFields::getFieldAttributeName( def, def._listTarget ).c_str() ) != nullptr;
        const bool bTargetsEmpty   = bTargetsWritten && def._listTarget.empty(); // 구분자만 적으면 아무것도 공격하지 못한다
        if ( bValid && bTargetsEmpty )
        {
            context.addError( "RTSCatalog.TargetsEmpty", "'%#' has an empty targets list (Ground, Air)", def._id.c_str() );
            bValid = false;
        }
        const bool bSuperweaponBroken = def.isSuperweapon() && ( def._kind != RTSUnitKind::Building || def._blastRadius <= 0.0f );
        if ( bValid && bSuperweaponBroken )
        {
            context.addError( "RTSCatalog.SuperweaponInvalid", "'%#' has blastDamage but is not a building with a blastRadius", def._id.c_str() );
            bValid = false;
        }
        // 태우기 · 성벽 · 점령 칸은 종류가 맞지 않으면 아무 일도 하지 않으므로 읽을 때 멈춘다.
        const bool bBuilding      = def._kind == RTSUnitKind::Building;
        const bool bSoldierBroken = ( def._bInfantry && def._kind != RTSUnitKind::Unit ) || ( ( def._bCapturer || def._bSpy ) && def._bInfantry == false );
        const bool bWallBroken    = ( def._bWall && bBuilding == false ) || ( def._bGate && def._bWall == false );
        const bool bHolderBroken  = def._garrisonCapacity > 0 && bBuilding == false && def._kind != RTSUnitKind::Unit;
        const bool bNavalBroken   = def._bNaval && ( def._kind != RTSUnitKind::Unit || def._bAir );
        const bool bRoleBroken    = bSoldierBroken || bWallBroken || bHolderBroken || bNavalBroken;
        if ( bValid && bRoleBroken )
        {
            context.addError( "RTSCatalog.RoleInvalid", "'%#' has infantry, capturer, spy, wall, gate, garrison or naval on the wrong kind of unit", def._id.c_str() );
            bValid = false;
        }
        XMLReadUtil::forEachNamedNumber( def._costText, 0, XMLReadUtil::MissingValue::Reject, [&, &def = def, &bValid = bValid]( string_view token, string_view name, int32 amount, bool bAmountRead )
        {
            const hashed_string resource( name );
            const bool          bBadAmount = bAmountRead == false || amount < 0;
            if ( bBadAmount || _rules.hasResource( resource ) == false )
            {
                context.addError( "RTSCatalog.CostInvalid", "'%#' has a cost '%#' that is not 'resource:amount' of the rules' resources", def._id.c_str(), token );
                bValid = false;
                return;
            }
            def._listCost.push_back( RTSResourceAmount{ resource, amount } );
        } );
        const bool bResourceUnknown = def._kind == RTSUnitKind::Resource && _rules.hasResource( def._resource ) == false;
        if ( bValid && bResourceUnknown )
        {
            context.addError( "RTSCatalog.ResourceUnknown", "resource node '%#' names a resource the rules do not declare", def._id.c_str() );
            bValid = false;
        }
        if ( def._listTarget.empty() == false )
        {
            def._bTargetsGround = VectorUtil::contains( def._listTarget, RTSAttackTarget::Ground );
            def._bTargetsAir    = VectorUtil::contains( def._listTarget, RTSAttackTarget::Air );
        }
        // 건물과 자원의 몸 반지름은 막는 셀(`footprint`)이 정한다 — 두 값이 어긋나지 않게 데이터에 따로 적지 않는다.
        if ( def._kind != RTSUnitKind::Unit )
            def._radius = static_cast<float32>( def._footprint ) * 0.5f;
        return bValid && GameDataXML::addUnique( def, context, *this );
    }
} // namespace sw

namespace sw
{
    /** @brief `RTSCatalog` 의 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 어떤 파일을 어떻게 읽는지 압니다). */
    SW_MODULE_SHARED_ASSET_CACHE( RTSUnits, RTSCatalog, SW_KIT_API, RTSCatalog::kAssetType.withLoader( AssetTypeLoader::of<RTSCatalog>( MemoryTag::Game ) ) );
} // namespace sw
