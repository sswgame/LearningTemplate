#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"

#include "Core/Base/expected.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct JRPGCatalogInternal
        {
            /** @brief 최대 HP 는 1 이상이어야 합니다(0 이면 처음부터 쓰러진 상태다). 성장치도 같은 `JRPGStats` 라 칸의 `Min` 은 0 이다. */
            [[nodiscard]] static bool validateMaxHP( const JRPGStats& stats, const XMLNode& node, const hashed_string& id, ValidationContext& context )
            {
                if ( stats._maxHP >= 1 )
                    return true;
                context.addError( "JRPGCatalog.IdNeedsHpMore", "<%# id=\"%#\"> needs hp of 1 or more", node.getName(), id.c_str() );
                return false;
            }
        };
    } // namespace

    int32 JRPGStats::get( JRPGStat stat ) const
    {
        switch ( stat )
        {
            case JRPGStat::MaxHP:
                return _maxHP;
            case JRPGStat::MaxMP:
                return _maxMP;
            case JRPGStat::Strength:
                return _strength;
            case JRPGStat::Agility:
                return _agility;
            case JRPGStat::Vitality:
                return _vitality;
            case JRPGStat::Intellect:
                return _intellect;
            case JRPGStat::Luck:
                return _luck;
            case JRPGStat::Count:
                break;
        }
        return 0;
    }

    JRPGCatalog::JRPGCatalog()
        : _classCatalog{}
        , _spellCatalog{}
        , _comboCatalog{}
        , _manualCatalog{}
        , _enemyCatalog{}
        , _areaCatalog{}
        , _curve{}
        , _passiveCatalog{}
        , _passiveRules{}
        , _currency{}
    {
    }

    void JRPGCatalog::clear()
    {
        _classCatalog.clear();
        _spellCatalog.clear();
        _comboCatalog.clear();
        _manualCatalog.clear();
        _enemyCatalog.clear();
        _areaCatalog.clear();
        _curve = ExperienceCurve{};
        _passiveCatalog.clear();
        _passiveRules = PassiveRules{};
        _currency     = hashed_string{};
    }

    XMLElementReadResult JRPGCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        auto [rootDef, bRootRead] = root.readProperties<JRPGCatalogRootDef>( context );
        if ( bRootRead == false )
            return XMLElementReadResult::makeFailed();
        _currency = rootDef._currency;
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<JRPGCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&JRPGCatalog::_curve>( "ExperienceCurve" ),
            Element::of<&JRPGCatalog::loadClass>( "Class" ),
            Element::of<&JRPGCatalog::_spellCatalog>( "Spell" ),
            Element::of<&JRPGCatalog::loadCombo>( "Combo" ),
            Element::of<&JRPGCatalog::loadSkillBook>( "Manual" ),
            Element::of<&JRPGCatalog::loadEnemy>( "Enemy" ),
            Element::of<&JRPGCatalog::loadArea>( "Area" ),
            Element::of<&JRPGCatalog::loadPassive>( "Passive" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        // 전투는 모르는 주문을 위력 0 으로 터뜨린다 — 오타가 말없이 시전만 하는 적이 되지 않게 참조 표(`engine/settings/data_catalog_references.xml`)가 로드를 멈춘다.
        return result;
    }

    bool JRPGCatalog::loadClass( const XMLNode& node, ValidationContext& context )
    {
        using Internal = JRPGCatalogInternal;
        // 한 원소를 두 스키마로 읽는다. 능력치 칸은 Def 의 초기값 위에 겹쳐 읽는다.
        auto [def, bValid]   = XMLFields::readProperties<JRPGClassDef>( node, context, &XMLFields::isFieldName<JRPGStats> );
        bValid               = XMLFields::overlayProperties( node, def._base, context, &XMLFields::isFieldName<JRPGClassDef> ) && bValid;
        const XMLNode growth = node.findChild( "Growth" );
        if ( growth.isValid() )
            bValid = XMLFields::overlayProperties( growth, def._growth, context ) && bValid;
        bValid = Internal::validateMaxHP( def._base, node, def._id, context ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Learn", context, def._listLearn ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Require", context, def._listRequire ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _classCatalog );
    }

    bool JRPGCatalog::loadCombo( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<JRPGComboDef>( node, context );
        if ( bDefRead == false )
            return false;
        if ( def._listMemberID.size() < 2 )
        {
            context.addError( "JRPGCatalog.ComboNeedsTwoMore", "combo '%#' needs two or more members", def._id.c_str() );
            return false;
        }
        return GameDataXML::addUnique( def, context, _comboCatalog );
    }

    bool JRPGCatalog::loadSkillBook( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<JRPGSkillBookDef>( node, context );
        bValid             = GameDataXML::readChildrenInto( node, "Stage", context, def._listStage ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _manualCatalog );
    }

    bool JRPGCatalog::loadEnemy( const XMLNode& node, ValidationContext& context )
    {
        using Internal     = JRPGCatalogInternal;
        auto [def, bValid] = XMLFields::readProperties<JRPGEnemyDef>( node, context, &XMLFields::isFieldName<JRPGStats> );
        bValid             = XMLFields::overlayProperties( node, def._stats, context, &XMLFields::isFieldName<JRPGEnemyDef> ) && bValid;
        bValid             = Internal::validateMaxHP( def._stats, node, def._id, context ) && bValid;
        bValid             = GameDataXML::readChildrenInto( node, "Hit", context, def._listHit ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _enemyCatalog );
    }

    bool JRPGCatalog::loadArea( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<JRPGAreaDef> areaRead  = XMLFields::readProperties<JRPGAreaDef>( node, context );
        JRPGAreaDef&                    def       = areaRead._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        bool                            bValid    = areaRead._bValid;
        const auto                      readGroup = [&]( const XMLNode& groupNode )
        {
            PropertyReadResult<JRPGEncounterGroup> read = XMLFields::readProperties<JRPGEncounterGroup>( groupNode, context );
            if ( read._value._listEnemyID.empty() )
            {
                context.addError( "JRPGCatalog.AreaGroupWithoutEnemies", "area '%#' has a <Group> without enemies", def._id.c_str() );
                read._bValid = false;
            }
            return read;
        };
        bValid = GameDataXML::readChildrenInto( node, "Group", def._listGroup, readGroup ) && bValid;
        if ( def._minSteps > def._maxSteps && def._maxSteps > 0 )
        {
            context.addError( "JRPGCatalog.AreaStepRangeInverted", "지역 '%#' 의 stepsMin 이 stepsMax 보다 크다", def._id.c_str() );
            bValid = false;
        }
        return bValid && GameDataXML::addUnique( def, context, _areaCatalog );
    }

    bool JRPGCatalog::loadPassive( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bDefRead] = XMLFields::readProperties<JRPGPassiveDef>( node, context );
        if ( bDefRead == false )
            return false;
        if ( def._item.empty() == def._classID.empty() )
        {
            context.addError( "JRPGCatalog.PassiveNeedsOneSource", "passive '%#' needs exactly one of item=\"...\" or class=\"...\"", def._id.c_str() );
            return false;
        }
        if ( GameDataXML::addUnique( def, context, _passiveCatalog ) == false )
            return false;
        _passiveRules._listPassive.push_back( PassiveDef{ def._id, def._cost, def._battlesToLearn } );
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<JRPGCatalog>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( JRPGCatalog, JRPGCatalog, SW_KIT_API, JRPGCatalog::kAssetType.withLoader( AssetTypeLoader::of<JRPGCatalog>( MemoryTag::Game ) ) );
} // namespace sw
