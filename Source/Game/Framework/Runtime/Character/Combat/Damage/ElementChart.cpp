#include "pch.h"

#include "Game/Framework/Runtime/Character/Combat/Damage/ElementChart.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    ElementChart::ElementChart()
        : _elements{}
        , _ruleMap{}
        , _statusChances{}
        , _reactions{}
    {
    }

    void ElementChart::clear()
    {
        _elements.clear();
        _ruleMap.clear();
        _statusChances.clear();
        _reactions.clear();
    }

    ElementReactionResult ElementChart::applyElement( hashed_string& inoutAura, const hashed_string& trigger ) const
    {
        ElementReactionResult result;
        if ( trigger.empty() )
            return result;
        for ( const ElementReactionParams& reaction : _reactions )
        {
            if ( reaction._aura != inoutAura || reaction._trigger != trigger )
                continue;
            result    = ElementReactionResult{ reaction._id, reaction._status, reaction._multiplier };
            inoutAura = hashed_string{};
            return result;
        }
        inoutAura = trigger;
        return result;
    }

    void ElementChart::addElement( const hashed_string& element )
    {
        if ( element.empty() || hasElement( element ) )
            return;
        _elements.push_back( element );
    }

    bool ElementChart::hasElement( const hashed_string& element ) const
    {
        return VectorUtil::contains( _elements, element );
    }

    bool ElementChart::setMultiplier( const hashed_string& attack, const hashed_string& defend, float32 multiplier )
    {
        if ( multiplier < 0.0f )
        {
            SW_LOG_ERROR_ID( "ElementChart.ElementChartRefusedMultiplierMust", "ElementChart: refused multiplier %# for %# -> %# - it must not be negative", multiplier, attack.c_str(), defend.c_str() );
            return false;
        }
        _ruleMap[attack][defend] = multiplier;
        return true;
    }

    void ElementChart::addStatusChance( const ElementStatusChance& statusChance )
    {
        ElementStatusChance entry = statusChance;
        entry._chance             = MathUtil::saturate( entry._chance );
        _statusChances.push_back( entry );
    }

    float32 ElementChart::getMultiplier( const hashed_string& attack, const hashed_string& defend ) const
    {
        const auto attackIter = _ruleMap.find( attack );
        if ( attackIter == _ruleMap.end() )
            return 1.0f;
        const auto defendIter = attackIter->second.find( defend );
        return defendIter != attackIter->second.end() ? defendIter->second : 1.0f;
    }

    float32 ElementChart::computeMultiplier( const hashed_string& attack, const vector<hashed_string>& defends ) const
    {
        float32 multiplier = 1.0f;
        for ( const hashed_string& defend : defends )
        {
            multiplier *= getMultiplier( attack, defend );
        }
        return multiplier;
    }

    hashed_string ElementChart::rollStatus( const hashed_string& element, DeterministicRandom32& random ) const
    {
        for ( const ElementStatusChance& entry : _statusChances )
        {
            if ( entry._element == element && random.nextChance( entry._chance ) )
                return entry._status;
        }
        return hashed_string{};
    }

    XMLElementReadResult ElementChart::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        // 빈 표에 읽는다(`XMLCatalog` 가 새 값에 읽고 통과해야 옮긴다). 규칙 · 상태는 선언한 속성만 가리키므로 속성을 먼저 다 읽는다.
        using Element                        = XMLCatalogElement<ElementChart>;
        static constexpr Element kElements[] = {
            Element::of<&ElementChart::loadElement>( "Element" ),
            Element::of<&ElementChart::loadRule>( "Rule" ).uncounted(),
            Element::of<&ElementChart::loadStatus>( "Status" ).uncounted(),
            Element::of<&ElementChart::loadReaction>( "Reaction" ).uncounted(),
        };
        return XMLCatalogLoader::readInTableOrder( *this, root, context, kElements ); // 틀린 규칙 · 상태가 하나라도 있으면 파일째 읽지 않는다
    }

    bool ElementChart::loadElement( const XMLNode& node, ValidationContext& context )
    {
        auto [element, bElementRead] = XMLFields::readProperties<ElementDeclParams>( node, context );
        if ( bElementRead == false )
            return false;
        addElement( element._id );
        return true;
    }

    bool ElementChart::loadRule( const XMLNode& node, ValidationContext& context )
    {

        auto [rule, bRuleRead] = XMLFields::readProperties<ElementRuleParams>( node, context ); // 칸 · 배율 >= 0 은 PROPERTY 가 본다
        if ( bRuleRead == false )
            return false;
        if ( hasElement( rule._attack ) == false || hasElement( rule._defend ) == false )
        {
            context.addError( "ElementChart.RuleNamesUndeclaredElement", "rule '%#' -> '%#' names an undeclared element - skipped", rule._attack.c_str(), rule._defend.c_str() );
            return false;
        }
        (void)setMultiplier( rule._attack, rule._defend, rule._multiplier ); // 음수는 위에서 막았다
        return true;
    }

    bool ElementChart::loadStatus( const XMLNode& node, ValidationContext& context )
    {

        auto [entry, bEntryRead] = XMLFields::readProperties<ElementStatusChance>( node, context ); // 칸 · 확률 0..1 은 PROPERTY 가 본다
        const bool bEntryValid   = bEntryRead && hasElement( entry._element );
        if ( bEntryValid == false )
        {
            context.addError( "ElementChart.StatusInvalidSkipped", "status '%#' on '%#' is invalid - skipped", entry._status.c_str(), entry._element.c_str() );
            return false;
        }
        addStatusChance( entry );
        return true;
    }

    bool ElementChart::loadReaction( const XMLNode& node, ValidationContext& context )
    {
        auto [reaction, bRead] = XMLFields::readProperties<ElementReactionParams>( node, context );
        const bool bValid      = bRead && hasElement( reaction._aura ) && hasElement( reaction._trigger );
        if ( bValid == false )
        {
            context.addError( "ElementChart.ReactionInvalid", "reaction '%#' is invalid or names an undeclared element", reaction._id.c_str() );
            return false;
        }
        addReaction( reaction );
        return true;
    }

    /** 쓰는 쪽은 공유 캐시의 한 벌을 받는다(`SharedAssetCache<ElementChart>::acquire`). */
    SW_MODULE_SHARED_ASSET_CACHE( ElementChart, ElementChart, SW_GAME_API, ElementChart::kAssetType.withSuffixPathRule().withLoader( AssetTypeLoader::of<ElementChart>( MemoryTag::Game ) ) );
} // namespace sw
