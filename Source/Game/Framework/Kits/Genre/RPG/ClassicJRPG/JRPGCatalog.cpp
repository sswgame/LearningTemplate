#include "pch.h"

#include "Game/Framework/Kits/Genre/RPG/ClassicJRPG/JRPGCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"

#include "Engine/Module/ModuleSharedAssetCache.h"
#include "Engine/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        struct JRPGCatalogInternal
        {
            static constexpr const utf8* kArrStatName[kJRPGStatCount]   = { "hp", "mp", "str", "agi", "vit", "intellect", "luck" };
            static constexpr const utf8* kArrGrowthName[kJRPGStatCount] = { "growHP", "growMP", "growStr", "growAgi", "growVit", "growIntellect", "growLuck" };

            /** @brief 능력치 속성(`kArrStatName`)이면 true 입니다. 칸 읽기가 이 이름을 `readStats` 몫으로 넘긴다. */
            static bool isStatName( const utf8* pName )
            {
                return VectorUtil::containsIf( kArrStatName, [pName]( const utf8* pStat )
                { return XMLNode::isSameName( pName, pStat ); } );
            }

            /** @brief 능력치 · 성장치 속성(`kArrStatName` · `kArrGrowthName`)이면 true 입니다. */
            static bool isStatOrGrowthName( const utf8* pName )
            {
                return isStatName( pName ) || VectorUtil::containsIf( kArrGrowthName, [pName]( const utf8* pStat )
                { return XMLNode::isSameName( pName, pStat ); } );
            }

            /** @brief 능력치 일곱 칸을 이름(@p arrName)으로 읽습니다. 적지 않은 칸은 Def 의 초기값이고, 깨졌거나 0 보다 작으면 오류입니다. */
            [[nodiscard]] static bool readStats( const XMLNode& node, const utf8* const ( &arrName )[kJRPGStatCount], ValidationContext& context,
                                                 int32 ( &inoutArrValue )[kJRPGStatCount] )
            {
                bool bValid = true;
                for ( int32 index = 0; index < kJRPGStatCount; ++index )
                {
                    bValid = node.readAttributeInRange( arrName[index], Requirement::Optional, 0, MathUtil::kMaxInt32, inoutArrValue[index], context ) && bValid;
                }
                return bValid;
            }

            /** @brief 최대 HP 는 1 이상이어야 합니다(0 이면 처음부터 쓰러진 상태다). */
            [[nodiscard]] static bool validateMaxHP( const int32 ( &arrStat )[kJRPGStatCount], const XMLNode& node, ValidationContext& context )
            {
                if ( arrStat[static_cast<size_t>( JRPGStat::MaxHP )] >= 1 )
                    return true;
                context.addError( "JRPGCatalog.IdNeedsHpMore", "<%# id=\"%#\"> needs hp of 1 or more", node.getName(), node.getAttributeText( "id" ) );
                return false;
            }
        };
    } // namespace

    JRPGCatalog::JRPGCatalog()
        : _classCatalog{}
        , _spellCatalog{}
        , _comboCatalog{}
        , _manualCatalog{}
        , _enemyCatalog{}
        , _areaCatalog{}
        , _curve{}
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
    }

    XMLElementReadResult JRPGCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        using Element                          = XMLCatalogElement<JRPGCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&JRPGCatalog::_curve>( "ExperienceCurve" ),
            Element::of<&JRPGCatalog::loadClass>( "Class" ),
            Element::of<&JRPGCatalog::_spellCatalog>( "Spell" ),
            Element::of<&JRPGCatalog::loadCombo>( "Combo" ),
            Element::of<&JRPGCatalog::loadManual>( "Manual" ),
            Element::of<&JRPGCatalog::loadEnemy>( "Enemy" ),
            Element::of<&JRPGCatalog::loadArea>( "Area" ),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );

        // 전투는 모르는 주문을 위력 0 으로 터뜨린다 — 오타가 말없이 시전만 하는 적이 되지 않게 참조 표(`engine/settings/datacatalogreferences.xml`)가 로드를 멈춘다.
        return result;
    }

    bool JRPGCatalog::loadClass( const XMLNode& node, ValidationContext& context )
    {
        using Internal     = JRPGCatalogInternal;
        auto [def, bValid] = XMLFields::readProperties<JRPGClassDef>( node, context, &Internal::isStatOrGrowthName );
        // 능력치 판정은 문맥에 적고 배울 기술 읽기 앞에서 낸다.
        bValid = Internal::readStats( node, Internal::kArrStatName, context, def._arrBase ) && bValid;
        bValid = Internal::readStats( node, Internal::kArrGrowthName, context, def._arrGrowth ) && bValid;
        bValid = Internal::validateMaxHP( def._arrBase, node, context ) && bValid;
        bValid = GameDataXML::readChildrenInto( node, "Learn", context, def._listLearn ) && bValid;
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

    bool JRPGCatalog::loadManual( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<JRPGManualDef>( node, context );
        bValid             = GameDataXML::readChildrenInto( node, "Stage", context, def._listStage ) && bValid;
        return bValid && GameDataXML::addUnique( def, context, _manualCatalog );
    }

    bool JRPGCatalog::loadEnemy( const XMLNode& node, ValidationContext& context )
    {
        using Internal     = JRPGCatalogInternal;
        auto [def, bValid] = XMLFields::readProperties<JRPGEnemyDef>( node, context, &Internal::isStatName );
        bValid             = Internal::readStats( node, Internal::kArrStatName, context, def._arrStat ) && bValid;
        bValid             = Internal::validateMaxHP( def._arrStat, node, context ) && bValid;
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
        return bValid && GameDataXML::addUnique( def, context, _areaCatalog );
    }
} // namespace sw

namespace sw
{
    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<JRPGCatalog>::acquire`). 경로 규칙 없이 접미사로 가르는 종류라 카탈로그 편집기에는 나오지 않는다. */
    SW_MODULE_SHARED_ASSET_CACHE( JRPGCatalog, JRPGCatalog, SW_KIT_API, JRPGCatalog::kAssetType.withLoader( AssetTypeLoader::of<JRPGCatalog>( MemoryTag::Game ) ) );
} // namespace sw
