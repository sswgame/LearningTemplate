#include "pch.h"

#include "Game/Framework/Runtime/Character/AI/AIPatternDef.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Data/Serialization/XML/XMLDocument.h"

#include "Game/Framework/Runtime/Base/GameData/GameDataXML.h"

namespace sw
{
    PropertyReadResult<AIPatternDef> AIPatternDef::readXML( const XMLNode& node, ValidationContext& context )
    {
        PropertyReadResult<AIPatternDef> read    = XMLFields::readProperties<AIPatternDef>( node, context );
        AIPatternDef&                    pattern = read._value;
        bool                             bValid  = GameDataXML::readChildrenInto( node, "State", context, pattern._listState ) && read._bValid;
        if ( pattern._listState.empty() )
        {
            context.addError( "AIPatternDef.NoState", "<Pattern id=\"%#\"> has no <State>", pattern._id.c_str() );
            bValid = false;
        }
        bValid = GameDataXML::readChildrenInto( node, "Phase", context, pattern._listPhase ) && bValid;
        for ( size_t index = 1; index < pattern._listPhase.size(); ++index )
        {
            if ( pattern._listPhase[index]._below < pattern._listPhase[index - 1]._below )
                continue;
            context.addError( "AIPatternDef.PhaseOrder", "<Pattern id=\"%#\"> lists <Phase> out of order (below must go down)", pattern._id.c_str() );
            bValid = false;
        }
        // 같은 id 의 상태는 뒤의 것에 영영 가지 못한다.
        const AIPatternStateDef* pDuplicateState = VectorUtil::findDuplicateBy<&AIPatternStateDef::_id>( pattern._listState );
        if ( pDuplicateState != nullptr )
        {
            context.addError( "AIPatternDef.DuplicateState", "<Pattern id=\"%#\"> has two states named '%#'", pattern._id.c_str(), pDuplicateState->_id.c_str() );
            bValid = false;
        }
        // 공격은 상태에 들어선 프레임에 한 번 친다. 자기 자신으로는 다시 들어서지 않으므로(`AIPatternBrain::advanceFrame`) 되풀이하려던 공격이 한 번에 그친다.
        for ( const AIPatternStateDef& state : pattern._listState )
        {
            const bool bRepeatsSelf = state._next == state._id || state._onNear == state._id;
            if ( state._bAttack == false || bRepeatsSelf == false )
                continue;
            context.addError( "AIPatternDef.AttackRepeatsSelf", "<Pattern id=\"%#\"> attack state '%#' leads to itself - it would strike only once, go through another state", pattern._id.c_str(),
                              state._id.c_str() );
            bValid = false;
        }
        read._bValid = bValid;
        return read;
    }

    optional<int32> AIPatternDef::findStateIndex( const hashed_string& stateID ) const
    {
        return VectorUtil::findIndexBy<&AIPatternStateDef::_id, int32>( _listState, stateID );
    }
} // namespace sw
