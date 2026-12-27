#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/MechArena/MechHangar.h"

#include "Core/Container/vector.h"

namespace sw
{
    bool MechHangar::isOwned( const hashed_string& mechID ) const
    {
        const SkillTreeDef* const pTree = _state.getTree();
        return pTree == nullptr || pTree->findSkill( mechID ) == nullptr || _state.getRank( mechID ) > 0;
    }

    optional<hashed_string> MechHangar::unlockNextMech()
    {
        const SkillTreeDef* const pTree = _state.getTree();
        if ( pTree == nullptr )
            return nullopt;
        for ( const SkillDef& mech : pTree->_skillList )
        {
            if ( unlockMech( mech._id ) == SkillResult::Ok )
                return mech._id;
        }
        return nullopt;
    }

    hashed_string MechHangar::getLivery( const hashed_string& mechID ) const
    {
        for ( const MechLiveryChoice& choice : _liveries )
        {
            if ( choice._mechID == mechID )
                return choice._liveryID;
        }
        return hashed_string{};
    }

    void MechHangar::setLivery( const hashed_string& mechID, const hashed_string& liveryID )
    {
        SW_ASSERT( mechID.empty() == false && liveryID.empty() == false );
        for ( MechLiveryChoice& choice : _liveries )
        {
            if ( choice._mechID == mechID )
            {
                choice._liveryID = liveryID;
                return;
            }
        }
        _liveries.push_back( MechLiveryChoice{ mechID, liveryID } );
    }

    void MechHangar::serializeState( StateIO& io )
    {
        int32                 points = getPoints();
        vector<SkillRank>     ranks;
        vector<hashed_string> mechIDs;
        if ( io.isWriting() )
        {
            _state.captureRankList( ranks );
            for ( const SkillRank& rank : ranks )
            {
                mechIDs.push_back( rank._id );
            }
        }
        io.header( kStateFormat );
        io.value( points );
        io.list( mechIDs, []( StateIO& element, hashed_string& mechID )
        { element.value( mechID ); } );
        vector<MechLiveryChoice> liveries = _liveries;
        io.list( liveries, []( StateIO& element, MechLiveryChoice& choice )
        {
            element.value( choice._mechID );
            element.value( choice._liveryID );
        } );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const hashed_string& mechID : mechIDs )
        {
            ranks.push_back( SkillRank{ mechID, 1 } );
        }
        for ( const MechLiveryChoice& choice : liveries )
        {
            if ( io.validate( choice._mechID.empty() == false && choice._liveryID.empty() == false ) == false )
                return;
        }
        // 파일은 바깥 입력이다 — 트리의 규칙으로 닿을 수 있는 배치만 받는다.
        const bool bOpened = _state.getTree() != nullptr && points >= 0;
        if ( io.validate( bOpened && _state.restoreRankList( ranks, points, 0 ) ) )
            _liveries = std::move( liveries );
    }
} // namespace sw
