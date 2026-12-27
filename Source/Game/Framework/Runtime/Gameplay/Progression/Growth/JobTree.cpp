#include "pch.h"

#include "Game/Framework/Runtime/Gameplay/Progression/Growth/JobTree.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"

namespace sw
{
    const JobDef* JobTreeRules::findJob( const hashed_string& id ) const
    {
        return VectorUtil::findBy<&JobDef::_id>( _jobs, id );
    }

    bool JobTree::isMet( const vector<JobRequirement>& requires, const vector<NamedCount>& levelList )
    {
        for ( const JobRequirement& require : requires )
        {
            if ( NamedCount::get( levelList, require._job ) < require._level )
                return false;
        }
        return true;
    }

    bool JobTree::canTake( const JobTreeRules& rules, const hashed_string& jobID ) const
    {
        const JobDef* pDef = rules.findJob( jobID );
        return pDef != nullptr && isMet( pDef->_requires, _levels );
    }

    bool JobTree::setMainJob( const JobTreeRules& rules, const hashed_string& jobID )
    {
        if ( canTake( rules, jobID ) == false || jobID == _sub )
            return false;
        _main        = jobID;
        int32& level = NamedCount::edit( _levels, jobID );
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
            NamedCount::edit( _levels, _main ) += levels;
    }
} // namespace sw
