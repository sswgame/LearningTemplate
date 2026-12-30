#include "pch.h"

#include "Editor/Base/EditorSubsystem.h"

#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/thread.h"
#include "Core/Log/Logger.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw::editor
{
    namespace
    {
        /** @brief 지금 에디터 범위와 그 범위를 등록한 스레드입니다. 둘은 `setEditorScope` 가 함께 바꾸는 한 칸이다. */
        struct EditorScopeSlot
        {
            SubsystemCollection* _pScope{ nullptr }; ///< 지금 에디터 범위(에디터 범위 · 테스트가 건다)
            /// 지금 범위를 등록한 스레드(에디터 UI 가 도는 스레드)입니다. 범위가 없으면 기본값입니다. 읽는 쪽이 다른 스레드일 수 있어 atomic 입니다.
            atomic<thread::id> _ownerThreadID{};
        };

        EditorScopeSlot s_editorScope{};

        /**
         * @brief 에디터 상태(범위 · 포커스 · 미리보기 선택)를 만지는 스레드가 범위를 등록한 스레드인지 모든 구성에서 확인합니다.
         * @details 이 상태는 락 없이 읽고 쓴다 — 워커가 읽는 동안 종료가 범위를 허물면 해제된 메모리를 본다. 워커 본문은 에디터 상태를 직접 찾지 않고,
         *          제출 시점(범위를 등록한 스레드)에 서비스를 찾아 값으로 받는다. 어기면 여기서 멈춘다. 범위가 없으면 어느 스레드든 통과한다.
         *          Release 에서도 확인하는 이유: 비용이 원자 읽기 한 번과 스레드 번호 비교뿐이고, 어긴 호출은 Debug 가 돌지 않은 경로에서만 드러나
         *          종료 경합(해제된 범위 읽기)으로 나타나기 때문이다.
         */
        void assertEditorThread()
        {
            const thread::id scopeThreadID = s_editorScope._ownerThreadID.load( std::memory_order_relaxed );
            if ( scopeThreadID == thread::id{} || scopeThreadID == ThreadUtil::getCurrentThreadID() )
                return;
#if defined( SW_DO_CHECKS )
            if ( sw::internal::AssertUtil::tryCaptureAssert() )
            {
                // 단언 가로채기를 건 테스트(`ScopedAssertCapture`)만 멈추지 않고 개수를 센다 — 가로채기는 검사 구성에만 있다
                SW_LOG_ERROR_ID( "EditorService.EditorStateReadOff", "Editor state is read off the editor thread - look the service up on the editor thread and pass it by value (see findEditorScope)" );
                return;
            }
#endif
            FatalFormat::reportFatalError( "Editor state is read off the editor thread - look the service up on the editor thread and pass it by value (see findEditorScope)" );
        }
    } // namespace

    void EditorSubsystem::resetAllToFreshEditor( const SubsystemCollection& scope )
    {
        vector<Subsystem*> listSubsystem;
        scope.collectInitializedSubsystems( listSubsystem );
        for ( size_t index = listSubsystem.size(); index-- > 0; )
        {
            Subsystem& subsystem = *listSubsystem[index];
            SW_ASSERT( subsystem.getSubsystemMemoryTag() == MemoryTag::Editor ); // 에디터 범위의 소유물은 모두 EditorSubsystem 이다
            static_cast<EditorSubsystem&>( subsystem ).resetToFreshEditor();
        }
    }

    bool EditorSubsystem::isAnyFrameJobPending( const SubsystemCollection& scope )
    {
        vector<Subsystem*> listSubsystem;
        scope.collectInitializedSubsystems( listSubsystem );
        return ContainerUtil::containsIf( listSubsystem, []( const Subsystem* pSubsystem )
        {
            SW_ASSERT( pSubsystem->getSubsystemMemoryTag() == MemoryTag::Editor ); // 에디터 범위의 소유물은 모두 EditorSubsystem 이다
            return static_cast<const EditorSubsystem*>( pSubsystem )->hasPendingFrameJob();
        } );
    }

    SubsystemCollection* EditorSubsystem::findEditorScope()
    {
        assertEditorThread();
        return s_editorScope._pScope;
    }

    void EditorSubsystem::setEditorScope( SubsystemCollection* pScope )
    {
        s_editorScope._ownerThreadID.store( pScope != nullptr ? ThreadUtil::getCurrentThreadID() : thread::id{} );
        s_editorScope._pScope = pScope;
    }
} // namespace sw::editor
