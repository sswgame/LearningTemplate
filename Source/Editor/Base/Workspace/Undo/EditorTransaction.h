#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"

#include "Editor/Base/EditorSubsystem.h"
#include "Editor/Base/Workspace/Selection/EditorSelectionUpdateQueue.h"
#include "Editor/Base/Workspace/Undo/ObjectSnapshot.h"

namespace sw
{
    class CommandStack;
    class GameObject;
} // namespace sw

namespace sw::editor
{
    /**
     * @class EditorTransaction
     * @brief GameObject 편집을 Undo/Redo 에 기록하는 트랜잭션 관리자입니다.
     * @details 오브젝트 편집(수정 · 생성 · 삭제)은 데이터 명령(`ObjectSnapshot`)으로 기록해 에디터 모듈 핫 리로드를 넘깁니다. 열린 문서 편집은
     *          패널 버퍼에 묶인 코드 단계라 문서 패널의 기록기(`UndoRecorder`)가 문서 스택에 올린다.
     *          인스턴스는 거래 구간이다 — 만들 때 열고 사라질 때 닫는다(언리얼 `FScopedTransaction`). 씬을 바꾸는 명령(`EditorCommandEdit::Scene`)은
     *          레지스트리가 연 이 구간을 인자로 받는다 — 거래 밖에서 씬을 바꾸는 명령 동작은 형식이 받지 않는다.
     *          기록 함수(`recordModify` · `recordCreation` · `recordDestruction` · `recordObjectLifetime` · `pushSceneStep` · `pushAssetText`)는 인스턴스 멤버다 — 구간 없이 기록하는 길이 형식에 없다.
     */
    class SW_EDITOR_API EditorTransaction
    {
    public:
        /** @brief 오브젝트 수명 편집의 방향입니다(엔진의 `ObjectLifetimeEdit`). */
        using ObjectLifetimeEdit = sw::ObjectLifetimeEdit;

        /**
         * @brief 거래 구간을 엽니다. 구간 안의 기록은 되돌리기 한 단계가 된다. 안에 구간을 또 열면(이름 붙인 묶음) 바깥 구간에 합쳐진다.
         * @details 구간을 걸 스택(전역 스택 · 미리보기 창의 스택)은 여기서 한 번 모아 들고, 닫기 · 취소가 같은 스택에 한다 — 구간 사이에 창이 열리거나 닫혀도 짝이 어긋나지 않는다.
         * @param label 단계 이름입니다. 비우면 안쪽 거래의 이름, 그것도 없으면 첫 기록의 이름이 된다(`CommandStack::beginTransaction`).
         */
        explicit EditorTransaction( string_view label = {} );
        /** @brief 거래 구간을 닫습니다. 기록이 없으면 단계도 없다. 취소했으면 아무것도 하지 않는다. */
        ~EditorTransaction();
        /** @brief 거래 구간을 취소하고 쌓인 기록을 버립니다(`CommandStack::cancelTransaction` — 바깥 구간까지 버린다). 닫기는 하지 않는다. */
        void cancel();

        EditorTransaction( const EditorTransaction& )            = delete;
        EditorTransaction& operator=( const EditorTransaction& ) = delete;

        /**
         * @brief 되돌리기 기록 없이(스택이 없거나 문서 밖 단계 `pushSceneStep` 으로) 활성 씬을 바꿨으니 다음 저장까지 미저장으로 표시합니다. 씬 오브젝트 기록은 스택의 판 번호가 미저장을 정해 부르지 않는다.
         * @details 플레이 중이면 아무것도 하지 않는다. 컨텍스트가 없으면(테스트 · 도구) 지역 서비스로 건 워크스페이스에 표시합니다.
         */
        static void markActiveSceneUnsaved();

        /**
         * @brief 오브젝트 하나의 수정 전후 상태를 Undo/Redo 에 기록합니다. 전후 XML 이 같으면 기록하지 않습니다. 한쪽이라도 찍지 못했으면(`ObjectSnapshot::captureSnapshot` 의 오류)
         *        기록하지 않고 메인 씬을 미저장으로 표시합니다.
         * @details 실행 중에 세운 파생 오브젝트(`GameObject::isTransient` — 미리보기 기즈모 대리 · 외형 부품)는 기록하지 않는다. 세운 쪽이 자기 데이터에서 다시 놓으므로
         *          그 데이터의 편집이 되돌리기 단계다(언리얼 `RF_Transient` 오브젝트가 트랜잭션에 들지 않는 것과 같다).
         */
        void recordModify( GameObject* pObject, const expected<ObjectSnapshot>& before, const expected<ObjectSnapshot>& after,
                           string_view label = "Modify GameObject" );

        /**
         * @brief @p pObject 를 @p change 로 고치고 앞뒤 상태를 @p label 로 기록합니다(찍기 → 고치기 → 찍기 → `recordModify`).
         * @details @p change 는 bool 을 돌려준다. false 면 고치지 못한 것이라 기록하지 않고 false 를 돌려준다.
         */
        template <typename TChange>
        bool modify( GameObject* pObject, string_view label, TChange&& change )
        {
            const expected<ObjectSnapshot> before = captureSnapshot( pObject );
            if ( change() == false )
                return false;
            recordModify( pObject, before, captureSnapshot( pObject ), label );
            return true;
        }

        /** @brief 오브젝트 하나의 형제 순서 키 바꿈(@p beforeKey → @p afterKey)을 Undo/Redo 에 기록합니다. 같으면 기록하지 않습니다. 길은 `recordModify` 와 같다(미리보기 씬이면 그 창의 스택). */
        void recordSiblingOrder( GameObject* pObject, uint32 beforeKey, uint32 afterKey, string_view label );

        /**
         * @brief 오브젝트 @p owner 를 고친 데이터 명령 @p command 를 그 오브젝트가 사는 씬의 스택에 올립니다(미리보기 씬이면 그 창의 스택 — 메인 씬은 dirty 가 아니다).
         * @details 스냅샷이 아닌 단위로 기록하는 편집(형제 순서 키 · 인스펙터 프로퍼티 값 글 — `PropertyEditStep`)이 쓰는 길이다. 스택은 `recordModify` 와 같은 규칙으로 고른다.
         */
        void recordObjectCommand( const GameObject& owner, CommandStack::Command command );

        /** @brief 게임오브젝트 생성을 Undo/Redo에 등록합니다. */
        void recordCreation( GameObject* pObject, string_view label = "Create GameObject" );

        /** @brief 게임오브젝트 삭제를 Undo/Redo에 등록합니다 (삭제 전 스냅샷 보존). */
        void recordDestruction( GameObject* pObject, string_view label = "Delete GameObject" );

        /** @brief 현재 게임오브젝트의 전체 상태를 XML 스냅샷으로 캡처합니다(런타임 id 포함). nullptr 이거나 저장에 실패하면 오류입니다. */
        [[nodiscard]] static expected<ObjectSnapshot> captureSnapshot( const GameObject* pObject );

        /**
         * @brief 씬에 사는 값(씬 설정 · 지형 · 실행 중인 리그 노드)을 바꾸는 데이터 단계(`SW_UNDO_STEP` — 리로드를 넘는다)를 작업 공간 스택에 올립니다. 플레이 중에 올린 단계는 Stop 이 씬과 함께 버린다.
         * @details 씬 문서 밖의 편집으로 올린다(`CommandStack::pushOutsideDocument`). 씬 문서를 바꾸는 단계면 부르는 쪽이 `markActiveSceneUnsaved` 도 부른다.
         *          에셋 파일을 쓴 편집은 `pushAssetText`, 패널 인스턴스에 묶인 편집은 기록기(`UndoRecorder` — 문서 스택)로 올린다.
         */
        void pushSceneStep( UndoStep undo, UndoStep redo, string_view label );
        /**
         * @brief 에셋 @p asset 의 파일 글을 @p beforeText 에서 @p afterText 로 바꾼 편집을 되돌리기에 올립니다. 플레이 중에 올려도 Stop 뒤에 남는다(`CommandStack::pushAssetEdit`).
         * @tparam TWriteText 파일을 쓰는 단계 처리기입니다. `void( const UndoAssetRef& asset, const string& expectedText, const string& text )` — 파일이 기대 글일 때만 쓴다(`AssetWriter::replaceText`).
         */
        template <void ( *TWriteText )( const UndoAssetRef&, const string&, const string& )>
        void pushAssetText( const UndoAssetRef& asset, const string& beforeText, const string& afterText, string_view label )
        {
            pushAssetStep( UndoStepFunction<TWriteText>::make( asset, afterText, beforeText ), UndoStepFunction<TWriteText>::make( asset, beforeText, afterText ), label );
        }

    private:
        /** @brief `pushAssetText` 가 지은 단계 한 쌍을 작업 공간 스택에 올립니다. */
        void pushAssetStep( UndoStep undo, UndoStep redo, string_view label );
        /** @brief 생성·삭제를 한 절차로 기록합니다. 두 절차를 만들고 @p edit 이 순서를 정합니다. 상태를 찍지 못해 단계가 없으면 메인 씬을 미저장으로 표시합니다. */
        void recordObjectLifetime( GameObject* pObject, string_view label, ObjectLifetimeEdit edit );

    private:
        vector<CommandStack*> _listStack; ///< 연 구간의 스택(만들 때 한 번 모은다 — 닫기 · 취소가 같은 스택에 한다)
        uint8                 _bCanceled : 1;
    };

    /**
     * @class EditorObjectEditBindingSubsystem
     * @brief 데이터 명령의 알림(`CommandStack::ObjectEditEvent`)을 이 모듈이 받게 거는 주인입니다 — 선택에 입힐 일을 줄에 남기고(`EditorSelectionUpdateQueue`) 씬을 dirty 로 표시합니다.
     *        선택은 바로 고치지 않는다 — 선택은 되돌리기 기록 밖이고 UI 가 줄을 입힌다(`applySelectionUpdates`).
     * @details 스택의 알림 칸은 주인이 하나다. 전역 스택 하나에만 에디터가 설 때 겁니다(`ImGuiEditor`). 기록할 때 걸지 않는다 — 다른 범위의 스택에 기록하는 테스트가 그 스택을 남긴다. 이 서브시스템(에디터 범위)이 내려갈 때 뗀다 —
     *          범위의 모든 서브시스템은 어느 것이 지워지기 전에 내려가므로 스택은 아직 있다.
     */
    class SW_EDITOR_API EditorObjectEditBindingSubsystem final : public EditorSubsystem
    {
    public:
        SW_SUBSYSTEM_NAME( "EditorObjectEditBindingSubsystem", MemoryTag::Editor );
        void resetToFreshEditor() override { _selectionUpdates = EditorSelectionUpdateQueue{}; }
        void shutdownSubsystem() override
        {
            if ( _pBoundStack != nullptr )
                _pBoundStack->unregisterObjectEditListener();
            _pBoundStack = nullptr;
        }

        /** @brief 전역 스택 @p stack 의 알림 칸이 비어 있으면 이 모듈의 처리기를 겁니다(이미 걸려 있으면 아무것도 하지 않는다). */
        void ensureBound( CommandStack& stack );
        /** @brief 기록 쪽: 알림 @p event 에서 선택에 입힐 일을 줄에 남깁니다. */
        void queueSelectionUpdate( const CommandStack::ObjectEditEvent& event ) { _selectionUpdates.push( event ); }
        /** @brief UI 쪽: 남은 선택 고칠 일을 메인 선택 @p selection 에 입힙니다. UI 프레임 시작과 UI 의 되돌리기 입구가 부른다. */
        void applySelectionUpdates( EditorSelectionSubsystem& selection ) { _selectionUpdates.applyTo( selection ); }

    private:
        CommandStack*              _pBoundStack{ nullptr }; ///< 처리기를 건 전역 스택(안 걸었으면 nullptr)
        EditorSelectionUpdateQueue _selectionUpdates;       ///< 전역 스택의 알림이 남긴 선택 고칠 일(메인 선택에 입힌다)
    };
} // namespace sw::editor
