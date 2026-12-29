#include "pch.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/MultiplayerInProcessViewModel.h"

#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/FormatString.h"

#include "Dev/Game/Base/Network/NetSimulationGameRegistry.h"

#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Game/Framework/Plugin/Editor/NetSimulation/Model/NetSimulationEditorSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct MultiplayerInProcessViewModelInternal
        {
            /** @brief 이 확장의 에디터 서브시스템입니다(필수 — 확장이 올라와 있으면 있다). */
            static NetSimulationEditorSubsystem& getSession() { return editor::EditorSubsystem::getSubsystem<NetSimulationEditorSubsystem>(); }
        };
    } // namespace

    MultiplayerInProcessViewModel::MultiplayerInProcessViewModel()
        : _lastError{}
    {
    }

    void MultiplayerInProcessViewModel::gather( MultiplayerInProcessViewState& outState ) const
    {
        const vector<const NetSimulationGameEntry*>& listGame = NetSimulationGameRegistry::getGames();
        outState._listGameName.resize( listGame.size() );
        for ( size_t index = 0; index < listGame.size(); ++index )
        {
            outState._listGameName[index] = listGame[index]->_name;
        }
        const NetSimulationEditorSubsystem& session = MultiplayerInProcessViewModelInternal::getSession();
        outState._lastError                         = _lastError;
        outState._maxClientCount                    = NetSimulationEditorSubsystem::kMaxClients;
        outState._bRunning                          = session.isRunning() ? SW_TRUE : SW_FALSE;
        outState._tick                              = session.isRunning() ? static_cast<uint64>( session.getHarness()->getTick() ) : 0;
        outState._inputFocus                        = session.getInputFocus(); // 월드 목록은 탭이 진행 뒤에 `gatherWorlds` 로 한 번만 모은다(프레임마다 두 번 모으지 않는다)
    }

    void MultiplayerInProcessViewModel::gatherWorlds( MultiplayerInProcessViewState& outState ) const
    {
        const NetSimulationEditorSubsystem& session = MultiplayerInProcessViewModelInternal::getSession();
        outState._inputFocus                        = session.getInputFocus();
        session.collectWorldIndices( outState._listWorldIndex );
    }

    void MultiplayerInProcessViewModel::start( int32 gameIndex, int32 clientCount )
    {
        const vector<const NetSimulationGameEntry*>& listGame = NetSimulationGameRegistry::getGames();
        if ( gameIndex < 0 || static_cast<size_t>( gameIndex ) >= listGame.size() )
            return;
        NetSimulationEditorSubsystem& session = MultiplayerInProcessViewModelInternal::getSession();
        EditorNetSimulationDesc       settings;
        settings._gameName    = listGame[static_cast<size_t>( gameIndex )]->_name;
        settings._clientCount = clientCount;
        _lastError.clear();
        const expected<void> started = session.start( settings ); // 성공하면 첫 클라이언트가 입력 초점을 받는다
        if ( started.has_value() == false )
            _lastError = StringUtil::toString( started.error() );
    }

    void MultiplayerInProcessViewModel::stop()
    {
        MultiplayerInProcessViewModelInternal::getSession().stop();
    }

    void MultiplayerInProcessViewModel::advance( float64 frameSeconds )
    {
        (void)MultiplayerInProcessViewModelInternal::getSession().update( frameSeconds );
    }

    void MultiplayerInProcessViewModel::recordGameInputFocused()
    {
        editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().recordGameInputSurfaceFocused();
    }

    void MultiplayerInProcessViewModel::setInputFocus( int32 worldIndex )
    {
        (void)MultiplayerInProcessViewModelInternal::getSession().setInputFocus( worldIndex );
    }

    EditorPreviewViewport* MultiplayerInProcessViewModel::findViewport( int32 worldIndex )
    {
        return MultiplayerInProcessViewModelInternal::getSession().findViewport( worldIndex );
    }

    float2 MultiplayerInProcessViewModel::computeWorldViewSize( float2 available, int32 worldCount, float32 itemSpacingX, float32 lineHeight, float32 minHeight )
    {
        const int32 columnCount = MathUtil::max( 1, worldCount );
        return float2{ MathUtil::max( 1.0f, available._x / static_cast<float32>( columnCount ) - itemSpacingX ), MathUtil::max( minHeight, available._y - lineHeight * 2.0f ) };
    }
} // namespace sw::editor
