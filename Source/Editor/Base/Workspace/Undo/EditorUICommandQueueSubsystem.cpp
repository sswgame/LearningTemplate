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
        : _queue{}
        , _collectingFrame{ 1 }
        , _droppedCount{ 0 }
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
                PlaySessionData* pData = EditorPlaySessionSubsystem::findData( key );
                if ( pData != nullptr && EditorPlaySessionSubsystem::isStopped() )
                {
                    const CameraComponent* pEditorCamera = EditorCamera::find( editor::EditorSceneUtil::getActiveScene() );
                    if ( command._bStartAtCamera != SW_FALSE && pEditorCamera != nullptr )
                        EditorPlaySessionSubsystem::setStartPosition( *pData, pEditorCamera->getWorldPosition() );
                    else
                        EditorPlaySessionSubsystem::clearStartPosition( *pData );
                }
                const bool bSimulate = command._type == EditorUICommandType::StartSimulate;
                EditorPlaySessionSubsystem::startSession( key, bSimulate ? EditorPlaySessionMode::Simulate : EditorPlaySessionMode::Play );
            }

            /**
             * @brief F8 Eject/Possess — 세션 종류(Simulate/Play)와 `_bEjected` 를 이 한 적용이 함께 바꾼다.
             * @details 플레이어 조종 중이면 조종을 놓는다 — 월드는 계속 돌고(Simulate) 에디터 카메라로 둘러본다. Eject 한 세션이면 다시 조종한다(언리얼 F8 Eject/Possess).
             *          배치(최대화 되돌리기)와 패널 포커스는 UI 가 세션 전이를 보고 정한다(`EditorPlayCommands::update`) — 게임 스레드는 작업 공간을 고치지 않는다.
             */
            static void toggleEject( const EditorPlaySessionWriteKey& key )
            {
                PlaySessionData* pData                = EditorPlaySessionSubsystem::findData( key );
                const bool       bNoActivePlaySession = pData == nullptr || pData->_state == PlaySessionState::Stopped;
                if ( bNoActivePlaySession )
                    return;
                if ( EditorPlaySessionSubsystem::makeStateSnapshot( *pData ).isPlayerActive() )
                {
                    EditorPlaySessionSubsystem::startSession( key, EditorPlaySessionMode::Simulate );
                    pData->_bEjected = SW_TRUE;
                    return;
                }
                if ( pData->_bEjected == SW_TRUE )
                {
                    EditorPlaySessionSubsystem::startSession( key, EditorPlaySessionMode::Play );
                    pData->_bEjected = SW_FALSE;
                }
            }

            /** @brief Keep Simulation Changes — 플레이 세션은 메인 월드에서 돈다. 남길 변경은 메인 씬의 선택이다. 적었으면 알린다. */
            static void keepSelectedChanges( const EditorPlaySessionWriteKey& key )
            {
                PlaySessionData* pData                = EditorPlaySessionSubsystem::findData( key );
                const bool       bNoActivePlaySession = pData == nullptr || pData->_state == PlaySessionState::Stopped;
                if ( bNoActivePlaySession )
                    return;
                vector<GameObject*> listSelected;
                editor::EditorFocusUtil::getMainSceneSelection().getSelectedObjects( listSelected );
                uint32 keptCount{ 0 };
                for ( const GameObject* pObject : listSelected )
                {
                    keptCount += EditorPlaySessionSubsystem::keepObjectState( *pData, pObject ) ? 1u : 0u;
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
                EditorPlaySessionSubsystem::pause( key );
                break;
            case EditorUICommandType::Resume:
                if ( EditorPlaySessionSubsystem::isPaused() )
                    EditorPlaySessionSubsystem::setState( key, PlaySessionState::Playing );
                break;
            case EditorUICommandType::Step:
                EditorPlaySessionSubsystem::stepFrames( key, command._stepFrameCount );
                break;
            case EditorUICommandType::Stop:
                EditorPlaySessionSubsystem::stop( key );
                break;
            case EditorUICommandType::ToggleEject:
                Internal::toggleEject( key );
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
