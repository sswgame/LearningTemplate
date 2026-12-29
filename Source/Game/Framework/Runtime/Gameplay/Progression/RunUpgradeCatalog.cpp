#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/System/Module/ModuleSharedAssetCacheMacros.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    int32 RunUpgradeDef::countTag( const hashed_string& tag ) const
    {
        const SkillRank* const pBonus = VectorUtil::findBy<&SkillRank::_id>( _tagBonuses, tag );
        return ( VectorUtil::contains( _tags, tag ) ? 1 : 0 ) + ( pBonus != nullptr ? pBonus->_rank : 0 );
    }

    RunUpgradeCatalog::RunUpgradeCatalog()
        : _deathLines{}
        , _tagSets{}
    {
    }

    const RunDialogueLine* RunUpgradeCatalog::findDeathDialogue( int32 deathCount ) const
    {
        if ( deathCount <= 0 || _deathLines.empty() )
            return nullptr;
        const size_t index = MathUtil::min( static_cast<size_t>( deathCount ), _deathLines.size() ) - 1;
        return &_deathLines[index];
    }

    bool RunUpgradeCatalog::validateStatNames( vector_reference<const utf8* const> names ) const
    {
        ValidationContext context( kXMLRootName );
        for ( const RunUpgradeDef& def : getAll() )
        {
            // 틀린 이름을 모두 적고 끝에서 판정한다.
            (void)def._stats.validateNames( names, def._id.c_str(), context );
            (void)def._curseStats.validateNames( names, def._id.c_str(), context );
        }
        for ( const RunTagSetDef& tagSet : _tagSets )
        {
            for ( const RunTagBonusDef& bonus : tagSet._bonuses )
            {
                (void)bonus._stats.validateNames( names, tagSet._tag.c_str(), context );
            }
        }
        return context.report();
    }

    XMLElementReadResult RunUpgradeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                        = XMLCatalogElement<RunUpgradeCatalog>;
        static constexpr Element kElements[] = {
            Element::of<&RunUpgradeCatalog::loadUpgrade>( "Upgrade" ),
            Element::of<&RunUpgradeCatalog::loadLine>( "Line" ).uncounted(),
            Element::of<&RunUpgradeCatalog::loadTagSet>( "TagSet" ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kElements );
        return validateTags( context ) ? result : XMLElementReadResult::makeFailed();
    }

    bool RunUpgradeCatalog::loadUpgrade( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RunUpgradeDef>( node, context );
        if ( def._name.empty() )
            def._name = def._id.c_str();
        if ( def._stats.readChildren( node, context ) == false )
            bValid = false;
        const XMLNode curseNode = node.findChild( "Curse" );
        if ( curseNode && def._curseStats.readAttributes( curseNode, context ) == false )
            bValid = false;
        return bValid && GameDataXML::addUnique( def, context, *this );
    }

    bool RunUpgradeCatalog::loadLine( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _deathLines );
    }

    bool RunUpgradeCatalog::loadTagSet( const XMLNode& node, ValidationContext& context )
    {
        auto [tagSet, bValid] = XMLFields::readProperties<RunTagSetDef>( node, context );
        for ( const XMLNode child : node.children( "Bonus" ) )
        {
            auto [bonus, bBonusRead] = XMLFields::readProperties<RunTagBonusDef>( child, context );
            const XMLNode statNode   = child.findChild( "Stats" );
            bValid                   = bBonusRead && statNode && bonus._stats.readAttributes( statNode, context ) && bValid;
            if ( statNode.isValid() == false )
                context.addError( "RunUpgradeCatalog.TagBonusEmpty", "<TagSet tag=\"%#\"> 의 <Bonus count=\"%#\"> 에 <Stats> 가 없습니다", tagSet._tag.c_str(), bonus._count );
            tagSet._bonuses.push_back( std::move( bonus ) );
        }
        if ( VectorUtil::containsBy<&RunTagSetDef::_tag>( _tagSets, tagSet._tag ) || tagSet._bonuses.empty() )
        {
            context.addError( "RunUpgradeCatalog.TagSetShape", "<TagSet tag=\"%#\"> 은 태그마다 하나이고 <Bonus> 가 하나 이상 있어야 합니다", tagSet._tag.c_str() );
            bValid = false;
        }
        if ( bValid )
            _tagSets.push_back( std::move( tagSet ) );
        return bValid;
    }

    bool RunUpgradeCatalog::validateTags( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const RunUpgradeDef& def : getAll() )
        {
            // 판을 넘는 종류는 판의 선택(`RunBuild`)과 다른 벌에 쌓인다 — 함께 세지 않으므로 태그를 적지 못한다.
            const bool bAcrossRuns = def._type == RunUpgradeType::Condition || def._type == RunUpgradeType::Permanent || def._type == RunUpgradeType::Keepsake;
            const bool bTagged     = def._tags.empty() == false || def._tagBonuses.empty() == false;
            if ( bAcrossRuns && bTagged )
            {
                context.addError( "RunUpgradeCatalog.TagAcrossRuns", "<Upgrade id=\"%#\"> 은 판 안에서 고르는 종류가 아니라 tags · tagBonus 를 적을 수 없습니다", def._id.c_str() );
                bValid = false;
            }
            vector<hashed_string> namedList = def._tags;
            for ( const SkillRank& bonus : def._tagBonuses )
            {
                namedList.push_back( bonus._id );
            }
            for ( const hashed_string& tag : namedList )
            {
                if ( VectorUtil::containsBy<&RunTagSetDef::_tag>( _tagSets, tag ) )
                    continue;
                context.addError( "RunUpgradeCatalog.TagUnknown", "<Upgrade id=\"%#\"> 의 태그 '%#' 에 <TagSet> 이 없습니다", def._id.c_str(), tag.c_str() );
                bValid = false;
            }
            // 덧수는 태그마다 한 줄이다 — 둘이면 `countTag` 가 앞의 것만 센다.
            const SkillRank* const pRepeated = VectorUtil::findDuplicateBy<&SkillRank::_id>( def._tagBonuses );
            if ( pRepeated != nullptr )
            {
                context.addError( "RunUpgradeCatalog.TagBonusRepeated", "<Upgrade id=\"%#\"> 의 tagBonus 에 태그 '%#' 이 둘 있습니다", def._id.c_str(), pRepeated->_id.c_str() );
                bValid = false;
            }
        }
        for ( const RunTagSetDef& tagSet : _tagSets )
        {
            // 다 모은 수: 그 태그의 선택지를 모두 골랐을 때 `RunBuild::countTag` 가 내는 값이다(덧수 포함).
            int32 taggedCount = 0;
            for ( const RunUpgradeDef& def : getAll() )
            {
                taggedCount += def.countTag( tagSet._tag );
            }
            CountTierUtil::forEachProblem( tagSet._bonuses, taggedCount, [&]( const RunTagBonusDef& bonus, const utf8* pReason )
            {
                context.addError( "RunUpgradeCatalog.TagBonusTier", "<TagSet tag=\"%#\"> 의 <Bonus count=\"%#\">(다 모으면 %# 개): %#", tagSet._tag.c_str(), bonus._count, taggedCount, pReason );
                bValid = false;
            } );
        }
        return bValid;
    }

    // ------------------------------------------------------------------------------
    // RunBuild
    // ------------------------------------------------------------------------------

    int32 RunBuild::getRank( const hashed_string& id ) const
    {
        const SkillRank* pRank = VectorUtil::findBy<&SkillRank::_id>( _ranks, id );
        return pRank != nullptr ? pRank->_rank : 0;
    }

    bool RunBuild::isAvailable( const RunUpgradeDef& def, const RunBuild* pPermanent ) const
    {
        if ( VectorUtil::contains( _banishedList, def._id ) || getRank( def._id ) >= def._maxRank )
            return false;
        for ( const SkillRank& requirement : def._requirements )
        {
            // id 는 카탈로그에서 하나라 한 선택지의 랭크는 두 벌 가운데 한쪽에만 있다.
            const int32 permanentRank = pPermanent != nullptr ? pPermanent->getRank( requirement._id ) : 0;
            if ( getRank( requirement._id ) + permanentRank < requirement._rank )
                return false;
        }
        for ( const hashed_string& excluded : def._excludes )
        {
            if ( getRank( excluded ) > 0 )
                return false;
        }
        return true;
    }

    void RunBuild::roll( const RunUpgradeCatalog& catalog, uint32 typeMask, int32 count, DeterministicRandom32& random, vector<hashed_string>& outIDs, const RunBuild* pPermanent ) const
    {
        struct Candidate
        {
            const RunUpgradeDef* _pDef{ nullptr };
            float32              _weight{ 0.0f };
        };
        outIDs.clear();
        // 가진 태그의 배율은 뽑는 동안 바뀌지 않는다 — 태그마다 한 번만 센다.
        vector<const RunTagSetDef*> heldTagSets;
        for ( const RunTagSetDef& tagSet : catalog.getTagSets() )
        {
            if ( countTag( catalog, tagSet._tag ) > 0 )
                heldTagSets.push_back( &tagSet );
        }
        vector<Candidate> candidates;
        for ( const RunUpgradeDef& def : catalog.getAll() )
        {
            const bool bTypeWanted = ( makeMask( def._type ) & typeMask ) != 0;
            if ( bTypeWanted == false || isAvailable( def, pPermanent ) == false )
                continue;
            float32 weight = def._weight;
            for ( const RunTagSetDef* pTagSet : heldTagSets )
            {
                if ( VectorUtil::contains( def._tags, pTagSet->_tag ) )
                    weight *= pTagSet->_heldWeight;
            }
            if ( weight > 0.0f )
                candidates.push_back( Candidate{ &def, weight } );
        }
        while ( static_cast<int32>( outIDs.size() ) < count && candidates.empty() == false )
        {
            const optional<int32> picked = random.pickWeightedIndex( candidates, []( const Candidate& candidate )
            { return candidate._weight; } );
            if ( picked.has_value() == false )
                return;
            outIDs.push_back( candidates[static_cast<size_t>( *picked )]._pDef->_id );
            candidates.erase( candidates.begin() + *picked );
        }
    }

    bool RunBuild::take( const RunUpgradeCatalog& catalog, const hashed_string& id, const RunBuild* pPermanent )
    {
        const RunUpgradeDef* pDef = catalog.find( id );
        if ( pDef == nullptr || isAvailable( *pDef, pPermanent ) == false )
            return false;
        if ( pDef->_replaces.empty() == false )
        {
            VectorUtil::removeIf( _ranks, [pDef]( const SkillRank& rank )
            { return rank._id == pDef->_replaces; } );
            banish( pDef->_replaces );
        }
        for ( SkillRank& rank : _ranks )
        {
            if ( rank._id == id )
            {
                ++rank._rank;
                return true;
            }
        }
        SkillRank rank;
        rank._id   = id;
        rank._rank = 1;
        _ranks.push_back( rank );
        if ( pDef->_curseRooms > 0 )
        {
            SkillRank curse;
            curse._id   = id;
            curse._rank = pDef->_curseRooms;
            _curses.push_back( curse );
        }
        return true;
    }

    bool RunBuild::cycle( const RunUpgradeCatalog& catalog, const hashed_string& id )
    {
        const RunUpgradeDef* pDef = catalog.find( id );
        if ( pDef == nullptr || getRank( id ) < pDef->_maxRank )
            return take( catalog, id );
        VectorUtil::removeIf( _ranks, [&id]( const SkillRank& rank )
        { return rank._id == id; } );
        return true;
    }

    bool RunBuild::buy( const RunUpgradeCatalog& catalog, const hashed_string& id, int32& inoutGold )
    {
        const RunUpgradeDef* pDef        = catalog.find( id );
        const bool           bAffordable = pDef != nullptr && inoutGold >= pDef->_price;
        if ( bAffordable == false || take( catalog, id ) == false )
            return false;
        inoutGold -= pDef->_price;
        return true;
    }

    bool RunBuild::refund( const RunUpgradeCatalog& catalog, int32& inoutGold )
    {
        if ( _ranks.empty() )
            return false;
        for ( const SkillRank& rank : _ranks )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef != nullptr )
                inoutGold += pDef->_price * rank._rank;
        }
        clear();
        return true;
    }

    int32 RunBuild::getCurseRooms( const hashed_string& id ) const
    {
        const SkillRank* pCurse = VectorUtil::findBy<&SkillRank::_id>( _curses, id );
        return pCurse != nullptr ? pCurse->_rank : 0;
    }

    void RunBuild::clearRoom()
    {
        for ( SkillRank& curse : _curses )
        {
            --curse._rank;
        }
        VectorUtil::removeIf( _curses, []( const SkillRank& curse )
        { return curse._rank <= 0; } );
    }

    void RunBuild::banish( const hashed_string& id )
    {
        VectorUtil::addUnique( _banishedList, id );
    }

    void RunBuild::computeStats( const RunUpgradeCatalog& catalog, StatBlock& outStats ) const
    {
        for ( const SkillRank& rank : _ranks )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef == nullptr )
                continue;
            if ( getCurseRooms( rank._id ) > 0 )
                outStats.merge( pDef->_curseStats );
            else
                pDef->_stats.addStats( rank._rank, outStats );
        }
        for ( const RunTagSetDef& tagSet : catalog.getTagSets() )
        {
            CountTierUtil::forEachReached( tagSet._bonuses, countTag( catalog, tagSet._tag ), [&outStats]( const RunTagBonusDef& bonus )
            { outStats.merge( bonus._stats ); } );
        }
    }

    int32 RunBuild::countTag( const RunUpgradeCatalog& catalog, const hashed_string& tag ) const
    {
        int32 count = 0;
        for ( const SkillRank& rank : _ranks )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            count += pDef != nullptr ? pDef->countTag( tag ) : 0;
        }
        return count;
    }

    int32 RunBuild::countTagBonuses( const RunUpgradeCatalog& catalog ) const
    {
        int32 count = 0;
        for ( const RunTagSetDef& tagSet : catalog.getTagSets() )
        {
            CountTierUtil::forEachReached( tagSet._bonuses, countTag( catalog, tagSet._tag ), [&count]( const RunTagBonusDef& )
            { ++count; } );
        }
        return count;
    }

    int32 RunBuild::computeHeat( const RunUpgradeCatalog& catalog ) const
    {
        int32 heat = 0;
        for ( const SkillRank& rank : _ranks )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef != nullptr )
                heat += pDef->_heat * rank._rank;
        }
        return heat;
    }

    void RunBuild::clear()
    {
        _ranks.clear();
        _banishedList.clear();
        _curses.clear();
    }

    SW_MODULE_SHARED_ASSET_CACHE( RunUpgradeCatalog, RunUpgradeCatalog, SW_GAME_API, RunUpgradeCatalog::kAssetType.withLoader( AssetTypeLoader::of<RunUpgradeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
