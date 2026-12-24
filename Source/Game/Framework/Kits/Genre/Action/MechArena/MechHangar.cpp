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

    void MechHangar::serializeState( StateIO& io )
    {
        int32                 points = getPoints();
        vector<SkillRank>     listRank;
        vector<hashed_string> listMechID;
        if ( io.isWriting() )
        {
            _state.captureRankList( listRank );
            for ( const SkillRank& rank : listRank )
            {
                listMechID.push_back( rank._id );
            }
        }
        io.header( kStateFormat );
        io.value( points );
        io.list( listMechID, []( StateIO& element, hashed_string& mechID )
        { element.value( mechID ); } );
        io.end();
        if ( io.isWriting() || io.isOk() == false )
            return;
        for ( const hashed_string& mechID : listMechID )
        {
            listRank.push_back( SkillRank{ mechID, 1 } );
        }
        // 파일은 바깥 입력이다 — 트리의 규칙으로 닿을 수 있는 배치만 받는다.
        (void)io.check( _state.getTree() != nullptr && points >= 0 && _state.restoreRankList( listRank, points, 0 ) );
    }
} // namespace sw
