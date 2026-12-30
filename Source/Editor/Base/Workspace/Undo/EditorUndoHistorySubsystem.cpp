#include "pch.h"

#include "Editor/Base/Workspace/Undo/EditorUndoHistorySubsystem.h"

#include "Core/Log/Logger.h"

#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Base/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Base/Workspace/View/EditorFrameStepRegistration.h"

#include "Engine/Base/Module/IModuleStateTable.h"
#include "Engine/Data/Serialization/Serializer/Archive.h"
#include "Engine/World/Scene/SceneSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorUndoHistorySubsystemInternal
        {
            /** @brief 맡김 칸의 키입니다. */
            static constexpr string_view kStoreKey = "editor.undoHistory";
            /** @brief 설정의 MB 를 바이트로 바꾸는 배수입니다. */
            static constexpr uint64 kBytesPerMegabyte = uint64{ 1 } << 20;

            /** @brief 게임 단계 끝 — 이번 프레임의 편집 · 되돌리기가 끝난 스택 값을 다음 UI 프레임이 읽을 스냅샷으로 짓습니다. */
            static void run( const EditorPlaySessionWriteKey& /*key*/ ) { editor::EditorSubsystem::getSubsystem<EditorUndoHistorySubsystem>().publishSnapshot(); }
        };
    } // namespace

    void EditorUndoHistorySnapshot::captureFrom( const CommandStack* pStack )
    {
        // 같은 값이면 쓰지 않는다 — 게임 단계마다 부르므로 바뀐 프레임에만 세대가 오르고 글을 복사한다.
        const uint8  bAvailable   = pStack != nullptr ? SW_TRUE : SW_FALSE;
        const size_t count        = pStack != nullptr ? pStack->getCommandCount() : 0;
        const size_t currentIndex = pStack != nullptr ? pStack->getCurrentIndex() : 0;
        const uint8  bCanUndo     = pStack != nullptr && pStack->canUndo() ? SW_TRUE : SW_FALSE;
        const uint8  bCanRedo     = pStack != nullptr && pStack->canRedo() ? SW_TRUE : SW_FALSE;
        bool         bChanged     = bAvailable != _bAvailable || count != _listLabel.size() || currentIndex != _currentIndex || bCanUndo != _bCanUndo || bCanRedo != _bCanRedo;
        _listLabel.resize( count );
        for ( size_t index = 0; index < count; ++index )
        {
            const string&     label = pStack->getCommand( index )._label;
            const string_view shown = label.empty() == false ? string_view( label ) : string_view( "Command" );
            if ( _listLabel[index] == shown )
                continue;
            _listLabel[index] = string{ shown };
            bChanged          = true;
        }
        _bAvailable   = bAvailable;
        _currentIndex = currentIndex;
        _bCanUndo     = bCanUndo;
        _bCanRedo     = bCanRedo;
        if ( bChanged )
            ++_generation;
    }

    void EditorUndoHistorySubsystem::publishSnapshot()
    {
        // Ctrl+Z 가 가는 스택(포커스한 문서 패널 · 미리보기 창의 스택, 없으면 메인) — 문서마다 스택이라(감사 E-3) 메인만 보이면 문서 기록이 보이지 않는다.
        _snapshot.captureFrom( EditorFocusUtil::getFocusedCommandStack() );
    }

    UndoBufferLimit EditorUndoHistorySubsystem::makeConfiguredLimit( const EditorToolDefaults& defaults )
    {
        return UndoBufferLimit{ defaults._undoMaxCommandCount, static_cast<uint64>( defaults._undoBufferMegabytes ) * EditorUndoHistorySubsystemInternal::kBytesPerMegabyte };
    }

    span<const utf8* const> EditorUndoHistorySubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorWorkspaceSubsystem::kSubsystemName }; // 스택 주인이 먼저 서고 나중에 내려간다
        return kArrDependency;
    }

    SubsystemInitResult EditorUndoHistorySubsystem::initializeSubsystem()
    {
        _pStack = &editor::EditorSubsystem::getSubsystem<CommandStack>(); // 작업 공간이 드러낸 씬 문서 스택
        // 선택 조회(②): 에디터 범위만 세우는 테스트 · 도구에는 씬 관리자 · 맡김 칸이 없다 — 그때는 비운 채로 시작한다.
        SceneSubsystem* const pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr )
            return SubsystemInitResult::Succeeded;
        _sceneInvalidatedSubscription = pSceneManager->onGameObjectsInvalidated().add( SW_DELEGATE_METHOD( Delegate<void()>, &CommandStack::clear, _pStack ) );

        IModuleStateTable* const pStore = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        vector<uint8>            bytes;
        if ( pStore == nullptr || pStore->take( EditorUndoHistorySubsystemInternal::kStoreKey, bytes ) == false )
            return SubsystemInitResult::Succeeded;
        Archive archive( bytes.data(), bytes.size() );
        uint64  sceneGeneration{ 0 };
        archive >> sceneGeneration;
        if ( archive.isOk() == false || sceneGeneration != pSceneManager->getSceneGeneration() )
            return SubsystemInitResult::Succeeded; // 다른 씬의 기록이다
        if ( _pStack->load( archive ) == false )
            SW_LOG_WARNING_ID( "EditorUndoHistorySubsystem.UndoHistoryPreviousEditor", "The undo history from the previous editor instance could not be read - starting empty" );
        else
            SW_LOG_INFO_ID( "EditorUndoHistorySubsystem.ResumedUndoHistoryCommand", "Resumed the undo history: %# command(s)", static_cast<uint32>( _pStack->getCommandCount() ) );
        return SubsystemInitResult::Succeeded;
    }

    void EditorUndoHistorySubsystem::shutdownSubsystem()
    {
        _sceneInvalidatedSubscription.reset();
        // 선택 조회(②): 종료 경로라 호스트가 서비스 결합을 먼저 풀었을 수 있다. 그때는 다음 인스턴스가 이어받을 기록도 없다.
        IModuleStateTable* const pStore        = editor::EditorSubsystem::findSubsystem<IModuleStateTable>();
        SceneSubsystem* const    pSceneManager = editor::EditorSubsystem::findSubsystem<SceneSubsystem>();
        if ( pStore == nullptr || pSceneManager == nullptr )
            return;
        Archive archive;
        archive << pSceneManager->getSceneGeneration();
        _pStack->save( archive );
        pStore->store( EditorUndoHistorySubsystemInternal::kStoreKey, archive.releaseBytes() );
        _pStack->clear();
    }

    SW_EDITOR_REGISTER( EditorGameStepRegistration, UndoHistory, { "undoHistory", EditorGameStepOrder::kUndoHistory }, &EditorUndoHistorySubsystemInternal::run );

    SW_EDITOR_SUBSYSTEM( EditorUndoHistorySubsystem );
} // namespace sw::editor
