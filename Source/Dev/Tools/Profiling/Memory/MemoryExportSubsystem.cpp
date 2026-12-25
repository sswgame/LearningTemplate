#include "pch.h"

#include "Dev/Tools/Profiling/Memory/MemoryExportSubsystem.h"

#include "Core/CommandLine/CommandLine.h"
#include "Core/Log/Logger.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Task/TaskSubsystem.h"

#include "Dev/Engine/Diagnostics/Automation/AutomationStepRegistry.h"
#include "Dev/Engine/Diagnostics/Automation/AutomationWatchRegistration.h"
#include "Dev/Tools/DevToolsArguments.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotExport.h"
#include "Dev/Tools/Profiling/Memory/MemorySnapshotSources.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/System/Config/ConfigSubsystem.h"

namespace sw
{
    namespace
    {
        struct MemoryExportSubsystemInternal
        {
            /** @brief 남은 쓰기를 시나리오 끝(`<Pass/>`)과 에디터 정지 대기가 기다린다 — 쓰기가 끝나기 전에 파일을 읽는 단계가 오지 않게. */
            static AutomationReadiness getPendingWriteReadiness()
            {
                const MemoryExportSubsystem* pExport = engine::findSubsystem<MemoryExportSubsystem>();
                if ( pExport == nullptr )
                    return AutomationReadiness::notApplicable();
                const uint32 pendingCount = pExport->getPendingWriteCount();
                if ( pendingCount == 0 )
                    return AutomationReadiness::ready();
                return AutomationReadiness::waiting( pendingCount, "memory exports are writing CSV files" );
            }

            /** @brief 감시 값 `Memory.TagCount` 입니다. 등록 매크로가 함수를 템플릿 인자로 받으므로 람다가 아닌 이름 붙은 함수다(C++17). */
            [[nodiscard]] static bool tryGetTagCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                outValue = static_cast<float64>( kMemoryTagCount );
                return true;
            }

            /** @brief 감시 값 `Memory.ExportPendingWrites` — 워커에서 쓰는 중인 메모리 내보내기 수입니다. */
            [[nodiscard]] static bool tryGetPendingWriteCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const MemoryExportSubsystem* pExport = engine::findSubsystem<MemoryExportSubsystem>();
                if ( pExport == nullptr ) // 개발 호스트는 늘 세운다 — 없으면 버그
                {
                    SW_LOG_ERROR_ID( "MemoryExport.WatchSubsystemMissing", "[Scenario] watch Memory.ExportPendingWrites: MemoryExportSubsystem is missing" );
                    return false;
                }
                outValue = static_cast<float64>( pExport->getPendingWriteCount() );
                return true;
            }
        };
    } // namespace

    SW_AUTOMATION_WATCH( memoryTagCount, "Memory.TagCount", "Memory tags this build counts (the rows of a Tags sheet)", &MemoryExportSubsystemInternal::tryGetTagCount, Simulation );
    SW_AUTOMATION_BLOCKER( memoryExportWrites, "MemoryExportWrites", &MemoryExportSubsystemInternal::getPendingWriteReadiness, Finish );
    SW_AUTOMATION_WATCH( memoryExportPendingWrites, "Memory.ExportPendingWrites", "Memory snapshot CSV exports still being written on a worker",
                         &MemoryExportSubsystemInternal::tryGetPendingWriteCount, Simulation );

    MemoryExportSubsystem::MemoryExportSubsystem()
        : _writeStage{}
    {
    }

    void MemoryExportSubsystem::shutdownSubsystem()
    {
        if ( _writeStage.isValid() )
            engine::getSubsystem<TaskSubsystem>().waitTaskGroup( _writeStage, "MemoryExportSubsystem::shutdown" );
    }

    uint32 MemoryExportSubsystem::getPendingWriteCount() const
    {
        if ( _writeStage.isValid() == false )
            return 0;
        return engine::getSubsystem<TaskSubsystem>().getTaskGroupPendingCount( _writeStage );
    }

    void MemoryExportSubsystem::writeAsync( const shared_ptr<const MemorySnapshot>& pSnapshot, const AbsolutePath& folder )
    {
        // 경로는 델리게이트 인라인 버퍼(40 B)에 들지 않으므로 공유 상태로 붙잡는다.
        const auto writeNow = [pSnapshot, pFolder = make_shared<const AbsolutePath>( folder )]()
        {
            const expected<MemoryExportResult> result = MemorySnapshotExport::writeSnapshot( *pSnapshot, *pFolder );
            if ( result.has_value() == false )
                SW_LOG_WARNING_ID( "MemoryExport.Failed", "memory export: %#", result.error() );
        };
        TaskSubsystem& taskManager = engine::getSubsystem<TaskSubsystem>();
        TaskHandle     handle      = taskManager.emplaceTask( "MemoryExportWrite", SW_DELEGATE_LAMBDA( TaskDelegate, writeNow ) );
        handle.setPriority( Priority::Low );
        taskManager.addToTaskGroup( _writeStage, handle, "MemoryExportWrite" ); // 제출 전에 넣는다
        handle.submit();
    }

    void MemoryExportSubsystem::exportOnLoopEnd()
    {
        const CommandLine* pCommandLine = engine::findSubsystem<CommandLine>();
        AbsolutePath       root;
        if ( pCommandLine == nullptr || pCommandLine->getArgument( DevToolsArguments::kMemoryExport, root ) == false )
            return;
        const expected<MemorySnapshotPolicy> policy = ConfigSubsystem::readConfig( MemorySnapshotPolicy::kConfigFile );
        if ( policy.has_value() == false )
        {
            SW_LOG_ERROR_ID( "MemoryExport.NoPolicy", "-memory-export: %#", policy.error() );
            return;
        }
        const AbsolutePath folder = MemorySnapshotExport::reserveFolder( root );
        if ( folder.empty() )
            return; // 이유는 `FileUtil::reserveUniquePath` 가 남겼다
        const MemorySnapshot               snapshot = MemorySnapshotSources::captureLocal( *policy );
        const expected<MemoryExportResult> result   = MemorySnapshotExport::writeSnapshot( snapshot, folder );
        if ( result.has_value() == false )
            SW_LOG_ERROR_ID( "MemoryExport.LoopEndFailed", "-memory-export: %#", result.error() );
    }
} // namespace sw
