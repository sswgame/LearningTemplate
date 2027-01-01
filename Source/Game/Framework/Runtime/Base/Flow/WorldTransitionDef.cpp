#include "pch.h"

#include "Game/Framework/Runtime/Base/Flow/WorldTransitionDef.h"

#include "Engine/Gameplay/Behavior/FlagRegistry.h"

#include "Game/Framework/Runtime/Base/Flow/WorldDef.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    bool WorldTransitionDef::validateProperties( ValidationContext& context ) const
    {
        const utf8* const pID             = _id.c_str();
        const int32       errorCount      = context.getErrorCount();
        const bool        bExitSequence   = _exit.has_value() && _exit->_sequence.empty() == false;
        const bool        bArriveSequence = _arrive.has_value() && _arrive->_sequence.empty() == false;
        const bool        bNeedsFrom      = bExitSequence || _bTwoWay;
        if ( bNeedsFrom && _from.empty() )
            context.addError( "WorldCatalog.TransitionFrom", "전환 '%#': 나가는 시퀀스는 떠나는 월드의 씬에 있고 양방향은 그리로 되돌아간다 - from 을 적는다", pID );
        if ( _bTwoWay == _fromEntrance.empty() )
            context.addError( "WorldCatalog.TransitionFromEntrance", "전환 '%#': fromEntrance 는 되돌아와 설 입구다 - twoWay=\"true\" 와 함께 적는다", pID );
        if ( _bTwoWay && _to == _from )
            context.addError( "WorldCatalog.TransitionSameWorld", "전환 '%#': 떠나는 월드와 도착할 월드가 같으면 어느 쪽으로 가는지 모른다 - 한 월드 안의 두 입구는 전환 두 줄로 적는다", pID );
        const bool bExitCamera   = _exit.has_value() && _exit->_cameraPreset.empty() == false;
        const bool bArriveCamera = _arrive.has_value() && _arrive->_cameraPreset.empty() == false;
        const bool bOneWayStep   = bExitSequence || bArriveSequence || bExitCamera || bArriveCamera;
        if ( _bTwoWay && bOneWayStep )
            context.addError( "WorldCatalog.TransitionTwoWayStep", "전환 '%#': 시퀀스와 카메라는 한 방향의 것이다 - 방향마다 전환 한 줄을 적는다", pID );
        if ( _once.isValid() && bArriveSequence == false )
            context.addError( "WorldCatalog.TransitionOnce", "전환 '%#': once 는 도착 시퀀스를 한 번만 트는 플래그다 - <Arrive sequence> 를 적는다", pID );
        // 씬을 바꾸는 전환은 모두가 함께 도착한다 — 사람마다 다른 값으로는 틀지 말지를 정하지 못한다.
        const optional<FlagScope> onceScope = FlagRegistry::findScope( _once );
        if ( onceScope.has_value() && *onceScope != FlagScope::World )
            context.addError( "WorldCatalog.TransitionOnceScope", "전환 '%#': once 의 플래그 '%#' 은 scope=\"World\" 여야 한다", pID, _once.getName().c_str() );
        if ( _seamless.has_value() )
        {
            if ( _entrance.empty() )
                context.addError( "WorldCatalog.SeamlessEntrance", "전환 '%#': 걸어서 넘어가면 너머의 입구로 나온다 - entrance 를 적는다", pID );
            const bool bArriveEffect = _arrive.has_value() && _arrive->_effect.has_value();
            const bool bCovers       = _exit.has_value() || bArriveEffect;
            const bool bStops        = _bKeepVelocity == false || _bKeepMusic == false;
            if ( bCovers || bStops )
                context.addError( "WorldCatalog.SeamlessField", "전환 '%#': 걸어서 넘어가는 전환은 화면을 덮거나 멈추지 않는다 - <Exit> · <Arrive> 의 <Effect> · keepVelocity=\"false\" · keepMusic=\"false\" 를 지운다", pID );
        }
        return context.getErrorCount() == errorCount;
    }

    bool WorldTransitionDef::validateWorlds( const WorldDef& to, const WorldDef* pFrom, ValidationContext& context ) const
    {
        const utf8* const pID        = _id.c_str();
        const int32       errorCount = context.getErrorCount();
        if ( _entrance.empty() == false && to.findEntrance( _entrance ) == nullptr )
            context.addError( "WorldCatalog.TransitionEntrance", "전환 '%#': 월드 '%#' 에 입구 '%#' 이 없다", pID, to._id.c_str(), _entrance.c_str() );
        const bool bHasReturn = pFrom != nullptr && _fromEntrance.empty() == false;
        if ( bHasReturn && pFrom->findEntrance( _fromEntrance ) == nullptr )
            context.addError( "WorldCatalog.TransitionEntrance", "전환 '%#': 월드 '%#' 에 입구 '%#' 이 없다", pID, pFrom->_id.c_str(), _fromEntrance.c_str() );
        // 링크는 바탕 씬 너머에 하위 레벨을 얹어 두 곳을 함께 보인다 — 씬을 바꾸는 월드는 얹을 수 없고, 되돌아오는 쪽은 바탕 씬이어야 한다.
        const bool bReturnsToBase = _bTwoWay == false || pFrom == nullptr || pFrom->isPrimaryScene();
        const bool bWalkable      = to._entry == SceneEntryMode::SubLevel && bReturnsToBase;
        if ( _seamless.has_value() && bWalkable == false )
            context.addError( "WorldCatalog.SeamlessWorld", "전환 '%#': 걸어서 넘어갈 수 있는 곳은 바탕 씬과 entry=\"SubLevel\" 월드 사이다 - 나머지는 <Seamless> 를 지우고 로딩 화면으로 간다", pID );
        return context.getErrorCount() == errorCount;
    }
} // namespace sw
