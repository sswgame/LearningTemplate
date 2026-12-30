#include "pch.h"

#include "Engine/World/Navigation/Scene/NavMeshStateTable.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/World/Navigation/INavMesh.h"
#include "Engine/World/Navigation/NavMeshSettings.h"
#include "Engine/World/Navigation/Scene/NavMeshState.h"

namespace sw
{
    NavMeshStateTable::NavMeshStateTable( const NavMeshSettings& settings )
        : _pSettings{ &settings }
        , _listState{}
    {
    }

    NavMeshStateTable::~NavMeshStateTable() = default;

    NavMeshState& NavMeshStateTable::add( unique_ptr<NavMeshState> pState )
    {
        return *_listState.emplace_back( std::move( pState ) );
    }

    void NavMeshStateTable::clear()
    {
        _listState.clear();
    }

    NavMeshState* NavMeshStateTable::find( const hashed_string& agentType ) const
    {
        const NavAgentTypeDef* pType  = _pSettings->findAgentType( agentType );
        const hashed_string&   wanted = pType != nullptr ? pType->_name : agentType;
        return VectorUtil::findBy<&NavMeshState::getAgentType>( _listState, wanted );
    }
} // namespace sw
