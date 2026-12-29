#include "pch.h"

#include "Game/Framework/Kits/Genre/Action/ActionBase/AIPatternBrain.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Foundation/Reflection/ReflectTypeName.h"

namespace sw
{
    AIPatternBrain::AIPatternBrain( const GameCatalog<AIPatternDef>& catalog )
        : _pPattern{ nullptr }
        , _pCatalog{ &catalog }
        , _stateIndex{}
    {
    }

    bool AIPatternBrain::initialize( const AIPatternDef& pattern, int32 facing )
    {
        setFacing( facing );
        const optional<int32> startIndex = pattern.findStateIndex( pattern._start );
        if ( startIndex.has_value() == false )
        {
            // 첫 상태로 대신 시작하지 않는다. 실패하면 앞 패턴의 진행도 남기지 않는다.
            _pPattern   = nullptr;
            _stateIndex = nullopt;
            _stateFrame = 0;
            _bEntered   = SW_FALSE;
            return false;
        }
        _pPattern   = &pattern;
        _phaseCount = 0;
        enterState( *startIndex );
        return true;
    }

    AIPatternAction AIPatternBrain::advanceFrame( float32 playerDistance )
    {
        AIPatternAction          action;
        const AIPatternStateDef* pState = getState();
        if ( pState == nullptr )
            return action;
        // 들어선 프레임에는 다음 상태로 넘어가지 않는다. 상태마다 적어도 한 프레임은 보여야 하기 때문이다.
        if ( _bEntered == SW_FALSE )
        {
            ++_stateFrame;
            optional<int32> targetIndex;
            if ( pState->_onNear.empty() == false && playerDistance <= pState->_nearRange )
                targetIndex = _pPattern->findStateIndex( pState->_onNear );
            const bool bShouldAdvanceToNextState = targetIndex.has_value() == false && pState->_next.empty() == false && _stateFrame >= pState->_frames;
            if ( bShouldAdvanceToNextState )
                targetIndex = _pPattern->findStateIndex( pState->_next );
            if ( targetIndex.has_value() && targetIndex != _stateIndex )
                enterState( *targetIndex );
            else if ( targetIndex.has_value() )
                _stateFrame = 0; // 같은 상태로 머물고 시간만 다시 센다
            pState = getState();
        }
        action._moveX         = pState->_moveX * static_cast<float32>( _facing );
        action._bAttack       = pState->_bAttack ? SW_TRUE : SW_FALSE;
        action._bStateChanged = _bEntered;
        if ( _bEntered == SW_TRUE && pState->_bFire )
        {
            action._bFire     = SW_TRUE;
            action._fireSpeed = pState->_fireSpeed;
        }
        _bEntered = SW_FALSE;
        return action;
    }

    float32 AIPatternBrain::computeWalkDelta( const AIPatternAction& action, float32 distance, float32 playerOffsetX ) const
    {
        const float32 delta = action._moveX * distance;
        if ( delta * static_cast<float32>( _facing ) <= 0.0f )
            return delta;
        const float32 reach = MathUtil::abs( playerOffsetX );
        return MathUtil::clamp( delta, -reach, reach );
    }

    bool AIPatternBrain::notifyHit()
    {
        const AIPatternStateDef* pState = getState();
        if ( pState == nullptr || pState->_onHit.empty() )
            return false;
        const optional<int32> targetIndex = _pPattern->findStateIndex( pState->_onHit );
        if ( targetIndex.has_value() == false )
            return false;
        enterState( *targetIndex );
        return true;
    }

    bool AIPatternBrain::enterPhase( float32 healthRatio )
    {
        if ( _pPattern == nullptr )
            return false;
        int32 reached = _phaseCount;
        while ( reached < static_cast<int32>( _pPattern->_listPhase.size() ) && healthRatio <= _pPattern->_listPhase[static_cast<size_t>( reached )]._below )
        {
            ++reached;
        }
        if ( reached == _phaseCount )
            return false;
        const optional<int32> targetIndex = _pPattern->findStateIndex( _pPattern->_listPhase[static_cast<size_t>( reached - 1 )]._start );
        if ( targetIndex.has_value() == false )
            return false;
        _phaseCount = reached;
        enterState( *targetIndex );
        return true;
    }

    const hashed_string& AIPatternBrain::getStateID() const
    {
        const AIPatternStateDef* pState = getState();
        if ( pState != nullptr )
            return pState->_id;
        static const hashed_string s_empty{};
        return s_empty;
    }

    void AIPatternBrain::enterState( int32 stateIndex )
    {
        _stateIndex = stateIndex;
        _stateFrame = 0;
        _bEntered   = SW_TRUE;
    }

    const AIPatternStateDef* AIPatternBrain::getState() const
    {
        const bool bStateIndexInvalid = _pPattern == nullptr || _stateIndex.has_value() == false || *_stateIndex < 0 || *_stateIndex >= static_cast<int32>( _pPattern->_listState.size() );
        if ( bStateIndexInvalid )
            return nullptr;
        return &_pPattern->_listState[static_cast<size_t>( *_stateIndex )];
    }

    void AIPatternBrain::serializeState( StateIO& io )
    {
        io.reflected( *this ); // 상태 프레임 · 방향 · 들어섬 — 범위는 칸의 `PROPERTY( Min · Max )`
        io.reference( _pPattern, [this]( const hashed_string& id )
        { return _pCatalog->find( id ); } );
        hashed_string stateID = io.isWriting() ? getStateID() : hashed_string{};
        io.value( stateID );
        io.validate( _facing != 0 ); // 방향은 −1 · 1 뿐이다(Min · Max 사이의 0 만 손으로)
        if ( io.isReading() )
        {
            _stateIndex = _pPattern != nullptr && stateID.empty() == false ? _pPattern->findStateIndex( stateID ) : optional<int32>{}; // 이름이 없으면 상태가 없다(getState 가 nullptr)
            io.validate( stateID.empty() || _stateIndex.has_value() );                                                                 // 이름이 있는데 찾지 못하면 다른 데이터의 바이트다
        }
    }

} // namespace sw
