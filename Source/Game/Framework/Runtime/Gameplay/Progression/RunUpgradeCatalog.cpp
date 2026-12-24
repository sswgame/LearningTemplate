#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/RunUpgradeCatalog.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Data/Serialization/XML/XMLReadUtil.h"
#include "Engine/System/Module/ModuleSharedAssetCache.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"
#include "Game/Framework/Runtime/Base/GameData/XMLCatalogElement.h"

namespace sw
{
    void RunUpgradeDef::addStats( int32 rank, StatBlock& outStats ) const
    {
        if ( rank <= 0 )
            return;
        outStats.merge( _baseStats );
        outStats.merge( _rankStats, static_cast<float32>( rank - 1 ) );
    }

    RunUpgradeCatalog::RunUpgradeCatalog()
        : _listDeathLine{}
    {
    }

    const RunDialogueLine* RunUpgradeCatalog::findDeathLine( int32 deathCount ) const
    {
        if ( deathCount <= 0 || _listDeathLine.empty() )
            return nullptr;
        const size_t index = MathUtil::min( static_cast<size_t>( deathCount ), _listDeathLine.size() ) - 1;
        return &_listDeathLine[index];
    }

    XMLElementReadResult RunUpgradeCatalog::loadRoot( const XMLCatalogRoot& root, ValidationContext& context )
    {
        using Element                          = XMLCatalogElement<RunUpgradeCatalog>;
        static constexpr Element kArrElement[] = {
            Element::of<&RunUpgradeCatalog::loadUpgrade>( "Upgrade" ),
            Element::of<&RunUpgradeCatalog::loadLine>( "Line" ).uncounted(),
        };
        return XMLCatalogLoader::readInDocumentOrder( *this, root, context, kArrElement );
    }

    bool RunUpgradeCatalog::loadUpgrade( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<RunUpgradeDef> read   = XMLFields::readProperties<RunUpgradeDef>( node, context );
        RunUpgradeDef&                    def    = read._value; // 람다가 잡는다 — C++17 은 구조적 바인딩을 람다로 잡지 못한다
        bool                              bValid = read._bValid;
        if ( def._name.empty() )
            def._name = def._id.c_str();
        XMLReadUtil::forEachNamedNumber( node.getAttributeText( "requires" ), SkillRank{}._rank, XMLReadUtil::MissingValue::UseDefault,
                                         [&]( string_view token, string_view name, int32 rank, bool bNumberValid )
        {
            if ( bNumberValid == false || rank < 1 )
            {
                context.addError( "RunUpgrade.InvalidRequirement", "upgrade '%#' has an invalid requirement '%#'", def._id.c_str(), token );
                bValid = false;
                return;
            }
            SkillRank requirement;
            requirement._id   = hashed_string( name );
            requirement._rank = rank;
            def._listRequirement.push_back( requirement );
        } );
        const XMLNode statNode = node.findChild( "Stats" );
        if ( statNode && def._baseStats.readAttributes( statNode, context ) == false )
            bValid = false;
        const XMLNode rankNode = node.findChild( "PerRank" );
        if ( rankNode && def._rankStats.readAttributes( rankNode, context ) == false )
            bValid = false;
        const XMLNode curseNode = node.findChild( "Curse" );
        if ( curseNode && def._curseStats.readAttributes( curseNode, context ) == false )
            bValid = false;
        return bValid && GameDataXML::addUnique( def, context, *this );
    }

    bool RunUpgradeCatalog::loadLine( const XMLNode& node, ValidationContext& context )
    {
        return GameDataXML::readInto( node, context, _listDeathLine );
    }

    // ------------------------------------------------------------------------------
    // RunBuild
    // ------------------------------------------------------------------------------

    int32 RunBuild::getRank( const hashed_string& id ) const
    {
        const SkillRank* pRank = VectorUtil::findBy<&SkillRank::_id>( _listRank, id );
        return pRank != nullptr ? pRank->_rank : 0;
    }

    bool RunBuild::isAvailable( const RunUpgradeDef& def ) const
    {
        if ( VectorUtil::contains( _listBanished, def._id ) || getRank( def._id ) >= def._maxRank )
            return false;
        for ( const SkillRank& requirement : def._listRequirement )
        {
            if ( getRank( requirement._id ) < requirement._rank )
                return false;
        }
        for ( const hashed_string& excluded : def._listExclude )
        {
            if ( getRank( excluded ) > 0 )
                return false;
        }
        return true;
    }

    void RunBuild::roll( const RunUpgradeCatalog& catalog, uint32 kindMask, int32 count, DeterministicRandom32& random, vector<hashed_string>& outListID ) const
    {
        outListID.clear();
        vector<const RunUpgradeDef*> listCandidate;
        for ( const RunUpgradeDef& def : catalog.getAll() )
        {
            const bool bKindWanted = ( makeMask( def._kind ) & kindMask ) != 0 && def._weight > 0.0f;
            if ( bKindWanted && isAvailable( def ) )
                listCandidate.push_back( &def );
        }
        while ( static_cast<int32>( outListID.size() ) < count && listCandidate.empty() == false )
        {
            const optional<int32> picked = random.pickWeightedIndex( listCandidate, []( const RunUpgradeDef* pDef )
            { return pDef->_weight; } );
            if ( picked.has_value() == false )
                return;
            outListID.push_back( listCandidate[static_cast<size_t>( *picked )]->_id );
            listCandidate.erase( listCandidate.begin() + *picked );
        }
    }

    bool RunBuild::take( const RunUpgradeCatalog& catalog, const hashed_string& id )
    {
        const RunUpgradeDef* pDef = catalog.find( id );
        if ( pDef == nullptr || isAvailable( *pDef ) == false )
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

    void RunBuild::computeStats( const RunUpgradeCatalog& catalog, StatBlock& outStats ) const
    {
        for ( const SkillRank& rank : _listRank )
        {
            const RunUpgradeDef* pDef = catalog.find( rank._id );
            if ( pDef == nullptr )
                continue;
            if ( getCurseRooms( rank._id ) > 0 )
                outStats.merge( pDef->_curseStats );
            else
                pDef->addStats( rank._rank, outStats );
        }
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
} // namespace sw

namespace sw
{
    SW_MODULE_SHARED_ASSET_CACHE( RunUpgradeCatalog, RunUpgradeCatalog, SW_GAME_API, RunUpgradeCatalog::kAssetType.withLoader( AssetTypeLoader::of<RunUpgradeCatalog>( MemoryTag::Game ) ) );
} // namespace sw
