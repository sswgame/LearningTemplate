/**
 * @file TelemetryWatches.cpp
 * @brief 텔레메트리의 자동화 감시 값(`Telemetry.Recorded` · `Telemetry.SpoolFiles`)과 개발 명령(`telemetry.flush`)입니다.
 */
#include "pch.h"

#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"
#include "Dev/Tools/Reflection/Interface/PrivateField.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Telemetry/TelemetrySubsystem.h"

namespace sw
{
    namespace
    {
        // 스풀 파일 수는 도구만 읽는다 — 런타임에 getter 를 두지 않는다.
        template <typename TName>
        constexpr UnboundPrivateField kTelemetryWatchField{};
        template <>
        constexpr PrivateField<&TelemetrySubsystem::_spool> kTelemetryWatchField<struct TelemetrySpoolMember>{};

        /** @brief 선 텔레메트리 서비스입니다. 서지 않았으면 nullptr — "꺼져 있어 0" 과 "서비스가 없어 0" 을 가른다. */
        [[nodiscard]] TelemetrySubsystem* findInitializedTelemetry()
        {
            TelemetrySubsystem* const pTelemetry = engine::EngineScopeUtil::findSubsystem<TelemetrySubsystem>();
            return pTelemetry != nullptr && pTelemetry->isInitialized() ? pTelemetry : nullptr;
        }

        /** @brief 감시 값 `Telemetry.Recorded` 입니다. */
        [[nodiscard]] bool tryGetRecorded( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const TelemetrySubsystem* const pTelemetry = findInitializedTelemetry();
            if ( pTelemetry == nullptr )
                return false;
            outValue = static_cast<float64>( pTelemetry->getStats()._recorded );
            return true;
        }

        /** @brief 감시 값 `Telemetry.SpoolFiles` 입니다. */
        [[nodiscard]] bool tryGetSpoolFiles( const GameObjectManager* /*pManager*/, float64& outValue )
        {
            const TelemetrySubsystem* const pTelemetry = findInitializedTelemetry();
            if ( pTelemetry == nullptr )
                return false;
            vector<AbsolutePath> listFilePath;
            kTelemetryWatchField<TelemetrySpoolMember>.read( *pTelemetry ).collectFiles( listFilePath );
            outValue = static_cast<float64>( listFilePath.size() );
            return true;
        }

        /** @brief `telemetry.flush` — 모인 사건을 쓰고 스풀 워커가 앞서 받은 일(동의를 거둬 지우기 포함)을 마칠 때까지 기다립니다. */
        DevCommandResult runFlushTelemetry( const vector<string>& /*listArgument*/ )
        {
            TelemetrySubsystem* const pTelemetry = findInitializedTelemetry();
            if ( pTelemetry == nullptr )
                return DevCommandFailure::make( "telemetry is not initialized" );
            pTelemetry->flush();
            return DevCommandReply::ok( "telemetry flushed" );
        }
    } // namespace

    SW_AUTOMATION_WATCH( telemetryRecorded, "Telemetry.Recorded", "Telemetry events recorded this session (0 without consent; only grows)", &tryGetRecorded, Simulation );
    SW_AUTOMATION_WATCH( telemetrySpoolFiles, "Telemetry.SpoolFiles", "Telemetry spool files on disk (telemetry.flush waits for the spool worker first)", &tryGetSpoolFiles, Simulation );

    SW_DEV_COMMAND( TelemetryFlush, "telemetry.flush", "telemetry.flush", "Write pending telemetry events and wait for the spool worker", &runFlushTelemetry );
} // namespace sw
