#include "pch.h"

#include "Editor/Base/Job/EditorBackgroundJob.h"

#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Tools/Automation/Interface/AutomationStepRegistry.h"

#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"

namespace sw::editor
{
    namespace
    {
        struct EditorBackgroundJobInternal
        {
            /** @brief 잡 하나를 (@p pAfter 가 있으면 그 뒤에) 내고 에디터 전체 태스크 그룹(와 있으면 잡 객체의 태스크 그룹)에 넣습니다. 작업 시스템이 없으면 이 스레드에서 바로 돌고 빈 핸들이다. */
            static TaskHandle submitJob( string_view name, const TaskArgsDelegate& delegate, const TaskArgs& args, TaskGroupHandle* pJobGroup, const TaskHandle* pAfter )
            {
                // 선택 조회(②): 작업 시스템 없이 도는 도구 · 테스트는 호출 스레드에서 바로 실행한다(결과는 같고 비동기만 빠진다).
                TaskSubsystem* pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>();
                if ( pTaskManager == nullptr )
                {
                    delegate( args );
                    return TaskHandle{};
                }

                TaskHandle handle = pTaskManager->emplaceTask( name, delegate, args );
                handle.setPriority( Priority::Low ); // 파일 스캔 · 색인은 수백 ms 다 — 프레임 안의 합류가 집지 않는다(`TaskSubsystem::launchBackground`)
                // 앞 잡이 이미 끝났으면 간선이 바로 채워진다. 빈 핸들이면 걸 것이 없다(거절은 사이클뿐인데 방금 만든 잡은 후속이 없어 사이클이 될 수 없다).
                if ( pAfter != nullptr && pAfter->isValid() )
                    (void)handle.runAfter( *pAfter );
                // 태스크 그룹은 에디터 범위의 서브시스템이 든다(게임 스레드에서만 낸다). 컨텍스트가 없으면(테스트) 종료에서 기다릴 주인도 없으므로 넣지 않는다.
                if ( EditorBackgroundJobSubsystem* pJobs = editor::EditorSubsystem::findSubsystem<EditorBackgroundJobSubsystem>() )
                    pTaskManager->addToTaskGroup( pJobs->getTaskGroup(), handle, "EditorBackgroundJobs" );
                // 태스크는 태스크 그룹 하나에만 완료를 알린다(`TaskGroupHandle::addTask`). 잡 객체의 태스크 그룹에는 잡 뒤에 도는 빈 태스크를 넣는다.
                if ( pJobGroup != nullptr )
                {
                    TaskHandle marker = pTaskManager->emplaceTask( name, TaskDelegate{} );
                    if ( marker.runAfter( handle ) )
                    {
                        pTaskManager->addToTaskGroup( *pJobGroup, marker, name ); // 제출 전에 넣는다
                        marker.submit();
                    }
                }
                handle.submit();
                return handle;
            }

            /**
             * @brief 에디터가 낸 백그라운드 잡(파일 스캔 · 현지화 로드 · 참조 색인)이 아직 돌면 기다림입니다(자동화 차단기 `EditorBackgroundJobs`).
             * @details 시나리오의 정지 판정(`EditorStabilityWait`)과 `<Pass/>` 가 이 잡을 기다린다 — 패널이 "Loading..." 을 그리는 동안 찍은 캡처 · 본 값이 정지 상태가 아니었다(데이터 표 창).
             *          언리얼 Automation 이 캡처 앞에서 비동기 일(`FlushAsyncLoading` · 셰이더 컴파일)을 비우는 것과 같은 자리다. 잡은 한 곳(`submitJob`)에서 내므로 하나도 빠지지 않는다.
             */
            static AutomationReadiness getBackgroundJobsReadiness()
            {
                const EditorBackgroundJobSubsystem* pJobs        = editor::EditorSubsystem::findSubsystem<EditorBackgroundJobSubsystem>(); // 선택: 편집기를 켜지 않은 실행에는 없다
                TaskSubsystem*                      pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>();
                if ( pJobs == nullptr || pTaskManager == nullptr )
                    return AutomationReadiness::notApplicable();
                const TaskGroupHandle& taskGroup = pJobs->getTaskGroup();
                if ( pTaskManager->isTaskGroupComplete( taskGroup ) )
                    return AutomationReadiness::ready();
                // 남은 잡 수가 진척이다(오래 기다리면 `AutomationBlocker::describeActiveBlockers` 가 그 수를 찍는다).
                return AutomationReadiness::waiting( static_cast<uint64>( pTaskManager->getTaskGroupPendingCount( taskGroup ) ), "editor background jobs (file scan, localization load, reference index) are running" );
            }
        };
    } // namespace

    TaskHandle EditorBackgroundJobSubsystem::submitAfter( string_view name, const TaskArgsDelegate& delegate, const TaskArgs& args, const TaskHandle& after )
    {
        return EditorBackgroundJobInternal::submitJob( name, delegate, args, nullptr, &after );
    }

    void EditorBackgroundJobSubsystem::submit( string_view name, const TaskArgsDelegate& delegate, const TaskArgs& args, TaskGroupHandle& inoutJobGroup )
    {
        (void)EditorBackgroundJobInternal::submitJob( name, delegate, args, &inoutJobGroup, nullptr );
    }

    void EditorBackgroundJobSubsystem::wait( const TaskGroupHandle& jobGroup, string_view owner )
    {
        TaskSubsystem* pTaskManager = editor::EditorSubsystem::findSubsystem<TaskSubsystem>(); // 선택: 없으면 제출이 같은 자리에서 돌았다(위) — 기다릴 것이 없다
        if ( pTaskManager != nullptr )
            pTaskManager->waitTaskGroup( jobGroup, owner );
    }

    void EditorBackgroundJobSubsystem::requestStop()
    {
        if ( EditorBackgroundJobSubsystem* pJobs = editor::EditorSubsystem::findSubsystem<EditorBackgroundJobSubsystem>() )
            pJobs->getStopSource().requestStop();
    }

    StopToken EditorBackgroundJobSubsystem::getStopSignal()
    {
        const EditorBackgroundJobSubsystem* pJobs = editor::EditorSubsystem::findSubsystem<EditorBackgroundJobSubsystem>();
        return pJobs != nullptr ? pJobs->getStopSource().getToken() : StopToken{};
    }

    SW_EDITOR_SUBSYSTEM( EditorBackgroundJobSubsystem );
} // namespace sw::editor

namespace sw
{
    SW_STATIC_REGISTRATION( AutomationBlocker, editorBackgroundJobs, "EditorBackgroundJobs", &editor::EditorBackgroundJobInternal::getBackgroundJobsReadiness, AutomationBlockScope::Finish );
} // namespace sw
