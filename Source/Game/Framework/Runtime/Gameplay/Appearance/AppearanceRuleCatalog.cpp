#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceRuleCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/String/formatString.h"

#include "Engine/Serialization/XML/XMLDocument.h"
#include "Engine/Serialization/XML/XMLFields.h"
#include "Engine/Serialization/XML/XMLReadUtil.h"

#include "Game/Framework/Runtime/Base/Condition/GameFlags.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceXMLUtil.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct AppearanceRuleInternal
        {
            /** @brief 동작 원소 @p node 의 칸을 그 동작의 칸 구조체로 읽습니다. 구조체에 없는 칸은 오류로 보고서에 쌓인다. */
            template <typename TParams>
            static TParams readActionParams( const XMLNode& node, ValidationContext& context, string_view sourceName, std::initializer_list<string_view> listHandRead = {} )
            {
                TParams params = AppearanceXMLUtil::readProperties<TParams>( node, context, sourceName, listHandRead )._value;
                return params;
            }

            [[nodiscard]] static bool readCondition( const XMLNode& node, AppearanceRuleCondition& outCondition, ValidationContext& context, string_view sourceName, const hashed_string& ruleID )
            {
                AppearanceRuleWhenParams params = AppearanceXMLUtil::readProperties<AppearanceRuleWhenParams>( node, context, sourceName, { "bodyShape", "bodyType" } )._value; // 오류는 보고서에 쌓인다
                outCondition._bNegate           = params._bNot ? SW_TRUE : SW_FALSE;
                outCondition._target            = params._target;                    // 태그 조건에서만 쓰는 선택 이름
                const utf8* pBodyShape          = node.findAttribute( "bodyShape" ); // 이름 목록은 칸이 아니라 손으로 푼다
                const utf8* pBodyType           = node.findAttribute( "bodyType" );
                const int32 predicateCount      = ( params._tag.has_value() ? 1 : 0 ) + ( params._characterTag.has_value() ? 1 : 0 ) + ( params._occupied.has_value() ? 1 : 0 ) + ( pBodyShape != nullptr ? 1 : 0 ) + ( pBodyType != nullptr ? 1 : 0 );
                const bool  bTargetUsed         = params._tag.has_value();
                const bool  bTargetIgnored      = outCondition._target.empty() == false && bTargetUsed == false;
                if ( predicateCount != 1 || bTargetIgnored )
                {
                    context.addError( "Appearance.RuleWhenShape", "%#: rule '%#' <When> needs exactly one of tag / characterTag / occupied / bodyShape / bodyType (target only with tag)", sourceName, ruleID.c_str() );
                    return false;
                }
                if ( params._tag.has_value() || params._characterTag.has_value() )
                {
                    const bool            bCharacter = params._characterTag.has_value();
                    const optional<TagID> tag        = AppearanceXMLUtil::findTag( bCharacter ? *params._characterTag : *params._tag, context, sourceName );
                    if ( tag.has_value() == false )
                        return false;
                    outCondition._tag  = *tag;
                    outCondition._kind = bCharacter ? AppearanceRuleConditionKind::CharacterTag
                                                    : ( outCondition._target.empty() ? AppearanceRuleConditionKind::AnyTag : AppearanceRuleConditionKind::TargetTag );
                }
                else if ( params._occupied.has_value() )
                {
                    outCondition._kind   = AppearanceRuleConditionKind::Occupied;
                    outCondition._target = *params._occupied;
                    if ( outCondition._target.empty() )
                        context.addError( "Appearance.NameEmpty", "%#: rule '%#' <When occupied> needs a slot name", sourceName, ruleID.c_str() );
                }
                else
                {
                    outCondition._kind = pBodyShape != nullptr ? AppearanceRuleConditionKind::BodyShape : AppearanceRuleConditionKind::BodyType;
                    AppearanceXMLUtil::readNameList( node, pBodyShape != nullptr ? "bodyShape" : "bodyType", outCondition._listName, context );
                }
                // 속성은 공통 조건 · 동작의 줄임말이다.
                StringBuilder<constant::buffer::kMax256> text;
                if ( outCondition._bNegate == SW_TRUE )
                    text.append( '!' );
                switch ( outCondition._kind )
                {
                    case AppearanceRuleConditionKind::TargetTag:
                    {
                        text.appendFormat( "targetTag(%#, %#)", outCondition._target.c_str(), params._tag->c_str() );
                        break;
                    }
                    case AppearanceRuleConditionKind::AnyTag:
                    {
                        text.appendFormat( "anyTag(%#)", params._tag->c_str() );
                        break;
                    }
                    case AppearanceRuleConditionKind::CharacterTag:
                    {
                        text.appendFormat( "tag(%#)", params._characterTag->c_str() );
                        break;
                    }
                    case AppearanceRuleConditionKind::Occupied:
                    {
                        text.appendFormat( "occupied(%#)", outCondition._target.c_str() );
                        break;
                    }
                    case AppearanceRuleConditionKind::BodyShape:
                    case AppearanceRuleConditionKind::BodyType:
                    {
                        text.append( outCondition._kind == AppearanceRuleConditionKind::BodyShape ? "bodyShape(" : "bodyType(" );
                        for ( size_t nameIndex = 0; nameIndex < outCondition._listName.size(); ++nameIndex )
                        {
                            if ( nameIndex > 0 )
                                text.append( ", " );
                            text.append( outCondition._listName[nameIndex].c_str() );
                        }
                        text.append( ')' );
                        break;
                    }
                }
                if ( outCondition._kind == AppearanceRuleConditionKind::Occupied && outCondition._target.empty() )
                    return false; // 빈 슬롯 이름은 위에서 알렸다
                if ( ConditionExpr::compile( text.view(), sourceName, outCondition._expr, GameFlags::makeNameResolver() ) == false )
                {
                    context.addError( "Appearance.RuleConditionInvalid", "%#: rule '%#' <When> could not be read", sourceName, ruleID.c_str() );
                    return false;
                }
                return true;
            }

            // 동작 원소마다 읽기 하나다. 주인(`target`)의 필수 여부는 동작 종류마다 달라 읽기마다 확인한다. false 는 필수 칸이 빠졌다는 뜻이다.
            using ReadActionFunction = bool ( * )( const XMLNode&, AppearanceRuleAction&, ValidationContext&, string_view, const hashed_string& );

            [[nodiscard]] static bool readHide( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& ruleID )
            {
                const auto params = readActionParams<AppearanceRuleHideParams>( node, context, sourceName );
                outAction._target = params._target;
                outAction._part   = params._part;

                const bool  bItemTag  = params._itemTag.has_value();
                const bool  bRegion   = params._region.has_value();
                const int32 kindCount = ( outAction._target.empty() ? 0 : 1 ) + ( bItemTag ? 1 : 0 ) + ( bRegion ? 1 : 0 );
                if ( kindCount != 1 )
                {
                    context.addError( "Appearance.RuleHideShape", "%#: rule '%#' <Hide> needs exactly one of target / itemTag / region", sourceName, ruleID.c_str() );
                    return false;
                }
                outAction._kind = AppearanceRuleActionKind::HideTarget;
                if ( outAction._part.empty() == false && outAction._target.empty() )
                {
                    context.addError( "Appearance.RuleHidePartNoTarget", "%#: rule '%#' <Hide part> needs a target (the owner whose part is hidden)", sourceName, ruleID.c_str() );
                    return false;
                }
                if ( bItemTag )
                {
                    const optional<TagID> tag = AppearanceXMLUtil::findTag( *params._itemTag, context, sourceName );
                    if ( tag.has_value() == false )
                        return false;
                    outAction._kind = AppearanceRuleActionKind::HideItemTag;
                    outAction._tag  = *tag;
                }
                else if ( bRegion )
                {
                    outAction._kind = AppearanceRuleActionKind::HideRegion;
                    outAction._name = *params._region;
                    return outAction._name.empty() == false;
                }
                return true;
            }
            [[nodiscard]] static bool readVariant( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& )
            {
                const auto params = readActionParams<AppearanceRuleVariantParams>( node, context, sourceName );
                outAction._kind   = AppearanceRuleActionKind::ChooseVariant;
                outAction._target = params._target;
                outAction._name   = params._name;
                return outAction._name.empty() == false;
            }
            [[nodiscard]] static bool readSwapMesh( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& )
            {
                const auto params = readActionParams<AppearanceRuleSwapMeshParams>( node, context, sourceName );
                outAction._kind   = AppearanceRuleActionKind::SwapMesh;
                outAction._target = params._target;
                outAction._part   = params._part;
                outAction._value  = params._mesh.key();
                return outAction._value.empty() == false && outAction._target.empty() == false;
            }
            [[nodiscard]] static bool readSwapMaterial( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& )
            {
                const auto params  = readActionParams<AppearanceRuleSwapMaterialParams>( node, context, sourceName );
                outAction._kind    = AppearanceRuleActionKind::SwapMaterial;
                outAction._target  = params._target;
                outAction._part    = params._part;
                outAction._section = params._section;
                outAction._value   = params._material.key();
                return outAction._value.empty() == false && outAction._target.empty() == false;
            }
            [[nodiscard]] static bool readMorph( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& )
            {
                const auto params = readActionParams<AppearanceRuleMorphParams>( node, context, sourceName );
                outAction._kind   = AppearanceRuleActionKind::ApplyMorph;
                outAction._target = params._target;
                outAction._name   = params._name;
                outAction._weight = params._weight;
                return outAction._name.empty() == false;
            }
            [[nodiscard]] static bool readMaterialValue( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& )
            {
                // 주인이 비면 몸이다(`Morph` 와 같다). 값은 스칼라 · 벡터 네 모양이고, 빠지면 읽기가 보고서에 남긴다.
                const auto params  = readActionParams<AppearanceRuleMaterialValueParams>( node, context, sourceName, { "value" } );
                outAction._kind    = AppearanceRuleActionKind::MaterialValue;
                outAction._target  = params._target;
                outAction._part    = params._part;
                outAction._section = params._section;
                outAction._name    = params._name;
                AppearanceXMLUtil::readShaderValue( node, "value", outAction._materialValue, context, sourceName );
                return outAction._name.empty() == false;
            }
            [[nodiscard]] static bool readOverrideSocket( const XMLNode& node, AppearanceRuleAction& outAction, ValidationContext& context, string_view sourceName, const hashed_string& )
            {
                const auto params = readActionParams<AppearanceRuleOverrideSocketParams>( node, context, sourceName, { "parent", "offset", "rotation" } );
                outAction._kind   = AppearanceRuleActionKind::OverrideSocket;
                outAction._name   = params._name;
                AppearanceXMLUtil::readPlacement( node, "parent", outAction._placement, context, sourceName );
                return outAction._name.empty() == false && outAction._placement.isEmpty() == false;
            }

            /** @brief 규칙 하나의 자식(`<When>` 과 동작 원소)을 읽는 쪽입니다. 오류는 문맥에 남아 로드가 지므로 줄은 늘 true 다. */
            struct RuleReader
            {
                AppearanceRuleDef& _rule;
                string_view        _sourceName;

                bool readWhen( const XMLNode& node, ValidationContext& context )
                {
                    AppearanceRuleCondition condition;
                    if ( readCondition( node, condition, context, _sourceName, _rule._id ) )
                        _rule._listCondition.push_back( condition );
                    return true;
                }
                template <ReadActionFunction pRead>
                bool readAction( const XMLNode& node, ValidationContext& context )
                {
                    AppearanceRuleAction action;
                    const size_t         errorCountBefore = context.getIssues().size();
                    if ( pRead( node, action, context, _sourceName, _rule._id ) )
                        _rule._listAction.push_back( action );
                    else if ( context.getIssues().size() == errorCountBefore )
                        context.addError( "Appearance.RuleActionAttributeMissing", "%#: rule '%#' <%#> is missing a required attribute", _sourceName, _rule._id.c_str(), node.getName() );
                    return true;
                }
            };
        };
    } // namespace
} // namespace sw

namespace sw
{
    bool AppearanceRuleCondition::isSameQuestion( const AppearanceRuleCondition& other ) const
    {
        return _kind == other._kind && _target == other._target && _tag == other._tag && _listName == other._listName;
    }

    bool AppearanceRuleAction::isHide() const
    {
        return _kind == AppearanceRuleActionKind::HideTarget || _kind == AppearanceRuleActionKind::HideItemTag || _kind == AppearanceRuleActionKind::HideRegion;
    }

    bool AppearanceRuleAction::hasSameTarget( const AppearanceRuleAction& other ) const
    {
        if ( _kind != other._kind || _target != other._target )
            return false;
        switch ( _kind )
        {
            case AppearanceRuleActionKind::SwapMesh:
                return _part == other._part;
            case AppearanceRuleActionKind::SwapMaterial:
                return _part == other._part && _section == other._section; // 구간 하나를 바꾸는 것과 부품 전체를 바꾸는 것은 겹쳐 건다(넓은 것 먼저)
            case AppearanceRuleActionKind::MaterialValue:
                return _part == other._part && _section == other._section && _name == other._name;
            case AppearanceRuleActionKind::ApplyMorph:
            case AppearanceRuleActionKind::OverrideSocket:
                return _name == other._name;
            default:
                return true;
        }
    }

    bool AppearanceRuleAction::hasSameValue( const AppearanceRuleAction& other ) const
    {
        return _name == other._name && _value == other._value && _weight == other._weight && _placement == other._placement && _materialValue == other._materialValue;
    }

    bool AppearanceRuleCatalog::load( const XMLNode& root, ValidationContext& context, string_view sourceName )
    {
        clear();
        const size_t errorCountBefore = context.getIssues().size();
        (void)AppearanceXMLUtil::reportUnknownAttributes( root, nullptr, 0, context, sourceName );
        /** 비공개 목록에 더하므로 함수 안의 형식으로 둔다. */
        struct CatalogReader
        {
            AppearanceRuleCatalog& _catalog;
            string_view            _sourceName;

            bool readRule( const XMLNode& node, ValidationContext& context )
            {
                AppearanceRuleDef rule = AppearanceXMLUtil::readProperties<AppearanceRuleDef>( node, context, _sourceName )._value;
                if ( rule._id.empty() )
                    return true; // 빠진 id 는 위 읽기가 보고서에 남겼다
                if ( _catalog.findRule( rule._id ) != nullptr )
                {
                    context.addError( "Appearance.IDDuplicate", "%#: <Rule> has a duplicate id '%#'", _sourceName, rule._id.c_str() );
                    return true;
                }
                using Internal                         = AppearanceRuleInternal;
                using Reader                           = Internal::RuleReader;
                using Element                          = XMLCatalogElement<Reader>;
                static constexpr Element kArrElement[] = {
                    Element::of<&Reader::readWhen>( "When" ),
                    Element::of<&Reader::readAction<&Internal::readHide>>( "Hide" ),
                    Element::of<&Reader::readAction<&Internal::readVariant>>( "Variant" ),
                    Element::of<&Reader::readAction<&Internal::readSwapMesh>>( "SwapMesh" ),
                    Element::of<&Reader::readAction<&Internal::readSwapMaterial>>( "SwapMaterial" ),
                    Element::of<&Reader::readAction<&Internal::readMorph>>( "Morph" ),
                    Element::of<&Reader::readAction<&Internal::readMaterialValue>>( "MaterialValue" ),
                    Element::of<&Reader::readAction<&Internal::readOverrideSocket>>( "OverrideSocket" ),
                };
                Reader reader{ rule, _sourceName };
                (void)XMLElementReadResult::readChildren( reader, node, context, kArrElement, XMLSourceText{ _sourceName, {} } );
                if ( rule._listAction.empty() )
                    context.addError( "Appearance.RuleNoAction", "%#: rule '%#' has no action", _sourceName, rule._id.c_str() );
                _catalog._listRule.push_back( rule );
                return true;
            }
        };
        using Element                          = XMLCatalogElement<CatalogReader>;
        static constexpr Element kArrElement[] = {
            Element::of<&CatalogReader::readRule>( "Rule" ),
        };
        CatalogReader reader{ *this, sourceName };
        (void)XMLElementReadResult::readChildren( reader, root, context, kArrElement, XMLSourceText{ sourceName, {} } );
        reportConflicts( context, sourceName );
        return context.getIssues().size() == errorCountBefore;
    }

    const AppearanceRuleDef* AppearanceRuleCatalog::findRule( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&AppearanceRuleDef::_id>( _listRule, id );
    }

    bool AppearanceRuleCatalog::isExclusive( const AppearanceRuleDef& lhs, const AppearanceRuleDef& rhs )
    {
        for ( const AppearanceRuleCondition& left : lhs._listCondition )
        {
            for ( const AppearanceRuleCondition& right : rhs._listCondition )
            {
                if ( left.isSameQuestion( right ) && left._bNegate != right._bNegate )
                    return true;
            }
        }
        return false;
    }

    void AppearanceRuleCatalog::reportConflicts( ValidationContext& context, string_view sourceName ) const
    {
        for ( size_t lhsIndex = 0; lhsIndex < _listRule.size(); ++lhsIndex )
        {
            for ( size_t rhsIndex = lhsIndex + 1; rhsIndex < _listRule.size(); ++rhsIndex )
            {
                const AppearanceRuleDef& lhs = _listRule[lhsIndex];
                const AppearanceRuleDef& rhs = _listRule[rhsIndex];
                if ( lhs._priority != rhs._priority || isExclusive( lhs, rhs ) )
                    continue;
                for ( const AppearanceRuleAction& left : lhs._listAction )
                {
                    for ( const AppearanceRuleAction& right : rhs._listAction )
                    {
                        const bool bConflict = left.isHide() == false && left.hasSameTarget( right ) && left.hasSameValue( right ) == false;
                        if ( bConflict )
                        {
                            context.addError( "Appearance.RuleConflict", "%#: rules '%#' and '%#' both %# '%#' differently at priority %# - give one a higher priority", sourceName, lhs._id.c_str(), rhs._id.c_str(),
                                              getEnumName( left._kind ), left._target.empty() ? left._name.c_str() : left._target.c_str(), lhs._priority );
                        }
                    }
                }
            }
        }
    }
} // namespace sw
