#include "pch.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameDef.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetIO.h"
#include "Engine/Platform/Input/InputSubsystem.h"
#include "Engine/Platform/Input/Map/InputMap.h"

#include "Game/Framework/Runtime/Base/GameFeature/GameFeatureSubsystem.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"

namespace sw
{
    void MinigameDef::insertPortal( vector<MinigameDef>& inoutListPortal, MinigameDef definition )
    {
        size_t index = 0;
        while ( index < inoutListPortal.size() && inoutListPortal[index]._portalSlot < definition._portalSlot )
        {
            ++index;
        }
        inoutListPortal.insert( inoutListPortal.begin() + static_cast<ptrdiff_t>( index ), std::move( definition ) );
    }

    bool MinigameDef::validate( const GameFeatureSubsystem& features, string_view sourceName ) const
    {
        bool bValid = true;
        for ( const hashed_string& feature : _listFeature )
        {
            if ( features.findFeature( feature.view() ) != nullptr )
                continue;
            SW_LOG_ERROR_ID( "MinigameDef.UnknownFeature", "%#: game feature '%#' is not registered (SW_GAME_FEATURE) - check the name or the kit module", sourceName, feature.c_str() );
            bValid = false;
        }
        // 같은 이름을 두 번 켜면 같은 서비스를 두 번 걸어 둘째가 진다 — 읽을 때 막는다.
        for ( const vector<hashed_string>* pList : { &_listFeature, &_listInputContext } )
        {
            const hashed_string* pDuplicate = VectorUtil::findDuplicate( *pList );
            if ( pDuplicate == nullptr )
                continue;
            SW_LOG_ERROR_ID( "MinigameDef.DuplicateName", "%#: '%#' is listed twice", sourceName, pDuplicate->c_str() );
            bValid = false;
        }
        // 매치형 칸은 한 벌이다 — 배정만 있고 결과를 낼 곳이 없거나, 결과만 있고 배정이 없는 정의는 어느 쪽도 돌지 않는다. 매치는 서버의 판이라 세이브로 되살리지 않는다.
        const bool bMatchAny = isMatch() || _roomMode.empty() == false || _matchBoard.empty() == false || _matchScore.empty() == false;
        const bool bMatchAll = isMatch() && _matchBoard.empty() == false && _matchScore.empty() == false && _entry == MinigameEntry::SceneSwitch && _bSaveAllowed == false;
        if ( bMatchAny && bMatchAll == false )
        {
            SW_LOG_ERROR_ID( "MinigameDef.MatchIncomplete", "%#: a match minigame needs matchMode, matchBoard and matchScore together, entry=\"SceneSwitch\" and saveAllowed=\"false\"", sourceName );
            bValid = false;
        }
        if ( _map.isSet() == false || AssetIO::hasAsset( AssetID{ _map.get() } ) == false )
        {
            SW_LOG_ERROR_ID( "MinigameDef.MapMissing", "%#: map '%#' does not exist", sourceName, _map.isSet() ? _map.c_str() : "" );
            bValid = false;
        }
        for ( const DataPath& document : _listUI )
        {
            if ( document.isSet() && AssetIO::hasAsset( AssetID{ document.get() } ) )
                continue;
            SW_LOG_ERROR_ID( "MinigameDef.UIMissing", "%#: UI document '%#' does not exist", sourceName, document.isSet() ? document.c_str() : "" );
            bValid = false;
        }
        return bValid;
    }

    bool MinigameDef::validateInputLayers( const InputMap& inputMap, string_view sourceName ) const
    {
        if ( inputMap.getDef().canStackLayers( _listInputContext, sourceName ) )
            return true;
        SW_LOG_ERROR_ID( "MinigameDef.InputContextsConflict", "%#: the input contexts cannot be on together - a virtual cursor layer and a layer that binds the same stick or buttons (listed above)", sourceName );
        return false;
    }

    bool MinigameDef::validateInGame() const
    {
        const string_view name = _name.view();
        // 등록부는 GameFramework 의 모듈 서브시스템이다 — 없으면 호스트가 모듈을 올리지 않은 것이라 멈춘다.
        if ( validate( GameInstanceSubsystem::getSubsystem<GameFeatureSubsystem>(), name ) == false )
            return false;
        // 입력 서비스가 없는 실행(전용 서버)은 켤 입력이 없다.
        const InputSubsystem* const pInput = GameInstanceSubsystem::findSubsystem<InputSubsystem>();
        return pInput == nullptr || validateInputLayers( pInput->getInputMap(), name );
    }
} // namespace sw
