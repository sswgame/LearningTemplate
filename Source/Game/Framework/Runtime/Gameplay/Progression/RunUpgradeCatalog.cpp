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
        const SkillRank* const pBonus = VectorUtil::findBy<&SkillRank::_id>( _listTagBonus, tag );
        return ( VectorUtil::contains( _listTag, tag ) ? 1 : 0 ) + ( pBonus != nullptr ? pBonus->_rank : 0 );
    }

    RunUpgradeCatalog::RunUpgradeCatalog()
        : _listDeathLine{}
        , _listTagSet{}
    {
    }

    const RunDialogueLine* RunUpgradeCatalog::findDeathDialogue( int32 deathCount ) const
    {
        if ( deathCount <= 0 || _listDeathLine.empty() )
            return nullptr;
        const size_t index = MathUtil::min( static_cast<size_t>( deathCount ), _listDeathLine.size() ) - 1;
        return &_listDeathLine[index];
    }

    bool RunUpgradeCatalog::validateStatNames( vector_reference<const utf8* const> listName ) const
    {
        ValidationContext context( kXMLRootName );
        for ( const RunUpgradeDef& def : getAll() )
        {
            // 틀린 이름을 모두 적고 끝에서 판정한다.
            (void)def.validateStatNames( listName, def._id.c_str(), context );
            (void)def._curseStats.validateNames( listName, def._id.c_str(), context );
        }
        for ( const RunTagSetDef& tagSet : _listTagSet )
        {
            for ( const RunTagBonusDef& bonus : tagSet._listBonus )
            {
                (void)bonus._stats.validateNames( listName, tagSet._tag.c_str(), context );
            }
        }
        return context.report();
    }

    XMLElementReadResult RunUpgradeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<RunUpgradeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RunUpgradeCatalog::loadUpgrade>( "Upgrade" ),
            Element::of<&RunUpgradeCatalog::loadLine>( "Line" ).uncounted(),
            Element::of<&RunUpgradeCatalog::loadTagSet>( "TagSet" ).uncounted(),
        };
        const XMLElementReadResult result = XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
        return validateTags( context ) ? result : XMLElementReadResult::makeFailed();
    }

    bool RunUpgradeCatalog::loadUpgrade( const XMLNode& node, ValidationContext& context )
    {
        auto [def, bValid] = XMLFields::readProperties<RunUpgradeDef>( node, context );
        if ( def._name.empty() )
            def._name = def._id.c_str();
        return bValid && GameDataXML::addUnique( def, context, *this );
    }

    bool RunUpgradeCatalog::loadLine( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listDeathLine );
    }

    bool RunUpgradeCatalog::loadTagSet( const XMLNode& node, ValidationContext& context )
    {
        auto [tagSet, bValid] = XMLFields::readProperties<RunTagSetDef>( node, context );
        for ( const RunTagBonusDef& bonus : tagSet._listBonus )
        {
            if ( bonus._stats.isEmpty() == false )
                continue;
            context.addError( "RunUpgradeCatalog.TagBonusEmpty", "<TagSet tag=\"%#\"> 의 <Bonus count=\"%#\"> 에 <Stats> 값이 없습니다", tagSet._tag.c_str(), bonus._count );
            bValid = false;
        }
        if ( VectorUtil::containsBy<&RunTagSetDef::_tag>( _listTagSet, tagSet._tag ) || tagSet._listBonus.empty() )
        {
            context.addError( "RunUpgradeCatalog.TagSetShape", "<TagSet tag=\"%#\"> 은 태그마다 하나이고 <Bonus> 가 하나 이상 있어야 합니다", tagSet._tag.c_str() );
            bValid = false;
        }
        if ( bValid )
            _listTagSet.push_back( std::move( tagSet ) );
        return bValid;
    }

    bool RunUpgradeCatalog::validateTags( ValidationContext& context ) const
    {
        bool bValid = true;
        for ( const RunUpgradeDef& def : getAll() )
        {
            // 판을 넘는 종류는 판의 선택(`RunBuild`)과 다른 벌에 쌓인다 — 함께 세지 않으므로 태그를 적지 못한다.
            const bool bAcrossRuns = def._type == RunUpgradeType::Condition || def._type == RunUpgradeType::Permanent || def._type == RunUpgradeType::Keepsake;
            const bool bTagged     = def._listTag.empty() == false || def._listTagBonus.empty() == false;
            if ( bAcrossRuns && bTagged )
            {
                context.addError( "RunUpgradeCatalog.TagAcrossRuns", "<Upgrade id=\"%#\"> 은 판 안에서 고르는 종류가 아니라 tags · <TagBonus> 를 적을 수 없습니다", def._id.c_str() );
                bValid = false;
            }
            vector<hashed_string> listNamed = def._listTag;
            for ( const SkillRank& bonus : def._listTagBonus )
            {
                listNamed.push_back( bonus._id );
            }
            for ( const hashed_string& tag : listNamed )
            {
                if ( VectorUtil::containsBy<&RunTagSetDef::_tag>( _listTagSet, tag ) )
                    continue;
                context.addError( "RunUpgradeCatalog.TagUnknown", "<Upgrade id=\"%#\"> 의 태그 '%#' 에 <TagSet> 이 없습니다", def._id.c_str(), tag.c_str() );
                bValid = false;
            }
            // 덧수는 태그마다 한 줄이다 — 둘이면 `countTag` 가 앞의 것만 센다.
            const SkillRank* const pRepeated = VectorUtil::findDuplicateBy<&SkillRank::_id>( def._listTagBonus );
            if ( pRepeated != nullptr )
            {
                context.addError( "RunUpgradeCatalog.TagBonusRepeated", "<Upgrade id=\"%#\"> 의 <TagBonus> 에 태그 '%#' 이 둘 있습니다", def._id.c_str(), pRepeated->_id.c_str() );
                bValid = false;
            }
        }
        for ( const RunTagSetDef& tagSet : _listTagSet )
        {
            // 다 모은 수: 그 태그의 선택지를 모두 골랐을 때 `RunBuild::countTag` 가 내는 값이다(덧수 포함).
            int32 taggedCount = 0;
            for ( const RunUpgradeDef& def : getAll() )
            {
                taggedCount += def.countTag( tagSet._tag );
            }
            CountTierUtil::forEachProblem( tagSet._listBonus, taggedCount, [&]( const RunTagBonusDef& bonus, const utf8* pReason )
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
        const SkillRank* pRank = VectorUtil::findBy<&SkillRank::_id>( _listRank, id );
        return pRank != nullptr ? pRank->_rank : 0;
    }

    bool RunBuild::isAvailable( const RunUpgradeDef& def, const RunBuild* pPermanent ) const
    {
        if ( VectorUtil::contains( _listBanished, def._id ) || getRank( def._id ) >= def._maxRank )
            return false;
        for ( const SkillRank& requirement : def._listRequirement )
        {
            // id 는 카탈로그에서 하나라 한 선택지의 랭크는 두 벌 가운데 한쪽에만 있다.
            const int32 permanentRank = pPermanent != nullptr ? pPermanent->getRank( requirement._id ) : 0;
            if ( getRank( requirement._id ) + permanentRank < requirement._rank )
                return false;
        }
        for ( const hashed_string& excluded : def._listExclude )
        {
            if ( getRank( excluded ) > 0 )
                return false;
        }
        return true;
    }

    void RunBuild::roll( const RunUpgradeCatalog& catalog, uint32 typeMask, int32 count, DeterministicRandom32& random, vector<hashed_string>& outListID, const RunBuild* pPermanent ) const
    {
        struct Candidate
        {
            const RunUpgradeDef* _pDef{ nullptr };
            float32              _weight{ 0.0f };
        };
        outListID.clear();
        // 가진 태그의 배율은 뽑는 동안 바뀌지 않는다 — 태그마다 한 번만 센다.
        vector<const RunTagSetDef*> listHeldTagSet;
        for ( const RunTagSetDef& tagSet : catalog.getTagSets() )
        {
            if ( countTag( catalog, tagSet._tag ) > 0 )
                listHeldTagSet.push_back( &tagSet );
        }
        vector<Candidate> listCandidate;
        for ( const RunUpgradeDef& def : catalog.getAll() )
        {
            const bool bTypeWanted = ( makeMask( def._type ) & typeMask ) != 0;
            if ( bTypeWanted == false || isAvailable( def, pPermanent ) == false )
                continue;
            float32 weight = def._weight;
            for ( const RunTagSetDef* pTagSet : listHeldTagSet )
            {
                if ( VectorUtil::contains( def._listTag, pTagSet->_tag ) )
                    weight *= pTagSet->_heldWeight;
            }
            if ( weight > 0.0f )
                listCandidate.push_back( Candidate{ &def, weight } );
        }
        while ( static_cast<int32>( outListID.size() ) < count && listCandidate.empty() == false )
        {
            const optional<int32> picked = random.pickWeightedIndex( listCandidate, []( const Candidate& candidate )
            { return candidate._weight; } );
            if ( picked.has_value() == false )
                return;
            outListID.push_back( listCandidate[static_cast<size_t>( *picked )]._pDef->_id );
            listCandidate.erase( listCandidate.begin() + *picked );
        }
    }

    bool RunBuild::take( const RunUpgradeCatalog& catalog, const hashed_string& id, const RunBuild* pPermanent )
    {
        const RunUpgradeDef* pDef = catalog.find( id );
        if ( pDef == nullptr || isAvailable( *pDef, pPermanent ) == false )
            return false;
        if ( pDef->_replaces.empty() == false )
        {
            VectorUtil::removeIf( _listRank, [pDef]( const SkillRank& rank )
            { return rank._id == pDef->_replaces; } );
            banish( pDef->_replaces );
        }
        for ( SkillRank& rank : _listRank )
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
        _listRank.push_back( rank );
        if ( pDef->_curseRooms > 0 )
        {
            SkillRank curse;
            curse._id   = id;
            curse._rank = pDef->_curseRooms;
            _listCurse.push_back( curse );
        }
        return true;
    }

    bool RunBuild::cycle( const RunUpgradeCatalog& catalog, const hashed_string& id )
    {
        const RunUpgradeDef* pDef = catalog.find( id );
        if ( pDef == nullptr || getRank( id ) < pDef->_maxRank )
            return take( catalog, id );
        VectorUtil::removeIf( _listRank, [&id]( const SkillRank& rank )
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
        if ( _listRank.empty() )
            return false;
        for ( const SkillRank& rank : _listRank )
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
        const SkillRank* pCurse = VectorUtil::findBy<&SkillRank::_id>( _listCurse, id );
        return pCurse != nullptr ? pCurse->_rank : 0;
    }

    void RunBuild::clearRoom()
    {
        for ( SkillRank& curse : _listCurse )
        {
            --curse._rank;
        }
        VectorUtil::removeIf( _listCurse, []( const SkillRank& curse )
        { return curse._rank <= 0; } );
    }

    void RunBuild::banish( const hashed_string& id )
    {
        VectorUtil::addUnique( _listBanished, id );
    }

    template <typename Visitor>
    void RunBuild::forEachStats( const RunUpgradeCatalog& catalog, Visitor&& visit ) const
    {
        for ( const SkillRank& rank : _listRank )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef == nullptr )
                continue;
            if ( getCurseRooms( rank._id ) > 0 )
                visit( pDef->_curseStats, 1.0f );
            else
                pDef->forEachStats( rank._rank, visit );
        }
        for ( const RunTagSetDef& tagSet : catalog.getTagSets() )
        {
            CountTierUtil::forEachReached( tagSet._listBonus, countTag( catalog, tagSet._tag ), [&visit]( const RunTagBonusDef& bonus )
            { visit( bonus._stats, 1.0f ); } );
        }
    }

    void RunBuild::computeStats( const RunUpgradeCatalog& catalog, StatBlock& outStats ) const
    {
        forEachStats( catalog, [&outStats]( const StatBlock& stats, float32 scale )
        { outStats.merge( stats, scale ); } );
    }

    void RunBuild::addStat( const RunUpgradeCatalog& catalog, const hashed_string& name, float32& inoutValue ) const
    {
        forEachStats( catalog, [&name, &inoutValue]( const StatBlock& stats, float32 scale )
        { inoutValue += stats.getValue( name ) * scale; } );
    }

    int32 RunBuild::countTag( const RunUpgradeCatalog& catalog, const hashed_string& tag ) const
    {
        int32 count = 0;
        for ( const SkillRank& rank : _listRank )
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
            CountTierUtil::forEachReached( tagSet._listBonus, countTag( catalog, tagSet._tag ), [&count]( const RunTagBonusDef& )
            { ++count; } );
        }
        return count;
    }

    int32 RunBuild::computeHeat( const RunUpgradeCatalog& catalog ) const
    {
        int32 heat = 0;
        for ( const SkillRank& rank : _listRank )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef != nullptr )
                heat += pDef->_heat * rank._rank;
        }
        return heat;
    }

    void RunBuild::clear()
    {
        _listRank.clear();
        _listBanished.clear();
        _listCurse.clear();
    }

    SW_MODULE_SHARED_ASSET_CACHE( RunUpgradeCatalog, RunUpgradeCatalog, SW_GAME_API, RunUpgradeCatalog::kAssetType.withLoader( AssetTypeLoader::of<RunUpgradeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
