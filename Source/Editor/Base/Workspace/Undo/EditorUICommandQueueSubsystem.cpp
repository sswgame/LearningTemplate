#include "pch.h"

#include "Editor/Base/Workspace/Undo/EditorUICommandQueueSubsystem.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Notification/EditorNotificationSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorCamera.h"
#include "Editor/Base/Workspace/View/EditorRenderViewSubsystem.h"

#include "Engine/Text/Localization/LocalizedText.h"
#include "Engine/World/Object/Component/CameraComponent.h"

namespace sw::editor
{
    EditorUICommand EditorUICommand::makeFitViewTarget( EditorViewType view, uint32 width, uint32 height )
    {
        EditorUICommand command;
        command._type   = EditorUICommandType::FitViewTarget;
        command._view   = view;
        command._width  = width;
        command._height = height;
        return command;
    }

    EditorUICommand EditorUICommand::makeFitPreviewTarget( uint32 targetID, uint32 width, uint32 height )
    {
        EditorUICommand command;
        command._type     = EditorUICommandType::FitPreviewTarget;
        command._targetID = targetID;
        command._width    = width;
        command._height   = height;
        return command;
    }

    EditorUICommand EditorUICommand::makeFreePreviewTarget( uint32 targetID )
    {
        EditorUICommand command;
        command._type     = EditorUICommandType::FreePreviewTarget;
        command._targetID = targetID;
        return command;
    }

    EditorUICommand EditorUICommand::makeStart( EditorPlaySessionMode mode, bool bStartAtCamera )
    {
        EditorUICommand command;
        command._type           = mode == EditorPlaySessionMode::Simulate ? EditorUICommandType::StartSimulate : EditorUICommandType::StartPlay;
        command._bStartAtCamera = bStartAtCamera ? SW_TRUE : SW_FALSE;
        return command;
    }

    EditorUICommand EditorUICommand::makeStep( uint32 frameCount )
    {
        EditorUICommand command;
        command._type           = EditorUICommandType::Step;
        command._stepFrameCount = frameCount;
        return command;
    }

    EditorUICommand EditorUICommand::make( EditorUICommandType type )
    {
        EditorUICommand command;
        command._type = type;
        return command;
    }

    EditorUICommandQueueSubsystem::EditorUICommandQueueSubsystem()
        : _collectingFrame{ 1 }
        , _droppedCount{ 0 }
        , _queue{}
        , _listTaken{}
        , _listDue{}
    {
    }

    void EditorUICommandQueueSubsystem::shutdownSubsystem()
    {
        resetToFreshEditor();
    }

    void EditorUICommandQueueSubsystem::resetToFreshEditor()
    {
        _queue.clear();
        _listTaken.clear();
        _listDue.clear();
    }

    bool EditorUICommandQueueSubsystem::post( const EditorUICommand& command )
    {
        return postAt( command, getCollectingFrame() );
    }

    bool EditorUICommandQueueSubsystem::postAt( const EditorUICommand& command, uint32 frame )
    {
        QueuedCommand queued{ command, frame };
        if ( _queue.tryEnqueue( queued ) )
            return true;
        _droppedCount.fetch_add( 1, std::memory_order_relaxed );
        SW_LOG_ERROR_ID( "EditorUICommandQueueSubsystem.Full", "The editor UI command queue is full (%# slots) - command %# dropped", kCapacity, static_cast<uint32>( command._type ) );
        return false;
    }

    void EditorUICommandQueueSubsystem::takeDue( vector<EditorUICommand>& outList )
    {
        outList.clear();
        const uint32 frame = _collectingFrame.fetch_add( 1, std::memory_order_acq_rel );
        _queue.takeAll( _listTaken );
        size_t keptCount = 0;
        for ( const QueuedCommand& queued : _listTaken )
        {
            if ( queued._frame <= frame )
                outList.push_back( queued._command );
            else
                _listTaken[keptCount++] = queued;
        }
        _listTaken.resize( keptCount );
    }

    namespace
    {
        struct EditorUICommandQueueSubsystemInternal
        {
            /** @brief 재생을 시작합니다. 카메라에서 시작은 멈춤에서 시작할 때만 정한다(Simulate 는 옮길 플레이어가 없지만 시작 위치는 세션 값이라 같이 지운다). */
            static void start( const EditorPlaySessionWriteKey& key, const EditorUICommand& command )
            {
                EditorPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>();
                if ( EditorPlaySessionSubsystem::getLiveState().isStopped() )
                {
                    const CameraComponent* pEditorCamera = EditorCamera::find( editor::EditorSceneUtil::getActiveScene() );
                    if ( command._bStartAtCamera != SW_FALSE && pEditorCamera != nullptr )
                        session.setStartPosition( key, pEditorCamera->getWorldPosition() );
                    else
                        session.clearStartPosition( key );
                }
                const bool bSimulate = command._type == EditorUICommandType::StartSimulate;
                session.startSession( key, bSimulate ? EditorPlaySessionMode::Simulate : EditorPlaySessionMode::Play );
            }

            /** @brief Keep Simulation Changes — 플레이 세션은 메인 월드에서 돈다. 남길 변경은 메인 씬의 선택이다. 적었으면 알린다(정지 상태이면 적히는 것이 없다). */
            static void keepSelectedChanges( const EditorPlaySessionWriteKey& key )
            {
                EditorPlaySessionSubsystem& session = editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>();
                vector<GameObject*>         listSelected;
                editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjects( listSelected );
                uint32 keptCount{ 0 };
                for ( const GameObject* pObject : listSelected )
                {
                    keptCount += session.keepObjectState( key, pObject ) ? 1u : 0u;
                }
                if ( keptCount > 0 )
                {
                    editor::EditorSubsystem::getSubsystem<EditorNotificationSubsystem>().push( { SW_LOCKEY( "EdCommon", "NotifyKeepSimulationTitle" ),
                                                                                                 SW_LOCKEY( "EdCommon", "NotifyKeepSimulation" ), NotificationType::Info } );
                }
            }

            static void fitViewTarget( const EditorUICommand& command )
            {
                EditorRenderViewSubsystem& views = editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>();
                const EditorViewTarget&    view  = views.getViewTarget( command._view );
                // 같은 크기를 두 프레임 보낼 수 있다(UI 는 적용 전 프레임에 요청한 크기를 아직 모른다) — 적용 쪽이 다시 견준다.
                if ( EditorViewRect::needsResize( view.getRequestedWidth(), view.getRequestedHeight(), command._width, command._height ) )
                    views.ensureViewTargetSize( command._view, command._width, command._height );
            }
        };
    } // namespace

    void EditorUICommandQueueSubsystem::postToEditor( const EditorUICommand& command )
    {
        EditorUICommandQueueSubsystem* const pQueue = editor::EditorSubsystem::findSubsystem<EditorUICommandQueueSubsystem>(); // 컨텍스트 없이 도는 테스트 · 종료 정리에는 큐가 없다
        if ( pQueue != nullptr )
            (void)pQueue->post( command ); // 차면 큐가 오류를 남겼다
    }

    void EditorUICommandQueueSubsystem::applyDue()
    {
        takeDue( _listDue );
        for ( const EditorUICommand& command : _listDue )
        {
            command.apply();
        }
    }

    void EditorUICommand::apply() const
    {
        using Internal                          = EditorUICommandQueueSubsystemInternal;
        const EditorUICommand&          command = *this;
        const EditorPlaySessionWriteKey key{}; // 게임 스레드 입구 — 아래 적용만 세션을 바꾼다
        switch ( _type )
        {
            case EditorUICommandType::FitViewTarget:
                Internal::fitViewTarget( command );
                break;
            case EditorUICommandType::FitPreviewTarget:
                editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().ensurePreviewTargetSize( command._targetID, command._width, command._height );
                break;
            case EditorUICommandType::FreePreviewTarget:
                editor::EditorSubsystem::getSubsystem<EditorRenderViewSubsystem>().freePreviewTarget( command._targetID );
                break;
            case EditorUICommandType::StartPlay:
            case EditorUICommandType::StartSimulate:
                Internal::start( key, command );
                break;
            case EditorUICommandType::Pause:
                editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().pause( key );
                break;
            case EditorUICommandType::Resume:
                if ( EditorPlaySessionSubsystem::getLiveState().isPaused() )
                    editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().setState( key, PlaySessionState::Playing );
                break;
            case EditorUICommandType::Step:
                editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().stepFrames( key, command._stepFrameCount );
                break;
            case EditorUICommandType::Stop:
                editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().stop( key );
                break;
            case EditorUICommandType::ToggleEject:
                editor::EditorSubsystem::getSubsystem<EditorPlaySessionSubsystem>().toggleEject( key );
                break;
            case EditorUICommandType::KeepSelectedChanges:
                Internal::keepSelectedChanges( key );
                break;
            case EditorUICommandType::None:
            case EditorUICommandType::Count:
                SW_LOG_ERROR_ID( "EditorUICommandQueueSubsystem.EmptyCommand", "An editor UI command without a type reached the game thread" );
                break;
        }
    }

    SW_EDITOR_SUBSYSTEM( EditorUICommandQueueSubsystem );
} // namespace sw::editor
