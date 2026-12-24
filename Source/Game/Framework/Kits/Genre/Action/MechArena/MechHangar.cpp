#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechHangar.h"

#include "Core/Container/vector.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    namespace
    {
        struct MechHangarInternal
        {
            static constexpr const utf8* kPointsKey    = "points";
            static constexpr const utf8* kLiveryPrefix = "livery.";
        };
    } // namespace

    bool MechHangar::isOwned( const hashed_string& mechID ) const
    {
        const SkillTreeDef* const pTree = _state.getTree();
        return pTree == nullptr || pTree->findSkill( mechID ) == nullptr || _state.getRank( mechID ) > 0;
    }

    optional<hashed_string> MechHangar::developNext()
    {
        const SkillTreeDef* const pTree = _state.getTree();
        if ( pTree == nullptr )
            return nullopt;
        for ( const SkillDef& mech : pTree->_listSkill )
        {
            if ( develop( mech._id ) == SkillResult::Ok )
                return mech._id;
        }
        return nullopt;
    }

    hashed_string MechHangar::getLivery( const hashed_string& mechID ) const
    {
        for ( const MechLiveryChoice& choice : _listLivery )
        {
            if ( choice._mechID == mechID )
                return choice._liveryID;
        }
        return hashed_string{};
    }

    void MechHangar::setLivery( const hashed_string& mechID, const hashed_string& liveryID )
    {
        SW_ASSERT( mechID.empty() == false && liveryID.empty() == false );
        for ( MechLiveryChoice& choice : _listLivery )
        {
            if ( choice._mechID == mechID )
            {
                choice._liveryID = liveryID;
                return;
            }
        }
        _listLivery.push_back( MechLiveryChoice{ mechID, liveryID } );
    }

    string MechHangar::toText() const
    {
        string text{ MechHangarInternal::kPointsKey };
        text += "=";
        StringUtil::appendNumber( text, getPoints() );
        text += "\n";
        vector<SkillRank> listRank;
        _state.captureRankList( listRank );
        for ( const SkillRank& rank : listRank )
        {
            text += rank._id.c_str();
            text += "\n";
        }
        for ( const MechLiveryChoice& choice : _listLivery )
        {
            text += MechHangarInternal::kLiveryPrefix;
            text += choice._mechID.c_str();
            text += "=";
            text += choice._liveryID.c_str();
            text += "\n";
        }
        return text;
    }

    bool MechHangar::fromText( string_view text )
    {
        optional<int32>          points;
        vector<SkillRank>        listRank;
        vector<MechLiveryChoice> listLivery;
        for ( const string_view line : StringUtil::split( text, "\n" ) )
        {
            if ( line.empty() )
                continue;
            string_view key;
            string_view value;
            if ( StringUtil::trySplitOnce( line, '=', key, value ) == false )
            {
                listRank.push_back( SkillRank{ hashed_string( string( line ) ), 1 } );
                continue;
            }
            const string_view prefix{ MechHangarInternal::kLiveryPrefix };
            if ( key.substr( 0, prefix.size() ) == prefix )
            {
                const string_view mechID = key.substr( prefix.size() );
                if ( mechID.empty() || value.empty() )
                    return false;
                listLivery.push_back( MechLiveryChoice{ hashed_string( string( mechID ) ), hashed_string( string( value ) ) } );
                continue;
            }
            int32      number{ 0 };
            const bool bPointsLine = key == MechHangarInternal::kPointsKey && StringUtil::parseInt( value, number );
            if ( bPointsLine == false || number < 0 )
                return false;
            points = number;
        }
        const bool bRestored = _state.getTree() != nullptr && points.has_value() && _state.restoreRankList( listRank, *points, 0 );
        if ( bRestored )
            _listLivery = std::move( listLivery );
        return bRestored;
    }
} // namespace sw
