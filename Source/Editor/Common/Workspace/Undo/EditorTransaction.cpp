#include "pch.h"

#include "Editor/Common/Workspace/Undo/EditorTransaction.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringUtil.h"

#include "Editor/Common/Workspace/EditorSubsystems.h"
#include "Editor/Common/Workspace/EditorWorkspaceSubsystem.h"
#include "Editor/Common/Workspace/Play/EditorPlaySessionSubsystem.h"
#include "Editor/Common/Workspace/Selection/EditorSelectionSubsystem.h"
#include "Editor/Common/Workspace/Undo/CommandStack.h"

#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Scene/Scene.h"
#include "Engine/Scene/SceneSubsystem.h"

namespace sw::editor
{
    namespace
    {
        struct EditorTransactionInternal
        {
            /** @brief 두 문자열의 공통 접두 · 접미를 뺀 변경 구간입니다(텍스트 Undo). */
            struct StringChangeSpan
            {
                string _removed;
                string _added;
                uint32 _prefixLength{ 0 };
                uint32 _suffixLength{ 0 };

                /** @brief 편집 후 텍스트와 변경 구간으로 편집 전 본문을 만듭니다. */
                string reconstructBefore( string_view afterText ) const
                {
                    const size_t prefixLength = static_cast<size_t>( _prefixLength );
                    const size_t suffixLength = static_cast<size_t>( _suffixLength );
                    if ( afterText.size() < prefixLength + suffixLength )
                        return string{ afterText };
                    string result;
                    result.reserve( prefixLength + _removed.size() + suffixLength );
                    // `data()` 를 넘기지만 길이도 함께 넘기므로, 널 종료를 기대하는 호출이 아니다.
                    // 검사기가 커스텀 string 의 (ptr, count) 오버로드를 알아보지 못한다.
                    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
                    result.append( afterText.data(), prefixLength );
                    result.append( _removed );
                    if ( suffixLength > 0 )
                        result.append( afterText.data() + ( afterText.size() - suffixLength ), suffixLength );
                    return result;
                }

                /** @brief 편집 전 텍스트와 변경 구간으로 편집 후 본문을 만듭니다. */
                string reconstructAfter( string_view beforeText ) const
                {
                    const size_t prefixLength = static_cast<size_t>( _prefixLength );
                    const size_t suffixLength = static_cast<size_t>( _suffixLength );
                    if ( beforeText.size() < prefixLength + suffixLength )
                        return string{ beforeText };
                    string result;
                    result.reserve( prefixLength + _added.size() + suffixLength );
                    // 위와 같다. 길이를 함께 넘긴다.
                    // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage)
                    result.append( beforeText.data(), prefixLength );
                    result.append( _added );
                    if ( suffixLength > 0 )
                        result.append( beforeText.data() + ( beforeText.size() - suffixLength ), suffixLength );
                    return result;
                }
            };

            /** @brief 편집 전후 텍스트의 공통 접두 · 접미를 빼고 바뀐 가운데 부분만 남깁니다. */
            static StringChangeSpan makeChangeSpan( string_view before, string_view after )
            {
                StringChangeSpan span{};
                const size_t     beforeSize = before.size();
                const size_t     afterSize  = after.size();
                const size_t     minSize    = ( beforeSize < afterSize ) ? beforeSize : afterSize;
                size_t           prefix     = 0;
                while ( prefix < minSize && before[prefix] == after[prefix] )
                {
                    ++prefix;
                }

                size_t suffix = 0;
                while ( true )
                {
                    const bool bSuffixMatches = suffix < ( beforeSize - prefix ) && suffix < ( afterSize - prefix ) &&
                                                before[beforeSize - 1 - suffix] == after[afterSize - 1 - suffix];
                    if ( bSuffixMatches == false )
                        break;
                    ++suffix;
                }

                span._prefixLength = static_cast<uint32>( prefix );
                span._suffixLength = static_cast<uint32>( suffix );
                span._removed      = string{ before.substr( prefix, beforeSize - prefix - suffix ) };
                span._added        = string{ after.substr( prefix, afterSize - prefix - suffix ) };
                return span;
            }

            /** @brief Undo 스택입니다. 서비스가 풀린 뒤(종료 · 테스트)에는 nullptr 이라 부르는 쪽이 확인합니다. */
            static CommandStack* getCommandStack()
            {
                return editor::findSubsystem<CommandStack>();
            }

            /**
             * @brief 데이터 명령이 오브젝트에 한 일을 에디터 상태에 맞춥니다 — 선택에 입힐 일(지운 오브젝트 빼기 · 되살린 오브젝트 고르기)은 줄에 남기고, 씬을 dirty 로 표시합니다.
             * @details 선택은 바로 고치지 않는다. 선택은 UI 상태이고 되돌리기 기록 밖이다(`EditorSelectionUpdateQueue`). 이 처리기는 전역 스택에만 걸린다. 전역 스택은 메인 씬
             *          오브젝트만 받는다(미리보기 씬 것은 창의 스택, `findPreviewScopeOf`).
             */
            static void onObjectEdit( const CommandStack::ObjectEditEvent& event )
            {
                EditorObjectEditBindingSubsystem* const pBindings = editor::findSubsystem<EditorObjectEditBindingSubsystem>();
                if ( pBindings != nullptr )
                    pBindings->queueSelectionUpdate( event );
                // 되돌리기 · 다시 하기가 스택의 판 번호를 옮겨 미저장은 씬 문서가 이미 안다 — 편집 알림만 낸다.
                EditorWorkspaceSubsystem* const pWorkspace = findStoppedWorkspace();
                if ( pWorkspace != nullptr )
                    pWorkspace->notifySceneEdited();
            }

            /**
             * @brief 기록을 스택에 넣고 활성 씬이 바뀌었다고 알립니다. 미저장은 스택의 판 번호가 정한다.
             * @details 스택이 없어도 씬은 이미 바뀌었습니다. 되돌리기 기록만 남기지 못할 뿐이므로 미저장으로 표시합니다(`markActiveSceneUnsaved`).
             */
            static void pushCommand( CommandStack* pStack, CommandStack::Command&& cmd )
            {
                if ( pStack == nullptr )
                {
                    EditorTransaction::markActiveSceneUnsaved();
                    return;
                }
                // 선택 조회: 처리기 주인은 에디터 범위의 서브시스템이다 — 범위에 없으면(서비스를 일부만 건 테스트) 알림 없이 기록만 한다.
                EditorObjectEditBindingSubsystem* const pBindings = editor::findSubsystem<EditorObjectEditBindingSubsystem>();
                if ( pBindings != nullptr )
                    pBindings->ensureBound( *pStack );
                pStack->push( std::move( cmd ) );
                EditorWorkspaceSubsystem* const pWorkspace = findStoppedWorkspace();
                if ( pWorkspace != nullptr )
                    pWorkspace->notifySceneEdited();
            }

            /**
             * @brief 편집 씬의 작업 공간입니다. 플레이 중이면 nullptr 입니다(활성 씬은 사본이고 Stop 이 되돌린다 — 기록은 맡겨 둔 내역 밖의 스택이 Stop 과 함께 버린다).
             * @details 메뉴 · 콘솔 · 요청 줄 · 시나리오 단계가 모두 이 문을 지난다 — 입구마다 묻지 않는다.
             */
            static EditorWorkspaceSubsystem* findStoppedWorkspace()
            {
                if ( EditorPlaySessionSubsystem::isStopped() == false )
                    return nullptr;
                return editor::isEditorShellActive() ? &editor::getSubsystem<EditorWorkspaceSubsystem>() : editor::findSubsystem<EditorWorkspaceSubsystem>();
            }

            /**
             * @brief @p object 가 미리보기 씬에 살면 그 씬에 묶인 선택(창의 범위)입니다. 메인 씬 오브젝트면 nullptr 입니다.
             * @details 기록이 갈 스택은 부른 쪽의 포커스가 아니라 오브젝트가 사는 씬이 정한다 — 명령이 창 선택의 오브젝트를 고쳐도 전역 스택 ·
             *          메인 씬 dirty 로 새지 않는다(창을 닫으면 그 기록도 함께 사라진다, 계획의 되돌리기 어려운 결정 4).
             */
            static EditorSelectionSubsystem* findPreviewScopeOf( const GameObject& object )
            {
                const GameObjectManager* pManager = object.getManager();
                if ( pManager == nullptr )
                    return nullptr;
                for ( EditorSelectionSubsystem* pSelection : editor::getPreviewSelections() )
                {
                    const Scene* pScene = pSelection->getScene();
                    if ( pScene != nullptr && pScene->getObjectManager() == pManager )
                        return pSelection;
                }
                return nullptr;
            }

            /**
             * @brief 그룹(`beginTransaction` …)을 걸 스택들 — 전역 스택과 미리보기 창의 스택입니다.
             * @details 그룹은 어느 씬의 기록이 들어올지 모른다(기록마다 오브젝트의 씬이 스택을 고른다). 모두에 걸고, 기록이 들지 않은 빈 그룹은 스택이 버린다.
             */
            static void collectRecordStacks( vector<CommandStack*>& outListStack )
            {
                outListStack.clear();
                CommandStack* pGlobal = getCommandStack();
                if ( pGlobal != nullptr )
                    outListStack.push_back( pGlobal );
                for ( EditorSelectionSubsystem* pSelection : editor::getPreviewSelections() )
                {
                    CommandStack* pStack = pSelection->findPreviewCommandStack();
                    if ( pStack != nullptr && pStack != pGlobal )
                        outListStack.push_back( pStack );
                }
            }
        };
    } // namespace
} // namespace sw::editor

namespace sw::editor
{
    void EditorTransaction::markActiveSceneUnsaved()
    {
        EditorWorkspaceSubsystem* const pWorkspace = EditorTransactionInternal::findStoppedWorkspace();
        if ( pWorkspace != nullptr )
            pWorkspace->markSceneUnsaved();
    }

    EditorTransaction::EditorTransaction( string_view label )
    {
        beginTransaction( label );
    }

    EditorTransaction::~EditorTransaction()
    {
        endTransaction();
    }

    void EditorTransaction::beginTransaction( string_view label )
    {
        vector<CommandStack*> listStack;
        EditorTransactionInternal::collectRecordStacks( listStack );
        for ( CommandStack* pStack : listStack )
        {
            pStack->beginTransaction( label );
        }
    }

    void EditorTransaction::endTransaction()
    {
        vector<CommandStack*> listStack;
        EditorTransactionInternal::collectRecordStacks( listStack );
        for ( CommandStack* pStack : listStack )
        {
            pStack->endTransaction();
        }
    }

    void EditorTransaction::cancelTransaction()
    {
        vector<CommandStack*> listStack;
        EditorTransactionInternal::collectRecordStacks( listStack );
        for ( CommandStack* pStack : listStack )
        {
            pStack->cancelTransaction();
        }
    }

    void EditorObjectEditBindingSubsystem::ensureBound( CommandStack& stack )
    {
        if ( stack.hasObjectEditListener() )
            return;
        // 사라진 스택의 구독(무효)은 걷는다 — 미리보기 창을 여닫아도 목록이 자라지 않는다.
        (void)VectorUtil::removeIf( _listSubscription, []( const Subscription& subscription )
        { return subscription.isActive() == false; } );
        _listSubscription.push_back( stack.registerObjectEditListener( SW_DELEGATE_FUNCTION( CommandStack::ObjectEditListener, EditorTransactionInternal::onObjectEdit ) ) );
    }

    ObjectSnapshot EditorTransaction::captureSnapshot( const GameObject* pObject )
    {
        return ObjectSnapshot::captureSnapshot( pObject );
    }

    void EditorTransaction::recordModify( GameObject* pObject, const ObjectSnapshot& before, const ObjectSnapshot& after,
                                          string_view label )
    {
        if ( pObject == nullptr || pObject->isTransient() || before._xml == after._xml )
            return;

        const EditorSelectionSubsystem* pPreviewScope = EditorTransactionInternal::findPreviewScopeOf( *pObject );
        if ( pPreviewScope != nullptr )
        {
            // 창의 스택에 남긴다 — 메인 씬은 dirty 가 아니다. 명령은 기록할 때의 씬 키를 기억해 활성 씬이 바뀌어도 그 미리보기 씬에서 되돌린다(`ObjectSnapshot`).
            // 선택은 범위(씬 · 스택)만 알려 주고 기록하지 않는다 — 선택은 되돌리기 기록 밖이다(`EditorSelectionUpdateQueue`).
            SceneSubsystem* pPreviewSceneManager = editor::findSubsystem<SceneSubsystem>();
            CommandStack*   pPreviewStack        = pPreviewScope->findPreviewCommandStack();
            if ( pPreviewSceneManager == nullptr || pPreviewStack == nullptr )
            {
                SW_LOG_ERROR_ID( "EditorTransaction.NoSceneManagerEditPreview", "No SceneSubsystem - the edit of '%#' in the preview scene is not recorded", pObject->getName().c_str() );
                return;
            }
            pPreviewStack->push( ObjectSnapshot::makeModify( *pPreviewSceneManager, *pObject, before, after, label ) );
            return;
        }

        // 선택 조회(②): 스택이나 씬 관리자가 없는 곳은 종료 뒤 · 테스트 · 도구뿐이다. 기록은 못 남겨도 dirty 는 표시한다.
        CommandStack*   pStack        = EditorTransactionInternal::getCommandStack();
        SceneSubsystem* pSceneManager = editor::findSubsystem<SceneSubsystem>();
        if ( pStack == nullptr || pSceneManager == nullptr )
        {
            EditorTransaction::markActiveSceneUnsaved();
            return;
        }
        EditorTransactionInternal::pushCommand( pStack, ObjectSnapshot::makeModify( *pSceneManager, *pObject, before, after, label ) );
    }

    void EditorTransaction::recordSiblingOrder( GameObject* pObject, uint32 beforeKey, uint32 afterKey, string_view label )
    {
        if ( pObject == nullptr || beforeKey == afterKey )
            return;

        SceneSubsystem* pSceneManager = editor::findSubsystem<SceneSubsystem>();
        if ( pSceneManager == nullptr ) // 종료 뒤 · 테스트 · 도구뿐이다 — 기록은 못 남겨도 dirty 는 표시한다(`recordModify` 와 같다)
        {
            EditorTransaction::markActiveSceneUnsaved();
            return;
        }
        recordObjectCommand( *pObject, ObjectSnapshot::makeSiblingOrder( *pSceneManager, *pObject, beforeKey, afterKey, label ) );
    }

    void EditorTransaction::recordObjectCommand( const GameObject& owner, CommandStack::Command command )
    {
        const EditorSelectionSubsystem* pPreviewScope = EditorTransactionInternal::findPreviewScopeOf( owner );
        if ( pPreviewScope != nullptr )
        {
            // 창의 스택에 남긴다 — 메인 씬은 dirty 가 아니다(`recordObjectLifetime` 과 같다).
            CommandStack* pPreviewStack = pPreviewScope->findPreviewCommandStack();
            if ( pPreviewStack == nullptr )
            {
                SW_LOG_ERROR_ID( "EditorTransaction.NoPreviewStack", "No command stack for the preview scene of '%#' - the edit is not recorded", owner.getName().c_str() );
                return;
            }
            pPreviewStack->push( std::move( command ) );
            return;
        }

        // 선택 조회(②): `recordModify` 와 같다. 스택이 없으면 dirty 만 표시한다.
        EditorTransactionInternal::pushCommand( EditorTransactionInternal::getCommandStack(), std::move( command ) );
    }

    void EditorTransaction::recordObjectLifetime( GameObject* pObject, string_view label, ObjectLifetimeEdit edit )
    {
        if ( pObject == nullptr )
            return;

        SceneSubsystem*                 pSceneManager = editor::findSubsystem<SceneSubsystem>();
        const EditorSelectionSubsystem* pPreviewScope = EditorTransactionInternal::findPreviewScopeOf( *pObject );
        if ( pPreviewScope != nullptr )
        {
            // 창의 스택에 남긴다 — 메인 씬은 dirty 가 아니다. 미리보기 스택에는 메인 선택을 고치는 처리기(`onObjectEdit`)를 걸지 않는다.
            CommandStack* pPreviewStack = pPreviewScope->findPreviewCommandStack();
            if ( pSceneManager == nullptr || pPreviewStack == nullptr )
            {
                SW_LOG_ERROR_ID( "EditorTransaction.NoSceneManagerLifetimeEdit", "No SceneSubsystem - the lifetime edit of '%#' in the preview scene is not recorded", pObject->getName().c_str() );
                return;
            }
            pPreviewStack->push( ObjectSnapshot::makeLifetime( *pSceneManager, pObject, edit, label ) );
            return;
        }

        // 선택 조회(②): `recordModify` 와 같다.
        CommandStack* pStack = EditorTransactionInternal::getCommandStack();
        if ( pStack == nullptr || pSceneManager == nullptr )
        {
            EditorTransaction::markActiveSceneUnsaved();
            return;
        }
        EditorTransactionInternal::pushCommand( pStack, ObjectSnapshot::makeLifetime( *pSceneManager, pObject, edit, label ) );
    }

    void EditorTransaction::recordCreation( GameObject* pObject, string_view label )
    {
        recordObjectLifetime( pObject, label, ObjectLifetimeEdit::Created );
    }

    void EditorTransaction::recordDestruction( GameObject* pObject, string_view label )
    {
        recordObjectLifetime( pObject, label, ObjectLifetimeEdit::Destroyed );
    }

    void EditorTransaction::push( UndoStep undo, UndoStep redo, string_view label )
    {
        // 선택 조회(②): 스택이 없는 곳은 종료 뒤 · 테스트 · 도구뿐이다. 되돌리기 기록은 남기지 못하지만 편집 자체는 이미 끝났으므로 로그만 남기고 넘어간다.
        CommandStack* pStack = editor::findSubsystem<CommandStack>();
        if ( pStack == nullptr )
        {
            SW_LOG_TRACE_ID( "EditorTransaction.NoCommandStackUndoRecord", "No CommandStack - the undo record '%#' is not kept", string{ label }.c_str() );
            return;
        }

        CommandStack::Command cmd;
        cmd._label = string{ label };
        cmd._undo  = std::move( undo );
        cmd._redo  = std::move( redo );
        pStack->pushOutsideDocument( std::move( cmd ) ); // 씬을 바꾸는 부르는 쪽은 미저장을 스스로 표시한다(`markActiveSceneUnsaved`)
    }

    void EditorTransaction::push( UndoStep undo, UndoStep redo, string_view label, CommandStack& documentStack )
    {
        CommandStack::Command cmd;
        cmd._label = string{ label };
        cmd._undo  = std::move( undo );
        cmd._redo  = std::move( redo );
        documentStack.push( std::move( cmd ) );
    }

    void EditorTransaction::recordDocumentText( string_view beforeText, string_view afterText, string_view label, const UndoStepOwner& owner,
                                                const EditorDocumentRestoreDelegate& restore, const EditorDocumentCaptureDelegate& capture, CommandStack& stack )
    {
        if ( beforeText == afterText || restore.isBound() == false || capture.isBound() == false )
            return;

        // 바뀐 가운데만 쥔다 — 문서 전체 글 두 벌을 단계마다 들지 않는다. 단계는 스택 순서로만 실행되므로 되돌릴 때의 지금 글은 이 편집 뒤의 글이다.
        const EditorTransactionInternal::StringChangeSpan span = EditorTransactionInternal::makeChangeSpan( beforeText, afterText );
        const uint64                                      held = static_cast<uint64>( span._removed.size() + span._added.size() ); // 두 단계가 구간을 한 벌씩 쥔다
        CommandStack::Command                             cmd;
        cmd._label = string{ label };
        cmd._undo  = UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [restore, capture, span]()
         {
            restore( span.reconstructBefore( capture() ) );
        } ),
                                              owner, held );
        cmd._redo  = UndoStep::makeTransient( SW_DELEGATE_LAMBDA( Delegate<void()>, [restore, capture, span]()
         {
            restore( span.reconstructAfter( capture() ) );
        } ),
                                              owner, held );
        stack.push( std::move( cmd ) );
    }
} // namespace sw::editor
