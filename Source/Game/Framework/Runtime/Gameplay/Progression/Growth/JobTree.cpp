#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    const JobDef* JobTreeRules::findJob( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&JobDef::_id>( _listJob, id );
    }

    bool JobTree::isMet( const vector<JobRequirement>& listRequire, const vector<NamedCount>& listLevel )
    {
        for ( const JobRequirement& require : listRequire )
        {
            if ( NamedCount::get( listLevel, require._job ) < require._level )
                return false;
        }
        return true;
    }

    bool JobTree::canTake( const JobTreeRules& rules, const hashed_string& jobID ) const
    {
        const JobDef* pDef = rules.findJob( jobID );
        return pDef != nullptr && isMet( pDef->_listRequire, _listLevel );
    }

    bool JobTree::setMainJob( const JobTreeRules& rules, const hashed_string& jobID )
    {
        if ( canTake( rules, jobID ) == false || jobID == _sub )
            return false;
        _main        = jobID;
        int32& level = NamedCount::edit( _listLevel, jobID );
        level        = MathUtil::max( 1, level );
        return true;
    }

    bool JobTree::setSecondaryJob( const JobTreeRules& rules, const hashed_string& jobID )
    {
        if ( canTake( rules, jobID ) == false || jobID == _main )
            return false;
        _sub = jobID;
        return true;
    }

    void JobTree::addLevel( int32 levels )
    {
        if ( _main.empty() == false && levels > 0 )
            NamedCount::edit( _listLevel, _main ) += levels;
    }
} // namespace sw
