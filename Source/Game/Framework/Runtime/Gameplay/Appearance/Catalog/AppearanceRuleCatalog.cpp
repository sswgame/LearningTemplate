#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceRuleCatalog.h"

#include "Core/Math/MathUtil.h"
#include "Core/String/FormatString.h"
#include "Core/String/StringUtil.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Rendering/Graphics/Material/Material.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearancePartDef.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    /**
     * @brief 규칙 조건(`<When …/>`)의 칸입니다. `tag` · `characterTag` · `occupied` · `bodyShape` · `bodyType` 중 정확히 하나를 적는다(읽기가 본다).
     * @details 몸 모양 · 몸 종류는 이름 목록이다. `target` 은 `tag` 와만 쓴다.
     */
    REFLECT()
    struct AppearanceRuleWhenParams
    {
        REFLECT_BODY();

        PROPERTY( Name = "bodyShape" )
        vector<hashed_string> _listBodyShape{};
        PROPERTY( Name = "bodyType" )
        vector<hashed_string> _listBodyType{};
        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        optional<TagID> _tag{};
        PROPERTY()
        optional<TagID> _characterTag{};
        PROPERTY()
        optional<hashed_string> _occupied{};
        PROPERTY( Name = "not" )
        bool _bNot{ false };
    };

    /** @brief `<Hide>` 의 칸입니다. `target` · `itemTag` · `region` 중 정확히 하나를 적는다(읽기가 본다). */
    REFLECT()
    struct AppearanceRuleHideParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        hashed_string _part{};
        PROPERTY()
        optional<TagID> _itemTag{};
        PROPERTY()
        optional<hashed_string> _region{};
    };

    /** @brief `<Variant>` 의 칸입니다. */
    REFLECT()
    struct AppearanceRuleVariantParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        hashed_string _name{};
    };

    /** @brief `<SwapMesh>` 의 칸입니다. 메시는 GUID 참조(`AssetRefBase`)로 쓴다. */
    REFLECT()
    struct AppearanceRuleSwapMeshParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        hashed_string _part{};
        PROPERTY()
        AssetRef<MeshAssetFormat> _mesh;
    };

    /** @brief `<SwapMaterial>` 의 칸입니다. 머티리얼은 GUID 참조(`AssetRefBase`)로 쓴다. */
    REFLECT()
    struct AppearanceRuleSwapMaterialParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        hashed_string _part{};
        PROPERTY()
        hashed_string _section{};
        PROPERTY()
        AssetRef<Material> _material;
    };

    /** @brief `<Morph>` 의 칸입니다. */
    REFLECT()
    struct AppearanceRuleMorphParams
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        hashed_string _name{};
        PROPERTY()
        float32 _weight{ 1.0f }; ///< 적지 않으면 모프를 다 건다
    };

    /** @brief `<MaterialValue>` 의 칸입니다. 값의 성분은 1~4 개다(`AppearanceMaterialValueDef::makeValue`). */
    REFLECT()
    struct AppearanceRuleMaterialValueParams
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "value" )
        vector<float32> _listValue{};
        PROPERTY()
        hashed_string _target{};
        PROPERTY()
        hashed_string _part{};
        PROPERTY()
        hashed_string _section{};
        PROPERTY()
        hashed_string _name{};
    };

    namespace
    {
        struct AppearanceRuleCatalogInternal
        {
            [[nodiscard]] static bool readCondition( const XMLNode& node, AppearanceRuleDef::Condition& outCondition, ValidationContext& context, const XMLSourceText& source, const hashed_string& ruleID )
            {
                const auto [params, bRead] = GameDataXML::readDef<AppearanceRuleWhenParams>( node, source, context );
                if ( bRead == false )
                    return false; // 깨진 값 · 선언하지 않은 태그는 위 읽기가 보고서에 남겼다
                outCondition._bNegate      = params._bNot ? SW_TRUE : SW_FALSE;
                outCondition._target       = params._target; // 태그 조건에서만 쓰는 선택 이름
                const bool  bBodyShape     = params._listBodyShape.empty() == false;
                const bool  bBodyType      = params._listBodyType.empty() == false;
                const int32 predicateCount = ( params._tag.has_value() ? 1 : 0 ) + ( params._characterTag.has_value() ? 1 : 0 ) + ( params._occupied.has_value() ? 1 : 0 ) + ( bBodyShape ? 1 : 0 ) + ( bBodyType ? 1 : 0 );
                const bool  bTargetUsed    = params._tag.has_value();
                const bool  bTargetIgnored = outCondition._target.empty() == false && bTargetUsed == false;
                if ( predicateCount != 1 || bTargetIgnored )
                {
                    context.addError( "Appearance.RuleWhenShape", "%#: rule '%#' <When> needs exactly one of tag / characterTag / occupied / bodyShape / bodyType (target only with tag)", source._path, ruleID.c_str() );
                    return false;
                }
                // 속성은 공통 조건 · 동작의 줄임말이다.
                StringBuilder<constant::buffer::kMax256> question;
                if ( params._tag.has_value() || params._characterTag.has_value() )
                {
                    const TagID& tag = params._characterTag.has_value() ? *params._characterTag : *params._tag;
                    if ( tag.empty() )
                    {
                        context.addError( "Appearance.NameEmpty", "%#: rule '%#' <When> has an empty tag", source._path, ruleID.c_str() );
                        return false;
                    }
                    if ( params._characterTag.has_value() )
                        question.appendFormat( "tag(%#)", tag.c_str() );
                    else if ( outCondition._target.empty() )
                        question.appendFormat( "anyTag(%#)", tag.c_str() );
                    else
                        question.appendFormat( "targetTag(%#, %#)", outCondition._target.c_str(), tag.c_str() );
                }
                else if ( params._occupied.has_value() )
                {
                    outCondition._target = *params._occupied;
                    if ( outCondition._target.empty() )
                    {
                        context.addError( "Appearance.NameEmpty", "%#: rule '%#' <When occupied> needs a slot name", source._path, ruleID.c_str() );
                        return false;
                    }
                    question.appendFormat( "occupied(%#)", outCondition._target.c_str() );
                }
                else
                {
                    question.append( bBodyShape ? "bodyShape(" : "bodyType(" );
                    StringUtil::appendJoined( question, bBodyShape ? params._listBodyShape : params._listBodyType, ", ", []( const hashed_string& name )
                    { return name.c_str(); } );
                    question.append( ')' );
                }
                outCondition._question = question.toString();
                string text{ outCondition._bNegate == SW_TRUE ? "!" : "" };
                text += outCondition._question;
                if ( ConditionExpr::compile( text, source._path, outCondition._expr, GameFlags::makeNameResolver() ) == false )
                {
                    context.addError( "Appearance.RuleConditionInvalid", "%#: rule '%#' <When> could not be read", source._path, ruleID.c_str() );
                    return false;
                }
                return true;
            }

            // 동작 원소마다 읽기 하나다. 주인(`target`)의 필수 여부는 동작 종류마다 달라 읽기마다 확인한다. false 는 필수 칸이 빠졌다는 뜻이다.
            using ReadActionFunction = bool ( * )( const XMLNode&, AppearanceRuleDef::Action&, ValidationContext&, const XMLSourceText&, const hashed_string& );

            [[nodiscard]] static bool readHide( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& ruleID )
            {
                const auto [params, bRead] = GameDataXML::readDef<AppearanceRuleHideParams>( node, source, context );
                if ( bRead == false )
                    return false; // 깨진 값 · 선언하지 않은 태그는 위 읽기가 보고서에 남겼다
                outAction._target = params._target;
                outAction._part   = params._part;

                const bool  bItemTag  = params._itemTag.has_value();
                const bool  bRegion   = params._region.has_value();
                const int32 typeCount = ( outAction._target.empty() ? 0 : 1 ) + ( bItemTag ? 1 : 0 ) + ( bRegion ? 1 : 0 );
                if ( typeCount != 1 )
                {
                    context.addError( "Appearance.RuleHideShape", "%#: rule '%#' <Hide> needs exactly one of target / itemTag / region", source._path, ruleID.c_str() );
                    return false;
                }
                outAction._type = AppearanceRuleActionType::HideTarget;
                if ( outAction._part.empty() == false && outAction._target.empty() )
                {
                    context.addError( "Appearance.RuleHidePartNoTarget", "%#: rule '%#' <Hide part> needs a target (the owner whose part is hidden)", source._path, ruleID.c_str() );
                    return false;
                }
                if ( bItemTag )
                {
                    outAction._type = AppearanceRuleActionType::HideItemTag;
                    outAction._tag  = *params._itemTag;
                    return outAction._tag.empty() == false;
                }
                if ( bRegion )
                {
                    outAction._type = AppearanceRuleActionType::HideRegion;
                    outAction._name = *params._region;
                    return outAction._name.empty() == false;
                }
                return true;
            }
            [[nodiscard]] static bool readVariant( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& )
            {
                const AppearanceRuleVariantParams params = GameDataXML::readDef<AppearanceRuleVariantParams>( node, source, context )._value;
                outAction._type                          = AppearanceRuleActionType::ChooseVariant;
                outAction._target                        = params._target;
                outAction._name                          = params._name;
                return outAction._name.empty() == false;
            }
            [[nodiscard]] static bool readSwapMesh( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& )
            {
                const AppearanceRuleSwapMeshParams params = GameDataXML::readDef<AppearanceRuleSwapMeshParams>( node, source, context )._value;
                outAction._type                           = AppearanceRuleActionType::SwapMesh;
                outAction._target                         = params._target;
                outAction._part                           = params._part;
                outAction._value                          = params._mesh.getKey();
                return outAction._value.empty() == false && outAction._target.empty() == false;
            }
            [[nodiscard]] static bool readSwapMaterial( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& )
            {
                const AppearanceRuleSwapMaterialParams params = GameDataXML::readDef<AppearanceRuleSwapMaterialParams>( node, source, context )._value;
                outAction._type                               = AppearanceRuleActionType::SwapMaterial;
                outAction._target                             = params._target;
                outAction._part                               = params._part;
                outAction._section                            = params._section;
                outAction._value                              = params._material.getKey();
                return outAction._value.empty() == false && outAction._target.empty() == false;
            }
            [[nodiscard]] static bool readMorph( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& )
            {
                const AppearanceRuleMorphParams params = GameDataXML::readDef<AppearanceRuleMorphParams>( node, source, context )._value;
                outAction._type                        = AppearanceRuleActionType::ApplyMorph;
                outAction._target                      = params._target;
                outAction._name                        = params._name;
                outAction._weight                      = params._weight;
                return outAction._name.empty() == false;
            }
            [[nodiscard]] static bool readMaterialValue( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& )
            {
                // 주인이 비면 몸이다(`Morph` 와 같다). 값은 스칼라 · 벡터 네 모양이고, 빠지면 읽기가 보고서에 남긴다.
                const auto [params, bRead]   = GameDataXML::readDef<AppearanceRuleMaterialValueParams>( node, source, context );
                outAction._type              = AppearanceRuleActionType::MaterialValue;
                outAction._target            = params._target;
                outAction._part              = params._part;
                outAction._section           = params._section;
                outAction._name              = params._name;
                const optional<float4> value = AppearanceMaterialValueDef::makeValue( params._listValue );
                if ( value.has_value() )
                    outAction._materialValue = *value;
                else if ( bRead )
                    source.addError( context, "Appearance.MaterialValueShape", node, "<MaterialValue value> needs one to four numbers" );
                return value.has_value() && outAction._name.empty() == false;
            }
            [[nodiscard]] static bool readOverrideSocket( const XMLNode& node, AppearanceRuleDef::Action& outAction, ValidationContext& context, const XMLSourceText& source, const hashed_string& )
            {
                const AppearanceSocketOverrideParams params = GameDataXML::readDef<AppearanceSocketOverrideParams>( node, source, context )._value;
                outAction._type                             = AppearanceRuleActionType::OverrideSocket;
                outAction._name                             = params._name;
                outAction._placement                        = params.makePlacement();
                return outAction._name.empty() == false && outAction._placement.isEmpty() == false;
            }

            /** @brief 규칙 하나의 자식(`<When>` 과 동작 원소)을 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct RuleReader
            {
                AppearanceRuleDef&   _rule;
                const XMLSourceText& _source;

                bool readWhen( const XMLNode& node, ValidationContext& context )
                {
                    AppearanceRuleDef::Condition condition;
                    if ( readCondition( node, condition, context, _source, _rule._id ) )
                        _rule._listCondition.push_back( condition );
                    return true;
                }
                template <ReadActionFunction pRead>
                bool readAction( const XMLNode& node, ValidationContext& context )
                {
                    AppearanceRuleDef::Action action;
                    const size_t              errorCountBefore = context.getIssues().size();
                    if ( pRead( node, action, context, _source, _rule._id ) )
                        _rule._listAction.push_back( action );
                    else if ( context.getIssues().size() == errorCountBefore )
                        context.addError( "Appearance.RuleActionAttributeMissing", "%#: rule '%#' <%#> is missing a required attribute", _source._path, _rule._id.c_str(), node.getName() );
                    return true;
                }
            };

            /** @brief `<Rule>` 하나를 읽어 카탈로그에 더합니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            static bool readEntry( XMLCatalogEntryReader<AppearanceRuleDef>& reader, const XMLNode& node, ValidationContext& context )
            {
                AppearanceRuleDef rule = GameDataXML::readDef<AppearanceRuleDef>( node, reader._source, context, &XMLFields::isChildReadByCaller )._value;
                if ( rule._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                using Element                          = XMLCatalogElement<RuleReader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&RuleReader::readWhen>( "When" ),
                    Element::of<&RuleReader::readAction<&readHide>>( "Hide" ),
                    Element::of<&RuleReader::readAction<&readVariant>>( "Variant" ),
                    Element::of<&RuleReader::readAction<&readSwapMesh>>( "SwapMesh" ),
                    Element::of<&RuleReader::readAction<&readSwapMaterial>>( "SwapMaterial" ),
                    Element::of<&RuleReader::readAction<&readMorph>>( "Morph" ),
                    Element::of<&RuleReader::readAction<&readMaterialValue>>( "MaterialValue" ),
                    Element::of<&RuleReader::readAction<&readOverrideSocket>>( "OverrideSocket" ),
                };
                RuleReader ruleReader{ rule, reader._source };
                XMLElementReadResult::readChildren( ruleReader, node, context, kArrElement, reader._source ).relayTo( context );
                if ( rule._listAction.empty() )
                    context.addError( "Appearance.RuleNoAction", "%#: rule '%#' has no action", reader._source._path, rule._id.c_str() );
                (void)GameDataXML::addUnique( rule, node, reader._source, context, reader._catalog ); // 겹친 id 는 더하지 않고 오류로 남는다
                return true;
            }

            /** @brief 두 규칙이 함께 맞을 수 없음이 글에서 바로 드러나면 true 입니다. */
            static bool isExclusive( const AppearanceRuleDef& lhs, const AppearanceRuleDef& rhs )
            {
                for ( const AppearanceRuleDef::Condition& left : lhs._listCondition )
                {
                    for ( const AppearanceRuleDef::Condition& right : rhs._listCondition )
                    {
                        if ( left.isSameQuestion( right ) && left._bNegate != right._bNegate )
                            return true;
                    }
                }
                return false;
            }
        };
    } // namespace

    bool AppearanceRuleDef::Condition::isSameQuestion( const Condition& other ) const
    {
        return _question == other._question;
    }

    bool AppearanceRuleDef::Action::isHide() const
    {
        return _type == AppearanceRuleActionType::HideTarget || _type == AppearanceRuleActionType::HideItemTag || _type == AppearanceRuleActionType::HideRegion;
    }

    bool AppearanceRuleDef::Action::hasSameTarget( const Action& other ) const
    {
        if ( _type != other._type || _target != other._target )
            return false;
        switch ( _type )
        {
            case AppearanceRuleActionType::SwapMesh:
                return _part == other._part;
            case AppearanceRuleActionType::SwapMaterial:
                return _part == other._part && _section == other._section; // 구간 하나를 바꾸는 것과 부품 전체를 바꾸는 것은 겹쳐 건다(넓은 것 먼저)
            case AppearanceRuleActionType::MaterialValue:
                return _part == other._part && _section == other._section && _name == other._name;
            case AppearanceRuleActionType::ApplyMorph:
            case AppearanceRuleActionType::OverrideSocket:
                return _name == other._name;
            default:
                return true;
        }
    }

    bool AppearanceRuleDef::Action::hasSameValue( const Action& other ) const
    {
        return _name == other._name && _value == other._value && _weight == other._weight && _placement == other._placement && _materialValue == other._materialValue;
    }

    bool AppearanceRuleCatalog::load( const XMLNode& root, ValidationContext& context, const XMLSourceText& source )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        GameDataXML::reportRootAttributes( root, source, context );
        (void)XMLCatalogEntryReader<AppearanceRuleDef>::readRoot<&AppearanceRuleCatalogInternal::readEntry>( _ruleCatalog, root, "Rule", context, source );
        reportConflicts( context, source );
        return context.getIssues().size() == errorCountBefore;
    }

    void AppearanceRuleCatalog::reportConflicts( ValidationContext& context, const XMLSourceText& source ) const
    {
        const vector<AppearanceRuleDef>& listRule = _ruleCatalog.getAll();
        for ( size_t lhsIndex = 0; lhsIndex < listRule.size(); ++lhsIndex )
        {
            for ( size_t rhsIndex = lhsIndex + 1; rhsIndex < listRule.size(); ++rhsIndex )
            {
                const AppearanceRuleDef& lhs = listRule[lhsIndex];
                const AppearanceRuleDef& rhs = listRule[rhsIndex];
                if ( lhs._priority != rhs._priority || AppearanceRuleCatalogInternal::isExclusive( lhs, rhs ) )
                    continue;
                for ( const AppearanceRuleDef::Action& left : lhs._listAction )
                {
                    for ( const AppearanceRuleDef::Action& right : rhs._listAction )
                    {
                        const bool bConflict = left.isHide() == false && left.hasSameTarget( right ) && left.hasSameValue( right ) == false;
                        if ( bConflict )
                        {
                            context.addError( "Appearance.RuleConflict", "%#: rules '%#' and '%#' both %# '%#' differently at priority %# - give one a higher priority", source._path, lhs._id.c_str(), rhs._id.c_str(),
                                              EnumNameCache::getEnumName( left._type ), left._target.empty() ? left._name.c_str() : left._target.c_str(), lhs._priority );
                        }
                    }
                }
            }
        }
    }
} // namespace sw

#include "AppearanceRuleCatalog.cpp.gen.inl"
