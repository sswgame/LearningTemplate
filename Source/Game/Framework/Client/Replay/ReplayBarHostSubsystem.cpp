#include "pch.h"

#include "Game/Framework/Client/Replay/ReplayBarHostSubsystem.h"

#include "Core/Log/Logger.h"

#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/UI/UISubsystem.h"

#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Replay/ReplaySubsystem.h"

namespace sw
{
    ReplayBarHostSubsystem::ReplayBarHostSubsystem( ReplaySubsystem& replay )
        : _replay{ replay }
        , _pUI{ nullptr }
        , _bar{}
        , _updateSubscription{}
        , _bShownForPlayback{ SW_FALSE }
    {
    }

    ReplayBarHostSubsystem::~ReplayBarHostSubsystem() = default;

    SubsystemInitResult ReplayBarHostSubsystem::initializeSubsystem()
    {
        _pUI = GameInstanceSubsystem::findSubsystem<UISubsystem>();
        if ( _pUI == nullptr )
            return SubsystemInitResult::Succeeded; // 창이 없는 호스트(헤드리스)에는 띄울 화면이 없다
        _updateSubscription = _pUI->onUpdateBeforeScreens().add( SW_DELEGATE_METHOD( Delegate<void( RealSeconds )>, &ReplayBarHostSubsystem::update, this ) );
        return SubsystemInitResult::Succeeded;
    }

    void ReplayBarHostSubsystem::shutdownSubsystem()
    {
        _updateSubscription.reset();
        _bar.close();
        _pUI = nullptr;
    }

    void ReplayBarHostSubsystem::update( RealSeconds /*unscaledDeltaTime*/ )
    {
        // 킬캠은 게임 흐름 안의 짧은 다시 보기라 막대를 띄우지 않는다.
        const bool bShowBar = _replay.isPlaying() && _replay.isKillcam() == false;
        if ( bShowBar == false )
        {
            _bar.close();
            _bShownForPlayback = SW_FALSE;
            return;
        }
        if ( _bShownForPlayback == SW_FALSE )
        {
            _bShownForPlayback = SW_TRUE;
            // 문서는 엔진 기본 에셋 표의 필수 칸이다. 열지 못하면(문서 오류) 까닭을 남기고 이 재생은 막대 없이 간다.
            const EngineDefaultAssets& assets = GameInstanceSubsystem::getSubsystem<EngineDefaultAssets>();
            if ( _bar.open( *_pUI, assets._uiReplayBar.get(), _replay ) == false )
                SW_LOG_ERROR_ID( "ReplayBarHost.NotOpened", "Replay bar '%#' could not be opened for the playback (see the error above)", assets._uiReplayBar.c_str() );
        }
        _bar.update();
    }
} // namespace sw
