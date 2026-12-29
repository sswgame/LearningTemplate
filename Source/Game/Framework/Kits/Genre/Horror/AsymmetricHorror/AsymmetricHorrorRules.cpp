#include "pch.h"

#include "Game/Framework/Kits/Genre/Horror/AsymmetricHorror/AsymmetricHorrorRules.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/expected.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 스킬 체크 창에 판정 폭(`TimingWindow`)과 함께 적는 키트의 칸입니다(`<Window grade="Great" bonus="0.02">`). */
    REFLECT()
    struct AsymmetricHorrorSkillCheckWindowDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _grade{};
        PROPERTY()
        optional<float32> _bonus{}; ///< 이 등급이 더하는 진행량이다. 비면 더하지 않는다
    };

    /** @brief `<Category id="Objectives" cap="8000"/>` — 블러드포인트 범주 하나의 상한입니다. */
    REFLECT()
    struct AsymmetricHorrorScoreCategoryDef
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Required, Min = 0.0 )
        float32 _cap{ 0.0f }; ///< 0 이면 상한이 없다
    };

    AsymmetricHorrorRulesCatalog::AsymmetricHorrorRulesCatalog()
        : _rules{}
        , _judge{}
        , _listScoreRule{}
        , _categoryCap{}
    {
    }

    const AsymmetricHorrorScoreRule* AsymmetricHorrorRulesCatalog::findScoreRule( AsymmetricHorrorScoreAction action ) const
    {
        return VectorUtil::findBy<&AsymmetricHorrorScoreRule::_action>( _listScoreRule, action );
    }

    XMLElementReadResult AsymmetricHorrorRulesCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 칸의 기본값은 Def 의 초기값, 범위는 `PROPERTY( Min · Max )` 다. 범위 밖 · 모르는 속성 · 깨진 값은 그 원소를 넣지 않고 오류다(readProperties 가 남긴다).
        auto [rules, bRulesRead] = root.readProperties<AsymmetricHorrorRules>( context );
        if ( bRulesRead )
            _rules = rules;
        // 살인마가 없으면 판을 열 수 없다 — 세는 줄은 살인마뿐이고 없으면 읽기 실패다.
        using Catalog                          = AsymmetricHorrorRulesCatalog;
        using Rules                            = AsymmetricHorrorRules;
        using Element                          = XMLCatalogElement<Catalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&Catalog::_rules, &Rules::_generator>( "Generator" ).uncounted(),
            Element::of<&Catalog::_rules, &Rules::_heal>( "Heal" ).uncounted(),
            Element::of<&Catalog::loadSkillCheck>( "SkillCheck" ).uncounted(),
            Element::of<&Catalog::_rules, &Rules::_hook>( "Hook" ).uncounted(),
            Element::of<&Catalog::_rules, &Rules::_pallet>( "Pallet" ).uncounted(),
            Element::of<&Catalog::_rules, &Rules::_window>( "Window" ).uncounted(),
            Element::of<&Catalog::_rules, &Rules::_locker>( "Locker" ).uncounted(),
            Element::of<&Catalog::_rules, &Rules::_endgame>( "Endgame" ).uncounted(),
            Element::of<&Catalog::loadCategory>( "Category" ).uncounted(),
            Element::of<&Catalog::loadScore>( "Score" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, _elementRows.with( kArrElement ) );
    }

    bool AsymmetricHorrorRulesCatalog::loadCategory( const XMLNode& node, ValidationContext& context )
    {
        auto [category, bCategoryRead] = XMLFields::readProperties<AsymmetricHorrorScoreCategoryDef>( node, context );
        if ( bCategoryRead == false )
            return false;
        if ( _categoryCap.findValue( category._id ).has_value() )
        {
            context.addError( "AsymmetricHorrorRulesCatalog.DuplicateCategory", "category '%#' is defined twice", category._id.c_str() );
            return false;
        }
        _categoryCap.setValue( category._id, category._cap );
        return true;
    }

    bool AsymmetricHorrorRulesCatalog::loadScore( const XMLNode& node, ValidationContext& context )
    {
        auto [rule, bRuleRead] = XMLFields::readProperties<AsymmetricHorrorScoreRule>( node, context );
        if ( bRuleRead == false )
            return false;
        // 찾기는 앞의 규칙을 돌려주므로, 겹친 뒤 규칙은 말없이 쓰이지 않는다.
        if ( findScoreRule( rule._action ) != nullptr )
        {
            context.addError( "AsymmetricHorrorRulesCatalog.DuplicateScoreRule", "score of action '%#' is defined twice", EnumNameCache::getEnumName( rule._action ) );
            return false;
        }
        _listScoreRule.push_back( rule );
        return true;
    }

    bool AsymmetricHorrorRulesCatalog::loadSkillCheck( const XMLNode& node, ValidationContext& context )
    {
        auto [skillCheck, bValid] = XMLFields::readProperties<AsymmetricHorrorSkillCheckDef>( node, context );
        // 창의 판정 폭(early · late · score)은 기반 TimingJudge 가 읽고, 등급마다 더하는 진행량(bonus)은 여기서 읽는다. 두 스키마가 서로의 칸 이름을 받는다.
        using WindowDef = AsymmetricHorrorSkillCheckWindowDef;
        for ( const XMLNode window : node.children( "Window" ) )
        {
            const auto [windowDef, bWindowRead] = XMLFields::readProperties<WindowDef>( window, context, &XMLFields::isFieldName<TimingWindow> );
            if ( bWindowRead == false )
            {
                bValid = false;
                continue;
            }
            if ( windowDef._bonus.has_value() )
                skillCheck._bonus.setValue( windowDef._grade, *windowDef._bonus );
        }
        if ( bValid == false )
            return false;
        if ( _judge.load( node, context, &XMLFields::isFieldName<WindowDef> ) == false )
            return false;
        _rules._skillCheck = skillCheck;
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<AsymmetricHorrorRulesCatalog>::load`). */
    SW_MODULE_SHARED_ASSET_CACHE( AsymmetricHorrorRulesCatalog, AsymmetricHorrorRulesCatalog, SW_KIT_API, AsymmetricHorrorRulesCatalog::kAssetType.withLoader( AssetTypeLoader::of<AsymmetricHorrorRulesCatalog>( MemoryTag::Game ) ) );
} // namespace sw

#include "AsymmetricHorrorRules.cpp.gen.inl"
